/*
 * Copyright (C) 2020 The Android Open Source Project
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

import static com.google.common.truth.Truth.assertThat;
import static com.google.common.truth.Truth.assertWithMessage;

import android.app.Instrumentation;
import android.bluetooth.BluetoothAdapter;
import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.content.IntentFilter;
import android.hardware.location.ContextHubClient;
import android.hardware.location.ContextHubClientCallback;
import android.hardware.location.ContextHubInfo;
import android.hardware.location.ContextHubManager;
import android.hardware.location.ContextHubTransaction;
import android.hardware.location.NanoAppBinary;
import android.hardware.location.NanoAppMessage;
import android.util.Log;

import com.google.android.utils.chre.ChreTestUtil;
import com.google.android.utils.chre.SettingsUtil;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.Charset;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;

/**
 * A class that can execute the CHQTS "general" tests. Nanoapps using this "general" test framework
 * have the name "general_test".
 *
 * A test successfully passes in one of two ways:
 * - MessageType.SUCCESS received from the Nanoapp by this infrastructure.
 * - A call to ContextHubGeneralTestExecutor.pass() by the test code.
 *
 * NOTE: A test must extend this class and define the handleNanoappMessage() function to handle
 * specific messages for the test.
 *
 * TODO: Refactor this class to be able to be invoked for < P builds.
 */
public abstract class ContextHubGeneralTestExecutor extends ContextHubClientCallback {
    public static final String TAG = "ContextHubGeneralTestExecutor";

    private final List<GeneralTestNanoApp> mGeneralTestNanoAppList;

    private final Set<Long> mNanoAppIdSet;

    private ContextHubClient mContextHubClient;

    private final ContextHubManager mContextHubManager;

    private final ContextHubInfo mContextHubInfo;

    private CountDownLatch mCountDownLatch;

    private boolean mInitialized = false;

    private AtomicReference<String> mErrorString = new AtomicReference<>(null);

    private long mThreadId;

    private final Instrumentation mInstrumentation =
            androidx.test.platform.app.InstrumentationRegistry.getInstrumentation();

    private final Context mContext = mInstrumentation.getTargetContext();

    private final SettingsUtil mSettingsUtil;

    private boolean mInitialBluetoothEnabled = false;

    public static class BluetoothUpdateListener {
        public CountDownLatch mBluetoothLatch = new CountDownLatch(1);

        public BroadcastReceiver mBluetoothUpdateReceiver = new BroadcastReceiver() {
            @Override
            public void onReceive(Context context, Intent intent) {
                if (BluetoothAdapter.ACTION_STATE_CHANGED.equals(intent.getAction())) {
                    mBluetoothLatch.countDown();
                }
            }
        };
    }

    /**
     * A container class to describe a general_test nanoapp.
     */
    public static class GeneralTestNanoApp {
        private final NanoAppBinary mNanoAppBinary;
        private Long mNanoAppId;
        private final ContextHubTestConstants.TestNames mTestName;

        // Set to false if the nanoapp should not be loaded at init. An example of why this may be
        // needed are for nanoapps that are loaded in the middle of the test execution, but still
        // needs to be included in this test executor (e.g. deliver messages from it).
        private final boolean mLoadAtInit;

        // Set to false if the nanoapp should not send a start message at init. An example of where
        // this is not needed is for test nanoapps that use the general_test protocol, but do not
        // require a start message (e.g. starts on load like the busy_startup nanoapp).
        private final boolean mSendStartMessage;

        // Set to true if the nanoapp should be queried
        // for its result instead of sent a start message.
        private final boolean mSendQueryResultMessage;

        /**
         * Constructs a dynamic test nanoapp that is loaded and started automatically.
         *
         * @param nanoAppBinary The binary of the nanoapp to be dynamically loaded onto the device.
         * @param testName      The specific test to be run by the nanoapp.
         */
        public GeneralTestNanoApp(NanoAppBinary nanoAppBinary,
                ContextHubTestConstants.TestNames testName) {
            mTestName = testName;
            mNanoAppBinary = nanoAppBinary;
            mLoadAtInit = true;
            mSendStartMessage = true;
            mSendQueryResultMessage = false;
        }

        /**
         * Constructs a dynamic test nanoapp with custom load timing.
         *
         * @param nanoAppBinary The binary of the nanoapp to be dynamically loaded onto the device.
         * @param testName      The specific test to be run by the nanoapp.
         * @param loadAtInit    If true, the nanoapp is loaded during test initialization.
         * If false, the test executor must manually load it mid-execution.
         */
        public GeneralTestNanoApp(NanoAppBinary nanoAppBinary,
                ContextHubTestConstants.TestNames testName, boolean loadAtInit) {
            mTestName = testName;
            mNanoAppBinary = nanoAppBinary;
            mLoadAtInit = loadAtInit;
            mSendStartMessage = true;
            mSendQueryResultMessage = false;
        }

        /**
         * Constructs a dynamic test nanoapp with full control over load and startup behavior.
         *
         * @param nanoAppBinary    The binary of the nanoapp to be dynamically loaded to the device.
         * @param testName         The specific test to be run by the nanoapp.
         * @param loadAtInit       If true, the nanoapp is loaded during test initialization.
         * @param sendStartMessage If true, a start message is sent to the nanoapp upon loading.
         * @param sendQueryResultMessage If true, a query message is sent to the nanoapp.
         */
        public GeneralTestNanoApp(NanoAppBinary nanoAppBinary,
                ContextHubTestConstants.TestNames testName,
                boolean loadAtInit, boolean sendStartMessage, boolean sendQueryResultMessage) {
            mTestName = testName;
            mNanoAppBinary = nanoAppBinary;
            mLoadAtInit = loadAtInit;
            mSendStartMessage = sendStartMessage;
            mSendQueryResultMessage = false;
        }

        /**
         * Constructs a static/preloaded test nanoapp.
         * Because static nanoapps are baked into the firmware, no binary file is required.
         *
         * @param nanoAppId        The 64-bit ID of the preloaded nanoapp.
         * @param testName         The specific test to be run by the nanoapp.
         * @param loadAtInit       If true, the test assumes the nanoapp is ready at initialization.
         * (Note: the actual binary load step is skipped for static apps).
         * @param sendStartMessage If true, a start message is sent to the nanoapp to trigger it.
         * @param sendQueryResultMessage If true, a query message is sent to the nanoapp.
         */
        public GeneralTestNanoApp(Long nanoAppId,
                ContextHubTestConstants.TestNames testName,
                boolean loadAtInit, boolean sendStartMessage, boolean sendQueryResultMessage) {
            mTestName = testName;
            mNanoAppBinary = null;
            mNanoAppId = nanoAppId;
            mLoadAtInit = loadAtInit;
            mSendStartMessage = sendStartMessage;
            mSendQueryResultMessage = sendQueryResultMessage;
        }

        /**
         * Convenience constructor for a static/preloaded test nanoapp.
         * Assumes the app is ready at initialization and requires a start message.
         *
         * @param nanoAppId The 64-bit ID of the preloaded nanoapp.
         * @param testName  The specific test to be run by the nanoapp.
         */
        public GeneralTestNanoApp(Long nanoAppId,
                ContextHubTestConstants.TestNames testName) {
            this(nanoAppId, testName,
                    true /* loadAtInit */,
                    true /* sendStartMessage */,
                    false /* sendQueryResultMessage */);

        }

        /**
         * Retrieves the binary file associated with this test nanoapp.
         *
         * @return The nanoapp binary, or null if this is a static/preloaded nanoapp.
         */
        public NanoAppBinary getNanoAppBinary() {
            return mNanoAppBinary;
        }

        /**
         * Retrieves the 64-bit ID of the nanoapp.
         *
         * Returns the nanoapp ID, resolved either from the explicitly provided static ID
         * or extracted from the loaded binary.
         * throws assertionError if the test was configured without an ID or a binary.
         */
        public Long getNanoAppId() {
            if (mNanoAppId != null) return mNanoAppId;
            if (mNanoAppBinary != null) return mNanoAppBinary.getNanoAppId();
            throw new AssertionError("NanoApp ID is null.");
        }

        public ContextHubTestConstants.TestNames getTestName() {
            return mTestName;
        }

        public boolean loadAtInit() {
            return mLoadAtInit;
        }

        public boolean sendStartMessage() {
            return mSendStartMessage;
        }

        public boolean isStatic() {
            return mNanoAppBinary == null;
        }

        public boolean sendQueryResultMessage() {
            return mSendQueryResultMessage;
        }
    }

    /**
     * Note that this constructor accepts multiple general_test nanoapps to test.
     */
    public ContextHubGeneralTestExecutor(ContextHubManager manager, ContextHubInfo info,
            GeneralTestNanoApp... tests) {
        mContextHubManager = manager;
        mContextHubInfo = info;
        mGeneralTestNanoAppList = new ArrayList<>(Arrays.asList(tests));
        mNanoAppIdSet = new HashSet<>();
        for (GeneralTestNanoApp test : mGeneralTestNanoAppList) {
            Long appId = test.getNanoAppId();
            mNanoAppIdSet.add(appId);
        }
        mSettingsUtil = new SettingsUtil(mContext);
    }

    @Override
    public void onMessageFromNanoApp(ContextHubClient client, NanoAppMessage message) {
        if (mNanoAppIdSet.contains(message.getNanoAppId())) {
            NanoAppMessage realMessage = hackMessageFromNanoApp(message);

            int messageType = realMessage.getMessageType();
            ContextHubTestConstants.MessageType messageEnum =
                    ContextHubTestConstants.MessageType.fromInt(messageType, "");
            byte[] data = realMessage.getMessageBody();

            switch (messageEnum) {
                case INVALID_MESSAGE_TYPE:  // fall-through
                case FAILURE:  // fall-through
                case INTERNAL_FAILURE:
                    // These are univeral failure conditions for all tests.
                    // If they have data, it's expected to be an ASCII string.
                    String errorString = new String(data, Charset.forName("US-ASCII"));
                    fail(errorString);
                    break;

                case SKIPPED:
                    // TODO: Use junit Assume
                    String reason = new String(data, Charset.forName("US-ASCII"));
                    Log.w(TAG, "SKIPPED " + ":" + reason);
                    pass();
                    break;

                case SUCCESS:
                    // This is a universal success for the test.  We ignore
                    // 'data'.
                    pass();
                    break;

                default:
                    handleMessageFromNanoApp(message.getNanoAppId(), messageEnum, data);
            }
        }
    }

    /**
     * Should be invoked before run() is invoked to set up the test, e.g. in a @Before method.
     */
    public void init() {
        assertWithMessage("init() must not be invoked when already initialized")
                .that(mInitialized).isFalse();

        mInitialized = true;

        // Initialize the CountDownLatch before run() since some nanoapps will start on load.
        mCountDownLatch = new CountDownLatch(1);

        mContextHubClient = mContextHubManager.createClient(mContextHubInfo, this);

        for (GeneralTestNanoApp test : mGeneralTestNanoAppList) {
            if (test.getTestName() == ContextHubTestConstants.TestNames.BASIC_BLE_TEST) {
                handleBleTestSetup();
            }
            Long appId = test.getNanoAppId();
            if (test.loadAtInit()) {
                if (test.isStatic()) {
                    Log.i(TAG, "Nanoapp 0x" + Long.toHexString(appId)
                            + " is static. Skipping load.");
                    ChreTestUtil.assertNanoAppLoaded(mContextHubManager, mContextHubInfo, appId);
                } else {
                    ChreTestUtil.loadNanoAppAssertSuccess(mContextHubManager, mContextHubInfo,
                            test.getNanoAppBinary());
                }
            }
        }

        mErrorString.set(null);
    }

    private void handleBleTestSetup() {
        mInitialBluetoothEnabled = mSettingsUtil.isBluetoothEnabled();
        Log.i(TAG, "Initial bluetooth setting enabled: " + mInitialBluetoothEnabled);
        if (mInitialBluetoothEnabled) {
            return;
        }
        BluetoothUpdateListener bluetoothUpdateListener = new BluetoothUpdateListener();
        IntentFilter filter = new IntentFilter();
        filter.addAction(BluetoothAdapter.ACTION_STATE_CHANGED);
        mContext.registerReceiver(bluetoothUpdateListener.mBluetoothUpdateReceiver, filter);
        mSettingsUtil.setBluetooth(true /* enable */);
        try {
            bluetoothUpdateListener.mBluetoothLatch.await(10, TimeUnit.SECONDS);
            assertThat(mSettingsUtil.isBluetoothEnabled()).isTrue();
            Log.i(TAG, "Bluetooth enabled successfully");
            // Wait a few seconds to ensure setting is propagated to CHRE path
            // TODO(b/302018530): Remove Thread.sleep calls for CHRE settings propagation
            Thread.sleep(2000);
        } catch (InterruptedException e) {
            assertWithMessage(e.getMessage()).fail();
        }
    }

    /**
     * Run the test.
     */
    public void run(long timeoutSeconds) throws InterruptedException {
        mThreadId = Thread.currentThread().getId();

        for (GeneralTestNanoApp test : mGeneralTestNanoAppList) {
            if (test.loadAtInit() && test.sendStartMessage()) {
                sendMessageToNanoAppOrFail(test.getNanoAppId(),
                        test.getTestName().asInt(), new byte[0] /* data */);
            } else if (test.sendQueryResultMessage()) {
                sendMessageToNanoAppOrFail(test.getNanoAppId(),
                        ContextHubTestConstants.MessageType.QUERY_RESULT.asInt(), new byte[0]);
            }
        }

        boolean success = mCountDownLatch.await(timeoutSeconds, TimeUnit.SECONDS);
        assertWithMessage("Test timed out").that(success).isTrue();
    }

    /**
     * Invoke to indicate that the test has passed.
     */
    public void pass() {
        mCountDownLatch.countDown();
    }

    /**
     * Cleans up the test, should be invoked in e.g. @After method.
     */
    public void deinit() {
        assertWithMessage("deinit() must be invoked after init()").that(mInitialized).isTrue();

        // TODO: If the nanoapp aborted (i.e. test failed), wait for CHRE reset or nanoapp abort
        // callback, and otherwise assert unload success.
        for (GeneralTestNanoApp test : mGeneralTestNanoAppList) {
            if (test.getTestName() == ContextHubTestConstants.TestNames.BASIC_BLE_TEST
                    && !mInitialBluetoothEnabled) {
                mSettingsUtil.setBluetooth(mInitialBluetoothEnabled);
            }

            if (test.isStatic()) {
                sendMessageToNanoAppOrFail(test.getNanoAppId(),
                        ContextHubTestConstants.MessageType.TEST_TEARDOWN.asInt(),
                        new byte[0]);
            } else {
                ChreTestUtil.unloadNanoApp(mContextHubManager, mContextHubInfo,
                        test.getNanoAppId());
            }
        }

        mContextHubClient.close();
        mContextHubClient = null;

        mInitialized = false;

        if (mErrorString.get() != null) {
            assertWithMessage(mErrorString.get()).fail();
        }
    }

    /**
     * Sends a message to the test nanoapp.
     *
     * @param nanoAppId The 64-bit ID of the nanoapp to send the message to.
     * @param type      The message type.
     * @param data      The message payload.
     */
    protected void sendMessageToNanoAppOrFail(long nanoAppId, int type, byte[] data) {
        NanoAppMessage message = NanoAppMessage.createMessageToNanoApp(
                nanoAppId, type, data);

        int result = mContextHubClient.sendMessageToNanoApp(hackMessageToNanoApp(message));
        if (result != ContextHubTransaction.RESULT_SUCCESS) {
            fail("Failed to send message: result = " + result);
        }
    }

    /**
     * @param errorMessage The error message to display
     */
    protected void fail(String errorMessage) {
        assertTrue(errorMessage, false /* condition */);
    }

    /**
     * Semantics the same as Assert.assertEquals.
     */
    protected <T> void assertEquals(String errorMessage, T expected, T actual) {
        if (Thread.currentThread().getId() == mThreadId) {
            assertWithMessage(errorMessage).that(actual).isEqualTo(expected);
        } else if ((expected == null && actual != null) || (expected != null && !expected.equals(
                actual))) {
            mErrorString.set(errorMessage + ": " + expected + " != " + actual);
            mCountDownLatch.countDown();
        }
    }

    /**
     * Semantics the same as Assert.assertTrue.
     */
    protected void assertTrue(String errorMessage, boolean condition) {
        if (Thread.currentThread().getId() == mThreadId) {
            assertWithMessage(errorMessage).that(condition).isTrue();
        } else if (!condition) {
            mErrorString.set(errorMessage);
            mCountDownLatch.countDown();
        }
    }

    /**
     * Semantics are the same as Assert.assertFalse.
     */
    protected void assertFalse(String errorMessage, boolean condition) {
        assertTrue(errorMessage, !condition);
    }

    protected ContextHubManager getContextHubManager() {
        return mContextHubManager;
    }

    protected ContextHubInfo getContextHubInfo() {
        return mContextHubInfo;
    }

    /**
     * Handles a message specific for a test.
     *
     * @param nanoAppId The 64-bit ID of the nanoapp sending the message.
     * @param type      The message type.
     * @param data      The message body.
     */
    protected abstract void handleMessageFromNanoApp(
            long nanoAppId, ContextHubTestConstants.MessageType type, byte[] data);

    // TODO: Remove this hack
    protected NanoAppMessage hackMessageToNanoApp(NanoAppMessage message) {
        // For NYC, we are not able to assume that the messageType correctly
        // makes it to the nanoapp.  So we put it, in little endian, as the
        // first four bytes of the message.
        byte[] origData = message.getMessageBody();
        ByteBuffer newData = ByteBuffer.allocate(4 + origData.length);
        newData.order(ByteOrder.LITTLE_ENDIAN);
        newData.putInt(message.getMessageType());
        newData.put(origData);
        return NanoAppMessage.createMessageToNanoApp(
                message.getNanoAppId(), message.getMessageType(), newData.array());
    }

    // TODO: Remove this hack
    protected NanoAppMessage hackMessageFromNanoApp(NanoAppMessage message) {
        // For now, our nanohub HAL and JNI code end up not sending across the
        // message type of the user correctly.  So our testing protocol hacks
        // around this by putting the message type in the first four bytes of
        // the data payload, in little endian.
        ByteBuffer origData = ByteBuffer.wrap(message.getMessageBody());
        origData.order(ByteOrder.LITTLE_ENDIAN);
        int newMessageType = origData.getInt();
        // The new data is the remainder of this array (which could be empty).
        byte[] newData = new byte[origData.remaining()];
        origData.get(newData);
        return NanoAppMessage.createMessageFromNanoApp(
                message.getNanoAppId(), newMessageType, newData,
                message.isBroadcastMessage());
    }
}
