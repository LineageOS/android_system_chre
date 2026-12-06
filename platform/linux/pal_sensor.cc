/*
 * Copyright (C) 2022 The Android Open Source Project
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

#include "chre/pal/sensor.h"

#include "chre/platform/linux/task_util/task_manager.h"
#include "chre/platform/memory.h"
#include "chre/util/macros.h"
#include "chre/util/memory.h"
#include "chre/util/unique_ptr.h"

#include <atomic>
#include <chrono>
#include <cinttypes>
#include <cstdint>
#include <mutex>
#include <vector>

/**
 * A simulated implementation of the Sensor PAL for the linux platform.
 */
namespace {

using ::chre::TaskManagerSingleton;

const struct chrePalSystemApi *gSystemApi = nullptr;
const struct chrePalSensorCallbacks *gCallbacks = nullptr;

struct chreSensorInfo gSensors[] = {
    // Sensor 0 - Accelerometer.
    {
        .sensorName = "Test Accelerometer",
        .sensorType = CHRE_SENSOR_TYPE_UNCALIBRATED_ACCELEROMETER,
        .isOnChange = 0,
        .isOneShot = 0,
        .reportsBiasEvents = 0,
        .supportsPassiveMode = 0,
        .unusedFlags = 0,
        .minInterval = 0,
        .sensorIndex = CHRE_SENSOR_INDEX_DEFAULT,
    },
    // Sensor 1 - SMD.
    {
        .sensorName = "Test SMD",
        .sensorType = CHRE_SENSOR_TYPE_SIGNIFICANT_MOTION,
        .isOnChange = 0,
        .isOneShot = 1,
        .reportsBiasEvents = 0,
        .supportsPassiveMode = 0,
        .unusedFlags = 0,
        .minInterval = 0,
        .sensorIndex = CHRE_SENSOR_INDEX_DEFAULT,
    },
};

//! Task to deliver asynchronous sensor data after a CHRE request.
std::optional<uint32_t> gSensorTaskIds[ARRAY_SIZE(gSensors)];
std::atomic_bool gIsSensorEnabled[ARRAY_SIZE(gSensors)];
std::atomic_bool gManualOneShotEventModeEnabled = false;

struct PendingAsyncCallback {
  uint32_t sensorInfoIndex;
  uint32_t configureRequestId;
  uint8_t errorCode;
};
std::vector<PendingAsyncCallback> gPendingAsyncCallbacks;
bool gHoldAsyncCallbacks = false;
std::mutex gAsyncCallbackMutex;
std::atomic<uint32_t> gNextConfigureRequestId(0);

void stopSensor0Task() {
  if (gSensorTaskIds[0].has_value()) {
    TaskManagerSingleton::get()->cancelTask(gSensorTaskIds[0].value());
    gSensorTaskIds[0].reset();
  }
}

void stopSensor1Task() {
  if (gSensorTaskIds[1].has_value()) {
    TaskManagerSingleton::get()->cancelTask(gSensorTaskIds[1].value());
    gSensorTaskIds[1].reset();
  }
}

void chrePalSensorApiClose() {
  stopSensor0Task();
  stopSensor1Task();
  std::lock_guard<std::mutex> lock(gAsyncCallbackMutex);
  gPendingAsyncCallbacks.clear();
  gHoldAsyncCallbacks = false;
}

bool chrePalSensorApiOpen(const struct chrePalSystemApi *systemApi,
                          const struct chrePalSensorCallbacks *callbacks) {
  if (!TaskManagerSingleton::isInitialized()) {
    TaskManagerSingleton::init();
  }

  chrePalSensorApiClose();

  bool success = false;
  if (systemApi != nullptr && callbacks != nullptr) {
    gSystemApi = systemApi;
    gCallbacks = callbacks;
    success = true;
  }

  return success;
}

bool chrePalSensorApiGetSensors(const struct chreSensorInfo **sensors,
                                uint32_t *arraySize) {
  if (sensors != nullptr) {
    *sensors = gSensors;
  }
  if (arraySize != nullptr) {
    *arraySize = ARRAY_SIZE(gSensors);
  }
  return true;
}

void sendSensor0StatusUpdate(uint64_t intervalNs, bool enabled) {
  auto status = chre::MakeUniqueZeroFill<struct chreSensorSamplingStatus>();
  status->interval = intervalNs;
  status->latency = 0;
  status->enabled = enabled;
  gCallbacks->samplingStatusUpdateCallback(0, status.release());
}

void sendSensor0Events() {
  auto data = chre::MakeUniqueZeroFill<struct chreSensorThreeAxisData>();

  data->header.baseTimestamp = gSystemApi->getCurrentTime();
  data->header.sensorHandle = 0;
  data->header.readingCount = 1;
  data->header.accuracy = CHRE_SENSOR_ACCURACY_UNRELIABLE;
  data->header.reserved = 0;

  gCallbacks->dataEventCallback(/* sensorInfoIndex= */ 0, data.release());
}

void sendSensor1Events() {
  auto data = chre::MakeUniqueZeroFill<struct chreSensorOccurrenceData>();

  data->header.baseTimestamp = gSystemApi->getCurrentTime();
  data->header.sensorHandle = 1;
  data->header.readingCount = 1;
  data->header.accuracy = CHRE_SENSOR_ACCURACY_UNRELIABLE;
  data->header.reserved = 0;

  gCallbacks->dataEventCallback(/* sensorInfoIndex= */ 1, data.release());
}

bool chrePalSensorApiConfigureSensorInternal(
    uint32_t sensorInfoIndex, enum chreSensorConfigureMode mode,
    uint64_t intervalNs, uint64_t latencyNs, bool isAsync,
    uint32_t configureRequestId =
        CHRE_PAL_SENSOR_CONFIGURE_UNSUPPORTED_REQUEST_ID) {
  UNUSED_VAR(latencyNs);
  if (sensorInfoIndex > ARRAY_SIZE(gSensors) - 1) {
    return false;
  }

  bool success = false;
  if (sensorInfoIndex == 0) {
    if (mode == CHRE_SENSOR_CONFIGURE_MODE_CONTINUOUS) {
      stopSensor0Task();
      gSensorTaskIds[0] = TaskManagerSingleton::get()->addTask(
          sendSensor0Events, std::chrono::nanoseconds(intervalNs));
      success = gSensorTaskIds[0].has_value();
      gIsSensorEnabled[0] = success;
    } else if (mode == CHRE_SENSOR_CONFIGURE_MODE_DONE) {
      stopSensor0Task();
      gIsSensorEnabled[0] = false;
      success = true;
    }
  } else if (sensorInfoIndex == 1) {
    if (mode == CHRE_SENSOR_CONFIGURE_MODE_ONE_SHOT) {
      stopSensor1Task();
      if (!gManualOneShotEventModeEnabled) {
        gSensorTaskIds[1] =
            TaskManagerSingleton::get()->addTask(sendSensor1Events);
      }
      success = gManualOneShotEventModeEnabled || gSensorTaskIds[1].has_value();
      gIsSensorEnabled[1] = success;
    } else if (mode == CHRE_SENSOR_CONFIGURE_MODE_DONE) {
      stopSensor1Task();
      gIsSensorEnabled[1] = false;
      success = true;
    }
  } else {
    LOGE("Failed to configure sensor: invalid sensor info index %" PRIu32,
         sensorInfoIndex);
    success = false;
  }

  if (isAsync) {
    std::lock_guard<std::mutex> lock(gAsyncCallbackMutex);
    if (gHoldAsyncCallbacks) {
      gPendingAsyncCallbacks.push_back(
          {sensorInfoIndex, configureRequestId,
           static_cast<uint8_t>(success ? CHRE_ERROR_NONE : CHRE_ERROR)});
    } else {
      gCallbacks->configureSensorAsyncCallback(
          sensorInfoIndex, configureRequestId,
          success ? CHRE_ERROR_NONE : CHRE_ERROR);
    }
  }
  if (sensorInfoIndex == 0) {
    sendSensor0StatusUpdate(intervalNs, success && gIsSensorEnabled[0]);
  }

  return success;
}

bool chrePalSensorApiConfigureSensor(uint32_t sensorInfoIndex,
                                     enum chreSensorConfigureMode mode,
                                     uint64_t intervalNs, uint64_t latencyNs) {
  return chrePalSensorApiConfigureSensorInternal(
      sensorInfoIndex, mode, intervalNs, latencyNs, /* isAsync= */ false);
}

bool chrePalSensorApiFlush(uint32_t sensorInfoIndex, uint32_t *flushRequestId) {
  UNUSED_VAR(sensorInfoIndex);
  UNUSED_VAR(flushRequestId);
  return false;
}

bool chrePalSensorApiConfigureBiasEvents(uint32_t sensorInfoIndex, bool enable,
                                         uint64_t latencyNs) {
  UNUSED_VAR(sensorInfoIndex);
  UNUSED_VAR(enable);
  UNUSED_VAR(latencyNs);
  return false;
}

bool chrePalSensorApiGetThreeAxisBias(uint32_t sensorInfoIndex,
                                      struct chreSensorThreeAxisData *bias) {
  UNUSED_VAR(sensorInfoIndex);
  UNUSED_VAR(bias);
  return false;
}

void chrePalSensorApiReleaseSensorDataEvent(void *data) {
  chre::memoryFree(data);
}

void chrePalSensorApiReleaseSamplingStatusEvent(
    struct chreSensorSamplingStatus *status) {
  chre::memoryFree(status);
}

void chrePalSensorApiReleaseBiasEvent(void *bias) {
  chre::memoryFree(bias);
}

bool chrePalSensorApiConfigureSensorAsync(uint32_t sensorInfoIndex,
                                          enum chreSensorConfigureMode mode,
                                          uint64_t intervalNs,
                                          uint64_t latencyNs,
                                          uint32_t *configureRequestId) {
  uint32_t reqId = gNextConfigureRequestId.fetch_add(1);
  if (reqId == CHRE_PAL_SENSOR_CONFIGURE_UNSUPPORTED_REQUEST_ID) {
    reqId = gNextConfigureRequestId.fetch_add(1);
  }
  if (configureRequestId != nullptr) {
    *configureRequestId = reqId;
  }
  return chrePalSensorApiConfigureSensorInternal(
      sensorInfoIndex, mode, intervalNs, latencyNs, /* isAsync= */ true, reqId);
}

uint32_t chrePalSensorApiGetCapabilities() {
  return CHRE_SENSOR_CAPABILITIES_CONFIGURE_ASYNC;
}

}  // namespace

bool chrePalSensorIsEnabled(uint32_t sensorHandle) {
  if (sensorHandle >= ARRAY_SIZE(gSensors)) {
    return false;
  }
  return gIsSensorEnabled[sensorHandle];
}

void chrePalSensorSetManualOneShotEventMode(bool enable) {
  gManualOneShotEventModeEnabled = enable;
}

void chrePalSensorSendOneShotSignificantMotionDataEvent() {
  sendSensor1Events();
}

const chrePalSensorApi *chrePalSensorGetApi(uint32_t requestedApiVersion) {
  static const struct chrePalSensorApi kApi = {
      .moduleVersion = CHRE_PAL_SENSOR_API_CURRENT_VERSION,
      .open = chrePalSensorApiOpen,
      .close = chrePalSensorApiClose,
      .getSensors = chrePalSensorApiGetSensors,
      .configureSensor = chrePalSensorApiConfigureSensor,
      .flush = chrePalSensorApiFlush,
      .configureBiasEvents = chrePalSensorApiConfigureBiasEvents,
      .getThreeAxisBias = chrePalSensorApiGetThreeAxisBias,
      .releaseSensorDataEvent = chrePalSensorApiReleaseSensorDataEvent,
      .releaseSamplingStatusEvent = chrePalSensorApiReleaseSamplingStatusEvent,
      .releaseBiasEvent = chrePalSensorApiReleaseBiasEvent,
      .configureSensorAsync = chrePalSensorApiConfigureSensorAsync,
      .getCapabilities = chrePalSensorApiGetCapabilities,

  };

  if (!CHRE_PAL_VERSIONS_ARE_COMPATIBLE(kApi.moduleVersion,
                                        requestedApiVersion)) {
    return nullptr;
  } else {
    return &kApi;
  }
}

void chrePalSensorSetHoldAsyncCallbacks(bool enable) {
  std::vector<PendingAsyncCallback> callbacksToFire;
  {
    std::lock_guard<std::mutex> lock(gAsyncCallbackMutex);
    gHoldAsyncCallbacks = enable;
    if (!enable) {
      callbacksToFire = std::move(gPendingAsyncCallbacks);
      gPendingAsyncCallbacks.clear();
    }
  }
  for (const auto &cb : callbacksToFire) {
    gCallbacks->configureSensorAsyncCallback(
        cb.sensorInfoIndex, cb.configureRequestId, cb.errorCode);
  }
}
