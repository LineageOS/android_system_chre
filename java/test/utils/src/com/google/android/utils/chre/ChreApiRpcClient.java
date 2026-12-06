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

package com.google.android.utils.chre;

import android.hardware.location.ContextHubClient;
import android.hardware.location.ContextHubClientCallback;
import android.hardware.location.ContextHubInfo;
import android.hardware.location.ContextHubManager;

import androidx.annotation.NonNull;
import androidx.annotation.Nullable;

import com.google.android.utils.chre.pigweed.ChreRpcClient;

import java.util.List;
import java.util.concurrent.Future;

import dev.chre.rpc.proto.ChreApiTest;

/**
 * Specialized RPC client for communicating with the CHRE API Test nanoapp.
 */
public class ChreApiRpcClient extends ChreRpcClient {
    public ChreApiRpcClient(
            @NonNull ContextHubManager manager,
            @NonNull ContextHubInfo info,
            long nanoAppId,
            @Nullable ContextHubClientCallback callback) {
        super(manager, info, nanoAppId, List.of(ChreApiTestUtil.getChreApiService()), callback);
    }

    public ChreApiRpcClient(
            @NonNull ContextHubManager manager,
            @NonNull ContextHubInfo info,
            long nanoAppId) {
        this(manager, info, nanoAppId, null);
    }

    public ChreApiRpcClient(
            @NonNull ContextHubClient contextHubClient,
            long nanoAppId) {
        super(contextHubClient, nanoAppId, List.of(ChreApiTestUtil.getChreApiService()));
    }

    /** Returns the Sensor capabilities. */
    public ChreApiTest.Capabilities getSensorCapabilities() {
        return ChreApiTestUtil.callUnaryRpcMethodSync(
                this, "chre.rpc.ChreApiTestService.ChreSensorGetCapabilities");
    }

    /** Finds the default sensor for the given sensor type. */
    public ChreApiTest.ChreSensorFindDefaultOutput chreSensorFindDefault(int sensorType) {
        ChreApiTest.ChreSensorFindDefaultInput input =
                ChreApiTest.ChreSensorFindDefaultInput.newBuilder()
                        .setSensorType(sensorType)
                        .build();
        return ChreApiTestUtil.callUnaryRpcMethodSync(
                this, "chre.rpc.ChreApiTestService.ChreSensorFindDefault", input);
    }

    /** Gets the information about a sensor for the given sensor handle. */
    public ChreApiTest.ChreGetSensorInfoOutput chreGetSensorInfo(int sensorHandle) {
        ChreApiTest.ChreHandleInput input =
                ChreApiTest.ChreHandleInput.newBuilder()
                        .setHandle(sensorHandle)
                        .build();
        return ChreApiTestUtil.callUnaryRpcMethodSync(
                this, "chre.rpc.ChreApiTestService.ChreGetSensorInfo", input);
    }

    /** Gets the sampling status for the sensor for the given sensor handle. */
    public ChreApiTest.ChreGetSensorSamplingStatusOutput chreGetSensorSamplingStatus(
            int sensorHandle) {
        ChreApiTest.ChreHandleInput input =
                ChreApiTest.ChreHandleInput.newBuilder()
                        .setHandle(sensorHandle)
                        .build();
        return ChreApiTestUtil.callUnaryRpcMethodSync(
                this, "chre.rpc.ChreApiTestService.ChreGetSensorSamplingStatus", input);
    }

    /** Gets the audio source information for the given handle. */
    public ChreApiTest.ChreAudioGetSourceOutput chreAudioGetSource(int handle) {
        ChreApiTest.ChreHandleInput input =
                ChreApiTest.ChreHandleInput.newBuilder()
                        .setHandle(handle)
                        .build();
        return ChreApiTestUtil.callUnaryRpcMethodSync(
                this, "chre.rpc.ChreApiTestService.ChreAudioGetSource", input);
    }

    /** Gets the host endpoint info for the given host endpoint ID. */
    public ChreApiTest.ChreGetHostEndpointInfoOutput chreGetHostEndpointInfo(int hostEndpointId) {
        ChreApiTest.ChreGetHostEndpointInfoInput input =
                ChreApiTest.ChreGetHostEndpointInfoInput.newBuilder()
                        .setHostEndpointId(hostEndpointId)
                        .build();
        return ChreApiTestUtil.callUnaryRpcMethodSync(
                this, "chre.rpc.ChreApiTestService.ChreGetHostEndpointInfo", input);
    }

    /** Configures host endpoint notifications for the given host endpoint ID and enable state. */
    public ChreApiTest.Status chreConfigureHostEndpointNotifications(
            int hostEndpointId, boolean enable) {
        ChreApiTest.ChreConfigureHostEndpointNotificationsInput input =
                ChreApiTest.ChreConfigureHostEndpointNotificationsInput.newBuilder()
                        .setHostEndpointId(hostEndpointId)
                        .setEnable(enable)
                        .build();
        return ChreApiTestUtil.callUnaryRpcMethodSync(
                this,
                "chre.rpc.ChreApiTestService.ChreConfigureHostEndpointNotifications",
                input);
    }

    private ChreApiTestUtil mChreApiTestUtil;

    private synchronized ChreApiTestUtil getChreApiTestUtil() {
        if (mChreApiTestUtil == null) {
            mChreApiTestUtil = new ChreApiTestUtil();
        }
        return mChreApiTestUtil;
    }

    /** Gathers events that match the eventTypes for this RPC client. */
    public Future<List<ChreApiTest.GeneralEventsMessage>> gatherEvents(
            @NonNull List<Integer> eventTypes, int eventCount, long timeoutInNs) throws Exception {
        return getChreApiTestUtil().gatherEvents(this, eventTypes, eventCount, timeoutInNs);
    }

    /** Gathers events that match the eventType for this RPC client. */
    public Future<List<ChreApiTest.GeneralEventsMessage>> gatherEvents(
            int eventType, int eventCount, long timeoutInNs) throws Exception {
        return gatherEvents(List.of(eventType), eventCount, timeoutInNs);
    }
}
