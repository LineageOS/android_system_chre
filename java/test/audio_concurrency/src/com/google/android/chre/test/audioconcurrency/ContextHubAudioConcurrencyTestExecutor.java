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
package com.google.android.chre.test.audioconcurrency;

import static com.google.common.truth.Truth.assertThat;
import static com.google.common.truth.Truth.assertWithMessage;

import android.hardware.location.ContextHubClient;
import android.hardware.location.ContextHubClientCallback;
import android.hardware.location.ContextHubInfo;
import android.hardware.location.ContextHubManager;
import android.hardware.location.ContextHubTransaction;
import android.hardware.location.NanoAppBinary;
import android.hardware.location.NanoAppMessage;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import android.os.Build.VERSION;
import android.os.Build.VERSION_CODES;
import android.util.Log;

import com.google.android.chre.nanoapp.proto.ChreAudioConcurrencyTest;
import com.google.android.chre.nanoapp.proto.ChreTestCommon;
import com.google.android.utils.chre.ChreTestUtil;
import com.google.protobuf.ByteString;
import com.google.protobuf.InvalidProtocolBufferException;

import org.junit.Assume;

import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicBoolean;
import java.util.concurrent.atomic.AtomicReference;

/**
 * A class that can execute the CHRE audio concurrency test.
 */
public class ContextHubAudioConcurrencyTestExecutor extends ContextHubClientCallback {
    private static final String TAG = "ContextHubAudioConcurrencyTestExecutor";

    // Slightly longer than the timeout in the nanoapp
    private static final long TEST_TIMEOUT_SECONDS = 15;

    private static final String AUDIO_PERMISSION = "android.permission.RECORD_AUDIO";

    private final NanoAppBinary mNanoAppBinary;

    private final long mNanoAppId;

    private final ContextHubClient mContextHubClient;

    private final ContextHubManager mContextHubManager;

    private final ContextHubInfo mContextHubInfo;

    private CountDownLatch mCountDownLatch;

    private boolean mInitAttempted = false;

    private boolean mVerifyAudioGaps = false;

    private final boolean mIsStatic;

    private final AtomicBoolean mChreAudioEnabled = new AtomicBoolean(false);

    private final AtomicReference<ChreTestCommon.TestResult> mTestResult = new AtomicReference<>();

    private static final long AUDIO_CONCURRENCY_TEST_NANOAPP_ID = 0x476f6f6754000004L;

    // Options for updating test results
    private enum UpdateOption {
        ALWAYS,
        SKIP_IF_EXISTS
    }

    public ContextHubAudioConcurrencyTestExecutor(
            ContextHubManager manager, ContextHubInfo info, NanoAppBinary binary) {
        mContextHubManager = manager;
        mContextHubInfo = info;
        mNanoAppBinary = binary;
        mNanoAppId = mNanoAppBinary.getNanoAppId();
        mIsStatic = false;

        mContextHubClient = mContextHubManager.createClient(mContextHubInfo, this);
    }

    public ContextHubAudioConcurrencyTestExecutor(
            ContextHubManager manager, ContextHubInfo info) {
        mContextHubManager = manager;
        mContextHubInfo = info;
        mNanoAppBinary = null;
        mNanoAppId = AUDIO_CONCURRENCY_TEST_NANOAPP_ID;
        mIsStatic = true;

        mContextHubClient = mContextHubManager.createClient(mContextHubInfo, this);
    }

    @Override
    public void onMessageFromNanoApp(ContextHubClient client, NanoAppMessage message) {
        if (message.getNanoAppId() == mNanoAppId) {
            boolean valid = true;
            ChreTestCommon.TestResult result = null;
            switch (message.getMessageType()) {
                case ChreAudioConcurrencyTest.MessageType.TEST_RESULT_VALUE: {
                    try {
                        result = ChreTestCommon.TestResult.parseFrom(message.getMessageBody());
                        Log.d(TAG, "Got test result message with code: " + result.getCode()
                                + (result.hasErrorMessage() ? ", error message: "
                                        + result.getErrorMessage().toStringUtf8() : ""));
                    } catch (InvalidProtocolBufferException e) {
                        Log.e(TAG, "Failed to parse message: " + e.getMessage());
                    }
                    break;
                }
                case ChreAudioConcurrencyTest.MessageType.TEST_AUDIO_ENABLED_VALUE: {
                    Log.d(TAG, "CHRE audio enabled");
                    mChreAudioEnabled.set(true);
                    break;
                }
                default: {
                    valid = false;
                    Log.e(TAG, "Unknown message type " + message.getMessageType());
                }
            }

            if (valid) {
                updateTestResult(result, UpdateOption.SKIP_IF_EXISTS);
            }
        }
    }

    @Override
    public void onHubReset(ContextHubClient client) {
        updateTestResult(ChreTestCommon.TestResult.newBuilder()
                .setCode(ChreTestCommon.TestResult.Code.FAILED)
                .setErrorMessage(ByteString.copyFromUtf8("Hub Reset"))
                .build(), UpdateOption.ALWAYS);
    }

    /**
     * Should be invoked before run() is invoked to set up the test, e.g. in a @Before method.
     */
    public void init() {
        assertWithMessage("init() must not be invoked when already initialized")
                .that(mInitAttempted).isFalse();
        mInitAttempted = true;

        if (!mIsStatic) {
            ChreTestUtil.loadNanoAppAssertSuccess(
                    mContextHubManager, mContextHubInfo, mNanoAppBinary);
        } else {
            ChreTestUtil.assertNanoAppLoaded(
                    mContextHubManager, mContextHubInfo, mNanoAppId);
        }

        mVerifyAudioGaps = shouldVerifyAudioGaps();
    }

    /**
     * Runs the test.
     */
    public void run() throws InterruptedException {
        // Send a message to the nanoapp to enable CHRE audio
        mCountDownLatch = new CountDownLatch(1);
        if (mVerifyAudioGaps) {
            sendTestCommandMessage(
                    ChreAudioConcurrencyTest.TestCommand.Step.ENABLE_AUDIO_WITH_GAP_VERIFICATION);
        } else {
            sendTestCommandMessage(ChreAudioConcurrencyTest.TestCommand.Step.ENABLE_AUDIO);
        }
        boolean success = mCountDownLatch.await(TEST_TIMEOUT_SECONDS, TimeUnit.SECONDS);
        assertWithMessage("Timeout waiting for signal: ENABLE_AUDIO").that(success).isTrue();
        assertWithMessage("Failed to enable CHRE audio")
                .that(mChreAudioEnabled.get() || mTestResult.get() != null).isTrue();

        if (mTestResult.get() != null && !mChreAudioEnabled.get()) {
            Assume.assumeTrue("CHRE audio is not supported on this device", false);
            return;
        }

        recordAudio();

        // Send a message to the nanoapp to verify that CHRE audio resumes
        mCountDownLatch = new CountDownLatch(1);
        sendTestCommandMessage(ChreAudioConcurrencyTest.TestCommand.Step.VERIFY_AUDIO_RESUME);
        success = mCountDownLatch.await(TEST_TIMEOUT_SECONDS, TimeUnit.SECONDS);
        assertWithMessage("Timeout waiting for signal: VERIFY_AUDIO_RESUME").that(success).isTrue();

        if (mTestResult.get() == null) {
            assertWithMessage("No test result received").fail();
        } else {
            if (mTestResult.get().hasErrorMessage()) {
                assertWithMessage(mTestResult.get().getErrorMessage().toStringUtf8())
                        .that(mTestResult.get().getCode())
                        .isEqualTo(ChreTestCommon.TestResult.Code.PASSED);
            } else {
                assertThat(mTestResult.get().getCode())
                        .isEqualTo(ChreTestCommon.TestResult.Code.PASSED);
            }
        }
    }

    /**
     * Cleans up the test, should be invoked in e.g. @After method.
     */
    public void deinit() {
        assertWithMessage("deinit() must be invoked after init()").that(mInitAttempted).isTrue();
        mInitAttempted = false;

        if (!mIsStatic) {
            ChreTestUtil.unloadNanoAppAssertSuccess(
                    mContextHubManager, mContextHubInfo, mNanoAppId);
        }
        mContextHubClient.close();
    }

    /**
     * Records audio from the mic.
     */
    private void recordAudio() {
        // Hold the mic for 1 second
        int samplingRateHz = 16000; // 16 KHz
        int durationSeconds = 1;
        int minBufferSize = AudioRecord.getMinBufferSize(
                samplingRateHz, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
        int size = Math.max(minBufferSize, samplingRateHz * durationSeconds);
        AudioRecord record = new AudioRecord(
                MediaRecorder.AudioSource.MIC, samplingRateHz,
                AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT, size);
        assertWithMessage("AudioRecord could not be initialized.")
                .that(record.getState() == AudioRecord.STATE_INITIALIZED).isTrue();
        record.startRecording();

        byte[] buf = new byte[size];
        record.read(buf, 0 /* offsetInBytes */, size);
        Log.d(TAG, "AP read audio for " + 1000 * size / samplingRateHz + " ms");
        record.release();
    }

    /**
     * @param step The test step to start.
     */
    private void sendTestCommandMessage(ChreAudioConcurrencyTest.TestCommand.Step step) {
        ChreAudioConcurrencyTest.TestCommand testCommand =
                ChreAudioConcurrencyTest.TestCommand.newBuilder().setStep(step).build();
        NanoAppMessage message = NanoAppMessage.createMessageToNanoApp(
                mNanoAppId, ChreAudioConcurrencyTest.MessageType.TEST_COMMAND_VALUE,
                testCommand.toByteArray());
        int result = mContextHubClient.sendMessageToNanoApp(message);
        if (result != ContextHubTransaction.RESULT_SUCCESS) {
            assertWithMessage("Failed to send message: result = " + result).fail();
        }
    }

    /**
     * Set test result and update count
     */
    private void updateTestResult(ChreTestCommon.TestResult result, UpdateOption option) {
        if (result != null && (mTestResult.get() == null || option == UpdateOption.ALWAYS)) {
            mTestResult.set(result);
        }

        if (mCountDownLatch != null) {
            mCountDownLatch.countDown();
        }
    }

    /**
     * Returns whether we should verify audio gaps. This is only supported on devices
     * that are currently running Android U or later and were shipped with Android U
     * or later.
     */
    private boolean shouldVerifyAudioGaps() {
        return VERSION.SDK_INT >= VERSION_CODES.UPSIDE_DOWN_CAKE &&
               VERSION.DEVICE_INITIAL_SDK_INT >= VERSION_CODES.UPSIDE_DOWN_CAKE;
    }
}
