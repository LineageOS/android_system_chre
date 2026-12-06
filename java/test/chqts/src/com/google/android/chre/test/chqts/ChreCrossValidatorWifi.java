/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

package com.google.android.chre.test.chqts;

import static com.google.common.truth.Truth.assertWithMessage;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.location.NanoAppBinary;
import android.net.MacAddress;
import android.net.wifi.ScanResult;
import android.net.wifi.WifiManager;
import android.os.SystemClock;
import android.util.Log;

import androidx.test.platform.app.InstrumentationRegistry;

import com.google.android.utils.chre.ChreTestUtil;
import com.google.android.utils.chre.SettingsUtil;

import org.junit.Assume;

import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Set;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

import javax.annotation.CheckReturnValue;

import dev.chre.rpc.proto.ChreApiTest.Capabilities;
import dev.chre.rpc.proto.ChreApiTest.ChreWifiConfigureScanMonitorAsyncInput;
import dev.chre.rpc.proto.ChreApiTest.ChreWifiScanEvent;
import dev.chre.rpc.proto.ChreApiTest.ChreWifiScanResult;
import dev.chre.rpc.proto.ChreApiTest.GatherEventsInput;
import dev.chre.rpc.proto.ChreApiTest.GeneralEventsMessage;
import dev.chre.rpc.proto.ChreApiTest.Status;

/**
 * WiFi Cross Validator that uses RPC-based chre_api_test nanoapp.
 */
public class ChreCrossValidatorWifi extends ContextHubChreApiTestExecutor {
    private static final String TAG = "ChreCrossValidatorWifi";

    private static final long AWAIT_WIFI_SCAN_RESULT_TIMEOUT_SEC = 30;

    /**
     * Minimum RSSI threshold to require matching. Signals weaker than this
     * on either AP or CHRE side are ignored if they are missing from the other side.
     */
    private static final int MIN_RSSI_DBM = -79;

    /** Wifi capabilities flags listed in //system/chre/chre_api/include/chre_api/chre/wifi.h */
    private static final int WIFI_CAPABILITIES_SCAN_MONITORING = 1;
    private static final int WIFI_CAPABILITIES_ON_DEMAND_SCAN = 2;
    private static final int WIFI_CAPABILITIES_VENUE_INFO = 32;

    private static final int EID_INTERWORKING = 107;
    private static final int IW_IE_LEN_WITH_VENUE_INFO = 3;
    private static final int IW_IE_LEN_WITH_VENUE_INFO_AND_HESSID = 9;

    private static final int CHRE_EVENT_WIFI_ASYNC_RESULT = 0x0310;
    private static final int CHRE_EVENT_WIFI_SCAN_RESULT = 0x0311;

    private static final int CHRE_WIFI_REQUEST_TYPE_CONFIGURE_SCAN_MONITOR = 1;

    private WifiManager mWifiManager;
    private BroadcastReceiver mWifiScanReceiver;
    private SettingsUtil mSettingsUtil;

    private boolean mInitialWifiEnabled;
    private boolean mInitialWifiScanningAlwaysEnabled;
    private boolean mInitialLocationEnabled;

    private final AtomicReference<Capabilities> mWifiCapabilities = new AtomicReference<>();
    private final AtomicBoolean mApWifiScanSuccess = new AtomicBoolean(false);
    private final CountDownLatch mAwaitApWifiSetupScan = new CountDownLatch(1);

    private volatile java.util.concurrent.Future<?> mGatherChreEventsFuture;
    private volatile boolean mIsGatheringChreEvents = false;

    /**
     * A class to hold the result of a CHRE operation or verification.
     */
    private static class Result {
        enum Status {
            VERIFICATION_PASS,
            ASYNC_PASS,
            FAIL_AND_KEEP_WAITING,
            FAIL_AND_ABORT,
            NEEDS_HOST_RETRY
        }

        private final Status mStatus;
        private final String mErrorMessage;
        private final List<ChreWifiScanResult> mExtraResults;

        Result(Status status, String errorMessage) {
            this(status, errorMessage, null);
        }

        Result(Status status, String errorMessage, List<ChreWifiScanResult> extraResults) {
            this.mStatus = status;
            this.mErrorMessage = errorMessage;
            this.mExtraResults = extraResults;
        }

        boolean isPass() {
            return mStatus == Status.VERIFICATION_PASS;
        }
    }

    private final LinkedBlockingQueue<Result> mResultQueue = new LinkedBlockingQueue<>();

    private static class ScanBatch {
        final List<ChreWifiScanResult> mResults = new ArrayList<>();
        final int mExpectedSize;
        int mLastIndex = -1;

        ScanBatch(int expectedSize) {
            this.mExpectedSize = expectedSize;
        }

        boolean isComplete() {
            return mResults.size() == mExpectedSize;
        }

        boolean isOver() {
            return mResults.size() > mExpectedSize;
        }
    }

    private final List<ScanBatch> mChreScanBatches = new ArrayList<>();
    private List<ScanResult> mApScanResultsSnapshot;
    /**
     * Threshold for result count verification. If result count > 100, we skip strict
     * count matching because AP and CHRE scan results might differ slightly due to
     * timing or environment, and CHRE memory limits might drop some results.
     */
    private static final int EXPECTED_MAX_CHRE_RESULT_CAN_HANDLE = 100;

    /**
     * Threshold for the percentage of extra results in AP compared to CHRE.
     * If the percentage of extra results is below this threshold, we retry the host scan
     * to see if the missing results appear in the next scan.
     */
    private static final int EXTRA_RESULT_THRESHOLD_PERCENT = 10;
    private static final int RESCAN_RETRY_LIMIT = 3;
    private static final int RESCAN_DELAY_MS = 2000;

    private final long mNanoAppId;

    private static class WifiVenueInfo {
        private int mVenueGroup = 0;
        private int mVenueType = 0;
    }

    /**
     * Constructs a WiFi cross validator for a dynamically loaded nanoapp.
     *
     * @param nanoapp The binary of the dynamically loaded nanoapp to test.
     */
    public ChreCrossValidatorWifi(NanoAppBinary nanoapp) {
        super(nanoapp);
        mNanoAppId = nanoapp.getNanoAppId();
        setUpWifiComponents();
    }

    /**
     * Constructs a WiFi cross validator for a statically linked (preloaded) nanoapp.
     * This constructor defaults to using the CHRE_API_TEST_NANOAPP_ID.
     */
    public ChreCrossValidatorWifi() {
        super(Arrays.asList(CHRE_API_TEST_NANOAPP_ID), true);
        mNanoAppId = CHRE_API_TEST_NANOAPP_ID;
        setUpWifiComponents();
    }

    /**
     * Initializes the WiFi manager, settings utility,
     * and scan receiver required for cross-validation.
     */
    private void setUpWifiComponents() {
        Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        mWifiManager = context.getSystemService(WifiManager.class);
        mSettingsUtil = new SettingsUtil(context);
        mWifiScanReceiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context c, Intent intent) {
                Log.i(TAG, "onReceive called");
                boolean success = intent.getBooleanExtra(WifiManager.EXTRA_RESULTS_UPDATED, false);
                mApWifiScanSuccess.set(success);
                mAwaitApWifiSetupScan.countDown();
            }
        };
        IntentFilter intentFilter = new IntentFilter();
        intentFilter.addAction(WifiManager.SCAN_RESULTS_AVAILABLE_ACTION);
        context.registerReceiver(mWifiScanReceiver, intentFilter);
    }

    /**
     * Initializes the WiFi cross validator.
     */
    @Override
    public void init() {
        super.init();
        mInitialWifiEnabled = mSettingsUtil.isWifiEnabled();
        mInitialWifiScanningAlwaysEnabled = mSettingsUtil.isWifiScanningAlwaysEnabled();
        mInitialLocationEnabled = mSettingsUtil.isLocationEnabled();

        if (!mInitialWifiEnabled) {
            mSettingsUtil.setWifi(true);
        }
        if (!mInitialWifiScanningAlwaysEnabled) {
            mSettingsUtil.setWifiScanningSettings(true);
        }

        if (!mInitialWifiEnabled || !mInitialWifiScanningAlwaysEnabled
                || !mInitialLocationEnabled) {
            waitTillSettingsPropagated();
        }

        ChreTestUtil.executeShellCommand(
                InstrumentationRegistry.getInstrumentation(),
                "cmd wifi set-verbose-logging enabled");
    }

    private void waitTillSettingsPropagated() {
        // TODO(b/485888531): Move away from sleep to waiting nanoapp response.
        try {
            for (int i = 0; i < 10; i++) {
                if (mSettingsUtil.isWifiEnabled()
                        && mSettingsUtil.isWifiScanningAlwaysEnabled()
                        && mSettingsUtil.isLocationEnabled()) {
                    break;
                }
                TimeUnit.SECONDS.sleep(1);
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            assertWithMessage("Interrupted while waiting for settings to propagate: "
                    + e.getMessage()).fail();
        }
        assertWithMessage("Settings did not propagate in time").that(mSettingsUtil.isWifiEnabled()
                        && mSettingsUtil.isWifiScanningAlwaysEnabled()
                        && mSettingsUtil.isLocationEnabled()).isTrue();
    }

    /**
     * Deinitializes the WiFi cross validator.
     */
    @Override
    public void deinit() {
        ChreTestUtil.executeShellCommand(
                InstrumentationRegistry.getInstrumentation(),
                "cmd wifi set-verbose-logging disabled");
        InstrumentationRegistry.getInstrumentation().getTargetContext()
                .unregisterReceiver(mWifiScanReceiver);

        mSettingsUtil.setWifi(mInitialWifiEnabled);
        mSettingsUtil.setWifiScanningSettings(mInitialWifiScanningAlwaysEnabled);

        super.deinit();
    }
    /**
     * Validates the WiFi scan results by comparing them with AP results.
     */
    public void validate() throws AssertionError, InterruptedException {
        checkNanoappVersion();
        checkWifiCapabilities();

        mGatherChreEventsFuture = startGatheringChreEvents();

        try {
            configureAndVerifyScanMonitor();
            startApScanAndVerifyEarlyBatches();
            waitForVerificationResult();
        } finally {
            stopGatheringChreEvents();
        }
    }

    private void checkNanoappVersion() {
        int version = ChreTestUtil.getNanoAppVersion(mContextHubManager, mContextHub, mNanoAppId);
        Log.i(TAG, "Nanoapp version: " + Integer.toHexString(version));
        assertWithMessage("Nanoapp version must be >= 0.1.0").that(version >= 0x00010000).isTrue();
    }

    private void checkWifiCapabilities() {
        Capabilities capabilities =
                com.google.android.utils.chre.ChreApiTestUtil.callUnaryRpcMethodSync(
                        getRpcClient(), "chre.rpc.ChreApiTestService.ChreWifiGetCapabilities");
        assertWithMessage("Failed to get capabilities from CHRE").that(capabilities).isNotNull();
        mWifiCapabilities.set(capabilities);
        Assume.assumeTrue("CHRE WiFi is not enabled", chreWifiHasCapabilities(capabilities));
    }

    private java.util.concurrent.Future<?> startGatheringChreEvents() {
        mIsGatheringChreEvents = true;
        GatherEventsInput gatherInput = GatherEventsInput.newBuilder()
                .addEventTypes(CHRE_EVENT_WIFI_ASYNC_RESULT)
                .addEventTypes(CHRE_EVENT_WIFI_SCAN_RESULT)
                .setEventCount(1000) // Large enough to not stop prematurely
                .setTimeoutInNs(30L * 1000 * 1000 * 1000) // 30s
                .build();

        return getRpcClient()
                .getMethodClient("chre.rpc.ChreApiTestService.GatherEvents")
                .invokeServerStreamingFuture(
                        gatherInput,
                        (GeneralEventsMessage message) -> {
                            if (!mIsGatheringChreEvents) {
                                return;
                            }
                            if (message.hasChreWifiScanEvent()) {
                                handleChreScanEvent(message.getChreWifiScanEvent());
                            } else if (message.hasChreAsyncResult()) {
                                handleAsyncResult(message.getChreAsyncResult());
                            } else {
                                Log.e(TAG, "Received unexpected event type: "
                                        + message.getDataCase());
                            }
                        });
    }

    private void stopGatheringChreEvents() {
        mIsGatheringChreEvents = false;
        if (mGatherChreEventsFuture != null) {
            mGatherChreEventsFuture.cancel(true);
        }
    }

    private Status configureScanMonitorRpc(boolean enable) {
        ChreWifiConfigureScanMonitorAsyncInput setupInput =
                ChreWifiConfigureScanMonitorAsyncInput.newBuilder()
                        .setEnable(enable)
                        .build();
        return com.google.android.utils.chre.ChreApiTestUtil.callUnaryRpcMethodSync(
                getRpcClient(), "chre.rpc.ChreApiTestService.ChreWifiConfigureScanMonitorAsync",
                setupInput);
    }

    private void configureAndVerifyScanMonitor() throws InterruptedException {
        Status status = configureScanMonitorRpc(true);
        assertWithMessage("Failed to configure scan monitor").that(status.getStatus()).isTrue();

        Result configResult = mResultQueue.poll(
                AWAIT_WIFI_SCAN_RESULT_TIMEOUT_SEC, TimeUnit.SECONDS);
        assertWithMessage("Timeout waiting for scan monitor configuration")
                .that(configResult).isNotNull();
        assertWithMessage(configResult.mErrorMessage)
                .that(configResult.mStatus == Result.Status.ASYNC_PASS).isTrue();

        // Clear any events that might have been received before/during configuration
        mResultQueue.clear();
    }

    private void startApScanAndVerifyEarlyBatches() throws InterruptedException {
        assertWithMessage("Wifi manager start scan failed").that(mWifiManager.startScan()).isTrue();
        waitForApScanResults();

        synchronized (mChreScanBatches) {
            List<ScanResult> apResults = mWifiManager.getScanResults();
            mApScanResultsSnapshot = new ArrayList<>();
            for (ScanResult result : apResults) {
                if (result.getBand() != ScanResult.WIFI_BAND_6_GHZ) {
                    mApScanResultsSnapshot.add(result);
                }
            }

            // Verify any batches that arrived before AP results were ready
            for (int i = 0; i < mChreScanBatches.size(); i++) {
                if (mChreScanBatches.get(i).isComplete()) {
                    Result result = verifyBatch(i);
                    if (result != null) {
                        mResultQueue.offer(result);
                    }
                }
            }
        }
    }

    private boolean stopMonitorAndCheckForLatePass() throws InterruptedException {
        configureScanMonitorRpc(false);

        long deadline = SystemClock.elapsedRealtimeNanos() + TimeUnit.MILLISECONDS.toNanos(500);
        while (true) {
            long remaining = deadline - SystemClock.elapsedRealtimeNanos();
            if (remaining <= 0) {
                break;
            }
            Result result = mResultQueue.poll(remaining, TimeUnit.NANOSECONDS);
            if (result != null && result.mStatus == Result.Status.VERIFICATION_PASS) {
                Log.i(TAG, "Found late passing result after stopping monitor");
                return true;
            }
        }
        return false;
    }

    private boolean executeHostRescanRetry(List<ChreWifiScanResult> extraResults)
            throws InterruptedException {
        Context context = InstrumentationRegistry.getInstrumentation().getTargetContext();
        for (int i = 0; i < RESCAN_RETRY_LIMIT; i++) {
            Log.i(TAG, "Retrying host scan " + (i + 1) + "/" + RESCAN_RETRY_LIMIT);
            TimeUnit.MILLISECONDS.sleep(RESCAN_DELAY_MS);

            final CountDownLatch retryLatch = new CountDownLatch(1);
            BroadcastReceiver retryReceiver = new BroadcastReceiver() {
                @Override
                public void onReceive(Context c, Intent intent) {
                    if (intent.getBooleanExtra(WifiManager.EXTRA_RESULTS_UPDATED, false)) {
                        retryLatch.countDown();
                    }
                }
            };
            IntentFilter intentFilter = new IntentFilter(WifiManager.SCAN_RESULTS_AVAILABLE_ACTION);
            context.registerReceiver(retryReceiver, intentFilter);

            try {
                if (!mWifiManager.startScan()) {
                    Log.w(TAG, "Host startScan failed during retry");
                    continue;
                }

                if (!retryLatch.await(AWAIT_WIFI_SCAN_RESULT_TIMEOUT_SEC, TimeUnit.SECONDS)) {
                    Log.w(TAG, "Timeout waiting for host rescan result");
                    continue;
                }

                List<ScanResult> newResultsRaw = mWifiManager.getScanResults();
                List<ScanResult> newResults = new ArrayList<>();
                for (ScanResult result : newResultsRaw) {
                    if (result.getBand() != ScanResult.WIFI_BAND_6_GHZ) {
                        newResults.add(result);
                    }
                }

                boolean allExtraFound = true;
                for (ChreWifiScanResult chreResult : extraResults) {
                    String bssid = bssidBytesToString(chreResult.getBssid().toByteArray());
                    int freq = chreResult.getPrimaryChannel();
                    ScanResult match = findMatchingApResult(bssid, freq, newResults);
                    if (match == null
                            || !chreWifiResultMatchesAp(chreResult, match, new StringBuilder())) {
                        allExtraFound = false;
                        Log.i(TAG, "Extra BSSID " + bssid + " at " + freq
                                + "MHz still missing or mismatched in host scan");
                        // This break only exits the BSSID check for the current retry
                        break;
                    }
                }
                if (allExtraFound) {
                    Log.i(TAG, "All extra BSSIDs are found in host rescan");
                    return true;
                }
            } finally {
                context.unregisterReceiver(retryReceiver);
            }
        }
        return false;
    }

    private void waitForVerificationResult() throws InterruptedException {
        // We loop here because we might receive results for older/incomplete batches
        // before the correct batch arrives. We want to pass if ANY batch succeeds within the
        // timeout.
        long deadline = SystemClock.elapsedRealtimeNanos() + TimeUnit.SECONDS.toNanos(
                AWAIT_WIFI_SCAN_RESULT_TIMEOUT_SEC);
        boolean success = false;
        String lastError = "No results received";

        while (true) {
            long remaining = deadline - SystemClock.elapsedRealtimeNanos();
            if (remaining <= 0) {
                break;
            }

            Result result = mResultQueue.poll(remaining, TimeUnit.NANOSECONDS);
            if (result != null) {
                if (result.isPass()) {
                    success = true;
                    stopMonitorAndCheckForLatePass();
                    break;
                }

                if (result.mStatus == Result.Status.NEEDS_HOST_RETRY) {
                    configureScanMonitorRpc(false);
                    stopGatheringChreEvents();
                    synchronized (mChreScanBatches) {
                        mChreScanBatches.clear();
                    }
                    mResultQueue.clear();

                    if (executeHostRescanRetry(result.mExtraResults)) {
                        success = true;
                        break;
                    } else {
                        assertWithMessage("Host rescan retry failed. Last error: "
                                + result.mErrorMessage).fail();
                    }
                }

                lastError = result.mErrorMessage;
                if (result.mStatus == Result.Status.FAIL_AND_ABORT) {
                    if (stopMonitorAndCheckForLatePass()) {
                        success = true;
                        break;
                    }
                    assertWithMessage("CHRE scan results verification failed (Abort): "
                            + lastError).fail();
                }

                Log.w(TAG, "Received failed result, keeping waiting: " + lastError);
            }
        }

        if (!success && stopMonitorAndCheckForLatePass()) {
            success = true;
        }

        assertWithMessage("CHRE scan results verification failed. Last error: " + lastError)
                .that(success).isTrue();
    }

    /**
     * Checks if CHRE wifi has the required capabilities.
     * @param capabilities The wifi capabilities message from CHRE.
     * @return true if CHRE wifi has the necessary capabilities to run the test.
     */
    private boolean chreWifiHasCapabilities(Capabilities capabilities) {
        return (capabilities.getCapabilities() & WIFI_CAPABILITIES_SCAN_MONITORING) != 0
                && (capabilities.getCapabilities() & WIFI_CAPABILITIES_ON_DEMAND_SCAN) != 0;
    }

    /**
     * Waits for AP scan results to be available.
     */
    private void waitForApScanResults() throws InterruptedException {
        boolean success = mAwaitApWifiSetupScan.await(AWAIT_WIFI_SCAN_RESULT_TIMEOUT_SEC,
                                                      TimeUnit.SECONDS);
        assertWithMessage("Timeout waiting for AP scan results").that(success).isTrue();
        assertWithMessage("AP wifi scan failed").that(mApWifiScanSuccess.get()).isTrue();
    }

    private void handleAsyncResult(dev.chre.rpc.proto.ChreApiTest.ChreAsyncResult result) {
        if (result.getRequestType() == CHRE_WIFI_REQUEST_TYPE_CONFIGURE_SCAN_MONITOR) {
            if (result.getSuccess()) {
                mResultQueue.offer(new Result(Result.Status.ASYNC_PASS, null));
            } else {
                mResultQueue.offer(new Result(Result.Status.FAIL_AND_ABORT,
                        "Async operation failed. Type: " + result.getRequestType()
                        + ", Error: " + result.getErrorCode()));
            }
        } else {
            Log.e(TAG, "Received unexpected async result type: " + result.getRequestType());
        }
    }

    private void handleChreScanEvent(ChreWifiScanEvent event) {
        synchronized (mChreScanBatches) {
            ScanBatch lastBatch = mChreScanBatches.isEmpty()
                    ? null : mChreScanBatches.get(mChreScanBatches.size() - 1);

            int eventIndex = event.getEventIndex();
            ScanBatch targetBatch;
            // TODO(b/486040497): Create a new field in ChreWifiScanEvent to make sure we
            // are receiving events in order.
            if (lastBatch != null && !lastBatch.isComplete()) {
                // Continuation of the current batch
                if (eventIndex != lastBatch.mLastIndex + 1 && eventIndex != lastBatch.mLastIndex) {
                    setFatalErrorStr("Received out-of-order event. Expected index "
                            + (lastBatch.mLastIndex + 1) + " or " + lastBatch.mLastIndex
                            + ", got " + eventIndex);
                }
                targetBatch = lastBatch;
            } else {
                if (eventIndex != 0) {
                    setFatalErrorStr(
                            "Dropping event because it's not a start of a new batch (Index "
                            + eventIndex + " != 0).");
                    return;
                }
                targetBatch = new ScanBatch(event.getTotalNumResults());
                mChreScanBatches.add(targetBatch);
            }

            targetBatch.mLastIndex = eventIndex;
            targetBatch.mResults.addAll(event.getResultsList());

            if (targetBatch.isOver()) {
                String error = "Batch overflow! Expected " + targetBatch.mExpectedSize
                        + " but got " + targetBatch.mResults.size();
                Log.e(TAG, error);
                mResultQueue.offer(new Result(Result.Status.FAIL_AND_ABORT, error));
            } else if (targetBatch.isComplete()) {
                Log.i(TAG, "Batch " + (mChreScanBatches.size() - 1) + " complete.");
                Result result = verifyBatch(mChreScanBatches.size() - 1);
                if (result != null) {
                    mResultQueue.offer(result);
                }
            }
        }
    }

    @CheckReturnValue
    private Result verifyBatch(long scanIndex) {
        synchronized (mChreScanBatches) {
            ScanBatch batch = null;
            if (scanIndex < mChreScanBatches.size()) {
                batch = mChreScanBatches.get((int) scanIndex);
            }
            if (batch == null) {
                return null;
            }

            List<ChreWifiScanResult> chreResults = batch.mResults;
            List<ScanResult> apResults = mApScanResultsSnapshot;
            if (apResults == null) {
                Log.i(TAG, "AP results not ready for batch " + scanIndex);
                return null;
            }

            int apCount = apResults.size();
            int chreCount = chreResults.size();
            int strongApCount = 0;
            for (ScanResult r : apResults) {
                if (r.level >= MIN_RSSI_DBM) {
                    strongApCount++;
                }
            }
            int expectedMinCount = Math.min(strongApCount, EXPECTED_MAX_CHRE_RESULT_CAN_HANDLE);

            Log.i(TAG, "Counts: AP=" + apCount + " (strong=" + strongApCount + "), CHRE="
                       + chreCount + ", MAX=" + EXPECTED_MAX_CHRE_RESULT_CAN_HANDLE);
            if (chreCount < expectedMinCount) {
                String error = String.format(Locale.US,
                        "Count too low: AP=%d (strong=%d), CHRE=%d, expected at least %d; ",
                        apCount, strongApCount, chreCount, expectedMinCount);
                return new Result(Result.Status.FAIL_AND_KEEP_WAITING, error);
            }

            StringBuilder errorMsg = new StringBuilder();
            if (!checkDuplicateChreResults(chreResults, errorMsg)) {
                return new Result(Result.Status.FAIL_AND_KEEP_WAITING, errorMsg.toString());
            }

            return verifyChreResultsMatchAp(chreResults, apResults);
        }
    }

    @CheckReturnValue
    private Result verifyChreResultsMatchAp(List<ChreWifiScanResult> chreResults,
                                            List<ScanResult> apResults) {
        boolean allMatched = true;
        StringBuilder errorMsg = new StringBuilder();
        Set<String> seenApResults = new HashSet<>();
        Set<ChreWifiScanResult> matchedChreResults = new HashSet<>();
        List<ChreWifiScanResult> extraChreResults = new ArrayList<>();

        // Pass 1: Exact matching (BSSID + Frequency) for all CHRE results
        for (ChreWifiScanResult chreResult : chreResults) {
            String chreBssid = bssidBytesToString(chreResult.getBssid().toByteArray());
            int chreFreq = chreResult.getPrimaryChannel();
            ScanResult match =
                findExactMatchingApResult(chreBssid, chreFreq, apResults, seenApResults);
            if (match != null) {
                String uniqueKey = match.BSSID.toLowerCase(Locale.US) + "@" + match.frequency;
                if (!chreWifiResultMatchesAp(chreResult, match, errorMsg)) allMatched = false;
                seenApResults.add(uniqueKey);
                matchedChreResults.add(chreResult);
            }
        }

        // Pass 2: Fallback matching (BSSID only) for remaining unmatched CHRE results
        for (ChreWifiScanResult chreResult : chreResults) {
            if (matchedChreResults.contains(chreResult)) {
                continue;
            }
            String chreBssid = bssidBytesToString(chreResult.getBssid().toByteArray());
            int chreFreq = chreResult.getPrimaryChannel();
            ScanResult match = findBssidOnlyMatchingApResult(chreBssid, apResults, seenApResults);
            if (match != null) {
                Log.w(TAG, String.format(Locale.US,
                        "Pass 2 Fallback: Matched BSSID %s without frequency: CHRE=%dMHz, AP=%dMHz",
                        chreBssid, chreFreq, match.frequency));
                String uniqueKey = match.BSSID.toLowerCase(Locale.US) + "@" + match.frequency;
                if (!chreWifiResultMatchesAp(chreResult, match, errorMsg)) allMatched = false;
                seenApResults.add(uniqueKey);
                matchedChreResults.add(chreResult);
            }
        }

        // Pass 3: Process remaining unmatched CHRE results
        for (ChreWifiScanResult chreResult : chreResults) {
            if (!matchedChreResults.contains(chreResult)) {
                String chreBssid = bssidBytesToString(chreResult.getBssid().toByteArray());
                int chreFreq = chreResult.getPrimaryChannel();
                if (chreResult.getRssi() < MIN_RSSI_DBM) {
                    Log.i(TAG, "Ignoring CHRE BSSID not in AP: " + chreBssid + " at "
                            + chreFreq + "MHz due to low RSSI: " + chreResult.getRssi() + "dBm");
                    continue;
                }
                if (chreResult.getSsid().isEmpty()) {
                    Log.i(TAG, "Ignoring CHRE BSSID not in AP: " + chreBssid + " at "
                            + chreFreq + "MHz due to empty SSID (hidden network)");
                    continue;
                }
                String chreLog = String.format(Locale.US,
                        "BSSID: %s, SSID: \"%s\", RSSI: %ddBm, Band: %d, Ch: %dMHz, Age: %dms",
                        chreBssid, chreResult.getSsid(), chreResult.getRssi(),
                        chreResult.getBand(), chreResult.getPrimaryChannel(),
                        chreResult.getAgeMs());
                Log.i(TAG, "CHRE BSSID not found in AP. CHRE result -> " + chreLog);
                errorMsg.append("CHRE BSSID not in AP: ").append(chreBssid).append(" at ")
                        .append(chreFreq).append("MHz; ");
                extraChreResults.add(chreResult);
            }
        }

        if (!allMatched) {
            return new Result(Result.Status.FAIL_AND_KEEP_WAITING, errorMsg.toString());
        }

        List<String> missingApResults = new ArrayList<>();
        for (ScanResult apResult : apResults) {
            String bssid = apResult.BSSID.toLowerCase(Locale.US);
            String uniqueKey = bssid + "@" + apResult.frequency;
            if (!seenApResults.contains(uniqueKey)) {
                if (apResult.level < MIN_RSSI_DBM) {
                    Log.i(TAG, "Ignoring AP BSSID not in CHRE: " + bssid + " at "
                            + apResult.frequency + "MHz due to low RSSI: " + apResult.level
                            + "dBm");
                    continue;
                }
                if (apResult.SSID == null || apResult.SSID.isEmpty()) {
                    Log.i(TAG, "Ignoring AP BSSID not in CHRE: " + bssid + " at "
                            + apResult.frequency + "MHz due to empty SSID (hidden network)");
                    continue;
                }
                String apLog = String.format(Locale.US,
                        "BSSID: %s, SSID: \"%s\", RSSI: %ddBm, Freq: %dMHz, TS: %dus",
                        apResult.BSSID, apResult.SSID, apResult.level,
                        apResult.frequency, apResult.timestamp);
                Log.i(TAG, "AP BSSID not found in CHRE. AP result -> " + apLog);
                missingApResults.add(bssid + " at " + apResult.frequency + "MHz");
            }
        }

        if (!missingApResults.isEmpty()
                && apResults.size() <= EXPECTED_MAX_CHRE_RESULT_CAN_HANDLE) {
            for (String resultKey : missingApResults) {
                errorMsg.append("AP BSSID not in CHRE: ").append(resultKey).append("; ");
            }
            return new Result(Result.Status.FAIL_AND_KEEP_WAITING, errorMsg.toString());
        }

        if (!extraChreResults.isEmpty()) {
            if (extraChreResults.size() * 100 / chreResults.size()
                    <= EXTRA_RESULT_THRESHOLD_PERCENT) {
                return new Result(Result.Status.NEEDS_HOST_RETRY, errorMsg.toString(),
                        extraChreResults);
            }
            return new Result(Result.Status.FAIL_AND_KEEP_WAITING, errorMsg.toString());
        }

        return new Result(Result.Status.VERIFICATION_PASS, null);
    }

    private boolean chreWifiResultMatchesAp(ChreWifiScanResult chreResult, ScanResult apResult,
                                            StringBuilder errorMsg) {
        if (!chreResult.getSsid().equals(apResult.SSID)) {
            Log.i(TAG, String.format(Locale.US, "SSID mismatch. AP BSSID: %s, AP SSID: \"%s\", "
                    + "CHRE SSID: \"%s\"",
                    apResult.BSSID, apResult.SSID, chreResult.getSsid()));
            errorMsg.append("SSID mismatch for ").append(apResult.BSSID).append("; ");
            return false;
        }
        if ((mWifiCapabilities.get().getCapabilities() & WIFI_CAPABILITIES_VENUE_INFO) == 0) {
            return true;
        }
        WifiVenueInfo venueInfo = getVenueInfo(apResult);
        if (chreResult.getVenueGroup() != venueInfo.mVenueGroup
                || chreResult.getVenueType() != venueInfo.mVenueType) {
            Log.i(TAG, String.format(Locale.US,
                    "Venue mismatch for %s. AP Venue: %d/%d, CHRE Venue: %d/%d",
                    apResult.BSSID, venueInfo.mVenueGroup, venueInfo.mVenueType,
                    chreResult.getVenueGroup(), chreResult.getVenueType()));
            errorMsg.append("Venue mismatch for ").append(apResult.BSSID)
                    .append(". AP: ").append(venueInfo.mVenueGroup).append("/")
                    .append(venueInfo.mVenueType).append(", CHRE: ")
                    .append(chreResult.getVenueGroup()).append("/")
                    .append(chreResult.getVenueType()).append("; ");
            return false;
        }
        return true;
    }

    private boolean checkDuplicateChreResults(List<ChreWifiScanResult> chreResults,
                                              StringBuilder errorMsg) {
        boolean noDuplicates = true;
        Set<String> seenChreKeys = new HashSet<>();
        for (ChreWifiScanResult chreResult : chreResults) {
            String chreBssid = bssidBytesToString(chreResult.getBssid().toByteArray());
            int chreFreq = chreResult.getPrimaryChannel();
            String uniqueKey = chreBssid.toLowerCase(Locale.US) + "@" + chreFreq;
            if (!seenChreKeys.add(uniqueKey)) {
                errorMsg.append("Duplicate CHRE BSSID: ").append(chreBssid).append(" at ")
                        .append(chreFreq).append("MHz; ");
                noDuplicates = false;
            }
        }
        return noDuplicates;
    }

    private WifiVenueInfo getVenueInfo(ScanResult result) {
        WifiVenueInfo venueInfo = new WifiVenueInfo();
        if (android.os.Build.VERSION.SDK_INT < android.os.Build.VERSION_CODES.R) {
            return venueInfo;
        }
        List<ScanResult.InformationElement> elements = result.getInformationElements();
        if (elements != null) {
            for (ScanResult.InformationElement element : elements) {
                if (element != null && element.getId() == EID_INTERWORKING) {
                    ByteBuffer payload = element.getBytes();
                    if (payload.limit() == IW_IE_LEN_WITH_VENUE_INFO
                            || payload.limit() == IW_IE_LEN_WITH_VENUE_INFO_AND_HESSID) {
                        venueInfo.mVenueGroup = convertBufferByte(payload, 1);
                        venueInfo.mVenueType = convertBufferByte(payload, 2);
                        break;
                    } else {
                        Log.e(TAG, "Ignoring Interworking IE with unexpected length: "
                                + payload.limit());
                    }
                }
            }
        }
        return venueInfo;
    }

    private static int convertBufferByte(ByteBuffer buffer, int index) {
        if (buffer.limit() > index) {
            return Byte.toUnsignedInt(buffer.get(index));
        }
        return 0;
    }

    private ScanResult findExactMatchingApResult(String bssid, int freq,
            List<ScanResult> apResults, Set<String> matchedApKeys) {
        for (ScanResult apResult : apResults) {
            String key = apResult.BSSID.toLowerCase(Locale.US) + "@" + apResult.frequency;
            if (!matchedApKeys.contains(key)
                    && apResult.BSSID.equalsIgnoreCase(bssid)
                    && apResult.frequency == freq) {
                return apResult;
            }
        }
        return null;
    }

    private ScanResult findBssidOnlyMatchingApResult(String bssid,
            List<ScanResult> apResults, Set<String> matchedApKeys) {
        for (ScanResult apResult : apResults) {
            String key = apResult.BSSID.toLowerCase(Locale.US) + "@" + apResult.frequency;
            if (!matchedApKeys.contains(key) && apResult.BSSID.equalsIgnoreCase(bssid)) {
                return apResult;
            }
        }
        return null;
    }

    private ScanResult findMatchingApResult(String bssid, int freq,
            List<ScanResult> apResults) {
        ScanResult match = findExactMatchingApResult(bssid, freq, apResults, new HashSet<>());
        if (match != null) {
            return match;
        }
        return findBssidOnlyMatchingApResult(bssid, apResults, new HashSet<>());
    }

    private String bssidBytesToString(byte[] bssid) {
        if (bssid == null || bssid.length != 6) {
            StringBuilder errorMsg = new StringBuilder("Invalid BSSID received from CHRE: ");
            if (bssid == null) {
                errorMsg.append("null");
            } else {
                errorMsg.append("length ").append(bssid.length).append(" [");
                for (int i = 0; i < bssid.length; i++) {
                    if (i > 0) errorMsg.append(":");
                    errorMsg.append(String.format(Locale.US, "%02x", bssid[i] & 0xFF));
                }
                errorMsg.append("]");
            }
            String error = errorMsg.toString();
            Log.e(TAG, error);
            setFatalErrorStr(error);
            return "invalid_bssid";
        }
        return MacAddress.fromBytes(bssid).toString();
    }

    protected void setErrorStr(String errorStr) {
        mResultQueue.offer(new Result(Result.Status.FAIL_AND_KEEP_WAITING, errorStr));
    }

    protected void setFatalErrorStr(String errorStr) {
        // TODO(b/397357827): Platform bug - CHRE sending out-of-order events or invalid batches.
        mResultQueue.offer(new Result(Result.Status.FAIL_AND_ABORT, errorStr));
    }
}
