/*
 * Copyright (C) 2016 The Android Open Source Project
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

#ifdef CHRE_SENSORS_SUPPORT_ENABLED

#include "chre/core/sensor_request_manager.h"

#include "chre/core/event_loop_manager.h"
#include "chre/core/multi_threading_api_mutex.h"
#include "chre/platform/context.h"
#include "chre/target_variant/config.h"
#include "chre/util/macros.h"
#include "chre/util/nested_data_ptr.h"
#include "chre/util/system/debug_dump.h"
#include "chre/util/system/event_callbacks.h"
#include "chre/util/time.h"
#include "chre_api/chre/version.h"

#define LOG_INVALID_HANDLE(x) \
  LOGE("Invalid sensor handle %" PRIu32 ": line %d", x, __LINE__)

namespace chre {
namespace {

bool isSensorRequestValid(const Sensor &sensor,
                          const SensorRequest &sensorRequest) {
  bool isRequestOneShot = sensorModeIsOneShot(sensorRequest.getMode());
  bool isRequestOff = sensorRequest.getMode() == SensorMode::Off;
  uint64_t requestedInterval = sensorRequest.getInterval().toRawNanoseconds();
  bool isRequestPassive = sensorModeIsPassive(sensorRequest.getMode());

  bool success = false;
  if (!isRequestOff && requestedInterval < sensor.getMinInterval()) {
    LOGE("Requested interval %" PRIu64 " < sensor's minInterval %" PRIu64,
         requestedInterval, sensor.getMinInterval());
  } else if (!isRequestOff && isRequestOneShot != sensor.isOneShot()) {
    LOGE("Invalid request type for sensor reporting mode");
  } else if (isRequestPassive && !sensor.supportsPassiveMode()) {
    LOGE("Passive mode not supported");
  } else {
    success = true;
  }
  return success;
}

/**
 * A helper function that updates the last event of a sensor in the main thread.
 *
 * @param eventData A non-null pointer to the sensor's CHRE event data.
 */
void updateLastEvent(void *eventData) {
  CHRE_ASSERT(eventData);

  auto callback = [](uint16_t /*type*/, void *data, void * /*extraData*/) {
    auto *sensorData = static_cast<ChreSensorData *>(data);
    Sensor *sensor =
        EventLoopManagerSingleton::get()->getSensorRequestManager().getSensor(
            sensorData->header.sensorHandle);

    // Mark last event as valid only if the sensor is enabled. Event data may
    // arrive after sensor is disabled.
    if (sensor != nullptr &&
        sensor->getMaximalRequest().getMode() != SensorMode::Off) {
      sensor->setLastEvent(sensorData);
    }
  };

  // Schedule a deferred callback.
  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::SensorLastEventUpdate, eventData, callback);
}

void sensorDataEventFree(uint16_t eventType, void *eventData) {
  EventLoopManagerSingleton::get()
      ->getSensorRequestManager()
      .releaseSensorDataEvent(eventType, eventData);
}

void sensorOneShotDataEventFree(uint16_t eventType, void *eventData) {
  EventLoopManagerSingleton::get()
      ->getSensorRequestManager()
      .releaseOneShotSensorDataEvent(eventType, eventData);
}

/**
 * Posts a CHRE_EVENT_SENSOR_SAMPLING_CHANGE event to the specified Nanoapp.
 *
 * @param instanceId The instance ID of the nanoapp with an open request.
 * @param sensorHandle The handle of the sensor.
 * @param status A reference of the sampling status to be posted.
 */
void postSamplingStatusEvent(uint16_t instanceId, uint32_t sensorHandle,
                             const struct chreSensorSamplingStatus &status) {
  auto *event = memoryAlloc<struct chreSensorSamplingStatusEvent>();
  if (event == nullptr) {
    LOG_OOM();
  } else {
    event->sensorHandle = sensorHandle;
    event->status = status;

    EventLoopManagerSingleton::get()->postEventOrDie(
        CHRE_EVENT_SENSOR_SAMPLING_CHANGE, event, freeEventDataCallback,
        instanceId);
  }
}

/**
 * Notifies all listening nanoapps of the latest sampling status update.
 *
 * @param sensorHandle The handle of the sensor.
 * @param status A reference of the sampling status to be posted.
 */
void postSamplingStatus(uint32_t sensorHandle,
                        struct chreSensorSamplingStatus &status) {
  // Only post to Nanoapps with an open request.
  const DynamicVector<SensorRequest> &requests =
      EventLoopManagerSingleton::get()->getSensorRequestManager().getRequests(
          sensorHandle);
  for (const auto &req : requests) {
    postSamplingStatusEvent(req.getInstanceId(), sensorHandle, status);
  }
}

#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
/**
 * @param instanceId The instance ID of the nanoapp.
 * @return A non-null pointer to the nanoapp if it is found in any event loop.
 */
Nanoapp *getNanoappFromInstanceId(uint16_t instanceId) {
  EventLoop *eventLoop =
      EventLoopManagerSingleton::get()->getEventLoopByInstanceId(instanceId);
  if (eventLoop == nullptr) {
    LOGE("Failed to find event loop for instanceId %" PRIu16, instanceId);
    return nullptr;
  }

  return eventLoop->findNanoappByInstanceId(instanceId);
}
#endif

}  // namespace

SensorRequestManager::~SensorRequestManager() {
  for (size_t i = 0; i < mSensors.size(); i++) {
    // Disable sensors that have been enabled previously.
    removeAllRequests(mSensors[i]);
  }
}

void SensorRequestManager::init() {
  // The Platform sensor must be initialized prior to interacting with any
  // sensors.
  mPlatformSensorManager.init();

  mSensors = mPlatformSensorManager.getSensors();

  // Reserve space for mPendingOneShotSensorEvents to reduce fragmentation.
  size_t oneShotSensorCount = 0;
  for (const auto &sensor : mSensors) {
    if (sensor.isOneShot()) {
      oneShotSensorCount++;
    }
  }
  if (oneShotSensorCount > 0) {
    mPendingOneShotSensorEvents.reserve(oneShotSensorCount);
  }
}

bool SensorRequestManager::getSensorHandle(uint8_t sensorType,
                                           uint8_t sensorIndex,
                                           uint16_t targetGroupId,
                                           uint32_t *sensorHandle) const {
  CHRE_ASSERT(sensorHandle);

  bool sensorHandleIsValid = false;
  for (uint32_t i = 0; i < mSensors.size(); i++) {
    if ((mSensors[i].getSensorType() == sensorType) &&
        (mSensors[i].getSensorIndex() == sensorIndex) &&
        ((mSensors[i].getTargetGroupMask() & targetGroupId) == targetGroupId)) {
      sensorHandleIsValid = true;
      *sensorHandle = i;
      break;
    }
  }

  return sensorHandleIsValid;
}

void SensorRequestManager::onSensorRequestRemoveSuccess(Nanoapp *nanoapp,
                                                        Sensor &sensor,
                                                        uint32_t sensorHandle) {
  cancelFlushRequests(sensorHandle, nanoapp->getInstanceId());

  // Only unregister if nanoapp no longer has an outstanding request
  // for a sensor + target group mask.
  uint8_t sensorType = sensor.getSensorType();
  uint16_t activeMask =
      getActiveTargetGroupMask(nanoapp->getInstanceId(), sensorType);
  uint16_t inactiveMask = sensor.getTargetGroupMask() & ~activeMask;
  if (inactiveMask != 0) {
    uint16_t eventType = getSampleEventTypeForSensorType(sensorType);
    nanoapp->unregisterForBroadcastEvent(eventType, inactiveMask);

    uint16_t biasEventType;
    if (sensor.getBiasEventType(&biasEventType)) {
      // Per API requirements, turn off bias reporting when
      // unsubscribing from the sensor.
      nanoapp->unregisterForBroadcastEvent(biasEventType, inactiveMask);
    }
  }
}

void SensorRequestManager::onSensorRequestAddSuccess(
    Nanoapp *nanoapp, Sensor &sensor, const SensorRequest &request) {
  uint8_t sensorType = sensor.getSensorType();
  uint16_t eventType = getSampleEventTypeForSensorType(sensorType);
  nanoapp->registerForBroadcastEvent(eventType, sensor.getTargetGroupMask());

  if (request.getBiasUpdatesRequested()) {
    uint16_t biasEventType;
    if (sensor.getBiasEventType(&biasEventType)) {
      nanoapp->registerForBroadcastEvent(biasEventType,
                                         sensor.getTargetGroupMask());
    }
  }

  // Deliver last valid event to new clients of on-change sensors
  if (sensor.getLastEvent() != nullptr) {
    EventLoopManagerSingleton::get()->postEventOrDie(
        eventType, sensor.getLastEvent(), nullptr /* freeCallback */,
        nanoapp->getInstanceId());
  }
}

#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
void SensorRequestManager::dispatchNextSensorRequest(Sensor &sensor,
                                                     uint32_t sensorHandle) {
  while (sensor.hasPendingRequests() && !sensor.isRequestInFlight()) {
    Sensor::SensorRequestWithCookie requestWithCookie =
        sensor.getNextPendingRequest();
    const SensorRequest &request = requestWithCookie.request;

    Nanoapp *nanoapp = getNanoappFromInstanceId(request.getInstanceId());
    uint16_t nanoappInstanceId = request.getInstanceId();
    const void *cookie = requestWithCookie.cookie;
    if (nanoapp == nullptr) {
      LOGE("Failed to find nanoapp with instanceId 0x%" PRIx16,
           request.getInstanceId());
    } else {
      bool success = setSensorRequest(nanoapp, sensorHandle, request,
                                      /* isAsyncRequest= */ true);
      if (!sensor.isRequestInFlight()) {
        if (success) {
          // This means that our request was no-op. Send the configure complete
          // event to the nanoapp immediately.
          postConfigureCompleteEvent(sensorHandle, CHRE_ERROR_NONE, cookie,
                                     nanoappInstanceId,
                                     sensor.getTargetGroupMask());
        } else {
          postConfigureCompleteEvent(sensorHandle, CHRE_ERROR, cookie,
                                     nanoappInstanceId,
                                     sensor.getTargetGroupMask());
        }
      } else {
        setConfigureTimeoutTimer(sensorHandle);
      }
    }
    if (!sensor.isRequestInFlight()) {
      sensor.popNextPendingRequest();
    }
  }
}
#endif

bool SensorRequestManager::setSensorRequest(Nanoapp *nanoapp,
                                            uint32_t sensorHandle,
                                            const SensorRequest &sensorRequest,
                                            bool isAsyncRequest) {
  CHRE_ASSERT(nanoapp);
  bool success = false;
  bool requestChanged = false;

  if (sensorHandle >= mSensors.size()) {
    LOG_INVALID_HANDLE(sensorHandle);
#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
  } else if (mSensors[sensorHandle].isRequestInFlight()) {
    LOGE("Sensor has a pending async config request");
#endif
  } else {
    Sensor &sensor = mSensors[sensorHandle];
    if (isSensorRequestValid(sensor, sensorRequest)) {
      // Copy the request so it can be modified below.
      SensorRequest request = sensorRequest;
      if (sensor.isOneShot()) {
        // Always use a latency value of ASAP for one-shot sensors since
        // one-shot data is always expected to be delivered immediately.
        request.setLatency(Nanoseconds(CHRE_SENSOR_LATENCY_ASAP));
      }

      size_t requestIndex;
      bool nanoappHasRequest =
          sensor.getRequestMultiplexer().findRequest(nanoapp->getInstanceId(),
                                                     &requestIndex) != nullptr;

      if (request.getMode() == SensorMode::Off) {
        if (nanoappHasRequest) {
          // The request changes the mode to off and there was an existing
          // request. The existing request is removed from the multiplexer. The
          // nanoapp is unregistered from events of this type if this request
          // was successful.
          success = removeRequest(sensor, requestIndex, &requestChanged,
                                  isAsyncRequest);
          if (success && (!isAsyncRequest || !requestChanged)) {
            onSensorRequestRemoveSuccess(nanoapp, sensor, sensorHandle);
          }
        } else {
          // The sensor is being configured to Off, but is already Off (there is
          // no existing request). We assign to success to be true and no other
          // operation is required.
          success = true;
        }
      } else if (!nanoappHasRequest) {
        // The request changes the mode to the enabled state and there was no
        // existing request. The request is newly created and added to the
        // multiplexer. The nanoapp is registered for events if this request was
        // successful.
        uint16_t biasEventType;
        if (sensor.getBiasEventType(&biasEventType) && sensor.isCalibrated()) {
          // Per API requirements, turn on bias reporting for calibrated sensors
          // by default when subscribed.
          request.setBiasUpdatesRequested(true);
        }

        success = addRequest(sensor, request, &requestChanged, isAsyncRequest);
        if (success && (!isAsyncRequest || !requestChanged)) {
          onSensorRequestAddSuccess(nanoapp, sensor, request);
        }
      } else {
        // Ensure bias events stay requested if they were previously enabled.
        const SensorRequest &previousRequest =
            sensor.getRequestMultiplexer().getRequests()[requestIndex];
        if (previousRequest.getBiasUpdatesRequested()) {
          request.setBiasUpdatesRequested(true);
        }
        // The request changes the mode to the enabled state and there was an
        // existing request. The existing request is updated.
        success = updateRequest(sensor, requestIndex, request, &requestChanged,
                                isAsyncRequest);
      }

      // TODO: Allow translating the sensor request

      if (requestChanged) {
        // TODO: Send an event to nanoapps to indicate the rate change.
      }

      if (success) {
        addSensorRequestLog(nanoapp->getInstanceId(), sensorHandle, request);
      }
    }
  }

  return success;
}

bool SensorRequestManager::getSensorInfo(uint32_t sensorHandle,
                                         const Nanoapp &nanoapp,
                                         struct chreSensorInfo *info) const {
  CHRE_ASSERT(info);

  bool success = false;
  if (sensorHandle >= mSensors.size()) {
    LOG_INVALID_HANDLE(sensorHandle);
  } else {
    mSensors[sensorHandle].populateSensorInfo(info,
                                              nanoapp.getTargetApiVersion());
    success = true;
  }

  return success;
}

bool SensorRequestManager::removeAllRequests(uint32_t sensorHandle) {
  bool success = false;
  if (sensorHandle >= mSensors.size()) {
    LOG_INVALID_HANDLE(sensorHandle);
  } else {
    Sensor &sensor = mSensors[sensorHandle];
    cancelFlushRequests(sensorHandle);
    success = removeAllRequests(sensor);
  }

  return success;
}

Sensor *SensorRequestManager::getSensor(uint32_t sensorHandle) {
  Sensor *sensorPtr = nullptr;
  if (sensorHandle < mSensors.size()) {
    sensorPtr = &mSensors[sensorHandle];
  }
  return sensorPtr;
}

bool SensorRequestManager::getSensorSamplingStatus(
    uint32_t sensorHandle, struct chreSensorSamplingStatus *status) const {
  CHRE_ASSERT(status);

  bool success = false;
  if (sensorHandle >= mSensors.size()) {
    LOG_INVALID_HANDLE(sensorHandle);
  } else {
    success = mSensors[sensorHandle].getSamplingStatus(status);
  }

  return success;
}

const DynamicVector<SensorRequest> &SensorRequestManager::getRequests(
    uint32_t sensorHandle) const {
  if (sensorHandle >= mSensors.size()) {
    LOG_INVALID_HANDLE(sensorHandle);
    sensorHandle = 0;
  }
  return mSensors[sensorHandle].getRequests();
}

bool SensorRequestManager::configureBiasEvents(Nanoapp *nanoapp,
                                               uint32_t sensorHandle,
                                               bool enable) {
  bool success = false;
  uint16_t eventType;
  if (sensorHandle >= mSensors.size()) {
    LOG_INVALID_HANDLE(sensorHandle);
  } else if (enable && !mSensors[sensorHandle].isSensorEnabled()) {
    LOGE("Bias events can't be configured for a disabled sensor!");
  } else if (mSensors[sensorHandle].getBiasEventType(&eventType)) {
    Sensor &sensor = mSensors[sensorHandle];
    size_t requestIndex;

    bool nanoappHasRequest =
        sensor.getRequestMultiplexer().findRequest(nanoapp->getInstanceId(),
                                                   &requestIndex) != nullptr;
    if (enable && !nanoappHasRequest) {
      LOGE("0x%" PRIx64
           " configuring bias events without an existing sensor request",
           nanoapp->getAppId());
    } else if (!enable && !nanoappHasRequest) {
      // Treat configuration request as a success since the nanoapp's request
      // already has been removed which would result in disabling bias event
      // updates
      success = true;
    } else {
      SensorRequest previousRequest =
          sensor.getRequestMultiplexer().getRequests()[requestIndex];
      previousRequest.setBiasUpdatesRequested(enable);
      bool requestChanged;
      success = updateRequest(sensor, requestIndex, previousRequest,
                              &requestChanged, /* isAsyncRequest= */ false);
      if (success) {
        if (enable) {
          nanoapp->registerForBroadcastEvent(eventType,
                                             sensor.getTargetGroupMask());
        } else {
          nanoapp->unregisterForBroadcastEvent(eventType,
                                               sensor.getTargetGroupMask());
        }
      }
    }
  }

  return success;
}

bool SensorRequestManager::getThreeAxisBias(
    uint32_t sensorHandle, struct chreSensorThreeAxisData *bias) const {
  CHRE_ASSERT(bias != nullptr);

  bool success = false;
  if (bias != nullptr) {
    if (sensorHandle >= mSensors.size()) {
      LOG_INVALID_HANDLE(sensorHandle);
    } else {
      success =
          mPlatformSensorManager.getThreeAxisBias(mSensors[sensorHandle], bias);
    }
  }

  return success;
}

bool SensorRequestManager::flushAsync(Nanoapp *nanoapp, uint32_t sensorHandle,
                                      const void *cookie) {
  bool success = false;

  uint16_t nanoappInstanceId = nanoapp->getInstanceId();
  if (sensorHandle >= mSensors.size()) {
    LOG_INVALID_HANDLE(sensorHandle);
  } else if (mSensors[sensorHandle].isOneShot()) {
    LOGE("Cannot flush a one-shot sensor of type %" PRIu8,
         mSensors[sensorHandle].getSensorType());
  } else if (mFlushRequestQueue.full()) {
    LOG_OOM();
  } else {
    mFlushRequestQueue.emplace_back(sensorHandle, nanoappInstanceId, cookie);
    success = makeFlushRequest(mFlushRequestQueue.back()) == CHRE_ERROR_NONE;
    if (!success) {
      mFlushRequestQueue.pop_back();
    }
  }

  return success;
}

void SensorRequestManager::releaseSensorDataEvent(uint16_t /* eventType */,
                                                  void *eventData) {
  mPlatformSensorManager.releaseSensorDataEvent(eventData);
}

void SensorRequestManager::releaseOneShotSensorDataEvent(uint16_t eventType,
                                                         void *eventData) {
  // Release the one-shot sensor data event when it has been delivered to
  // all clients.
  for (size_t i = 0; i < mPendingOneShotSensorEvents.size(); i++) {
    auto &eventRef = mPendingOneShotSensorEvents[i];
    if (eventRef.eventData == eventData) {
      EventLoop *eventLoop = getCurrentEventLoop();
      CHRE_ASSERT(eventLoop != nullptr);
      const Event *event = eventLoop->getCurrentFreeingEvent();
      CHRE_ASSERT(event != nullptr);
      eventLoop->unregisterEventForNanoapp(event->targetInstanceId, eventType,
                                           event->targetAppGroupMask);
      if (eventRef.refCount-- == 1) {
        mPlatformSensorManager.releaseSensorDataEvent(eventData);
        mPendingOneShotSensorEvents.erase(i);
        break;
      }
    }
  }
}

void SensorRequestManager::handleFlushCompleteEvent(uint32_t sensorHandle,
                                                    uint32_t flushRequestId,
                                                    uint8_t errorCode) {
  UNUSED_VAR(flushRequestId);

  if (sensorHandle < mSensors.size() &&
      mSensors[sensorHandle].isFlushRequestPending()) {
    // Cancel flush request timer before posting to the event queue to ensure
    // a timeout event isn't processed by CHRE now that the complete event
    // has been received.
    mSensors[sensorHandle].cancelPendingFlushRequestTimer();

    auto callback = [](uint16_t /*type*/, void *data, void *extraData) {
      uint8_t cbErrorCode = NestedDataPtr<uint8_t>(data);
      uint32_t cbSensorHandle = NestedDataPtr<uint32_t>(extraData);
      EventLoopManagerSingleton::get()
          ->getSensorRequestManager()
          .handleFlushCompleteEventSync(cbErrorCode, cbSensorHandle);
    };

    EventLoopManagerSingleton::get()->deferCallback(
        SystemCallbackType::SensorFlushComplete,
        NestedDataPtr<uint8_t>(errorCode), callback,
        NestedDataPtr<uint32_t>(sensorHandle));
  }
}

#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
bool SensorRequestManager::handleSensorBiasConfiguration(
    Sensor &sensor, const SensorRequest &newMaxRequest,
    const SensorRequest &oldMaxRequest) {
  bool success = true;
  bool biasChanged = (newMaxRequest.getBiasUpdatesRequested() !=
                      oldMaxRequest.getBiasUpdatesRequested());
  if (biasChanged) {
    uint64_t latency = newMaxRequest.getMode() != SensorMode::Off
                           ? newMaxRequest.getLatency().toRawNanoseconds()
                           : 0;
    if (!mPlatformSensorManager.configureBiasEvents(
            sensor, newMaxRequest.getBiasUpdatesRequested(), latency)) {
      LOGE("Failed to configure platform sensor bias");
      success = false;
    }
  }
  return success;
}

void SensorRequestManager::handleSensorConfigureFailure(
    Sensor &sensor, const Sensor::SensorRequestWithCookie *inFlightReq,
    bool initialConfigureSuccess) {
  uint16_t nanoappInstanceId = inFlightReq->request.getInstanceId();
  auto action = inFlightReq->action;
  size_t requestIndex;
  bool hasRequest = sensor.getRequestMultiplexer().findRequest(
                        nanoappInstanceId, &requestIndex) != nullptr;

  if (hasRequest) {
    bool requestChanged = false;
    if (action == SensorRequestAction::Add) {
      sensor.getRequestMultiplexer().removeRequest(requestIndex,
                                                   &requestChanged);
    } else if (action == SensorRequestAction::Update &&
               inFlightReq->prevNanoappRequest.has_value()) {
      sensor.getRequestMultiplexer().updateRequest(
          requestIndex, inFlightReq->prevNanoappRequest.value(),
          &requestChanged);
    }

    // We only need to revert the platform sensor data configuration if the
    // initial platform configuration succeeded (which can happen if we are
    // rolling back due to a subsequent failure, such as bias configuration
    // failure).
    if (initialConfigureSuccess && requestChanged) {
      // Revert platform data configuration because bias configuration failed
      if (!mPlatformSensorManager.configureSensor(sensor,
                                                  sensor.getMaximalRequest())) {
        LOGE("Failed to revert platform sensor data request");
        // If we failed to roll back to the previous state, the system could be
        // in a broken state (for example, a sensor disablement failed, leading
        // to power issues), so we assert here to catch unexpected bugs.
        CHRE_ASSERT(false);
      }
    }
  }
}

void SensorRequestManager::handleSensorConfigureSuccess(
    Sensor &sensor, uint32_t sensorHandle,
    const Sensor::SensorRequestWithCookie *inFlightReq) {
  uint16_t nanoappInstanceId = inFlightReq->request.getInstanceId();
  auto action = inFlightReq->action;
  const SensorRequest &newMaxRequest = sensor.getMaximalRequest();

  Nanoapp *nanoapp = getNanoappFromInstanceId(nanoappInstanceId);
  if (nanoapp != nullptr) {
    if (action == SensorRequestAction::Add) {
      onSensorRequestAddSuccess(nanoapp, sensor, inFlightReq->request);
    } else if (action == SensorRequestAction::Remove) {
      onSensorRequestRemoveSuccess(nanoapp, sensor, sensorHandle);
    }

    // Clear sensor-wide cached events ONLY if the entire sensor is now
    // disabled
    if (newMaxRequest.getMode() == SensorMode::Off) {
      sensor.clearLastEvent();
    }
  } else {
    size_t requestIndex;
    bool hasRequest = sensor.getRequestMultiplexer().findRequest(
                          nanoappInstanceId, &requestIndex) != nullptr;
    if (action == SensorRequestAction::Add && hasRequest) {
      // Clean up orphaned request if the nanoapp was destroyed while the add
      // was in-flight
      bool ignored;
      sensor.getRequestMultiplexer().removeRequest(requestIndex, &ignored);
    }
  }
}

void SensorRequestManager::handleSensorConfigureAsyncEventSync(
    uint32_t sensorHandle, uint8_t errorCode) {
  if (sensorHandle >= mSensors.size()) {
    LOG_INVALID_HANDLE(sensorHandle);
    return;
  }

  Sensor &sensor = mSensors[sensorHandle];
  const auto *inFlightReq = sensor.getInFlightRequest();

  if (inFlightReq == nullptr) {
    LOGE("No pending async configure request for sensor handle %" PRIu32,
         sensorHandle);
  } else {
    sensor.cancelPendingConfigureRequestTimer();
    uint16_t nanoappInstanceId = inFlightReq->request.getInstanceId();
    const SensorRequest &oldMaxRequest =
        inFlightReq->prevSensorMaximalRequest.value();
    const SensorRequest &newMaxRequest = sensor.getMaximalRequest();
    const void *cookie = inFlightReq->cookie;

    bool initialConfigureSuccess = (errorCode == CHRE_ERROR_NONE);
    bool overallSuccess = initialConfigureSuccess;

    if (initialConfigureSuccess) {
      if (!handleSensorBiasConfiguration(sensor, newMaxRequest,
                                         oldMaxRequest)) {
        overallSuccess = false;
        errorCode = CHRE_ERROR;
      }
    }

    if (!overallSuccess) {
      handleSensorConfigureFailure(sensor, inFlightReq,
                                   initialConfigureSuccess);
    } else {
      handleSensorConfigureSuccess(sensor, sensorHandle, inFlightReq);
    }

    postConfigureCompleteEvent(sensorHandle, errorCode, cookie,
                               nanoappInstanceId, sensor.getTargetGroupMask());
    sensor.popNextPendingRequest();
  }

  dispatchNextSensorRequest(sensor, sensorHandle);
}

void SensorRequestManager::setConfigureTimeoutTimer(uint32_t sensorHandle) {
  if (sensorHandle < mSensors.size()) {
    Sensor &sensor = mSensors[sensorHandle];
    auto callback = [](uint16_t /*type*/, void *data, void * /*extraData*/) {
      LOGE("Configure request timed out");
      NestedDataPtr<uint32_t> cbSensorHandle(data);
      EventLoopManagerSingleton::get()
          ->getSensorRequestManager()
          .handleSensorConfigureAsyncEventSync(cbSensorHandle,
                                               CHRE_ERROR_TIMEOUT);
    };

    sensor.setConfigureRequestTimerHandle(
        EventLoopManagerSingleton::get()->setDelayedCallback(
            SystemCallbackType::SensorConfigureTimeout,
            NestedDataPtr<uint32_t>(sensorHandle), callback,
            Nanoseconds(CHRE_SENSOR_CONFIGURE_COMPLETE_TIMEOUT_NS)));
  }
}

void SensorRequestManager::handleSensorConfigureAsyncEvent(
    uint32_t sensorHandle, uint32_t configureRequestId, uint8_t errorCode) {
  UNUSED_VAR(configureRequestId);

  auto callback = [](uint16_t /*type*/, void *data, void *extraData) {
    uint32_t cbSensorHandle = NestedDataPtr<uint32_t>(data);
    uint8_t cbErrorCode = NestedDataPtr<uint8_t>(extraData);
    EventLoopManagerSingleton::get()
        ->getSensorRequestManager()
        .handleSensorConfigureAsyncEventSync(cbSensorHandle, cbErrorCode);
  };

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::SensorConfigureComplete,
      NestedDataPtr<uint32_t>(sensorHandle), callback,
      NestedDataPtr<uint8_t>(errorCode));
}
#endif

void SensorRequestManager::handleSensorDataEvent(uint32_t sensorHandle,
                                                 void *event) {
  if (sensorHandle >= mSensors.size()) {
    LOG_INVALID_HANDLE(sensorHandle);
    mPlatformSensorManager.releaseSensorDataEvent(event);
  } else {
    Sensor &sensor = mSensors[sensorHandle];
    if (sensor.isOnChange()) {
      updateLastEvent(event);
    }

    sensor.setLastSampleTimestamp(
        SystemTime::getMonotonicTime().toRawNanoseconds());

    uint16_t eventType =
        getSampleEventTypeForSensorType(sensor.getSensorType());

    // Only allow dropping continuous sensor events since losing one-shot or
    // on-change events could result in nanoapps stuck in a bad state.
    if (sensor.isContinuous()) {
      EventLoopManagerSingleton::get()->postLowPriorityEventOrFree(
          eventType, event, sensorDataEventFree, kSystemInstanceId,
          kBroadcastInstanceId, sensor.getTargetGroupMask());
    } else if (sensor.isOneShot()) {
      auto callback = [](uint16_t /*type*/, void *data, void *extraData) {
        uint32_t cbSensorHandle = NestedDataPtr<uint32_t>(data);
        EventLoopManagerSingleton::get()
            ->getSensorRequestManager()
            .handleOneShotSensorEventSync(cbSensorHandle, extraData);
      };

      if (!EventLoopManagerSingleton::get()->deferCallback(
              SystemCallbackType::SensorOneShotEvent,
              NestedDataPtr<uint32_t>(sensorHandle), callback, event)) {
        mPlatformSensorManager.releaseSensorDataEvent(event);
      }
    } else {
      EventLoopManagerSingleton::get()->postEventOrDie(
          eventType, event, sensorDataEventFree, kBroadcastInstanceId,
          sensor.getTargetGroupMask());
    }
  }
}

void SensorRequestManager::handleSamplingStatusUpdate(
    uint32_t sensorHandle, struct chreSensorSamplingStatus *status) {
  Sensor *sensor =
      EventLoopManagerSingleton::get()->getSensorRequestManager().getSensor(
          sensorHandle);
  if (sensor == nullptr || sensor->isOneShot()) {
    // We don't log a warning for one-shot sensors because they are expected to
    // receive a sampling status update when they are enabled.
    if (sensor == nullptr) {
      LOGW(
          "Received a sampling status update for non existing sensorHandle "
          "%" PRIu32,
          sensorHandle);
    }
    releaseSamplingStatusUpdate(status);
  } else {
    sensor->setSamplingStatus(*status);

    auto callback = [](uint16_t /*type*/, void *data, void *extraData) {
      uint32_t cbSensorHandle = NestedDataPtr<uint32_t>(data);
      auto *cbStatus =
          static_cast<struct chreSensorSamplingStatus *>(extraData);
      EventLoopManagerSingleton::get()
          ->getSensorRequestManager()
          .mSensorSamplingUpdateLogs.kick_push(SensorSamplingStatusUpdateLog(
              SystemTime::getMonotonicTime(), cbSensorHandle, cbStatus));
      postSamplingStatus(cbSensorHandle, *cbStatus);
      EventLoopManagerSingleton::get()
          ->getSensorRequestManager()
          .releaseSamplingStatusUpdate(cbStatus);
    };

    // Schedule a deferred callback to handle sensor status change in the main
    // thread.
    if (!EventLoopManagerSingleton::get()->deferCallback(
            SystemCallbackType::SensorStatusUpdate,
            NestedDataPtr<uint32_t>(sensorHandle), callback, status)) {
      releaseSamplingStatusUpdate(status);
    }
  }
}

void SensorRequestManager::handleBiasEvent(uint32_t sensorHandle,
                                           void *biasData) {
  Sensor *sensor =
      EventLoopManagerSingleton::get()->getSensorRequestManager().getSensor(
          sensorHandle);
  CHRE_ASSERT(sensor != nullptr);

  if (sensor == nullptr) {
    releaseBiasData(biasData);
  } else {
    uint16_t eventType;
    if (!sensor->reportsBiasEvents() || !sensor->getBiasEventType(&eventType)) {
      LOGE("Received bias event for unsupported sensor type %s",
           sensor->getSensorName());
    } else {
      auto freeCallback = [](uint16_t /* type */, void *data) {
        EventLoopManagerSingleton::get()
            ->getSensorRequestManager()
            .releaseBiasData(data);
      };

      EventLoopManagerSingleton::get()->postEventOrDie(
          eventType, biasData, freeCallback, kBroadcastInstanceId,
          sensor->getTargetGroupMask());
    }
  }
}

void SensorRequestManager::logCurrentSensorStateToBuffer(
    DebugDumpWrapper &debugDump) const {
  debugDump.print("\nSensors:\n");
  for (uint8_t i = 0; i < mSensors.size(); i++) {
    for (const auto &request : mSensors[i].getRequests()) {
      debugDump.print(" %s: instanceId=0x%" PRIx16
                      " mode=%s intervalNs=%" PRIu64 " latencyNs=%" PRIu64 "\n",
                      mSensors[i].getSensorTypeName(), request.getInstanceId(),
                      getSensorModeName(request.getMode()),
                      request.getInterval().toRawNanoseconds(),
                      request.getLatency().toRawNanoseconds());
    }
  }
  debugDump.print("\n");
}

void SensorRequestManager::logSensorRequestLogsToBuffer(
    DebugDumpWrapper &debugDump) const {
  debugDump.print(" Last %zu Sensor Requests:\n", mSensorRequestLogs.size());
  static_assert(kMaxSensorRequestLogs <= INT8_MAX,
                "kMaxSensorRequestLogs must be <= INT8_MAX");
  for (int8_t i = static_cast<int8_t>(mSensorRequestLogs.size()) - 1; i >= 0;
       i--) {
    const auto &log = mSensorRequestLogs[static_cast<size_t>(i)];
    if (log.sensorHandle >= mSensors.size()) {
      LOGE("Invalid sensor handle %" PRIu32 " in sensor request log", log.sensorHandle);
      continue;
    }
    const Sensor &sensor = mSensors[log.sensorHandle];
    debugDump.print("  ts=%" PRIu64 " instanceId=0x%" PRIx16
                    " type=%s idx=%" PRIu8 " mask=0x%" PRIx16 " mode=%s",
                    log.timestamp.toRawNanoseconds(), log.instanceId,
                    sensor.getSensorTypeName(), sensor.getSensorIndex(),
                    sensor.getTargetGroupMask(), getSensorModeName(log.mode));

    if (sensorModeIsContinuous(log.mode)) {
      debugDump.print(" intervalNs=%" PRIu64 " latencyNs=%" PRIu64,
                      log.interval.toRawNanoseconds(),
                      log.latency.toRawNanoseconds());
    }
    debugDump.print("\n");
  }
  debugDump.print("\n");
}

void SensorRequestManager::logSensorSamplingStatusLogsToBuffer(
    DebugDumpWrapper &debugDump) const {
  debugDump.print(" Last %zu Sensor Sampling Status Updates:\n",
                  mSensorSamplingUpdateLogs.size());
  static_assert(kMaxSensorRequestLogs <= INT8_MAX,
                "kMaxSensorRequestLogs must be <= INT8_MAX");
  for (int8_t i = static_cast<int8_t>(mSensorSamplingUpdateLogs.size()) - 1;
       i >= 0; i--) {
    const auto &log = mSensorSamplingUpdateLogs[static_cast<size_t>(i)];
    if (log.sensorHandle >= mSensors.size()) {
      LOGE("Invalid sensor handle %" PRIu32 " in sensor sampling status log",
           log.sensorHandle);
      continue;
    }
    const Sensor &sensor = mSensors[log.sensorHandle];
    debugDump.print("  ts=%" PRIu64 " type=%s idx=%" PRIu8 " mask=0x%" PRIx16
                    " enable=%s intervalNs=%" PRIu64 " latencyNs=%" PRIu64,
                    log.timestamp.toRawNanoseconds(),
                    sensor.getSensorTypeName(), sensor.getSensorIndex(),
                    sensor.getTargetGroupMask(), log.enabled ? "true" : "false",
                    log.interval, log.latency);

    debugDump.print("\n");
  }
  debugDump.print("\n");
}

void SensorRequestManager::logSensorLastSampleTimestampsToBuffer(
    DebugDumpWrapper &debugDump) const {
  debugDump.print(" Last Sample Received Timestamps:\n");
  for (const auto &sensor : mSensors) {
    uint64_t lastTimestamp = sensor.getLastSampleTimestamp();
    if (lastTimestamp != 0) {
      debugDump.print("  Sensor Type %s, idx=%" PRIu8 ", mask=0x%" PRIx16
                      " ts=%" PRIu64 "\n",
                      sensor.getSensorTypeName(), sensor.getSensorIndex(),
                      sensor.getTargetGroupMask(), lastTimestamp);
    }
  }
  debugDump.print("\n");
}

void SensorRequestManager::logSensorCurrentSamplingConfigToBuffer(
    DebugDumpWrapper &debugDump) const {
  debugDump.print(" Current Sensor Sampling Config:\n");
  for (const auto &sensor : mSensors) {
    const SensorRequest &request = sensor.getMaximalRequest();
    bool enabled = (request.getMode() != SensorMode::Off);
    debugDump.print("  Sensor Type %s, idx=%" PRIu8 ", mask=0x%" PRIx16
                    ": en=%d, int=%" PRIu64 " ns, lat=%" PRIu64 " ns\n",
                    sensor.getSensorTypeName(), sensor.getSensorIndex(),
                    sensor.getTargetGroupMask(), enabled,
                    request.getInterval().toRawNanoseconds(),
                    request.getLatency().toRawNanoseconds());
  }
  debugDump.print("\n");
}

void SensorRequestManager::logStateToBuffer(DebugDumpWrapper &debugDump) const {
  logCurrentSensorStateToBuffer(debugDump);
  logSensorRequestLogsToBuffer(debugDump);
  logSensorCurrentSamplingConfigToBuffer(debugDump);
  logSensorSamplingStatusLogsToBuffer(debugDump);
  logSensorLastSampleTimestampsToBuffer(debugDump);
}

uint32_t SensorRequestManager::disableAllSubscriptions(Nanoapp *nanoapp) {
  uint32_t numDisabledSubscriptions = 0;

  const uint32_t numSensors = static_cast<uint32_t>(mSensors.size());
  for (uint32_t handle = 0; handle < numSensors; handle++) {
    Sensor &sensor = mSensors[handle];
    bool nanoappHasRequest =
        sensor.getRequestMultiplexer().findRequest(
            nanoapp->getInstanceId(), nullptr /*index*/) != nullptr;
    if (nanoappHasRequest) {
      numDisabledSubscriptions++;
      SensorRequest request(SensorMode::Off, Nanoseconds() /*interval*/,
                            Nanoseconds() /*latency*/);
      setSensorRequest(nanoapp, handle, request);
    }
  }

  return numDisabledSubscriptions;
}

uint32_t SensorRequestManager::getCapabilities() {
#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
  return mPlatformSensorManager.getCapabilities();
#else
  return mPlatformSensorManager.getCapabilities() &
         ~CHRE_SENSOR_CAPABILITIES_CONFIGURE_ASYNC;
#endif
}

bool SensorRequestManager::configureSensorAsync(
    Nanoapp *nanoapp, uint32_t sensorHandle, enum chreSensorConfigureMode mode,
    uint64_t interval, uint64_t latency, const void *cookie) {
#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
  bool success = false;
  if (sensorHandle >= mSensors.size()) {
    LOG_INVALID_HANDLE(sensorHandle);
    return false;
  }
  Sensor &sensor = mSensors[sensorHandle];
  uint16_t nanoappInstanceId = nanoapp->getInstanceId();

  SensorRequest request(nanoappInstanceId, getSensorModeFromEnum(mode),
                        Nanoseconds(interval), Nanoseconds(latency));
  // If the platform does not support async calls, try the sync API but provide
  // an async result to the nanoapp to make it look async.
  if ((getCapabilities() & CHRE_SENSOR_CAPABILITIES_CONFIGURE_ASYNC) == 0) {
    success = setSensorRequest(nanoapp, sensorHandle, request,
                               /* isAsyncRequest= */ false);
    if (success) {
      postConfigureCompleteEvent(sensorHandle, CHRE_ERROR_NONE, cookie,
                                 nanoappInstanceId,
                                 sensor.getTargetGroupMask());
    }
  } else {
    success = sensor.addSensorRequest(request, cookie);
    if (!success) {
      LOG_OOM();
    } else if (!sensor.isRequestInFlight()) {
      success = setSensorRequest(nanoapp, sensorHandle, request,
                                 /* isAsyncRequest= */ true);
      if (success) {
        if (!sensor.isRequestInFlight()) {
          // This means that our request was no-op. Send the configure complete
          // event to the nanoapp immediately.
          sensor.popNextPendingRequest();
          postConfigureCompleteEvent(sensorHandle, CHRE_ERROR_NONE, cookie,
                                     nanoappInstanceId,
                                     sensor.getTargetGroupMask());
        } else {
          setConfigureTimeoutTimer(sensorHandle);
        }
      }
    }
  }

  return success;
#else
  UNUSED_VAR(nanoapp);
  UNUSED_VAR(sensorHandle);
  UNUSED_VAR(mode);
  UNUSED_VAR(interval);
  UNUSED_VAR(latency);
  UNUSED_VAR(cookie);
  return false;
#endif
}

void SensorRequestManager::postFlushCompleteEvent(uint32_t sensorHandle,
                                                  uint8_t errorCode,
                                                  const FlushRequest &request) {
  auto *event = memoryAlloc<chreSensorFlushCompleteEvent>();
  if (event == nullptr) {
    LOG_OOM();
  } else {
    event->sensorHandle = sensorHandle;
    event->errorCode = errorCode;
    event->cookie = request.cookie;
    memset(event->reserved, 0, sizeof(event->reserved));

    EventLoopManagerSingleton::get()->postEventOrDie(
        CHRE_EVENT_SENSOR_FLUSH_COMPLETE, event, freeEventDataCallback,
        request.nanoappInstanceId);
  }
}

void SensorRequestManager::completeFlushRequestAtIndex(size_t index,
                                                       uint8_t errorCode) {
  if (index < mFlushRequestQueue.size()) {
    const FlushRequest &request = mFlushRequestQueue[index];
    uint32_t sensorHandle = request.sensorHandle;
    if (request.isActive) {
      mSensors[sensorHandle].clearPendingFlushRequest();
    }

    postFlushCompleteEvent(sensorHandle, errorCode, request);
    mFlushRequestQueue.erase(index);
  }
}

void SensorRequestManager::dispatchNextFlushRequest(uint32_t sensorHandle) {
  for (size_t i = 0; i < mFlushRequestQueue.size(); i++) {
    FlushRequest &request = mFlushRequestQueue[i];
    if (request.sensorHandle == sensorHandle) {
      uint8_t newRequestErrorCode = makeFlushRequest(request);
      if (newRequestErrorCode == CHRE_ERROR_NONE) {
        break;
      } else {
        completeFlushRequestAtIndex(i, newRequestErrorCode);
        i--;
      }
    }
  }
}

void SensorRequestManager::onFlushTimeout(uint32_t sensorHandle) {
  if (sensorHandle < mSensors.size()) {
    Sensor &sensor = mSensors[sensorHandle];
    sensor.setFlushRequestTimerHandle(CHRE_TIMER_INVALID);
  }
}

void SensorRequestManager::handleFlushCompleteEventSync(uint8_t errorCode,
                                                        uint32_t sensorHandle) {
  for (size_t i = 0; i < mFlushRequestQueue.size(); i++) {
    if (mFlushRequestQueue[i].sensorHandle == sensorHandle) {
      completeFlushRequestAtIndex(i, errorCode);
      dispatchNextFlushRequest(sensorHandle);
      break;
    }
  }
}

void SensorRequestManager::handleOneShotSensorEventSync(uint32_t sensorHandle,
                                                        void *event) {
  if (sensorHandle >= mSensors.size()) {
    LOG_INVALID_HANDLE(sensorHandle);
  } else {
    Sensor &sensor = mSensors[sensorHandle];
    uint16_t eventType =
        getSampleEventTypeForSensorType(sensor.getSensorType());
    const DynamicVector<SensorRequest> &requests = getRequests(sensorHandle);
    if (requests.empty()) {
      // If there are no requests, the event will not be posted and the free
      // callback will not be called, so release the event immediately.
      LOGW("Received one-shot sensor event for sensorHandle %" PRIu32
           " but no nanoapp is subscribed",
           sensorHandle);
      mPlatformSensorManager.releaseSensorDataEvent(event);
    } else {
      bool success = mPendingOneShotSensorEvents.emplace_back(
          event, static_cast<uint32_t>(requests.size()));
      if (!success) {
        FATAL_ERROR("Failed to allocate memory for one-shot refcounted event");
      } else {
        for (const auto &req : requests) {
          EventLoopManagerSingleton::get()->postEventOrDie(
              eventType, event, sensorOneShotDataEventFree, req.getInstanceId(),
              sensor.getTargetGroupMask());
        }
        removeAllRequests(sensorHandle);
      }
    }
  }
}

void SensorRequestManager::cancelFlushRequests(uint32_t sensorHandle,
                                               uint32_t nanoappInstanceId) {
  bool removeAll = (nanoappInstanceId == kSystemInstanceId);
  for (size_t i = 0; i < mFlushRequestQueue.size(); i++) {
    const FlushRequest &request = mFlushRequestQueue[i];
    if (request.sensorHandle == sensorHandle &&
        (request.nanoappInstanceId == nanoappInstanceId || removeAll)) {
      completeFlushRequestAtIndex(i,
                                  CHRE_ERROR_FUNCTION_DISABLED /* errorCode */);
      i--;
    }
  }

  if (!mSensors[sensorHandle].isFlushRequestPending()) {
    dispatchNextFlushRequest(sensorHandle);
  }
}

void SensorRequestManager::addSensorRequestLog(
    uint16_t nanoappInstanceId, uint32_t sensorHandle,
    const SensorRequest &sensorRequest) {
  mSensorRequestLogs.kick_push(SensorRequestLog(
      SystemTime::getMonotonicTime(), nanoappInstanceId, sensorHandle,
      sensorRequest.getMode(), sensorRequest.getInterval(),
      sensorRequest.getLatency()));
}

bool SensorRequestManager::addRequest(Sensor &sensor,
                                      const SensorRequest &request,
                                      bool *requestChanged,
                                      bool isAsyncRequest) {
  CHRE_ASSERT(requestChanged != nullptr);

  size_t addIndex;
  bool success = true;
  SensorRequestMultiplexer &multiplexer = sensor.getRequestMultiplexer();
  SensorRequest prevRequest = sensor.getMaximalRequest();

  if (!multiplexer.addRequest(request, &addIndex, requestChanged)) {
    *requestChanged = false;
    success = false;
    LOG_OOM();
  } else if (*requestChanged) {
    success = configurePlatformSensor(sensor, prevRequest, isAsyncRequest,
                                      SensorRequestAction::Add);
    if (!success) {
      // Remove the newly added request since the platform failed to handle
      // it. The sensor is expected to maintain the existing request so there is
      // no need to reset the platform to the last maximal request.
      multiplexer.removeRequest(addIndex, requestChanged);

      // This is a roll-back operation so the maximal change in the
      // multiplexer must not have changed. The request changed state is forced
      // to false.
      *requestChanged = false;
    }
  }

  return success;
}

bool SensorRequestManager::updateRequest(Sensor &sensor, size_t updateIndex,
                                         const SensorRequest &request,
                                         bool *requestChanged,
                                         bool isAsyncRequest) {
  CHRE_ASSERT(requestChanged != nullptr);

  bool success = true;
  SensorRequestMultiplexer &multiplexer = sensor.getRequestMultiplexer();
  SensorRequest previousRequest = multiplexer.getRequests()[updateIndex];
  SensorRequest prevMaxRequest = sensor.getMaximalRequest();

  multiplexer.updateRequest(updateIndex, request, requestChanged);
  if (*requestChanged) {
    success =
        configurePlatformSensor(sensor, prevMaxRequest, isAsyncRequest,
                                SensorRequestAction::Update, previousRequest);
    if (!success) {
      // Roll back the request since sending it to the sensor failed. The
      // request will roll back to the previous maximal. The sensor is
      // expected to maintain the existing request if a request fails so there
      // is no need to reset the platform to the last maximal request.
      multiplexer.updateRequest(updateIndex, previousRequest, requestChanged);

      // This is a roll-back operation so the maximal change in the multiplexer
      // must not have changed. The request changed state is forced to false.
      *requestChanged = false;
    }
  }

  return success;
}

bool SensorRequestManager::removeRequest(Sensor &sensor, size_t removeIndex,
                                         bool *requestChanged,
                                         bool isAsyncRequest) {
  CHRE_ASSERT(requestChanged != nullptr);

  bool success = true;
  const SensorRequest prevRequest = sensor.getMaximalRequest();
  sensor.getRequestMultiplexer().removeRequest(removeIndex, requestChanged);
  if (*requestChanged) {
    success = configurePlatformSensor(sensor, prevRequest, isAsyncRequest,
                                      SensorRequestAction::Remove);
    if (!success) {
      LOGE("SensorRequestManager failed to remove a request");

      // If the platform fails to handle this request in a debug build there is
      // likely an error in the platform. This is not strictly a programming
      // error but it does make sense to use assert semantics when a platform
      // fails to handle a request that it had been sent previously.
      CHRE_ASSERT(false);

      // The request to the platform to set a request when removing has failed
      // so the request has not changed.
      *requestChanged = false;
    }
  }
  return success;
}

bool SensorRequestManager::removeAllRequests(Sensor &sensor) {
  bool requestChanged;
  SensorRequest prevRequest = sensor.getMaximalRequest();
  sensor.getRequestMultiplexer().removeAllRequests(&requestChanged);

  bool success = true;
  if (requestChanged) {
    // This API is used to remove requests e.g. during shutdown or when handling
    // one-shot sensor events. For one-shot sensor events, we don't expect
    // disabling the sensor to take long (since it should already be disabled at
    // the platform level), and therefore use the synchronous version of the
    // APIs.
    success = configurePlatformSensor(sensor, prevRequest,
                                      /* isAsyncRequest= */ false);

    if (!success) {
      LOGE("SensorRequestManager failed to remove all requests");

      // If the platform fails to handle this request in a debug build there
      // is likely an error in the platform. This is not strictly a programming
      // error but it does make sense to use assert semantics when a platform
      // fails to handle a request that it had been sent previously.
      CHRE_ASSERT(false);
    }
  }

  return success;
}

uint8_t SensorRequestManager::makeFlushRequest(FlushRequest &request) {
  uint8_t errorCode = CHRE_ERROR;
  Sensor &sensor = mSensors[request.sensorHandle];
  if (!sensor.isSensorEnabled()) {
    LOGE("Cannot flush on disabled sensor");
  } else if (!sensor.isFlushRequestPending()) {
    Nanoseconds now = SystemTime::getMonotonicTime();
    Nanoseconds deadline = request.deadlineTimestamp;
    if (now >= deadline) {
      LOGE("Flush sensor %s failed for nanoapp ID 0x%" PRIx16
           ": deadline exceeded",
           sensor.getSensorName(), request.nanoappInstanceId);
      errorCode = CHRE_ERROR_TIMEOUT;
    } else if (doMakeFlushRequest(sensor)) {
      errorCode = CHRE_ERROR_NONE;
      Nanoseconds delay = deadline - now;
      request.isActive = true;

      auto callback = [](uint16_t /*type*/, void *data, void * /*extraData*/) {
        LOGE("Flush request timed out");
        NestedDataPtr<uint32_t> sensorHandle(data);
        EventLoopManagerSingleton::get()
            ->getSensorRequestManager()
            .onFlushTimeout(sensorHandle);

        // Send a complete event, thus closing out this flush request. If the
        // request that has just timed out receives a response later, this may
        // inadvertently close out a new request before it has actually
        // completed.
        // TODO: Attach an ID to all flush requests / responses so stale
        // responses can be properly dropped.
        EventLoopManagerSingleton::get()
            ->getSensorRequestManager()
            .handleFlushCompleteEventSync(CHRE_ERROR_TIMEOUT, sensorHandle);
      };

      sensor.setFlushRequestTimerHandle(
          EventLoopManagerSingleton::get()->setDelayedCallback(
              SystemCallbackType::SensorFlushTimeout,
              NestedDataPtr<uint32_t>(request.sensorHandle), callback, delay));
    }
  } else {
    // Flush request will be made once the pending request is completed.
    // Return true so that the nanoapp can wait for a result through the
    // CHRE_EVENT_SENSOR_FLUSH_COMPLETE event.
    errorCode = CHRE_ERROR_NONE;
  }

  return errorCode;
}

bool SensorRequestManager::doMakeFlushRequest(Sensor &sensor) {
  // Set to true before making the request since the request may be a
  // synchronous request and we may get the complete event before it returns.
  sensor.setFlushRequestPending(true);
  // TODO: Refactor code to take the request ID into account so multiple flush
  // requests can be issued.
  uint32_t flushRequestId;
  bool success = mPlatformSensorManager.flush(sensor, &flushRequestId);
  sensor.setFlushRequestPending(success);
  return success;
}

bool SensorRequestManager::configurePlatformSensor(
    Sensor &sensor, const SensorRequest &prevSensorRequest, bool isAsyncRequest,
    SensorRequestAction action,
    const Optional<SensorRequest> &prevNanoappRequest) {
  bool success = false;
  const SensorRequest &request = sensor.getMaximalRequest();

  // Ensures that only configureBiasEvents is invoked if that's the only value
  // that has changed since the previous request since CHRE shouldn't configure
  // the platform for data events if the sensor data request hasn't changed.
  bool biasChanged = (request.getBiasUpdatesRequested() !=
                      prevSensorRequest.getBiasUpdatesRequested());
  bool onlyBiasChanged = request.onlyBiasRequestUpdated(prevSensorRequest);
  uint64_t currentLatency = 0;
  bool enable = (request.getMode() != SensorMode::Off);
  if (enable) {
    currentLatency = request.getLatency().toRawNanoseconds();
  }

  // Per platform API requirements, an active sensor subscription must exist
  // before any bias configuration can be done.
  if (!onlyBiasChanged) {
    if (isAsyncRequest) {
#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
      uint32_t configureRequestId;
      success = mPlatformSensorManager.configureSensorAsync(
          sensor, request, &configureRequestId);
#else
      CHRE_ASSERT(false);
#endif
    } else {
      success = mPlatformSensorManager.configureSensor(sensor, request);
    }
    if (!success) {
      LOGE("Failed to make platform sensor data request");
    }
  } else {
    success = true;
  }

  // If the request is async, this logic will be applied on response.
  if (!isAsyncRequest) {
    if (success) {
      if (sensor.reportsBiasEvents() && biasChanged &&
          !mPlatformSensorManager.configureBiasEvents(
              sensor, request.getBiasUpdatesRequested(), currentLatency)) {
        LOGE("Failed to make platform sensor bias request");
        success = false;
        if (!onlyBiasChanged) {
          mPlatformSensorManager.configureSensor(sensor, prevSensorRequest);
        }
      } else {
        success = true;

        // Reset last event if an on-change sensor is turned off.
        if (request.getMode() == SensorMode::Off) {
          sensor.clearLastEvent();
        }
      }
    }
  }

  if (isAsyncRequest && success) {
#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
    sensor.markNextRequestInFlight(prevSensorRequest, action,
                                   prevNanoappRequest);
#else
    CHRE_ASSERT(false);
#endif
  }

#if !CHRE_ASYNC_SENSOR_CONFIG_ENABLED
  UNUSED_VAR(action);
  UNUSED_VAR(prevNanoappRequest);
#endif

  return success;
}

#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
void SensorRequestManager::postConfigureCompleteEvent(
    uint32_t sensorHandle, uint8_t errorCode, const void *cookie,
    uint16_t instanceId, uint16_t targetGroupMask) {
  auto event = MakeUnique<chreSensorConfigureCompleteEvent>();
  if (event == nullptr) {
    LOG_OOM();
  } else {
    event->sensorHandle = sensorHandle;
    event->errorCode = errorCode;
    event->cookie = cookie;

    EventLoopManagerSingleton::get()->postEventOrDie(
        CHRE_EVENT_SENSOR_CONFIGURE_COMPLETE, event.release(),
        freeEventDataCallback, instanceId, targetGroupMask);
  }
}
#endif

uint16_t SensorRequestManager::getActiveTargetGroupMask(
    uint16_t nanoappInstanceId, uint8_t sensorType) {
  uint16_t mask = 0;
  for (Sensor &sensor : mSensors) {
    if (sensor.getSensorType() == sensorType) {
      size_t index;
      if (sensor.getRequestMultiplexer().findRequest(nanoappInstanceId,
                                                     &index) != nullptr) {
        mask |= sensor.getTargetGroupMask();
        break;
      }
    }
  }

  return mask;
}

}  // namespace chre

#endif  // CHRE_SENSORS_SUPPORT_ENABLED
