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

import dev.chre.rpc.proto.ChreApiTestSensors;

/**
 * Specialized RPC client for communicating with the CHRE API Test Sensors nanoapp.
 */
public class ChreApiSensorsRpcClient extends ChreRpcClient {
    public ChreApiSensorsRpcClient(
            @NonNull ContextHubManager manager,
            @NonNull ContextHubInfo info,
            long nanoAppId,
            @Nullable ContextHubClientCallback callback) {
        super(manager, info, nanoAppId, List.of(ChreApiTestUtil.getChreApiSensorsService()),
                callback);
    }

    public ChreApiSensorsRpcClient(
            @NonNull ContextHubManager manager,
            @NonNull ContextHubInfo info,
            long nanoAppId) {
        this(manager, info, nanoAppId, null);
    }

    public ChreApiSensorsRpcClient(
            @NonNull ContextHubClient contextHubClient,
            long nanoAppId) {
        super(contextHubClient, nanoAppId, List.of(ChreApiTestUtil.getChreApiSensorsService()));
    }

    /** Finds the default sensor of the specified type. */
    public ChreApiTestSensors.ChreSensorFindDefaultSensorOutput chreSensorFindDefault(
            @NonNull ChreApiTestSensors.ChreSensorFindDefaultSensorInput input) {
        return ChreApiTestUtil.callUnaryRpcMethodSync(
                this, "chre.rpc.ChreApiTestSensorsService.ChreSensorFindDefault", input);
    }

    /** Finds the default sensor of the specified type. */
    public ChreApiTestSensors.ChreSensorFindDefaultSensorOutput chreSensorFindDefault(
            int sensorType) {
        ChreApiTestSensors.ChreSensorFindDefaultSensorInput input =
                ChreApiTestSensors.ChreSensorFindDefaultSensorInput.newBuilder()
                        .setSensorType(sensorType)
                        .build();
        return chreSensorFindDefault(input);
    }

    /** Configures a sensor and synchronously waits for configuration completion. */
    public ChreApiTestSensors.ChreSensorConfigureCompleteEvent chreSensorConfigureSync(
            @NonNull ChreApiTestSensors.ChreSensorConfigureAsyncInput input) {
        return ChreApiTestUtil.callUnaryRpcMethodSync(
                this, "chre.rpc.ChreApiTestSensorsService.ChreSensorConfigureSync", input);
    }

    /** Configures a sensor and synchronously waits for configuration completion. */
    public ChreApiTestSensors.ChreSensorConfigureCompleteEvent chreSensorConfigureSync(
            int sensorHandle, int mode, long intervalNs, long latencyNs) {
        ChreApiTestSensors.ChreSensorConfigureAsyncInput input =
                ChreApiTestSensors.ChreSensorConfigureAsyncInput.newBuilder()
                        .setSensorHandle(sensorHandle)
                        .setMode(mode)
                        .setInterval(intervalNs)
                        .setLatency(latencyNs)
                        .build();
        return chreSensorConfigureSync(input);
    }
}
