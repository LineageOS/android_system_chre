/*
 * Copyright (C) 2024 The Android Open Source Project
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
import android.hardware.contexthub.HubDiscoveryInfo;
import android.hardware.contexthub.HubEndpoint;
import android.hardware.contexthub.HubEndpointDiscoveryCallback;
import android.hardware.contexthub.HubEndpointInfo;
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
import android.hardware.location.NanoAppState;
import android.util.Log;
import android.util.Pair;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;
import androidx.test.InstrumentationRegistry;

import com.google.android.utils.chre.ChreApiTestUtil;
import com.google.android.utils.chre.ChreTestUtil;
import com.google.android.utils.chre.pigweed.ChreRpcClient;
import com.google.protobuf.Empty;

import org.junit.Assume;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collection;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.Set;
import java.util.concurrent.ArrayBlockingQueue;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.Executor;
import java.util.concurrent.ScheduledThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.function.Consumer;

import dev.chre.rpc.proto.EndpointEchoTest;
import dev.chre.rpc.proto.EndpointEchoTestInitiator;
import dev.pigweed.pw_rpc.Service;

/**
 * A test to validate endpoint connection and messaging with an service on the device. The device
 * tested in this class is expected to register a test echo service, which must behave as a loopback
 * service which echoes back a message sent to it with identical payload.
 */
public class ContextHubEndpointEchoExecutor {
    private static final String TAG = "ContextHubEndpointEchoExecutor";

    /** The service descriptor for an echo service. */
    private static final String ECHO_SERVICE_DESCRIPTOR =
            "android.hardware.contexthub.test.EchoService";

    private static final int ECHO_SERVICE_MAJOR_VERSION = 1;
    private static final int ECHO_SERVICE_MINOR_VERSION = 0;

    private static final int TIMEOUT_MESSAGE_SECONDS = 5;

    private static final int TIMEOUT_SESSION_OPEN_SECONDS = 5;
    private static final int TIMEOUT_DISCOVERY_SECONDS = 5;

    @NonNull private final ContextHubManager mContextHubManager;
    @Nullable private final ContextHubInfo mContextHubInfo;

    /** The nanoapp binary which publishes a test echo service */
    @Nullable private final NanoAppBinary mEchoNanoappBinary;

    /** The nanoapp binary which publishes a test echo initiator service */
    @Nullable private final NanoAppBinary mInitiatorNanoappBinary;

    /** The ID of the above nanoapp */
    private static final long ECHO_SERVICE_NANOAPP_ID = 0x476f6f6754000012L;

    /** The ID of the RPC service in the above nanoapp */
    private static final long ECHO_SERVICE_NANOAPP_RPC_SERVICE_ID = 0xb157d6b46418c40bL;

    /** The version of the RPC service in the above nanoapp */
    private static final int ECHO_SERVICE_NANOAPP_RPC_SERVICE_VERSION = 0x01000000;

    /** The ID of the initiator nanoapp */
    private static final long ECHO_INITIATOR_SERVICE_NANOAPP_ID = 0x476f6f6754000014L;

    /** The ID of the RPC service in the initiator nanoapp */
    private static final long ECHO_INITIATOR_SERVICE_NANOAPP_RPC_SERVICE_ID = 0xb157d6b46418c40cL;

    /** The version of the RPC service in the initiator nanoapp */
    private static final int ECHO_INITIATOR_SERVICE_NANOAPP_RPC_SERVICE_VERSION = 0x01000000;

    /** A local hub endpoint currently registered with the service. */
    private HubEndpoint mRegisteredEndpoint = null;

    /** Whether the echo service nanoapp is loaded */
    private boolean mIsEchoNanoappLoaded = false;

    /** Whether the initiator service nanoapp is loaded */
    private boolean mIsInitiatorNanoappLoaded = false;

    private final long mNanoAppId;

    static class TestLifecycleCallback implements HubEndpointLifecycleCallback {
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

        public HubEndpointSession waitForEndpointSession() throws InterruptedException {
            return mSessionQueue.poll(TIMEOUT_SESSION_OPEN_SECONDS, TimeUnit.SECONDS);
        }

        public HubEndpointSessionResult waitForOpenSessionRequest() throws InterruptedException {
            return mSessionRequestQueue.poll(TIMEOUT_SESSION_OPEN_SECONDS, TimeUnit.SECONDS);
        }

        public Pair<HubEndpointSession, Integer> waitForCloseSession() throws InterruptedException {
            return mSessionCloseQueue.poll(TIMEOUT_SESSION_OPEN_SECONDS, TimeUnit.SECONDS);
        }

        /** If true, accepts incoming sessions */
        private final boolean mAcceptSession;

        private final BlockingQueue<HubEndpointSession> mSessionQueue = new ArrayBlockingQueue<>(1);
        private final BlockingQueue<HubEndpointSessionResult> mSessionRequestQueue =
                new ArrayBlockingQueue<>(1);
        private final BlockingQueue<Pair<HubEndpointSession, Integer>> mSessionCloseQueue =
                new ArrayBlockingQueue<>(1);
    }

    static class TestMessageCallback implements HubEndpointMessageCallback {
        @Override
        public void onMessageReceived(HubEndpointSession session, HubMessage message) {
            Log.d(TAG, "onMessageReceived: session=" + session + ", message=" + message);
            if (!mMessageQueue.offer(message)) {
                Log.e(TAG, "Message queue is full. Dropping message from session: " + session);
            }
        }

        public HubMessage waitForMessage() throws InterruptedException {
            return mMessageQueue.poll(TIMEOUT_MESSAGE_SECONDS, TimeUnit.SECONDS);
        }

        private BlockingQueue<HubMessage> mMessageQueue = new ArrayBlockingQueue<>(1);
    }

    static class TestDiscoveryCallback implements HubEndpointDiscoveryCallback {
        @Override
        public void onEndpointsStarted(@NonNull List<HubDiscoveryInfo> discoveryInfoList) {
            Log.d(TAG, "onEndpointsStarted: discovery size=" + discoveryInfoList.size());
            if (!mEndpointStartedQueue.offer(discoveryInfoList)) {
                Log.e(TAG, "Endpoint 'started' queue is full! Dropping event.");
            }
        }

        @Override
        public void onEndpointsStopped(
                @NonNull List<HubDiscoveryInfo> discoveryInfoList, int reason) {
            Log.d(
                    TAG,
                    "onEndpointsStopped: discovery size="
                            + discoveryInfoList.size()
                            + ", reason="
                            + reason);
            if (!mEndpointStoppedQueue.offer(Pair.create(discoveryInfoList, reason))) {
                Log.e(TAG, "Endpoint 'stopped' queue is full. Dropping event.");
            }
        }

        public List<HubDiscoveryInfo> waitForStarted() throws InterruptedException {
            return mEndpointStartedQueue.poll(TIMEOUT_DISCOVERY_SECONDS, TimeUnit.SECONDS);
        }

        public Pair<List<HubDiscoveryInfo>, Integer> waitForStopped() throws InterruptedException {
            return mEndpointStoppedQueue.poll(TIMEOUT_DISCOVERY_SECONDS, TimeUnit.SECONDS);
        }

        public void clear() {
            mEndpointStartedQueue.clear();
            mEndpointStoppedQueue.clear();
        }

        private BlockingQueue<List<HubDiscoveryInfo>> mEndpointStartedQueue =
                new ArrayBlockingQueue<>(1);
        private BlockingQueue<Pair<List<HubDiscoveryInfo>, Integer>> mEndpointStoppedQueue =
                new ArrayBlockingQueue<>(1);
    }

    static class TestEchoMessageCallback implements HubEndpointMessageCallback {
        @Override
        public void onMessageReceived(HubEndpointSession session, HubMessage message) {
            Log.d(TAG, "onMessageReceived: session=" + session + ", message=" + message);
            session.sendMessage(message);
        }
    }

    public ContextHubEndpointEchoExecutor(ContextHubManager manager) {
        this(manager, null, null, null);
    }

    public ContextHubEndpointEchoExecutor(
            ContextHubManager manager, ContextHubInfo info) {
        this(manager, info, null, null);
    }

    public ContextHubEndpointEchoExecutor(
            ContextHubManager manager, ContextHubInfo info, NanoAppBinary echoNanoappBinary) {
        this(manager, info, echoNanoappBinary, null);
    }

    public ContextHubEndpointEchoExecutor(
            ContextHubManager manager, ContextHubInfo info, NanoAppBinary echoNanoappBinary,
            NanoAppBinary initiatorNanoappBinary) {
        mContextHubManager = manager;
        mContextHubInfo = info;
        mEchoNanoappBinary = echoNanoappBinary;
        mInitiatorNanoappBinary = initiatorNanoappBinary;
        mIsEchoNanoappLoaded = false;
        mIsInitiatorNanoappLoaded = false;

        if (echoNanoappBinary != null) {
            assertThat(echoNanoappBinary.getNanoAppId()).isEqualTo(ECHO_SERVICE_NANOAPP_ID);
            mNanoAppId = echoNanoappBinary.getNanoAppId();
        } else {
            mNanoAppId = ECHO_SERVICE_NANOAPP_ID;
        }
        if (initiatorNanoappBinary != null) {
            assertThat(initiatorNanoappBinary.getNanoAppId())
                    .isEqualTo(ECHO_INITIATOR_SERVICE_NANOAPP_ID);
        }
    }

    /**
     * Returns true if CHRE is implemented and the nanoapp is statically compiled in firmware.
     */
    private boolean isStaticMode() {
        return mContextHubInfo != null && mEchoNanoappBinary == null;
    }

    /**
     * Returns true if CHRE is implemented and the nanoapp must be dynamically loaded.
     */
    private boolean isDynamicMode() {
        return mContextHubInfo != null && mEchoNanoappBinary != null;
    }

    public void init() {
        if (isDynamicMode()) {
            loadEchoNanoappAndWait();
            loadInitiatorNanoapp();
        } else if (isStaticMode()) {
            ChreTestUtil.assertNanoAppLoaded(
                    mContextHubManager, mContextHubInfo, ECHO_SERVICE_NANOAPP_ID);
            ChreTestUtil.assertNanoAppLoaded(
                    mContextHubManager, mContextHubInfo, ECHO_INITIATOR_SERVICE_NANOAPP_ID);
            mIsInitiatorNanoappLoaded = true;
            mIsEchoNanoappLoaded = true;
        } else {
            mIsEchoNanoappLoaded = false;
            mIsInitiatorNanoappLoaded = false;
        }
    }

    /** Deinitialization code that should be called in e.g. @After. */
    public void deinit() {
        if (mRegisteredEndpoint != null) {
            unregisterRegisteredEndpointNoThrow();
        }
        unloadInitiatorNanoapp();
        unloadEchoNanoapp();
    }

    /**
     * Checks to see if an echo service exists on the device, and validates the endpoint discovery
     * info contents.
     *
     * @return The list of hub discovery info which contains the echo service.
     */
    public List<HubDiscoveryInfo> getEchoServiceList() {
        loadEchoNanoappAndWait();

        List<HubDiscoveryInfo> infoList = new ArrayList<>();
        checkApiSupport(
                (manager) -> infoList.addAll(manager.findEndpoints(ECHO_SERVICE_DESCRIPTOR)));
        if (mIsEchoNanoappLoaded) {
            assertThat(infoList.size()).isNotEqualTo(0);
        }
        for (HubDiscoveryInfo info : infoList) {
            printHubDiscoveryInfo(info);
            HubEndpointInfo endpointInfo = info.getHubEndpointInfo();
            assertThat(endpointInfo).isNotNull();
            // The first valid endpoint info type is 1
            assertThat(endpointInfo.getType()).isNotEqualTo(0);
            HubEndpointInfo.HubEndpointIdentifier identifier = endpointInfo.getIdentifier();
            assertThat(identifier).isNotNull();

            HubServiceInfo serviceInfo = info.getHubServiceInfo();
            assertThat(serviceInfo).isNotNull();
            assertThat(serviceInfo.getServiceDescriptor()).isEqualTo(ECHO_SERVICE_DESCRIPTOR);

            List<HubDiscoveryInfo> identifierDiscoveryList = new ArrayList<>();
            checkApiSupport(
                    (manager) ->
                            identifierDiscoveryList.addAll(
                                    manager.findEndpoints(ECHO_SERVICE_DESCRIPTOR)));
            assertThat(identifierDiscoveryList.size()).isNotEqualTo(0);
        }
        return infoList;
    }

    /** Validates that a local endpoint can be registered/unregistered. */
    public void testDefaultEndpointRegistration() throws Exception {
        mRegisteredEndpoint = registerDefaultEndpoint();
        unregisterRegisteredEndpoint();
    }

    /**
     * Creates a local endpoint and validates that a session can be opened with the echo service
     * endpoint.
     */
    public void testOpenEndpointSession() throws Exception {
        List<HubDiscoveryInfo> infoList = getEchoServiceList();
        for (HubDiscoveryInfo info : infoList) {
            HubEndpointInfo targetEndpointInfo = info.getHubEndpointInfo();
            assertThat(targetEndpointInfo).isNotNull();
            mRegisteredEndpoint = registerDefaultEndpoint();
            openSessionOrFailNoDescriptor(mRegisteredEndpoint, targetEndpointInfo);
            unregisterRegisteredEndpoint();
        }
    }

    /**
     * Creates a local endpoint and validates that a session can be opened with the echo service
     * endpoint, receives an onSessionOpened callback, and the session can be closed.
     */
    public void testOpenCloseEndpointSession() throws Exception {
        List<HubDiscoveryInfo> infoList = getEchoServiceList();
        for (HubDiscoveryInfo info : infoList) {
            HubEndpointInfo targetEndpointInfo = info.getHubEndpointInfo();

            TestLifecycleCallback callback = new TestLifecycleCallback();
            mRegisteredEndpoint = registerDefaultEndpoint(callback, null);
            openSessionOrFail(mRegisteredEndpoint, targetEndpointInfo);
            HubEndpointSession session = callback.waitForEndpointSession();
            assertThat(session.getServiceDescriptor()).isEqualTo(ECHO_SERVICE_DESCRIPTOR);
            assertThat(session).isNotNull();
            session.close();

            unregisterRegisteredEndpoint();
        }
    }

    public void testEndpointMessaging() throws Exception {
        doTestEndpointMessaging(/* executor= */ null);
    }

    public void testEndpointThreadedMessaging() throws Exception {
        ScheduledThreadPoolExecutor executor =
                new ScheduledThreadPoolExecutor(/* corePoolSize= */ 1);
        doTestEndpointMessaging(executor);
    }

    /**
     * Creates a local endpoint and validates that a session can be opened with the echo service
     * endpoint, receives an onSessionOpened callback, and confirms that a message can be echoed
     * through the service.
     *
     * @param executor An optional executor to invoke callbacks on.
     */
    private void doTestEndpointMessaging(@Nullable Executor executor) throws Exception {
        List<HubDiscoveryInfo> infoList = getEchoServiceList();
        for (HubDiscoveryInfo info : infoList) {
            HubEndpointInfo targetEndpointInfo = info.getHubEndpointInfo();

            TestLifecycleCallback callback = new TestLifecycleCallback();
            TestMessageCallback messageCallback = new TestMessageCallback();
            mRegisteredEndpoint =
                    (executor == null)
                            ? registerDefaultEndpoint(callback, messageCallback)
                            : registerDefaultEndpoint(callback, messageCallback, executor);
            openSessionOrFail(mRegisteredEndpoint, targetEndpointInfo);
            HubEndpointSession session = callback.waitForEndpointSession();
            assertThat(session).isNotNull();
            assertThat(session.getServiceDescriptor()).isEqualTo(ECHO_SERVICE_DESCRIPTOR);

            final int messageType = 1234;
            HubMessage message =
                    new HubMessage.Builder(messageType, new byte[] {1, 2, 3, 4, 5})
                            .setResponseRequired(true)
                            .build();
            ContextHubTransaction<Void> txn = session.sendMessage(message);
            assertThat(txn).isNotNull();
            ContextHubTransaction.Response<Void> txnResponse =
                    txn.waitForResponse(TIMEOUT_MESSAGE_SECONDS, TimeUnit.SECONDS);
            assertThat(txnResponse).isNotNull();
            assertThat(txnResponse.getResult()).isEqualTo(ContextHubTransaction.RESULT_SUCCESS);
            HubMessage response = messageCallback.waitForMessage();
            assertThat(response).isNotNull();
            assertThat(response.getMessageType()).isEqualTo(message.getMessageType());
            assertWithMessage("Echo message unidentical. Expected: "
                    + Arrays.toString(message.getMessageBody()) + ", actual: "
                    + Arrays.toString(response.getMessageBody()))
                    .that(Arrays.equals(message.getMessageBody(), response.getMessageBody()))
                    .isTrue();
            session.close();

            unregisterRegisteredEndpoint();
        }
    }

    public void testEndpointDiscovery() throws Exception {
        doTestEndpointDiscovery(/* executor= */ null);
    }

    public void testThreadedEndpointDiscovery() throws Exception {
        ScheduledThreadPoolExecutor executor =
                new ScheduledThreadPoolExecutor(/* corePoolSize= */ 1);
        doTestEndpointDiscovery(executor);
    }

    /**
     * Registers an endpoint discovery callback for endpoints with the echo service descriptor.
     *
     * @param executor An optional executor to invoke callbacks on.
     */
    private void doTestEndpointDiscovery(@Nullable Executor executor) throws Exception {
        // Unload before registering the callback to ensure that the endpoint is not already
        // registered.
        unloadEchoNanoapp();

        TestDiscoveryCallback callback = new TestDiscoveryCallback();
        if (executor != null) {
            checkApiSupport(
                    (manager) ->
                            manager.registerEndpointDiscoveryCallback(
                                    executor, callback, ECHO_SERVICE_DESCRIPTOR));
        } else {
            checkApiSupport(
                    (manager) ->
                            manager.registerEndpointDiscoveryCallback(
                                    callback, ECHO_SERVICE_DESCRIPTOR));
        }

        checkDynamicEndpointDiscovery(callback);
        checkApiSupport((manager) -> manager.unregisterEndpointDiscoveryCallback(callback));
    }

    public void testEndpointIdDiscovery() throws Exception {
        doTestEndpointIdDiscovery(/* executor= */ null);
    }

    public void testThreadedEndpointIdDiscovery() throws Exception {
        ScheduledThreadPoolExecutor executor =
                new ScheduledThreadPoolExecutor(/* corePoolSize= */ 1);
        doTestEndpointIdDiscovery(executor);
    }

    /**
     * Registers an endpoint discovery callback for endpoints with the echo message nanoapp ID.
     *
     * @param executor An optional executor to invoke callbacks on.
     */
    private void doTestEndpointIdDiscovery(@Nullable Executor executor) throws Exception {
        // Unload before registering the callback to ensure that the endpoint is not already
        // registered.
        unloadEchoNanoapp();

        TestDiscoveryCallback callback = new TestDiscoveryCallback();
        if (executor != null) {
            checkApiSupport(
                    (manager) ->
                            manager.registerEndpointDiscoveryCallback(
                                    executor, callback, ECHO_SERVICE_NANOAPP_ID));
        } else {
            checkApiSupport(
                    (manager) ->
                            manager.registerEndpointDiscoveryCallback(
                                    callback, ECHO_SERVICE_NANOAPP_ID));
        }
        callback.clear();

        checkDynamicEndpointDiscovery(callback);
        checkApiSupport((manager) -> manager.unregisterEndpointDiscoveryCallback(callback));
    }

    /**
     * A test to see if a echo test service can be registered by the application.
     *
     * <p>For CHRE-capable devices, we will also confirm that a connection can be started from the
     * embedded client and echo works as intended. The echo client nanoapp is expected to open a
     * session with the host-side service when the RPC starts, and sends a message to echo back to
     * the nanoapp once the session is opened.
     */
    public void testApplicationEchoService() throws Exception {
        TestLifecycleCallback callback = new TestLifecycleCallback(/* acceptSession= */ true);
        TestEchoMessageCallback messageCallback = new TestEchoMessageCallback();
        mRegisteredEndpoint =
                registerDefaultEndpoint(
                        callback, messageCallback, /* executor= */ null, createEchoServiceInfo());

        if (mContextHubInfo == null || mEchoNanoappBinary == null) {
            return; // skip rest of the test
        }

        loadEchoNanoappAndWait();

        ChreRpcClient rpcClient = getRpcClientForEchoNanoapp();
        ChreApiTestUtil util = new ChreApiTestUtil();

        List<EndpointEchoTest.ReturnStatus> responses =
                util.callServerStreamingRpcMethodSync(
                        rpcClient,
                        "chre.rpc.EndpointEchoTestService.RunNanoappToHostTest",
                        Empty.getDefaultInstance());
        assertThat(responses).isNotNull();
        assertThat(responses.size()).isEqualTo(1);
        EndpointEchoTest.ReturnStatus status = responses.get(0);
        assertWithMessage(status.getErrorMessage()).that(status.getStatus()).isTrue();

        unregisterRegisteredEndpoint();
    }

    /**
     * A test to verify that registered host endpoint info and can be read by the nanoapp via
     * chreMsgGetEndpointInfo API.
     */
    public void testChreGetEndpointInfo() throws Exception {
        Context context = InstrumentationRegistry.getTargetContext();
        String packageName = context.getPackageName();

        TestLifecycleCallback callback = new TestLifecycleCallback(/* acceptSession= */ true);
        TestEchoMessageCallback messageCallback = new TestEchoMessageCallback();
        mRegisteredEndpoint =
                registerDefaultEndpoint(
                        callback, messageCallback, /* executor= */ null, createEchoServiceInfo());

        if (mContextHubInfo == null || mEchoNanoappBinary == null) {
            return; // skip rest of the test
        }

        loadEchoNanoappAndWait();

        ChreRpcClient rpcClient = getRpcClientForEchoNanoapp();
        ChreApiTestUtil util = new ChreApiTestUtil();

        EndpointEchoTest.HostEndpointInfo request =
                EndpointEchoTest.HostEndpointInfo.newBuilder()
                        .setExpectedName(packageName)
                        .setExpectedTag(TAG)
                        .setExpectedType(HubEndpointInfo.TYPE_APP)
                        .setExpectedVersion(mRegisteredEndpoint.getVersion())
                        .build();

        List<EndpointEchoTest.ReturnStatus> responses =
                util.callServerStreamingRpcMethodSync(
                        rpcClient,
                        "chre.rpc.EndpointEchoTestService.RunNanoappGetEndpointInfoTest",
                        request);
        assertThat(responses).isNotNull();
        assertThat(responses.size()).isEqualTo(1);
        EndpointEchoTest.ReturnStatus status = responses.get(0);
        assertWithMessage(status.getErrorMessage()).that(status.getStatus()).isTrue();

        unregisterRegisteredEndpoint();
    }

    /** A test to see if the getHubs API returns a valid list of hubs. */
    public void testGetHubs() throws Exception {
        List<HubInfo> hubs = new ArrayList<>();
        checkApiSupport((manager) -> hubs.addAll(manager.getHubs()));
        assertThat(hubs).isNotEmpty();
        Set<Long> hubIds = new HashSet<>();
        for (HubInfo hub : hubs) {
            Log.d(TAG, "Found hub: " + hub);
            assertWithMessage("Hub type is invalid")
                    .that(hub.getType())
                    .isAnyOf(HubInfo.TYPE_CONTEXT_HUB, HubInfo.TYPE_VENDOR_HUB);
            assertWithMessage("Hub ID 0x" + Long.toHexString(hub.getId()) + " is not unique")
                    .that(hubIds.contains(hub.getId())).isFalse();
            if (hub.getType() == HubInfo.TYPE_CONTEXT_HUB) {
                assertWithMessage("ContextHubInfo is null")
                        .that(hub.getContextHubInfo()).isNotNull();
            } else if (hub.getType() == HubInfo.TYPE_VENDOR_HUB) {
                assertWithMessage("VendorHubInfo is null").that(hub.getVendorHubInfo()).isNotNull();
            }
            hubIds.add(hub.getId());
        }
    }

    private void printHubDiscoveryInfo(HubDiscoveryInfo info) {
        Log.d(TAG, "Found hub: ");
        Log.d(TAG, " - Endpoint info: " + info.getHubEndpointInfo());
        Log.d(TAG, " - Service info: " + info.getHubServiceInfo());
    }

    private HubEndpoint registerDefaultEndpoint() {
        return registerDefaultEndpoint(
                /* callback= */ null,
                /* messageCallback= */ null,
                /* executor= */ null,
                Collections.emptyList());
    }

    private HubEndpoint registerDefaultEndpoint(
            HubEndpointLifecycleCallback callback, HubEndpointMessageCallback messageCallback) {
        return registerDefaultEndpoint(
                callback, messageCallback, /* executor= */ null, Collections.emptyList());
    }

    private HubEndpoint registerDefaultEndpoint(
            HubEndpointLifecycleCallback callback,
            HubEndpointMessageCallback messageCallback,
            Executor executor) {
        return registerDefaultEndpoint(
                callback, messageCallback, executor, Collections.emptyList());
    }

    private HubEndpoint registerDefaultEndpoint(
            HubEndpointLifecycleCallback callback,
            HubEndpointMessageCallback messageCallback,
            Executor executor,
            Collection<HubServiceInfo> serviceList) {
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
        builder.setServiceInfoCollection(serviceList);
        HubEndpoint endpoint = builder.build();
        assertThat(endpoint).isNotNull();
        assertThat(endpoint.getTag()).isEqualTo(TAG);
        assertThat(endpoint.getLifecycleCallback()).isEqualTo(callback);
        assertThat(endpoint.getMessageCallback()).isEqualTo(messageCallback);
        assertThat(endpoint.getServiceInfoCollection().size()).isEqualTo(serviceList.size());

        checkApiSupport((manager) -> manager.registerEndpoint(endpoint));
        return endpoint;
    }

    private void openSessionOrFail(HubEndpoint endpoint, HubEndpointInfo target) {
        checkApiSupport(
                (manager) -> manager.openSession(endpoint, target, ECHO_SERVICE_DESCRIPTOR));
    }

    /** Same as openSessionOrFail but with no service descriptor. */
    private void openSessionOrFailNoDescriptor(HubEndpoint endpoint, HubEndpointInfo target) {
        checkApiSupport((manager) -> manager.openSession(endpoint, target));
    }

    private void unregisterRegisteredEndpointNoThrow() {
        try {
            unregisterRegisteredEndpoint();
        } catch (Exception e) {
            Log.e(TAG, "Exception when unregistering endpoint", e);
        }
    }

    private void unregisterRegisteredEndpoint() throws AssertionError {
        checkApiSupport((manager) -> manager.unregisterEndpoint(mRegisteredEndpoint));
        mRegisteredEndpoint = null;
    }

    private void checkApiSupport(Consumer<ContextHubManager> consumer) {
        try {
            consumer.accept(mContextHubManager);
        } catch (UnsupportedOperationException e) {
            // Forced assumption
            Assume.assumeTrue("Skipping endpoint test on unsupported device", false);
        }
    }

    private void checkDynamicEndpointDiscovery(TestDiscoveryCallback callback) throws Exception {
        if (mContextHubInfo == null || mEchoNanoappBinary == null) {
            return;
        }

        callback.clear();
        loadEchoNanoapp();
        List<HubDiscoveryInfo> discoveryList = callback.waitForStarted();
        assertThat(discoveryList).isNotNull();
        assertThat(discoveryList.size()).isNotEqualTo(0);
        assertThat(checkNanoappInDiscoveryList(discoveryList)).isTrue();

        callback.clear();
        unloadEchoNanoapp();
        Pair<List<HubDiscoveryInfo>, Integer> discoveryListAndReason = callback.waitForStopped();
        assertThat(discoveryListAndReason).isNotNull();
        discoveryList = discoveryListAndReason.first;
        assertThat(discoveryList).isNotNull();
        assertThat(discoveryList.size()).isNotEqualTo(0);
        assertThat(checkNanoappInDiscoveryList(discoveryList)).isTrue();
        Integer reason = discoveryListAndReason.second;
        assertThat(reason).isNotNull();
        assertThat(reason.intValue()).isEqualTo(HubEndpoint.REASON_ENDPOINT_STOPPED);
    }

    private boolean checkNanoappInDiscoveryList(List<HubDiscoveryInfo> discoveryList) {
        for (HubDiscoveryInfo info : discoveryList) {
            assertThat(info).isNotNull();
            HubEndpointInfo endpointInfo = info.getHubEndpointInfo();
            assertThat(endpointInfo).isNotNull();
            HubEndpointInfo.HubEndpointIdentifier id = endpointInfo.getIdentifier();
            assertThat(id).isNotNull();
            if (id.getEndpoint() == ECHO_SERVICE_NANOAPP_ID) {
                return true;
            }
        }
        return false;
    }

    private Collection<HubServiceInfo> createEchoServiceInfo() {
        Collection<HubServiceInfo> serviceList = new ArrayList<>();
        HubServiceInfo.Builder builder =
                new HubServiceInfo.Builder(
                        ECHO_SERVICE_DESCRIPTOR,
                        HubServiceInfo.FORMAT_CUSTOM,
                        ECHO_SERVICE_MAJOR_VERSION,
                        ECHO_SERVICE_MINOR_VERSION);
        HubServiceInfo info = builder.build();
        assertThat(info).isNotNull();
        serviceList.add(info);
        return serviceList;
    }

    /** Loads the echo service nanoapp if it is not already loaded. */
    private void loadEchoNanoapp() {
        if (!mIsEchoNanoappLoaded && mContextHubInfo != null) {
            if (mEchoNanoappBinary != null) {
                ChreTestUtil.loadNanoAppAssertSuccess(
                        mContextHubManager, mContextHubInfo, mEchoNanoappBinary);
            } else {
                ChreTestUtil.assertNanoAppLoaded(
                        mContextHubManager, mContextHubInfo, ECHO_SERVICE_NANOAPP_ID);
            }
            mIsEchoNanoappLoaded = true;
        }
    }

    /** Loads the echo service nanoapp and waits for its endpoint to be discovered. */
    private void loadEchoNanoappAndWait() {
        if (!mIsEchoNanoappLoaded && mContextHubInfo != null) {
            TestDiscoveryCallback callback = new TestDiscoveryCallback();
            checkApiSupport(
                    (manager) -> manager.registerEndpointDiscoveryCallback(
                            callback, ECHO_SERVICE_DESCRIPTOR));
            EndpointTestHelper.loadAndDiscoverNanoapp(
                    this::loadEchoNanoapp,
                    callback::waitForStarted,
                    () -> checkApiSupport(
                            (manager) -> manager.unregisterEndpointDiscoveryCallback(callback)));
        }
    }

    /** Unloads the echo service nanoapp if it is already loaded. */
    private void unloadEchoNanoapp() {
        if (mIsEchoNanoappLoaded && mContextHubInfo != null && mEchoNanoappBinary != null) {
            ChreTestUtil.unloadNanoAppAssertSuccess(
                    mContextHubManager, mContextHubInfo, mEchoNanoappBinary.getNanoAppId());
            mIsEchoNanoappLoaded = false;
        }
    }

    private ChreRpcClient getRpcClientForEchoNanoapp() {
        NanoAppState echoNanoAppState = getNanoAppStateForNanoappId(ECHO_SERVICE_NANOAPP_ID);
        assertThat(mEchoNanoappBinary).isNotNull();

        Service endpointEchoTestRpcService =
                new Service(
                        "chre.rpc.EndpointEchoTestService",
                        Service.serverStreamingMethod(
                                "RunNanoappToHostTest",
                                Empty.parser(),
                                EndpointEchoTest.ReturnStatus.parser()),
                        Service.serverStreamingMethod(
                                "RunNanoappGetEndpointInfoTest",
                                EndpointEchoTest.HostEndpointInfo.parser(),
                                EndpointEchoTest.ReturnStatus.parser()));
        ChreRpcClient rpcClient =
                new ChreRpcClient(
                        mContextHubManager,
                        mContextHubInfo,
                        mEchoNanoappBinary.getNanoAppId(),
                        List.of(endpointEchoTestRpcService),
                        /* callback= */ null);
        assertThat(rpcClient.hasService(
                        echoNanoAppState,
                        ECHO_SERVICE_NANOAPP_ID,
                        ECHO_SERVICE_NANOAPP_RPC_SERVICE_ID,
                        ECHO_SERVICE_NANOAPP_RPC_SERVICE_VERSION)).isTrue();
        return rpcClient;
    }

    /** Loads the initiator nanoapp if it is not already loaded. */
    private void loadInitiatorNanoapp() {
        if (!mIsInitiatorNanoappLoaded && mContextHubInfo != null) {
            if (mInitiatorNanoappBinary != null) {
                ChreTestUtil.loadNanoAppAssertSuccess(
                        mContextHubManager, mContextHubInfo, mInitiatorNanoappBinary);
            } else {
                ChreTestUtil.assertNanoAppLoaded(
                        mContextHubManager, mContextHubInfo, ECHO_INITIATOR_SERVICE_NANOAPP_ID);
            }
            mIsInitiatorNanoappLoaded = true;
        }
    }

    /** Unloads the initiator nanoapp if it is already loaded. */
    private void unloadInitiatorNanoapp() {
        if (mIsInitiatorNanoappLoaded && mContextHubInfo != null
                && mInitiatorNanoappBinary != null) {
            ChreTestUtil.unloadNanoAppAssertSuccess(
                    mContextHubManager, mContextHubInfo, mInitiatorNanoappBinary.getNanoAppId());
            mIsInitiatorNanoappLoaded = false;
        }
    }

    private ChreRpcClient getRpcClientForInitiatorNanoapp() {
        NanoAppState nanoAppState = getNanoAppStateForNanoappId(ECHO_INITIATOR_SERVICE_NANOAPP_ID);
        assertThat(mInitiatorNanoappBinary).isNotNull();

        Service endpointEchoTestInitiatorRpcService =
                new Service(
                        "chre.rpc.EndpointEchoTestInitiatorService",
                        Service.serverStreamingMethod(
                                "RunNanoappToNanoappTest",
                                Empty.parser(),
                                EndpointEchoTestInitiator.InitiatorReturnStatus.parser()));
        ChreRpcClient rpcClient =
                new ChreRpcClient(
                        mContextHubManager,
                        mContextHubInfo,
                        mInitiatorNanoappBinary.getNanoAppId(),
                        List.of(endpointEchoTestInitiatorRpcService),
                        /* callback= */ null);
        assertThat(rpcClient.hasService(
                        nanoAppState,
                        ECHO_INITIATOR_SERVICE_NANOAPP_ID,
                        ECHO_INITIATOR_SERVICE_NANOAPP_RPC_SERVICE_ID,
                        ECHO_INITIATOR_SERVICE_NANOAPP_RPC_SERVICE_VERSION)).isTrue();
        return rpcClient;
    }

    public void testNanoappToNanoappEndpointMessaging() throws Exception {
        if (mContextHubInfo == null || mEchoNanoappBinary == null
                || mInitiatorNanoappBinary == null) {
            return; // skip rest of the test
        }

        loadEchoNanoappAndWait();
        loadInitiatorNanoapp();

        ChreRpcClient rpcClient = getRpcClientForInitiatorNanoapp();
        ChreApiTestUtil util = new ChreApiTestUtil();

        List<EndpointEchoTestInitiator.InitiatorReturnStatus> responses =
                util.callServerStreamingRpcMethodSync(
                        rpcClient,
                        "chre.rpc.EndpointEchoTestInitiatorService.RunNanoappToNanoappTest",
                        Empty.getDefaultInstance());
        assertThat(responses).isNotNull();
        assertThat(responses.size()).isEqualTo(1);
        EndpointEchoTestInitiator.InitiatorReturnStatus status = responses.get(0);
        assertWithMessage(status.getErrorMessage()).that(status.getStatus()).isTrue();
    }

    private NanoAppState getNanoAppStateForNanoappId(long nanoappId) {
        List<NanoAppState> nanoAppStates =
                ChreTestUtil.queryNanoAppsAssertSuccess(mContextHubManager, mContextHubInfo);
        for (NanoAppState nanoAppState : nanoAppStates) {
            if (nanoAppState.getNanoAppId() == nanoappId) {
                return nanoAppState;
            }
        }
        assertWithMessage("Nanoapp with ID 0x" + Long.toHexString(nanoappId) + " not found").fail();
        return null;
    }
}
