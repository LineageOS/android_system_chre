/*
 * Copyright (C) 2025 The Android Open Source Project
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
package com.google.android.chre.test.endpoint;

import static com.google.common.truth.Truth.assertThat;
import static com.google.common.truth.Truth.assertWithMessage;

import android.content.Context;
import android.hardware.contexthub.DataFlowCallback;
import android.hardware.contexthub.DataFlowData;
import android.hardware.contexthub.DataFlowDataConfig;
import android.hardware.contexthub.DataFlowNewDataAlertPolicy;
import android.hardware.contexthub.DataFlowSink;
import android.hardware.contexthub.DataFlowSource;
import android.hardware.contexthub.HubDiscoveryInfo;
import android.hardware.contexthub.HubEndpoint;
import android.hardware.contexthub.HubEndpointInfo;
import android.hardware.contexthub.HubEndpointInfo.HubEndpointIdentifier;
import android.hardware.contexthub.HubEndpointLifecycleCallback;
import android.hardware.contexthub.HubEndpointMessageCallback;
import android.hardware.contexthub.HubEndpointSession;
import android.hardware.contexthub.HubEndpointSessionResult;
import android.hardware.contexthub.HubMessage;
import android.hardware.contexthub.HubServiceInfo;
import android.hardware.location.ContextHubInfo;
import android.hardware.location.ContextHubManager;
import android.hardware.location.ContextHubTransaction;
import android.hardware.location.HubInfo;
import android.hardware.location.NanoAppBinary;
import android.os.HandlerThread;
import android.os.Looper;
import android.util.Log;
import android.util.Pair;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.test.InstrumentationRegistry;

import com.google.android.utils.chre.ChreApiTestUtil;
import com.google.android.utils.chre.ChreTestUtil;
import com.google.android.utils.chre.pigweed.ChreRpcClient;
import com.google.protobuf.Empty;

import dev.chre.rpc.proto.EndpointEchoTest;
import dev.pigweed.pw_rpc.Call;
import dev.pigweed.pw_rpc.Service;
import dev.pigweed.pw_rpc.Status;

import org.junit.Assert;
import org.junit.Assume;

import java.nio.ByteBuffer;
import java.time.Duration;
import java.util.ArrayList;
import java.util.Collection;
import java.util.Collections;
import java.util.List;
import java.util.Optional;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.ExecutionException;
import java.util.concurrent.Executor;
import java.util.concurrent.ScheduledThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.TimeoutException;
import java.util.function.Consumer;

public class ContextHubEndpointDataFlowExecutor {
    private static final String TAG = "ContextHubEndpointDataFlowExecutor";

    /** The service descriptor for an echo service. */
    private static final String ECHO_SERVICE_DESCRIPTOR =
            "android.hardware.contexthub.test.EchoService";

    private static final int MIN_CAPACITY_BYTES = 1024;
    private static final int MAX_CAPACITY_BYTES = 16 * 1024;
    private static final int MAX_QUEUE_CAPACITY_BYTES = 100000;

    private static final int DATA_FLOW_ELEMENT_SIZE = 1;
    private static final int DATA_FLOW_ELEMENT_ALIGNMENT = 1;

    private static final int ECHO_DATA_SIZE_BYTES = 10;
    private static final int ECHO_DATA_NUM_ITERATIONS = 10;

    private static final int TIMEOUT_SECONDS = 5;
    private static final int PERFORMANCE_TIMEOUT_SECONDS = 240;

    private static final long RANDOM_SEED = 0xDEADBEEF;

    private static final String RPC_SERVICE_NAME = "chre.rpc.EndpointEchoTestService";
    private static final String RPC_HOST_TO_NANOAPP_PERFORMANCE_TEST_METHOD_NAME =
            "RunHostToNanoappPerformanceTest";
    private static final String RPC_HOST_TO_NANOAPP_PERFORMANCE_TEST_METHOD =
            RPC_SERVICE_NAME + "." + RPC_HOST_TO_NANOAPP_PERFORMANCE_TEST_METHOD_NAME;
    private static final String RPC_NANOAPP_TO_HOST_PERFORMANCE_TEST_METHOD_NAME =
            "RunNanoappToHostPerformanceTest";
    private static final String RPC_NANOAPP_TO_HOST_PERFORMANCE_TEST_METHOD =
            RPC_SERVICE_NAME + "." + RPC_NANOAPP_TO_HOST_PERFORMANCE_TEST_METHOD_NAME;

    private static final double BYTES_PER_KB = 1024.0;
    private static final double NANOS_PER_SECOND = 1e9;
    private static final int CLEANUP_WAIT_TIMEOUT_MS = 2500;

    @NonNull private final ContextHubManager mContextHubManager;
    @Nullable private final ContextHubInfo mContextHubInfo;
    @Nullable private final NanoAppBinary mNanoAppBinary;

    private HubEndpoint mHubEndpoint = null;
    private HandlerThread mEpollThread = null;
    private final TestLifecycleCallback mLifecycleCallback = new TestLifecycleCallback();
    private final TestDataFlowCallback mDataFlowCallback = new TestDataFlowCallback();

    private final boolean mIsStatic;

    /** Whether the echo service nanoapp is loaded */
    private boolean mIsNanoappLoaded = false;

    static class TestLifecycleCallback implements HubEndpointLifecycleCallback {
        private static final int TIMEOUT_SESSION_OPEN_SECONDS = 5;

        TestLifecycleCallback() {
            this(/* acceptSession= */ false);
        }

        TestLifecycleCallback(boolean acceptSession) {
            mAcceptSession = acceptSession;
        }

        @Override
        public HubEndpointSessionResult onSessionOpenRequest(
                HubEndpointInfo requester, String serviceDescriptor) {
            Log.d(TAG, "onSessionOpenRequest");
            HubEndpointSessionResult result =
                    mAcceptSession
                            ? HubEndpointSessionResult.accept()
                            : HubEndpointSessionResult.reject("Unexpected request");
            mSessionRequestQueue.add(result);
            return result;
        }

        @Override
        public void onSessionOpened(HubEndpointSession session) {
            Log.d(TAG, "onSessionOpened: session=" + session);
            mSessionQueue.add(session);
        }

        @Override
        public void onSessionClosed(HubEndpointSession session, int reason) {
            Log.d(TAG, "onSessionClosed: session=" + session);
            mSessionCloseQueue.add(Pair.create(session, reason));
        }

        public HubEndpointSession waitForEndpointSession() {
            try {
                return mSessionQueue.poll(TIMEOUT_SESSION_OPEN_SECONDS, TimeUnit.SECONDS);
            } catch (InterruptedException e) {
                assertWithMessage("InterruptedException in waitForEndpointSession: "
                        + e.getMessage()).fail();
                return null;
            }
        }

        public HubEndpointSessionResult waitForOpenSessionRequest() {
            try {
                return mSessionRequestQueue.poll(TIMEOUT_SESSION_OPEN_SECONDS, TimeUnit.SECONDS);
            } catch (InterruptedException e) {
                assertWithMessage("InterruptedException in waitForOpenSessionRequest: "
                        + e.getMessage()).fail();
                return null;
            }
        }

        public Pair<HubEndpointSession, Integer> waitForCloseSession() {
            try {
                return mSessionCloseQueue.poll(TIMEOUT_SESSION_OPEN_SECONDS, TimeUnit.SECONDS);
            } catch (InterruptedException e) {
                assertWithMessage("InterruptedException in waitForCloseSession: " + e.getMessage())
                        .fail();
                return null;
            }
        }

        /** If true, accepts incoming sessions */
        private final boolean mAcceptSession;

        private final BlockingQueue<HubEndpointSession> mSessionQueue = new ArrayBlockingQueue<>(1);
        private final BlockingQueue<HubEndpointSessionResult> mSessionRequestQueue =
                new ArrayBlockingQueue<>(1);
        private final BlockingQueue<Pair<HubEndpointSession, Integer>> mSessionCloseQueue =
                new ArrayBlockingQueue<>(1);
    }

    static class SinkAndSourceInfo {
        public DataFlowSink mSink;
        public HubEndpointInfo mSourceInfo;
        public HubEndpointSession mSession;
        public HubMessage mMessage;

        SinkAndSourceInfo(
                DataFlowSink sink,
                HubEndpointInfo sourceInfo,
                HubEndpointSession session,
                HubMessage message) {
            mSession = session;
            mMessage = message;
            mSink = sink;
            mSourceInfo = sourceInfo;
        }
    }

    static class TestDataFlowCallback implements DataFlowCallback {
        private final ArrayBlockingQueue<DataFlowData> mData = new ArrayBlockingQueue<>(1);
        private final ArrayBlockingQueue<SinkAndSourceInfo> mSinkQueue =
                new ArrayBlockingQueue<>(1);
        private HubEndpointSession mSession = null;
        private HubMessage mMessage = null;

        private final BlockingQueue<DataFlowSink> mPerformanceSinkQueue =
                new ArrayBlockingQueue<>(1);
        private boolean mPerformanceTestInProgress = false;

        @Override
        public void onReceivedDataFlowSink(
                DataFlowSink sink,
                HubEndpointInfo source,
                HubEndpointSession session,
                HubMessage msg) {
            Log.i(TAG, "onReceivedDataFlowSink: Started: sink=" + sink + " source=" + source
                    + " session=" + session + " msg=" + msg);
            if (mPerformanceTestInProgress) {
                if (!mPerformanceSinkQueue.offer(sink)) {
                    Log.e(TAG, "Failed to add sink to performance sink queue: queue full");
                }
            } else {
                mSinkQueue.add(new SinkAndSourceInfo(sink, source, session, msg));
            }
            Log.i(TAG, "onReceivedDataFlowSink: Finished");
        }

        @Override
        public void onDataFlowSourceEvent(DataFlowSource source, int event, SourceEventData data) {}

        @Override
        public void onDataFlowSinkEvent(DataFlowSink sink, int event) {
            if (mPerformanceTestInProgress) {
                return;
            }

            if (event == DataFlowCallback.SINK_EVENT_READABLE) {
                try {
                    boolean isFixedSize = sink.getDataFlowConfig().getFormat()
                                                   == DataFlowDataConfig.FORMAT_FIXED_SIZE;
                    int elementCount = isFixedSize ? ECHO_DATA_SIZE_BYTES : 1;
                    DataFlowData dataFlowData =
                            sink.awaitData(elementCount, Duration.ofSeconds(TIMEOUT_SECONDS));
                    assertThat(dataFlowData).isNotNull();
                    mData.add(dataFlowData);
                } catch (TimeoutException e) {
                    assertWithMessage("Timed out waiting for data flow sink" + e.getMessage())
                            .fail();
                }
            } else if (event == DataFlowCallback.SINK_EVENT_STOPPED) {
                assertWithMessage("Sink stopped unexpectedly").fail();
            } else {
                assertWithMessage("Unexpected sink event: " + event).fail();
            }
        }

        DataFlowSink waitForPerformanceSink(long timeoutSeconds) {
            try {
                DataFlowSink sink = mPerformanceSinkQueue.poll(timeoutSeconds, TimeUnit.SECONDS);
                assertThat(sink).isNotNull();
                return sink;
            } catch (InterruptedException e) {
                assertWithMessage("InterruptedException in waitForPerformanceSink: "
                        + e.getMessage())
                        .fail();
                return null;
            }
        }

        DataFlowSink waitForNewSink(HubEndpointInfo sourceInfo) {
            try {
                SinkAndSourceInfo sinkAndSourceInfo =
                        mSinkQueue.poll(TIMEOUT_SECONDS, TimeUnit.SECONDS);
                assertThat(sinkAndSourceInfo).isNotNull();
                assertThat(sinkAndSourceInfo.mSink).isNotNull();
                assertThat(sinkAndSourceInfo.mSourceInfo).isNotNull();
                assertThat(sinkAndSourceInfo.mSourceInfo).isEqualTo(sourceInfo);
                assertThat(sinkAndSourceInfo.mSession == null)
                        .isEqualTo(sinkAndSourceInfo.mMessage == null);
                if (sinkAndSourceInfo.mSession != null) {
                    assertThat(sinkAndSourceInfo.mSession).isEqualTo(mSession);
                    assertThat(sinkAndSourceInfo.mMessage.getMessageBody())
                            .isEqualTo(mMessage.getMessageBody());
                }
                return sinkAndSourceInfo.mSink;
            } catch (InterruptedException e) {
                assertWithMessage("InterruptedException in waitForNewSink: " + e.getMessage())
                        .fail();
                return null;
            }
        }

        DataFlowData waitForNewData(DataFlowSink sink) {
            try {
                DataFlowData data = mData.poll(TIMEOUT_SECONDS, TimeUnit.SECONDS);
                assertThat(data).isNotNull();
                return data;
            } catch (InterruptedException e) {
                assertWithMessage("InterruptedException in waitForNewData: " + e.getMessage())
                        .fail();
                return null;
            }
        }

        void setSession(HubEndpointSession session) {
            mSession = session;
        }

        void setMessage(HubMessage message) {
            mMessage = message;
        }

        void reset() {
            mSession = null;
            mMessage = null;
            mData.clear();
            mSinkQueue.clear();
            mPerformanceSinkQueue.clear();
        }

        void startPerformanceTest() {
            mPerformanceSinkQueue.clear();
            mPerformanceTestInProgress = true;
        }

        void stopPerformanceTest() {
            mPerformanceTestInProgress = false;
            mPerformanceSinkQueue.clear();
        }
    }

    public ContextHubEndpointDataFlowExecutor(ContextHubManager manager) {
        this(manager, /* info= */ null, /* nanoAppBinary= */ null);
    }

    public ContextHubEndpointDataFlowExecutor(
            ContextHubManager manager, ContextHubInfo info, NanoAppBinary nanoAppBinary) {
        mContextHubManager = manager;
        mContextHubInfo = info;
        mNanoAppBinary = nanoAppBinary;
        mIsStatic = (nanoAppBinary == null);
    }

    public ContextHubEndpointDataFlowExecutor(
            ContextHubManager manager, ContextHubInfo info) {
        mContextHubManager = manager;
        mContextHubInfo = info;
        mNanoAppBinary = null;
        mIsStatic = true;
    }

    /** Initialization code that should be called in e.g. @Before. */
    public void init() {
        if (mHubEndpoint == null) {
            // For this test, we use a non-default executor, since the TestDataFlowCallback
            // will perform a blocking read on callback execution, which can block the dataflow
            // Looper if they are both running on the same thread.
            ScheduledThreadPoolExecutor executor =
                    new ScheduledThreadPoolExecutor(/* corePoolSize= */ 1);

            mEpollThread = new HandlerThread("EpollThread");
            mEpollThread.start();

            HubEndpoint endpoint =
                    registerDefaultEndpoint(
                            mLifecycleCallback,
                            /* messageCallback= */ null,
                            mDataFlowCallback,
                            /* executor= */ executor,
                            Collections.emptyList(),
                            mEpollThread.getLooper());
            assertThat(endpoint).isNotNull();
            mHubEndpoint = endpoint;
        }
        loadEchoNanoappAndWait();
    }

    /** Deinitialization code that should be called in e.g. @After. */
    public void deinit() {
        if (mHubEndpoint != null) {
            checkApiSupport((manager) -> manager.unregisterEndpoint(mHubEndpoint));
            mHubEndpoint = null;
        }
        if (mEpollThread != null) {
            mEpollThread.quitSafely();
            mEpollThread = null;
        }
        unloadEchoNanoapp();
    }

    /** Loads the echo service nanoapp if it is not already loaded. */
    /** Loads the echo service nanoapp if it is not already loaded. */
    private void loadEchoNanoapp() {
        if (!mIsNanoappLoaded && mContextHubInfo != null) {
            if (!mIsStatic && mNanoAppBinary != null) {
                ChreTestUtil.loadNanoAppAssertSuccess(
                        mContextHubManager, mContextHubInfo, mNanoAppBinary);
            }
            mIsNanoappLoaded = true;
        }
    }

    /** Loads the echo service nanoapp and waits for its endpoint to be discovered. */
    private void loadEchoNanoappAndWait() {
        if (!mIsNanoappLoaded && mContextHubInfo != null) {
            BlockingQueue<List<HubDiscoveryInfo>> startedQueue = new ArrayBlockingQueue<>(1);
            android.hardware.contexthub.HubEndpointDiscoveryCallback callback =
                    new android.hardware.contexthub.HubEndpointDiscoveryCallback() {
                        @Override
                        public void onEndpointsStarted(
                                @NonNull List<HubDiscoveryInfo> discoveryInfoList) {
                            startedQueue.offer(discoveryInfoList);
                        }
                        @Override
                        public void onEndpointsStopped(
                                @NonNull List<HubDiscoveryInfo> discoveryInfoList, int reason) {
                        }
                    };

            checkApiSupport(
                    (manager) -> manager.registerEndpointDiscoveryCallback(
                            callback, ECHO_SERVICE_DESCRIPTOR));

            EndpointTestHelper.loadAndDiscoverNanoapp(
                    this::loadEchoNanoapp,
                    () -> startedQueue.poll(TIMEOUT_SECONDS, TimeUnit.SECONDS),
                    () -> checkApiSupport(
                            (manager) -> manager.unregisterEndpointDiscoveryCallback(callback)));
        }
    }

    /** Unloads the echo service nanoapp if it is already loaded. */
    private void unloadEchoNanoapp() {
        if (mIsNanoappLoaded && mContextHubInfo != null) {
            if (!mIsStatic && mNanoAppBinary != null) {
                ChreTestUtil.unloadNanoAppAssertSuccess(
                        mContextHubManager, mContextHubInfo, mNanoAppBinary.getNanoAppId());
            }
            mIsNanoappLoaded = false;
        }
    }

    /**
     * Tests the data flow functionality by creating a data flow source, sharing it with an offload
     * endpoint, and then pushing data to the sink and verifying that it is echoed back. This test
     * assumes the existence of an offload endpoint that supports data flows and echoes data.
     *
     * <p>The sequence of the test is as follows:
     *
     * <ol>
     *   <li>The test attempts to find the Echo service in the system
     *   <li>If the echo service is found, and if the hub hosting this service supports data flows,
     *       the data flow test is started.
     *   <li>The test starts by creating a fixed-size data flow source, and shares the data flow
     *       with the offload endpoint hosting the echo service.
     *   <li>The test wait a new DataSourceSink to be created as a result of the above step, through
     *       the DataFlowCallback.
     *   <li>The test pushes binary data to the source, and waits for equivalent data to arrive at
     *       the sink.
     * </ol>
     *
     * @param overSession Whether to send a message to the offload endpoint when sharing the data
     *     flow.
     * @param useFixedSizeDataFlow Whether to use a fixed-size data flow source. If false, a
     *     variable-size data flow source will be used.
     */
    public void testDataFlow(boolean overSession, boolean useFixedSizeDataFlow) {
        List<HubDiscoveryInfo> infoList = new ArrayList<>();
        checkApiSupport(
                (manager) -> infoList.addAll(manager.findEndpoints(ECHO_SERVICE_DESCRIPTOR)));
        for (HubDiscoveryInfo info : infoList) {
            doTestDataFlow(
                    info,
                    overSession,
                    useFixedSizeDataFlow);
        }
    }

    private void doTestDataFlow(
            HubDiscoveryInfo info,
            boolean overSession,
            boolean useFixedSizeDataFlow) {
        mDataFlowCallback.reset();
        printHubDiscoveryInfo(info);

        // Only run this test if we find an Echo service hosted on a hub that supports
        // data flows.
        Optional<Boolean> dataFlowSupported = Optional.empty();
        HubEndpointIdentifier id = info.getHubEndpointInfo().getIdentifier();
        List<HubInfo> hubs = new ArrayList<>();
        checkApiSupport((manager) -> hubs.addAll(manager.getHubs()));
        for (HubInfo hub : hubs) {
            if (hub.getId() == id.getHub()) {
                dataFlowSupported = Optional.of(hub.areDataFlowsSupported());
                break;
            }
        }
        assertWithMessage("Hub 0x" + Long.toHexString(id.getHub()) + " not found in getHubs()")
                .that(dataFlowSupported)
                .isPresent();
        if (!dataFlowSupported.get()) {
            Log.d(TAG, "Data flow not supported on hub 0x" + Long.toHexString(id.getHub())
                    + ", skipping");
            return;
        }

        HubEndpointInfo offloadEndpointInfo = info.getHubEndpointInfo();
        assertThat(offloadEndpointInfo).isNotNull();

        HubEndpointSession session = null;
        if (overSession) {
            checkApiSupport(
                (manager) -> manager.openSession(mHubEndpoint, offloadEndpointInfo));
            session = mLifecycleCallback.waitForEndpointSession();
            mDataFlowCallback.setSession(session);
        }

        // Create the data flow and add the offload endpoint as a sink
        DataFlowDataConfig dataConfig =
                useFixedSizeDataFlow
                        ? DataFlowDataConfig.createFixedSize(
                                DATA_FLOW_ELEMENT_SIZE, DATA_FLOW_ELEMENT_ALIGNMENT)
                        : DataFlowDataConfig.createVariableSizeAligned(
                                DATA_FLOW_ELEMENT_ALIGNMENT);
        DataFlowSource source =
                mHubEndpoint.createDataFlowSource(
                        Collections.singleton(offloadEndpointInfo.getIdentifier().getHub()),
                        dataConfig,
                        MIN_CAPACITY_BYTES,
                        MAX_CAPACITY_BYTES);
        assertThat(source).isNotNull();

        if (overSession) {
            HubMessage message = new HubMessage.Builder(1234, new byte[] {1, 2, 3, 4, 5})
                    .setResponseRequired(true)
                    .build();
            mDataFlowCallback.setMessage(message);

            ContextHubTransaction<Void> txn = source.shareDataFlowOverSession(
                    offloadEndpointInfo,
                    DataFlowNewDataAlertPolicy.createStreamingPolicy(),
                    /* canOverwrite= */ false, session, message);
            assertThat(txn).isNotNull();

            try {
                ContextHubTransaction.Response<Void> txnResponse =
                        txn.waitForResponse(TIMEOUT_SECONDS, TimeUnit.SECONDS);
                assertThat(txnResponse).isNotNull();
                assertThat(txnResponse.getResult()).isEqualTo(ContextHubTransaction.RESULT_SUCCESS);
            } catch (InterruptedException | TimeoutException e) {
                assertWithMessage("InterruptedException or TimeoutException in waitForResponse: "
                            + e.getMessage()).fail();
                return;
            }
        } else {
            source.shareDataFlow(
                    offloadEndpointInfo,
                    DataFlowNewDataAlertPolicy.createStreamingPolicy(),
                    /* canOverwrite= */ false);
        }

        // Wait for the sink to be created for us
        DataFlowSink sink = mDataFlowCallback.waitForNewSink(offloadEndpointInfo);
        assertThat(sink).isNotNull();

        // Send data to the sink and confirm it echos back to us
        ByteBuffer dataBuffer = ByteBuffer.allocate(ECHO_DATA_SIZE_BYTES);
        for (int i = 0; i < ECHO_DATA_SIZE_BYTES; ++i) {
            dataBuffer.put((byte) i);
        }
        dataBuffer.rewind();
        DataFlowData data = new DataFlowData(dataBuffer, dataConfig);

        DataFlowData data2 = null;
        ByteBuffer dataBuffer2 = null;
        if (!useFixedSizeDataFlow) {
            dataBuffer2 = ByteBuffer.allocate(ECHO_DATA_SIZE_BYTES * 2);
            for (int i = 0; i < ECHO_DATA_SIZE_BYTES * 2; ++i) {
                dataBuffer2.put((byte) i);
            }
            dataBuffer2.rewind();
            data2 = new DataFlowData(dataBuffer2, dataConfig);
        }

        for (int i = 0; i < ECHO_DATA_NUM_ITERATIONS; ++i) {
            Log.i(TAG, "Pushing data to source: " + i);
            if (useFixedSizeDataFlow) {
                source.push(data, /* canOverwrite= */ false);
            } else {
                source.push(i % 2 == 0 ? data : data2, /* canOverwrite= */ false);
            }

            DataFlowData echo = mDataFlowCallback.waitForNewData(sink);
            assertThat(echo).isNotNull();
            List<ByteBuffer> buffers = echo.getBuffers();
            assertThat(buffers).isNotEmpty();
            ByteBuffer echoBuffer = buffers.get(0);
            assertThat(echoBuffer).isNotNull();
            if (useFixedSizeDataFlow || i % 2 == 0) {
                assertThat(echoBuffer.capacity()).isEqualTo(dataBuffer.capacity());
                assertThat(echoBuffer.capacity()).isEqualTo(ECHO_DATA_SIZE_BYTES);
                for (int j = 0; j < ECHO_DATA_SIZE_BYTES; ++j) {
                    assertThat(echoBuffer.get(i)).isEqualTo(dataBuffer.get(i));
                }
            } else {
                assertThat(echoBuffer.capacity()).isEqualTo(dataBuffer2.capacity());
                assertThat(echoBuffer.capacity()).isEqualTo(ECHO_DATA_SIZE_BYTES * 2);
                for (int j = 0; j < ECHO_DATA_SIZE_BYTES * 2; ++j) {
                    assertThat(echoBuffer.get(i)).isEqualTo(dataBuffer2.get(i));
                }
            }
        }

        source.close();
        sink.close();

        if (overSession) {
            assertThat(session).isNotNull();
            session.close();
            mLifecycleCallback.waitForCloseSession();
        }
    }

    /**
     * Executes a fixed-size data flow performance test.
     *
     * <p>Shares a data flow source with an offload endpoint hosting the echo service, pushes a
     * specified number of elements, and measures the total streaming latency and throughput
     * in kB/s.
     *
     * @param numElements The number of elements to push.
     * @param elementSize The size of each element in bytes.
     */
    public void testFixedSizePerformance(int numElements, int elementSize) {
        DataFlowDataConfig dataConfig =
                DataFlowDataConfig.createFixedSize(
                        elementSize, /* alignment= */ 1);
        doTestPerformance(numElements, elementSize, elementSize, dataConfig);
    }

    /**
     * Executes a variable-size data flow performance test.
     *
     * <p>Shares a data flow source with an offload endpoint hosting the echo service, pushes a
     * specified number of elements, and measures the total streaming latency and throughput
     * in kB/s.
     *
     * @param numElements The number of elements to push.
     * @param minElementSize The minimum size of each element in bytes.
     * @param maxElementSize The maximum size of each element in bytes.
     */
    public void testVariableSizePerformance(
            int numElements, int minElementSize, int maxElementSize) {
        DataFlowDataConfig dataConfig =
                DataFlowDataConfig.createVariableSizeAligned(
                        /* alignment= */ 4);
        doTestPerformance(numElements, minElementSize, maxElementSize, dataConfig);
    }

    /**
     * Executes a data flow performance test.
     *
     * <p>Shares a data flow source with an offload endpoint hosting the echo service, pushes a
     * specified number of elements, and measures the total streaming latency and throughput
     * in kB/s.
     *
     * @param numElements The number of elements to push.
     * @param minElementSize The minimum size of each element in bytes.
     * @param maxElementSize The maximum size of each element in bytes.
     * @param dataConfig The configuration of elements in the data flow.
     */
    private void doTestPerformance(
            int numElements,
            int minElementSize,
            int maxElementSize,
            DataFlowDataConfig dataConfig) {
        boolean isFixedSize = dataConfig.getFormat() == DataFlowDataConfig.FORMAT_FIXED_SIZE;
        assertThat(numElements).isGreaterThan(0);
        assertThat(minElementSize).isGreaterThan(0);
        assertThat(maxElementSize).isGreaterThan(0);
        assertThat(maxElementSize).isAtLeast(minElementSize);

        // TODO(b/545657950): We will add more options on how to calculate the throughput. Right
        // now we calculate based on the data being received by the sink (nanoapp or host). We
        // will add the option to calculate based on how long it takes to push all data, without
        // considering sink time using an overwritable sink.

        List<HubDiscoveryInfo> infoList = new ArrayList<>();
        checkApiSupport(
                (manager) -> infoList.addAll(manager.findEndpoints(ECHO_SERVICE_DESCRIPTOR)));
        for (HubDiscoveryInfo info : infoList) {
            Log.i(TAG, "Running performance test for endpoint: "
                     + info.getHubEndpointInfo());

            HubEndpointInfo offloadEndpointInfo = info.getHubEndpointInfo();
            assertThat(offloadEndpointInfo).isNotNull();
            assertThat(mNanoAppBinary).isNotNull();

            ChreRpcClient rpcClient = createRpcClient();

            DataFlowDataConfig sourceConfig = dataConfig;
            if (isFixedSize) {
                sourceConfig = DataFlowDataConfig.createFixedSize(
                        /* elementSize= */ 1, /* alignment= */ 1);
            }
            DataFlowSource source = setupDataFlowSource(
                    offloadEndpointInfo,
                    sourceConfig,
                    numElements,
                    minElementSize,
                    maxElementSize,
                    isFixedSize);

            EndpointEchoTest.PerformanceTestConfig config =
                    EndpointEchoTest.PerformanceTestConfig.newBuilder()
                            .setNumElements(numElements)
                            .setIsFixedSize(isFixedSize)
                            .setMinElementSize(minElementSize)
                            .setMaxElementSize(maxElementSize)
                            .build();

            try {
                runHostToNanoappPerformanceTest(
                        offloadEndpointInfo, rpcClient, source, sourceConfig, config);
                source.close();
                source = null;

                // Wait for teardown to complete. Pushing large amounts of data can put stress
                // on CHRE and the CHRE->HAL transport. This allows those events to be processed
                // and the state to return to a clean state before the next test.
                Thread.sleep(CLEANUP_WAIT_TIMEOUT_MS);

                runNanoappToHostPerformanceTest(
                        rpcClient, config);
            } catch (InterruptedException | ExecutionException | TimeoutException e) {
                Assert.fail(e.getMessage());
            } finally {
                if (source != null) {
                    source.close();
                }
                if (rpcClient != null) {
                    rpcClient.close();
                }
            }
        }
    }

    private ChreRpcClient createRpcClient() {
        Service rpcServiceConfig =
                new Service(
                        RPC_SERVICE_NAME,
                        Service.serverStreamingMethod(
                                RPC_HOST_TO_NANOAPP_PERFORMANCE_TEST_METHOD_NAME,
                                EndpointEchoTest.PerformanceTestConfig.parser(),
                                EndpointEchoTest.PerformanceTestResult.parser()),
                        Service.serverStreamingMethod(
                                RPC_NANOAPP_TO_HOST_PERFORMANCE_TEST_METHOD_NAME,
                                EndpointEchoTest.PerformanceTestConfig.parser(),
                                EndpointEchoTest.PerformanceTestResult.parser()));
        return new ChreRpcClient(
                mContextHubManager,
                mContextHubInfo,
                mNanoAppBinary.getNanoAppId(),
                List.of(rpcServiceConfig),
                /* callback= */ null);
    }

    private DataFlowSource setupDataFlowSource(
            HubEndpointInfo offloadEndpointInfo,
            DataFlowDataConfig sourceConfig,
            int numElements,
            int minElementSize,
            int maxElementSize,
            boolean isFixedSize) {
        assertThat(minElementSize).isGreaterThan(0);
        assertThat(maxElementSize).isGreaterThan(0);
        assertThat(maxElementSize).isAtLeast(minElementSize);

        // If fixed-size, we minElementSize == maxElementSize
        int minCapacityBytes =
                Math.min(
                        numElements * minElementSize,
                        MAX_QUEUE_CAPACITY_BYTES);
        int maxCapacityBytes =
                Math.min(
                        isFixedSize ? minCapacityBytes : numElements * maxElementSize,
                        MAX_QUEUE_CAPACITY_BYTES);
        DataFlowSource source =
                mHubEndpoint.createDataFlowSource(
                        Collections.singleton(offloadEndpointInfo.getIdentifier().getHub()),
                        sourceConfig,
                        minCapacityBytes,
                        maxCapacityBytes);
        assertThat(source).isNotNull();
        return source;
    }

    private void runHostToNanoappPerformanceTest(
            HubEndpointInfo offloadEndpointInfo,
            ChreRpcClient rpcClient,
            DataFlowSource source,
            DataFlowDataConfig sourceConfig,
            EndpointEchoTest.PerformanceTestConfig config)
            throws InterruptedException, ExecutionException, TimeoutException {
        int numElements = config.getNumElements();
        int minElementSize = config.getMinElementSize();
        int maxElementSize = config.getMaxElementSize();
        boolean isFixedSize = config.getIsFixedSize();

        Log.i(TAG, "Running host-to-nanoapp performance test for endpoint: "
                + offloadEndpointInfo);
        Log.i(TAG, " - numElements: " + numElements);
        Log.i(TAG, " - isFixedSize: " + isFixedSize);
        Log.i(TAG, " - minElementSize: " + minElementSize);
        Log.i(TAG, " - maxElementSize: " + maxElementSize);

        BlockingQueue<EndpointEchoTest.PerformanceTestResult> responseQueue =
                new ArrayBlockingQueue<>(2);

        dev.pigweed.pw_rpc.MethodClient methodClient =
                rpcClient.getMethodClient(RPC_HOST_TO_NANOAPP_PERFORMANCE_TEST_METHOD);
        assertThat(methodClient).isNotNull();

        Call.ServerStreamingFuture callFuture =
                methodClient.invokeServerStreamingFuture(
                        config,
                        (EndpointEchoTest.PerformanceTestResult response) -> {
                            responseQueue.add(response);
                        });

        EndpointEchoTest.PerformanceTestResult ackResponse =
                responseQueue.poll(PERFORMANCE_TIMEOUT_SECONDS, TimeUnit.SECONDS);
        assertThat(ackResponse).isNotNull();
        assertThat(ackResponse.getIsAck()).isTrue();
        assertThat(ackResponse.getIsSuccess()).isTrue();

        int minCapacityBytes =
                Math.min(
                        numElements * (isFixedSize ? maxElementSize : minElementSize),
                        MAX_QUEUE_CAPACITY_BYTES);
        int highWatermark = isFixedSize
                ? Math.max(1, (minCapacityBytes / maxElementSize) / 2)
                : Math.max(1, minCapacityBytes / 2);
        source.shareDataFlow(
                offloadEndpointInfo,
                DataFlowNewDataAlertPolicy.createHighWatermarkPolicy(highWatermark),
                /* canOverwrite= */ false);

        Log.i(TAG, "Received initial ACK from nanoapp. Pushing elements...");
        long totalBytesPushed = 0;
        ByteBuffer buf = ByteBuffer.allocate(maxElementSize);
        DataFlowData dataFlowData = new DataFlowData(buf, sourceConfig);
        java.util.Random random = new java.util.Random(RANDOM_SEED);
        for (int i = 0; i < numElements; ++i) {
            int elementSize = isFixedSize
                    ? maxElementSize
                    : minElementSize + random.nextInt(maxElementSize - minElementSize + 1);

            buf.clear();
            buf.limit(elementSize);
            for (int j = 0; j < elementSize; j++) {
                buf.put((byte) (j % 2));
            }
            buf.rewind();

            source.pushBlocking(dataFlowData, Duration.ofSeconds(PERFORMANCE_TIMEOUT_SECONDS));
            totalBytesPushed += elementSize;
        }
        Log.i(TAG, "Done pushing elements");

        EndpointEchoTest.PerformanceTestResult finalResponse =
                responseQueue.poll(2 * PERFORMANCE_TIMEOUT_SECONDS, TimeUnit.SECONDS);
        assertThat(finalResponse).isNotNull();
        assertThat(finalResponse.getIsAck()).isFalse();
        assertThat(finalResponse.getIsSuccess()).isTrue();

        long elapsedTimeNs = finalResponse.getElapsedTimeNs();
        double kBs =
                (totalBytesPushed / BYTES_PER_KB) / (elapsedTimeNs / NANOS_PER_SECOND);
        Log.i(TAG, "Host-to-nanoapp streaming: latency: " + elapsedTimeNs + " ns");
        Log.i(TAG, "Host-to-nanoapp streaming: throughput: " + String.format("%.3f", kBs)
                + " kB/s");
        Log.i(TAG, "Host-to-nanoapp streaming: total bytes pushed: "
                + String.format("%.3f", totalBytesPushed / BYTES_PER_KB) + " kB");

        Status status = callFuture.get(2 * PERFORMANCE_TIMEOUT_SECONDS, TimeUnit.SECONDS);
        assertThat(status).isEqualTo(Status.OK);
    }

    private void runNanoappToHostPerformanceTest(
            ChreRpcClient rpcClient,
            EndpointEchoTest.PerformanceTestConfig config)
            throws InterruptedException, ExecutionException, TimeoutException {
        int numElements = config.getNumElements();
        int maxElementSize = config.getMaxElementSize();

        Log.i(TAG, "Running nanoapp-to-host performance test");
        Log.i(TAG, " - numElements: " + numElements);
        Log.i(TAG, " - isFixedSize: " + config.getIsFixedSize());
        Log.i(TAG, " - minElementSize: " + config.getMinElementSize());
        Log.i(TAG, " - maxElementSize: " + maxElementSize);

        BlockingQueue<EndpointEchoTest.PerformanceTestResult> responseQueue =
                new ArrayBlockingQueue<>(2);
        mDataFlowCallback.startPerformanceTest();

        Call.ServerStreamingFuture callFuture =
                rpcClient.getMethodClient(RPC_NANOAPP_TO_HOST_PERFORMANCE_TEST_METHOD)
                        .invokeServerStreamingFuture(
                                config,
                                (EndpointEchoTest.PerformanceTestResult response) -> {
                                    responseQueue.add(response);
                                });

        EndpointEchoTest.PerformanceTestResult ackResponse =
                responseQueue.poll(PERFORMANCE_TIMEOUT_SECONDS, TimeUnit.SECONDS);
        assertThat(ackResponse).isNotNull();
        assertThat(ackResponse.getIsAck()).isTrue();
        assertThat(ackResponse.getIsSuccess()).isTrue();

        Log.i(TAG, "Received Nanoapp-to-host ACK from nanoapp. Waiting for sink...");

        DataFlowSink sink = mDataFlowCallback.waitForPerformanceSink(PERFORMANCE_TIMEOUT_SECONDS);
        assertThat(sink).isNotNull();

        Log.i(TAG, "Received Nanoapp-to-host performance sink. Starting data transfer...");

        long startTimeNs = System.nanoTime();
        long endTimeNs = 0;
        long totalBytesReceived = 0;
        int elementsReceived = 0;

        boolean isFixedSize = sink.getDataFlowConfig().getFormat()
                == DataFlowDataConfig.FORMAT_FIXED_SIZE;
        int readElementCount = isFixedSize ? maxElementSize : 1;

        long deadlineNs = System.nanoTime()
                + TimeUnit.SECONDS.toNanos(2 * PERFORMANCE_TIMEOUT_SECONDS);
        try {
            while (elementsReceived < numElements) {
                if (System.nanoTime() > deadlineNs) {
                    assertWithMessage("Timed out waiting for nanoapp-to-host performance data")
                            .fail();
                    break;
                }

                DataFlowData data = sink.readData(readElementCount, /* allOrNothing= */ true);
                if (data != null) {
                    elementsReceived++;
                    for (ByteBuffer buf : data.getBuffers()) {
                        totalBytesReceived += buf.remaining();
                    }
                }
            }
        } finally {
            endTimeNs = System.nanoTime();
            sink.close();
            mDataFlowCallback.stopPerformanceTest();
        }

        long elapsedTimeNs = endTimeNs - startTimeNs;
        double kBs =
                (totalBytesReceived / BYTES_PER_KB) / (elapsedTimeNs / NANOS_PER_SECOND);

        Log.i(TAG, "Nanoapp-to-host streaming: latency: " + elapsedTimeNs + " ns");
        Log.i(TAG, "Nanoapp-to-host streaming: throughput: " + String.format("%.3f", kBs)
                + " kB/s");
        Log.i(TAG, "Nanoapp-to-host streaming: total bytes received: "
                + String.format("%.3f", totalBytesReceived / BYTES_PER_KB) + " kB");

        Status status = callFuture.get(2 * PERFORMANCE_TIMEOUT_SECONDS, TimeUnit.SECONDS);
        assertThat(status).isEqualTo(Status.OK);
    }

    private void checkApiSupport(Consumer<ContextHubManager> consumer) {
        try {
            consumer.accept(mContextHubManager);
        } catch (UnsupportedOperationException e) {
            // Forced assumption
            Assume.assumeTrue("Skipping endpoint test on unsupported device", false);
        }
    }

    private void printHubDiscoveryInfo(HubDiscoveryInfo info) {
        Log.d(TAG, "Found hub: ");
        Log.d(TAG, " - Endpoint info: " + info.getHubEndpointInfo());
        Log.d(TAG, " - Service info: " + info.getHubServiceInfo());
    }

    private HubEndpoint registerDefaultEndpoint(
            HubEndpointLifecycleCallback callback,
            HubEndpointMessageCallback messageCallback,
            DataFlowCallback dataCallback,
            Executor executor,
            Collection<HubServiceInfo> serviceList,
            Looper looper) {
        assertThat(serviceList).isNotNull();
        Context context = InstrumentationRegistry.getTargetContext();
        HubEndpoint.Builder builder = new HubEndpoint.Builder(context);
        builder.setTag(TAG);
        if (callback != null) {
            if (executor != null) {
                builder.setLifecycleCallback(executor, callback);
            } else {
                builder.setLifecycleCallback(callback);
            }
        }
        if (messageCallback != null) {
            if (executor != null) {
                builder.setMessageCallback(executor, messageCallback);
            } else {
                builder.setMessageCallback(messageCallback);
            }
        }
        if (dataCallback != null) {
            if (executor != null) {
                builder.setDataFlowCallback(executor, dataCallback);
            } else {
                builder.setDataFlowCallback(context.getMainExecutor(), dataCallback);
            }
        }
        builder.setEpollLooper(looper);
        builder.setServiceInfoCollection(serviceList);
        HubEndpoint endpoint = builder.build();
        assertThat(endpoint).isNotNull();
        assertThat(endpoint.getTag()).isEqualTo(TAG);
        assertThat(endpoint.getLifecycleCallback()).isEqualTo(callback);
        assertThat(endpoint.getMessageCallback()).isEqualTo(messageCallback);
        assertThat(endpoint.getDataFlowCallback()).isEqualTo(dataCallback);
        assertThat(endpoint.getServiceInfoCollection().size()).isEqualTo(serviceList.size());

        checkApiSupport((manager) -> manager.registerEndpoint(endpoint));
        return endpoint;
    }
}
