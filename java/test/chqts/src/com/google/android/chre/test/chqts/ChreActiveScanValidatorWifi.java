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

import android.content.pm.PackageManager;
import android.hardware.location.NanoAppBinary;
import android.net.wifi.ScanResult;
import android.net.wifi.WifiScanner;
import android.os.SystemClock;
import android.util.Log;

import androidx.test.platform.app.InstrumentationRegistry;

import com.google.android.utils.chre.ChreTestUtil;
import com.google.android.utils.chre.SettingsUtil;

import org.junit.Assume;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Optional;
import java.util.Set;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicLong;
import java.util.concurrent.atomic.AtomicReference;

import dev.chre.rpc.proto.ChreApiTest.Capabilities;
import dev.chre.rpc.proto.ChreApiTest.ChreAsyncResult;
import dev.chre.rpc.proto.ChreApiTest.ChreWifiRequestScanAsyncInput;
import dev.chre.rpc.proto.ChreApiTest.ChreWifiScanEvent;
import dev.chre.rpc.proto.ChreApiTest.ChreWifiScanResult;
import dev.chre.rpc.proto.ChreApiTest.GatherEventsInput;
import dev.chre.rpc.proto.ChreApiTest.GeneralEventsMessage;
import dev.chre.rpc.proto.ChreApiTest.Status;

/**
 * WiFi Active Scan Cross Validator.
 *
 * Verifies CHRE Wi-Fi active scans against the host Application Processor (AP) scans
 * across different power modes and DFS settings.
 *
 * Validation checks:
 * 1. Overall AP Match Rate: At least MIN_MATCH_RATE of APs >=
 *    ELIGIBLE_RSSI_THRESHOLD_DBM must be detected by CHRE.
 * 2. Strong AP Consistency: Reliable APs (avg RSSI >=
 *    CONSISTENT_AP_RSSI_THRESHOLD_DBM) must be consistently seen by CHRE.
 * 3. RSSI Accuracy: Matched APs must have bounded mean delta and standard deviation.
 */
public class ChreActiveScanValidatorWifi extends ContextHubChreApiTestExecutor {
    private static final String TAG = "ChreActiveScanValidatorWifi";

    private static final long AWAIT_WIFI_SCAN_RESULT_TIMEOUT_SEC = 30;
    private static final int WIFI_CAPABILITIES_ON_DEMAND_SCAN = 2;

    private static final int CHRE_EVENT_WIFI_ASYNC_RESULT = 0x0310;
    private static final int CHRE_EVENT_WIFI_SCAN_RESULT = 0x0311;
    private static final int CHRE_WIFI_REQUEST_TYPE_REQUEST_SCAN = 2;

    private static final int RSSI_INDIVIDUAL_TOLERANCE_DBM = 15;

    private static final int TEST_ITERATIONS = 5;
    private static final double MIN_MATCH_RATE = 0.70;
    private static final int ELIGIBLE_RSSI_THRESHOLD_DBM = -80;
    private static final double RSSI_MEAN_DELTA_LIMIT_DBM = 5.0;

    // Leaving 1 dBm as headroom for the "strong AP" definition.
    private static final double CONSISTENT_AP_RSSI_THRESHOLD_DBM = -69.0;

    private static final int LOCATION_SETTING_TIMEOUT_SEC = 10;
    private static final int SETTINGS_PROPAGATION_MAX_WAIT_SEC = 10;

    private static final long CHRE_ASYNC_RESULT_TIMEOUT_SEC = 5;
    private static final int CHRE_ERROR_BUSY = 3;

    private static final long CHRE_SCAN_COOKIE = 5555L;

    private static final int EVENT_GATHER_COUNT = 1000;
    private static final long EVENT_GATHER_TIMEOUT_NS = 900L * 1000 * 1000 * 1000;

    private static final int BSSID_LENGTH_BYTES = 6;

    // Definitions of the following constants can be found in:
    // system/chre/chre_api/include/chre_api/chre/wifi.h
    private static final int CHRE_WIFI_SCAN_TYPE_NO_PREFERENCE = 3;
    private static final int CHRE_WIFI_CHANNEL_SET_NON_DFS = 0;
    private static final int CHRE_WIFI_CHANNEL_SET_ALL = 1;
    private static final int CHRE_WIFI_RADIO_CHAIN_PREF_LOW_LATENCY = 1;
    private static final int CHRE_WIFI_RADIO_CHAIN_PREF_LOW_POWER = 2;
    private static final int CHRE_WIFI_RADIO_CHAIN_PREF_HIGH_ACCURACY = 3;

    private WifiScanner mWifiScanner;
    private WifiScanner.ScanListener mApScanListener;
    private SettingsUtil mSettingsUtil;

    private boolean mInitialWifiEnabled;
    private boolean mInitialWifiScanningAlwaysEnabled;
    private boolean mInitialLocationEnabled;

    private final AtomicReference<Capabilities> mWifiCapabilities = new AtomicReference<>();
    private final List<ScanResult> mApScanResults = new ArrayList<>();

    private final AtomicReference<CountDownLatch> mApScanLatch = new AtomicReference<>();
    private final AtomicBoolean mApWifiScanSuccess = new AtomicBoolean(false);

    private static class IterationResult {
        final List<ScanResult> mApResults;
        final List<ChreWifiScanResult> mChreResults;
        final long mChreReferenceTimeNs;
        final String mErrorMessage;

        IterationResult(List<ScanResult> apResults, List<ChreWifiScanResult> chreResults,
                        long chreReferenceTimeNs) {
            this(apResults, chreResults, chreReferenceTimeNs, null);
        }

        IterationResult(List<ScanResult> apResults, List<ChreWifiScanResult> chreResults,
                        long chreReferenceTimeNs, String errorMessage) {
            mApResults = apResults;
            mChreResults = chreResults;
            mChreReferenceTimeNs = chreReferenceTimeNs;
            mErrorMessage = errorMessage;
        }

        boolean isSuccess() {
            return mErrorMessage == null;
        }
    }

    private static class ChreBusyException extends RuntimeException {
        ChreBusyException(String message) {
            super(message);
        }
    }

    private static class ChreTimeoutException extends RuntimeException {
        ChreTimeoutException(String message) {
            super(message);
        }
    }

    private final LinkedBlockingQueue<IterationResult> mIterationResultQueue =
            new LinkedBlockingQueue<>();

    private final AtomicLong mApScanStartTime = new AtomicLong(0);
    private final AtomicLong mApScanEndTime = new AtomicLong(0);
    private final AtomicLong mChreScanStartTime = new AtomicLong(0);
    private final AtomicLong mChreScanEndTime = new AtomicLong(0);

    private final AtomicReference<CompletableFuture<ChreAsyncResult>> mChreAsyncResultFuture =
            new AtomicReference<>();

    private static class ScanBatch {
        final List<ChreWifiScanResult> mResults = new ArrayList<>();
        final int mExpectedSize;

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

    private enum PowerMode {
        LOW_LATENCY,
        LOW_POWER,
        HIGH_ACCURACY
    }

    private final Object mChreScanBatchLock = new Object();
    private Optional<ScanBatch> mChreScanBatch = Optional.empty();

    public ChreActiveScanValidatorWifi(NanoAppBinary nanoapp) {
        super(nanoapp);
        setUpWifiComponents();
    }

    public ChreActiveScanValidatorWifi() {
        super(Arrays.asList(CHRE_API_TEST_NANOAPP_ID), true);
        setUpWifiComponents();
    }

    private void setUpWifiComponents() {
        mWifiScanner = mContext.getSystemService(WifiScanner.class);
        mSettingsUtil = new SettingsUtil(mContext);
    }

    @Override
    public void init() {
        super.init();
        mInitialWifiEnabled = mSettingsUtil.isWifiEnabled();
        mInitialWifiScanningAlwaysEnabled = mSettingsUtil.isWifiScanningAlwaysEnabled();
        mInitialLocationEnabled = mSettingsUtil.isLocationEnabled();

        checkNanoappVersion();
        checkWifiCapabilities();

        if (!mInitialWifiEnabled) {
            mSettingsUtil.setWifi(true);
        }
        if (!mInitialWifiScanningAlwaysEnabled) {
            mSettingsUtil.setWifiScanningSettings(true);
        }
        if (!mInitialLocationEnabled) {
            try {
                mSettingsUtil.setLocationMode(true, LOCATION_SETTING_TIMEOUT_SEC);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
                assertWithMessage("Interrupted while enabling location: " + e.getMessage()).fail();
            }
        }

        if (!mInitialWifiEnabled
                || !mInitialWifiScanningAlwaysEnabled
                || !mInitialLocationEnabled) {
            waitTillSettingsPropagated();
        }

        ChreTestUtil.executeShellCommand(
                InstrumentationRegistry.getInstrumentation(),
                "cmd wifi set-verbose-logging enabled");
    }

    private void waitTillSettingsPropagated() {
        try {
            for (int i = 0; i < SETTINGS_PROPAGATION_MAX_WAIT_SEC; i++) {
                if (mSettingsUtil.isWifiEnabled()
                        && mSettingsUtil.isWifiScanningAlwaysEnabled()
                        && mSettingsUtil.isLocationEnabled()) {
                    break;
                }
                TimeUnit.SECONDS.sleep(1);
            }
        } catch (InterruptedException e) {
            Thread.currentThread().interrupt();
            assertWithMessage("Interrupted while waiting for settings: " + e.getMessage()).fail();
        }
    }

    @Override
    public void deinit() {
        ChreTestUtil.executeShellCommand(
                InstrumentationRegistry.getInstrumentation(),
                "cmd wifi set-verbose-logging disabled");
        mSettingsUtil.setWifi(mInitialWifiEnabled);
        mSettingsUtil.setWifiScanningSettings(mInitialWifiScanningAlwaysEnabled);
        if (!mInitialLocationEnabled) {
            try {
                mSettingsUtil.setLocationMode(false, LOCATION_SETTING_TIMEOUT_SEC);
            } catch (InterruptedException e) {
                Thread.currentThread().interrupt();
            }
        }
        super.deinit();
    }

    /**
     * Validates the active scan behavior in both low latency and high accuracy configurations.
     */
    public void validate() throws AssertionError, InterruptedException {
        checkNanoappVersion();
        checkWifiCapabilities();

        java.util.concurrent.Future<?> gatherFuture = startGatheringEvents();
        try {
            boolean hasNetworkStackPermission =
                    mContext.checkSelfPermission("android.permission.NETWORK_STACK")
                            == PackageManager.PERMISSION_GRANTED;
            if (!hasNetworkStackPermission) {
                Log.w(TAG, "App does not have NETWORK_STACK permission. "
                        + "Only testing LOW_LATENCY scan type.");
            }

            PowerMode[] powerModeValues = hasNetworkStackPermission
                    ? new PowerMode[]{PowerMode.LOW_LATENCY, PowerMode.LOW_POWER,
                            PowerMode.HIGH_ACCURACY}
                    : new PowerMode[]{PowerMode.LOW_LATENCY};
            boolean[] enableDfsValues = {false, true};

            for (PowerMode powerMode : powerModeValues) {
                for (boolean enableDfs : enableDfsValues) {
                    String powerStr = powerMode.toString().replace('_', ' ');
                    String configName = powerStr + " (" + (enableDfs ? "DFS" : "non-DFS") + ")";

                    List<IterationResult> iterResults = new ArrayList<>();
                    for (int i = 0; i < TEST_ITERATIONS; i++) {
                        Log.i(TAG, String.format(Locale.US,
                                "Starting %s verification iteration %d/%d",
                                configName, i + 1, TEST_ITERATIONS));

                        // Clear batching context before each iteration
                        synchronized (mChreScanBatchLock) {
                            mChreScanBatch = Optional.empty();
                        }
                        mIterationResultQueue.clear();

                        IterationResult iterResult = null;
                        int maxRetries = 3;
                        for (int attempt = 0; attempt < maxRetries; attempt++) {
                            try {
                                iterResult = validateWithConfig(powerMode, enableDfs);
                                break;
                            } catch (ChreBusyException | ChreTimeoutException | AssertionError e) {
                                if (attempt == maxRetries - 1) {
                                    throw e;
                                }
                                Log.w(TAG, "Iteration failed, retrying... " + e.getMessage());
                                TimeUnit.SECONDS.sleep(3);
                            }
                        }
                        iterResults.add(iterResult);

                        // Add a small delay between iterations to let the system settle
                        TimeUnit.SECONDS.sleep(2);
                    }

                    // Verify all iterations for this config together
                    verifyAllIterations(iterResults);
                }
            }
        } finally {
            gatherFuture.cancel(true);
        }
    }

    private IterationResult validateWithConfig(PowerMode powerMode, boolean enableDfs)
            throws InterruptedException {
        mApScanLatch.set(new CountDownLatch(1));
        mApWifiScanSuccess.set(false);

        triggerApScan(powerMode, enableDfs);
        waitForApScanResults();

        // Add a delay to let the Wi-Fi chip settle and return to idle
        TimeUnit.SECONDS.sleep(1);

        mIterationResultQueue.clear();
        synchronized (mChreScanBatchLock) {
            mChreScanBatch = Optional.empty();
        }

        CompletableFuture<ChreAsyncResult> asyncResultFuture = new CompletableFuture<>();
        mChreAsyncResultFuture.set(asyncResultFuture);

        triggerChreScan(powerMode, enableDfs);

        // Wait for async result first
        ChreAsyncResult asyncResult;
        try {
            asyncResult = asyncResultFuture.get(
                    CHRE_ASYNC_RESULT_TIMEOUT_SEC, TimeUnit.SECONDS);
        } catch (TimeoutException e) {
            throw new ChreTimeoutException("Timeout waiting for CHRE scan async result");
        } catch (ExecutionException e) {
            throw new RuntimeException("Error waiting for CHRE scan async result", e);
        } finally {
            mChreAsyncResultFuture.set(null);
        }
        if (!asyncResult.getSuccess()) {
            long errorCode = asyncResult.getErrorCode();
            if (errorCode == CHRE_ERROR_BUSY) {
                throw new ChreBusyException("CHRE active scan request returned BUSY");
            } else {
                throw new RuntimeException(
                        "CHRE active scan initiation failed. Error: " + errorCode);
            }
        }

        return waitForIterationResult();
    }

    private void triggerApScan(PowerMode powerMode, boolean enableDfs) {
        WifiScanner.ScanSettings settings = new WifiScanner.ScanSettings();

        switch (powerMode) {
            case HIGH_ACCURACY:
                settings.type = WifiScanner.SCAN_TYPE_HIGH_ACCURACY;
                break;
            case LOW_POWER:
                settings.type = WifiScanner.SCAN_TYPE_LOW_POWER;
                break;
            case LOW_LATENCY:
                settings.type = WifiScanner.SCAN_TYPE_LOW_LATENCY;
                break;
        }

        if (enableDfs) {
            settings.band = WifiScanner.WIFI_BAND_BOTH_WITH_DFS;
        } else {
            settings.band = WifiScanner.WIFI_BAND_BOTH;
        }

        mApScanListener = new WifiScanner.ScanListener() {
            @Override
            public void onSuccess() {
                Log.i(TAG, "AP WifiScanner requested active scan dispatched cleanly.");
            }

            @Override
            public void onFailure(int reason, String description) {
                Log.e(TAG, "AP WifiScanner execution error code: " + reason
                        + " - " + description);
                mApWifiScanSuccess.set(false);
                mApScanLatch.get().countDown();
            }

            @Override
            public void onPeriodChanged(int periodInMs) {}

            @Override
            public void onResults(WifiScanner.ScanData[] results) {
                if (results != null && results.length > 0) {
                    synchronized (mApScanResults) {
                        mApScanResults.clear();
                        mApScanResults.addAll(Arrays.asList(results[0].getResults()));
                    }
                    mApWifiScanSuccess.set(true);
                } else {
                    mApWifiScanSuccess.set(false);
                }
                mApScanLatch.get().countDown();
            }

            @Override
            public void onFullResult(ScanResult fullScanResult) {}
        };

        mApScanStartTime.set(System.currentTimeMillis());
        mWifiScanner.startScan(settings, mApScanListener);
    }

    private void triggerChreScan(PowerMode powerMode, boolean enableDfs) {
        ChreWifiRequestScanAsyncInput.Builder builder = ChreWifiRequestScanAsyncInput.newBuilder();
        builder.setScanType(CHRE_WIFI_SCAN_TYPE_NO_PREFERENCE);

        if (enableDfs) {
            builder.setChannelSet(CHRE_WIFI_CHANNEL_SET_ALL);
        } else {
            builder.setChannelSet(CHRE_WIFI_CHANNEL_SET_NON_DFS);
        }

        switch (powerMode) {
            case HIGH_ACCURACY:
                builder.setRadioChainPref(CHRE_WIFI_RADIO_CHAIN_PREF_HIGH_ACCURACY);
                break;
            case LOW_POWER:
                builder.setRadioChainPref(CHRE_WIFI_RADIO_CHAIN_PREF_LOW_POWER);
                break;
            case LOW_LATENCY:
                builder.setRadioChainPref(CHRE_WIFI_RADIO_CHAIN_PREF_LOW_LATENCY);
                break;
        }
        builder.setMaxScanAgeMs(0).setCookie(CHRE_SCAN_COOKIE);

        mChreScanStartTime.set(System.currentTimeMillis());
        Status status = com.google.android.utils.chre.ChreApiTestUtil.callUnaryRpcMethodSync(
                getRpcClient(),
                "chre.rpc.ChreApiTestService.ChreWifiRequestScanAsync",
                builder.build());
        assertWithMessage("Failed to initiate CHRE active scan request via RPC")
                .that(status.getStatus()).isTrue();
    }

    private void checkNanoappVersion() {
        int version = ChreTestUtil.getNanoAppVersion(mContextHubManager, mContextHub, mNanoAppId);
        assertWithMessage("Nanoapp version must be >= 0.2.0").that(version >= 0x00020000).isTrue();
    }

    private void checkWifiCapabilities() {
        Capabilities capabilities =
                com.google.android.utils.chre.ChreApiTestUtil.callUnaryRpcMethodSync(
                        getRpcClient(), "chre.rpc.ChreApiTestService.ChreWifiGetCapabilities");
        assertWithMessage("Failed to get capabilities from CHRE").that(capabilities).isNotNull();
        mWifiCapabilities.set(capabilities);
        Assume.assumeTrue("CHRE WiFi Active Scan is not supported",
                (capabilities.getCapabilities() & WIFI_CAPABILITIES_ON_DEMAND_SCAN) != 0);
    }

    private java.util.concurrent.Future<?> startGatheringEvents() {
        GatherEventsInput gatherInput = GatherEventsInput.newBuilder()
                .addEventTypes(CHRE_EVENT_WIFI_ASYNC_RESULT)
                .addEventTypes(CHRE_EVENT_WIFI_SCAN_RESULT)
                .setEventCount(EVENT_GATHER_COUNT)
                .setTimeoutInNs(EVENT_GATHER_TIMEOUT_NS)
                .build();

        return getRpcClient()
                .getMethodClient("chre.rpc.ChreApiTestService.GatherEvents")
                .invokeServerStreamingFuture(
                        gatherInput,
                        (GeneralEventsMessage message) -> {
                            if (message.hasChreWifiScanEvent()) {
                                handleChreScanEvent(message.getChreWifiScanEvent());
                            } else if (message.hasChreAsyncResult()) {
                                handleAsyncResult(message.getChreAsyncResult());
                            }
                        });
    }

    private void waitForApScanResults() throws InterruptedException {
        boolean success = mApScanLatch.get().await(
                AWAIT_WIFI_SCAN_RESULT_TIMEOUT_SEC, TimeUnit.SECONDS);
        assertWithMessage("Timeout waiting for AP scan results").that(success).isTrue();
        assertWithMessage("AP active scan reported systemic failure")
                .that(mApWifiScanSuccess.get()).isTrue();
    }

    private void handleAsyncResult(ChreAsyncResult result) {
        if (result.getRequestType() == CHRE_WIFI_REQUEST_TYPE_REQUEST_SCAN) {
            CompletableFuture<ChreAsyncResult> asyncResultFuture = mChreAsyncResultFuture.get();
            if (asyncResultFuture != null) {
                asyncResultFuture.complete(result);
            }
        }
    }

    private void handleChreScanEvent(ChreWifiScanEvent event) {
        synchronized (mChreScanBatchLock) {
            int eventIndex = event.getEventIndex();

            if (!mChreScanBatch.isPresent() || mChreScanBatch.get().isComplete()) {
                if (eventIndex != 0) return;
                mChreScanBatch = Optional.of(new ScanBatch(event.getTotalNumResults()));
            }

            ScanBatch batch = mChreScanBatch.get();
            batch.mResults.addAll(event.getResultsList());

            if (batch.isOver()) {
                mIterationResultQueue.offer(new IterationResult(
                        null, null, 0L, "Batch overflow occurred."));
            } else if (batch.isComplete()) {
                mChreScanEndTime.set(System.currentTimeMillis());
                Log.i(TAG, "CHRE scan results complete. Duration: "
                        + (mChreScanEndTime.get() - mChreScanStartTime.get()) + " ms");

                List<ScanResult> apResultsCopy;
                synchronized (mApScanResults) {
                    apResultsCopy = new ArrayList<>(mApScanResults);
                }

                IterationResult iterResult = new IterationResult(
                        apResultsCopy,
                        new ArrayList<>(batch.mResults),
                        event.getReferenceTime()
                );
                mIterationResultQueue.offer(iterResult);
            }
        }
    }

    private void logFullResults(
            List<ChreWifiScanResult> chreResults, List<ScanResult> apResults,
            long chreReferenceTimeNs) {
        Log.i(TAG, "=== Complete AP Scan Results ===");
        for (ScanResult scanResult : apResults) {
            Log.i(TAG, String.format(Locale.US,
                    "  BSSID %s RSSI: %d, Freq: %d MHz, TS: %d ms",
                    scanResult.BSSID, scanResult.level, scanResult.frequency,
                    scanResult.timestamp / 1000));
        }
        Log.i(TAG, "=== Complete CHRE Scan Results ===");
        long refTimeMs = chreReferenceTimeNs / 1000000;
        for (ChreWifiScanResult chreResult : chreResults) {
            String bssid = bssidBytesToString(chreResult.getBssid().toByteArray());
            long tsMs = refTimeMs - chreResult.getAgeMs();
            Log.i(TAG, String.format(Locale.US,
                    "  BSSID %s RSSI: %d, Freq: %d MHz, TS: %d ms",
                    bssid, chreResult.getRssi(), chreResult.getPrimaryChannel(), tsMs));
        }
    }

    private ScanResult findMatchingApResult(String bssid, List<ScanResult> apResults) {
        for (ScanResult apResult : apResults) {
            if (apResult.BSSID.equalsIgnoreCase(bssid)) {
                return apResult;
            }
        }
        return null;
    }

    private String bssidBytesToString(byte[] bssid) {
        if (bssid == null || bssid.length != BSSID_LENGTH_BYTES) return "";
        StringBuilder builder = new StringBuilder();
        for (int i = 0; i < bssid.length; i++) {
            if (i > 0) builder.append(":");
            builder.append(String.format(Locale.US, "%02x", bssid[i] & 0xFF));
        }
        return builder.toString();
    }

    private IterationResult waitForIterationResult() throws InterruptedException {
        long deadline = SystemClock.elapsedRealtimeNanos()
                + TimeUnit.SECONDS.toNanos(AWAIT_WIFI_SCAN_RESULT_TIMEOUT_SEC);

        while (true) {
            long remaining = deadline - SystemClock.elapsedRealtimeNanos();
            if (remaining <= 0) break;

            IterationResult result = mIterationResultQueue.poll(remaining, TimeUnit.NANOSECONDS);
            if (result != null) {
                if (!result.isSuccess()) {
                    throw new RuntimeException("CHRE active scan failed: " + result.mErrorMessage);
                }
                return result;
            }
        }
        throw new ChreTimeoutException("Timeout waiting for CHRE scan results");
    }

    private static class MatchStats {
        int mTotal = 0;
        int mMatched = 0;
        final List<Integer> mRssiDeltas = new ArrayList<>();
        final Set<String> mMatchedApBssids = new HashSet<>();
    }

    /**
     * Correlates the AP and CHRE scan results for a single iteration.
     *
     * An AP is counted as part of the validation set if its signal strength is >=
     * ELIGIBLE_RSSI_THRESHOLD_DBM.
     * It is considered a "match" if CHRE also detects the same AP (by BSSID and SSID) and the
     * difference in RSSI is within the RSSI_INDIVIDUAL_TOLERANCE_DBM tolerance.
     *
     * @param r The IterationResult containing scan results from both AP and CHRE.
     * @return MatchStats containing the matching statistics for this iteration.
     */
    private MatchStats computeIterationMatchStats(IterationResult iterationResult) {
        MatchStats stats = new MatchStats();
        // Step 1: Count total eligible APs detected by host
        for (ScanResult scanResult : iterationResult.mApResults) {
            if (scanResult.level >= ELIGIBLE_RSSI_THRESHOLD_DBM) {
                stats.mTotal++;
            }
        }
        // Step 2: Identify CHRE matches within tolerance
        for (ChreWifiScanResult chreResult : iterationResult.mChreResults) {
            String chreBssid = bssidBytesToString(
                    chreResult.getBssid().toByteArray()).toLowerCase(Locale.US);
            ScanResult apMatch = findMatchingApResult(chreBssid, iterationResult.mApResults);
            if (apMatch != null && chreResult.getSsid().equals(apMatch.SSID)) {
                if (apMatch.level >= ELIGIBLE_RSSI_THRESHOLD_DBM) {
                    int delta = chreResult.getRssi() - apMatch.level;
                    if (Math.abs(delta) <= RSSI_INDIVIDUAL_TOLERANCE_DBM) {
                        if (stats.mMatchedApBssids.add(chreBssid)) {
                            stats.mMatched++;
                            stats.mRssiDeltas.add(delta);
                        }
                    }
                }
            }
        }
        return stats;
    }

    /**
     * Performs cross-validation checks across all test iterations.
     *
     * Validates:
     * 1. Overall AP Match Rate (>= MIN_MATCH_RATE for APs >= ELIGIBLE_RSSI_THRESHOLD_DBM).
     * 2. Strong AP Consistency (strong APs seen in AP scans are also found in CHRE scans).
     * 3. RSSI Accuracy (mean delta within +/- RSSI_MEAN_DELTA_LIMIT_DBM).
     */
    private void verifyAllIterations(List<IterationResult> results) {
        Map<String, List<Integer>> apRssis = new HashMap<>();
        Map<String, List<Integer>> chreRssis = new HashMap<>();
        Map<String, String> bssidToSsid = new HashMap<>();

        // Group scan results by BSSID to track frequency of detection and average RSSI
        for (int iteration = 0; iteration < results.size(); iteration++) {
            IterationResult iterationResult = results.get(iteration);
            logFullResults(
                    iterationResult.mChreResults, iterationResult.mApResults,
                    iterationResult.mChreReferenceTimeNs);

            for (ScanResult scanResult : iterationResult.mApResults) {
                String bssid = scanResult.BSSID.toLowerCase(Locale.US);
                bssidToSsid.put(bssid, scanResult.SSID);
                apRssis.computeIfAbsent(bssid, k -> new ArrayList<>()).add(scanResult.level);
            }

            Set<String> chreBssidsInIter = new HashSet<>();
            for (ChreWifiScanResult chreResult : iterationResult.mChreResults) {
                String bssid = bssidBytesToString(
                        chreResult.getBssid().toByteArray()).toLowerCase(Locale.US);
                if (chreBssidsInIter.add(bssid)) {
                    chreRssis.computeIfAbsent(bssid, k -> new ArrayList<>())
                            .add(chreResult.getRssi());
                }
            }
        }

        int totalTotal = 0;
        int totalMatched = 0;
        List<Integer> allRssiDeltas = new ArrayList<>();

        // Step 1: Calculate overall AP match rate by aggregating matches across all iterations
        for (IterationResult iterationResult : results) {
            MatchStats stats = computeIterationMatchStats(iterationResult);
            totalTotal += stats.mTotal;
            totalMatched += stats.mMatched;
            allRssiDeltas.addAll(stats.mRssiDeltas);
        }

        double matchRate = totalTotal > 0
                ? (double) totalMatched / totalTotal : 1.0;

        Log.i(TAG, String.format(Locale.US,
                "Overall AP Match Rate: %d/%d (%.2f%%), Required: %.2f%%",
                totalMatched, totalTotal, matchRate * 100,
                MIN_MATCH_RATE * 100));

        // Assert that the overall detection rate meets the minimum required match rate
        assertWithMessage("AP Match Rate too low").that(matchRate >= MIN_MATCH_RATE).isTrue();

        // Step 2: AP Consistency Check
        // Verify that any access point consistently detected by the host AP (in all
        // TEST_ITERATIONS iterations) with a strong signal (avg RSSI >=
        // CONSISTENT_AP_RSSI_THRESHOLD_DBM) is detected by CHRE at least once during the test.
        for (Map.Entry<String, List<Integer>> entry : apRssis.entrySet()) {
            String bssid = entry.getKey();
            List<Integer> levels = entry.getValue();
            if (levels.size() == TEST_ITERATIONS) {
                double avgApRssi = getAverage(levels);
                if (avgApRssi < CONSISTENT_AP_RSSI_THRESHOLD_DBM) {
                    continue;
                }
                List<Integer> chreLevels = chreRssis.get(bssid);
                int chreCount = chreLevels != null ? chreLevels.size() : 0;
                Log.i(TAG, String.format(Locale.US,
                        "Consistency check for AP %s (%s): AP count: %d/%d "
                        + "(avg RSSI: %.1f), CHRE count: %d/%d",
                        bssid, bssidToSsid.get(bssid), TEST_ITERATIONS,
                        TEST_ITERATIONS, avgApRssi, chreCount,
                        TEST_ITERATIONS));
                assertWithMessage("Consistent AP " + bssid + " never found in CHRE")
                        .that(chreCount > 0).isTrue();
            }
        }

        // Step 3: RSSI Accuracy Check
        // Verify that the average difference between the signal strength reported by host AP and
        // CHRE is within the allowed mean RSSI delta limit.
        if (!allRssiDeltas.isEmpty()) {
            double meanDelta = getAverage(allRssiDeltas);
            double stdDevDelta = getStdDev(allRssiDeltas, meanDelta);
            Log.i(TAG, String.format(Locale.US,
                    "RSSI Delta Stats -> Mean: %.2f dB, StdDev: %.2f dB",
                    meanDelta, stdDevDelta));
            assertWithMessage("RSSI Mean Delta out of bounds: " + meanDelta)
                    .that(Math.abs(meanDelta) <= RSSI_MEAN_DELTA_LIMIT_DBM).isTrue();
        }
    }

    private static double getAverage(List<Integer> list) {
        if (list.isEmpty()) return 0.0;
        long sum = 0;
        for (int val : list) {
            sum += val;
        }
        return (double) sum / list.size();
    }

    private static double getStdDev(List<Integer> list, double mean) {
        if (list.size() <= 1) return 0.0;
        double sumSquares = 0.0;
        for (int val : list) {
            sumSquares += Math.pow(val - mean, 2);
        }
        return Math.sqrt(sumSquares / (list.size() - 1));
    }
}
