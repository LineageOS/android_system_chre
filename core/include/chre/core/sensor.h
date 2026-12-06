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

#ifndef CHRE_CORE_SENSOR_H_
#define CHRE_CORE_SENSOR_H_

#include "chre/core/sensor_request_multiplexer.h"
#include "chre/core/sensor_type_helpers.h"
#include "chre/core/timer_pool.h"
#include "chre/platform/atomic.h"
#include "chre/platform/platform_sensor.h"
#include "chre/util/dynamic_vector.h"
#include "chre/util/optional.h"

namespace chre {

/**
 * Specifies the intent of a sensor request modification.
 */
enum class SensorRequestAction : uint8_t {
  Add = 0,
  Update,
  Remove,
};

#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
/**
 * Specifies the processing state of an asynchronous sensor request.
 */
enum class SensorAsyncRequestState : uint8_t {
  Pending = 0,
  InFlight,
};
#endif

/**
 * Represents a sensor in the system that is exposed to nanoapps in CHRE.
 *
 * Note that like chre::Nanoapp, this class uses inheritance to separate the
 * common code (Sensor) from common interface with platform-specific
 * implementation (PlatformSensor). However, this inheritance relationship does
 * *not* imply polymorphism, and this object must only be referred to via the
 * most-derived type, i.e. chre::Sensor.
 */
class Sensor : public PlatformSensor {
 public:
  /**
   * Constructs a sensor in an unspecified state. Should not be called directly
   * by common code, as platform-specific initialization of the Sensor object is
   * required for it to be usable.
   *
   * @see PlatformSensorManager::getSensors
   */
  Sensor() : mFlushRequestPending(false) {}

  Sensor(Sensor &&other);
  Sensor &operator=(Sensor &&other);

  ~Sensor();

  /**
   * Initializes various Sensor class state. The platform implementation is
   * responsible for invoking this after any base class state necessary for
   * PlatformSensor methods to work is set up.
   */
  void init();

  /**
   * @return true if the sensor is currently enabled.
   */
  bool isSensorEnabled() const {
    return !mSensorRequests.getRequests().empty();
  }

  /**
   * @return true if the sensor has bias updates enabled.
   */
  bool biasEventsEnabled() const {
    return mSensorRequests.getCurrentMaximalRequest().getBiasUpdatesRequested();
  }

  /**
   * @return A const reference to the maximal request.
   */
  const SensorRequest &getMaximalRequest() const {
    return mSensorRequests.getCurrentMaximalRequest();
  }

  /**
   * @return A reference to the list of all active requests for this sensor.
   */
  const DynamicVector<SensorRequest> &getRequests() const {
    return mSensorRequests.getRequests();
  }

  /**
   * @return A reference to the multiplexer for all active requests for this
   *     sensor.
   */
  SensorRequestMultiplexer &getRequestMultiplexer() {
    return mSensorRequests;
  }

  /**
   * @return Whether this sensor is a one-shot sensor.
   */
  bool isOneShot() const {
    return SensorTypeHelpers::isOneShot(getSensorType());
  }

  /**
   * @return Whether this sensor is an on-change sensor.
   */
  bool isOnChange() const {
    return SensorTypeHelpers::isOnChange(getSensorType());
  }

  /**
   * @return Whether this sensor is a continuous sensor.
   */
  bool isContinuous() const {
    return SensorTypeHelpers::isContinuous(getSensorType());
  }

  /**
   * @return Whether this sensor is calibrated.
   */
  bool isCalibrated() const {
    return SensorTypeHelpers::isCalibrated(getSensorType());
  }

  /**
   * @param eventType A non-null pointer to the event type to populate
   * @return true if this sensor has a bias event type.
   */
  bool getBiasEventType(uint16_t *eventType) const {
    return SensorTypeHelpers::getBiasEventType(getSensorType(), eventType);
  }

  /**
   * Gets the sensor info of this sensor in the CHRE API format.
   *
   * @param info A non-null pointer to the chreSensor info to populate.
   * @param targetApiVersion CHRE_API_VERSION_ value corresponding to the API
   *     that the info struct should be populated for.
   */
  void populateSensorInfo(struct chreSensorInfo *info,
                          uint32_t targetApiVersion) const;

  /**
   * Clears any states (e.g. timeout timer and relevant flags) associated
   * with a pending flush request.
   */
  void clearPendingFlushRequest();

  /**
   * Cancels the pending timeout timer associated with a flush request.
   */
  void cancelPendingFlushRequestTimer();

  /**
   * Cancels the pending timeout timer associated with a configure request.
   */
  void cancelPendingConfigureRequestTimer();

  /**
   * Sets the timer handle used to time out an active flush request for this
   * sensor.
   *
   * @param handle Timer handle for the current flush request.
   */
  void setFlushRequestTimerHandle(TimerHandle handle) {
    mFlushRequestTimerHandle = handle;
  }

  /**
   * Sets the timer handle used to time out an active configure request for this
   * sensor.
   *
   * @param handle Timer handle for the current configure request.
   */
  void setConfigureRequestTimerHandle(TimerHandle handle) {
    mConfigureRequestTimerHandle = handle;
  }

  /**
   * Sets whether a flush request is pending or not.
   *
   * @param pending bool indicating whether a flush is pending.
   */
  void setFlushRequestPending(bool pending) {
    mFlushRequestPending = pending;
  }

  /**
   * @return true if a flush is pending.
   */
  bool isFlushRequestPending() const {
    return mFlushRequestPending;
  }

  /**
   * @return Pointer to this sensor's last data event. It returns a nullptr if
   *         the sensor doesn't provide it.
   */
  ChreSensorData *getLastEvent() const {
    return mLastEventValid ? mLastEvent : nullptr;
  }

  /**
   * Extracts the last sample from the supplied event to the sensor's last event
   * memory and marks last event valid. This method must be invoked within the
   * CHRE thread before the event containing the sensor data is delivered to
   * nanoapps.
   *
   * @param event The pointer to the event to update from. If nullptr, the last
   *      event is marked invalid.
   */
  void setLastEvent(ChreSensorData *event);

  /**
   * Marks the last event invalid.
   */
  void clearLastEvent() {
    mLastEventValid = false;
  }

  /**
   * Gets the current status of this sensor in the CHRE API format.
   *
   * @param status A non-null pointer to chreSensorSamplingStatus to populate
   * @return true if the sampling status has been successfully obtained.
   */
  bool getSamplingStatus(struct chreSensorSamplingStatus *status) const
      CHRE_EXCLUDES(mSamplingStatusMutex);

  /**
   * Sets the current status of this sensor in the CHRE API format.
   *
   * Note: This method is called on a thread other than the main event loop.
   *
   * @param status The current sampling status.
   */
  void setSamplingStatus(const struct chreSensorSamplingStatus &status)
      CHRE_EXCLUDES(mSamplingStatusMutex);

  const char *getSensorTypeName() const {
    return SensorTypeHelpers::getSensorTypeName(getSensorType());
  }

  /**
   * @return The timestamp of the last sample received for this sensor.
   */
  uint64_t getLastSampleTimestamp() const {
    return mLastSampleTimestamp;
  }

  /**
   * Sets the timestamp of the last sample received for this sensor.
   *
   * @param timestamp The timestamp of the last sample.
   */
  void setLastSampleTimestamp(uint64_t timestamp) {
    mLastSampleTimestamp = timestamp;
  }

#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
  /**
   * A wrapper for a SensorRequest that also contains a cookie, state, and
   * intent.
   */
  struct SensorRequestWithCookie {
    SensorRequestWithCookie(SensorRequest requestInput, const void *cookieInput)
        : request(requestInput),
          cookie(cookieInput),
          state(SensorAsyncRequestState::Pending),
          action(SensorRequestAction::Add) {}

    //! The requested parameters for this modification.
    SensorRequest request;
    //! An opaque cookie provided by the nanoapp.
    const void *cookie;
    //! The processing state of this request.
    SensorAsyncRequestState state;
    //! The sensor's previous aggregated maximal request before this
    //! modification.
    Optional<SensorRequest> prevSensorMaximalRequest;
    //! The nanoapp's previous request before this modification (used for update
    //! rollbacks).
    Optional<SensorRequest> prevNanoappRequest;
    //! The intent of this modification.
    SensorRequestAction action;
  };

  /**
   * Marks the front pending request as in-flight.
   *
   * @param prevRequest The previous sensor request to roll back if needed.
   * @param action The action intent of this request.
   * @param prevNanoappRequest The previous nanoapp request if this is an
   * update.
   */
  void markNextRequestInFlight(
      const SensorRequest &prevRequest, SensorRequestAction action,
      const Optional<SensorRequest> &prevNanoappRequest =
          Optional<SensorRequest>());

  /**
   * @return A pointer to the in-flight request, or nullptr if there is none.
   */
  const SensorRequestWithCookie *getInFlightRequest() const {
    return (!mPendingSensorRequests.empty() &&
            mPendingSensorRequests.front().state ==
                SensorAsyncRequestState::InFlight)
               ? &mPendingSensorRequests.front()
               : nullptr;
  }

  /**
   * @return true if there is an in-flight asynchronous configuration request.
   */
  bool isRequestInFlight() const {
    return !mPendingSensorRequests.empty() &&
           mPendingSensorRequests.front().state ==
               SensorAsyncRequestState::InFlight;
  }

  bool addSensorRequest(SensorRequest request, const void *cookie) {
    if (!mPendingSensorRequests.emplace_back(std::move(request), cookie)) {
      LOG_OOM();
      return false;
    }
    return true;
  }

  /**
   * @return true if there are pending asynchronous sensor requests in the
   * queue.
   */
  bool hasPendingRequests() const {
    return !mPendingSensorRequests.empty();
  }

  /**
   * @return The next pending request.
   */
  SensorRequestWithCookie getNextPendingRequest();

  /**
   * Pops the next pending request from the queue.
   */
  void popNextPendingRequest();
#endif

 private:
  size_t getLastEventSize() {
    return SensorTypeHelpers::getLastEventSize(getSensorType());
  }

  void moveFrom(Sensor &other);

  //! Mutex used to lock setting / getting the sampling status information for
  //! sensors. Share it among all sensors since nanoapps can only request a
  //! single sensor status at a time.
  static Mutex mSamplingStatusMutex;

  //! The latest sampling status provided by the sensor.
  struct chreSensorSamplingStatus mSamplingStatus
      CHRE_GUARDED_BY(mSamplingStatusMutex) = {};

  //! Set to true only when this sensor is currently active and we have a copy
  //! of the most recent event in lastEvent.
  bool mLastEventValid = false;

  //! The most recent event received for this sensor. Only enough memory is
  //! allocated to store the sensor data for this particular sensor (a.k.a.
  //! don't attempt to use other fields in this union).
  ChreSensorData *mLastEvent = nullptr;

  //! The multiplexer for all requests for this sensor.
  SensorRequestMultiplexer mSensorRequests;

  //! The timeout timer handle for the current flush request.
  TimerHandle mFlushRequestTimerHandle = CHRE_TIMER_INVALID;

  //! The timeout timer handle for the current configure request.
  TimerHandle mConfigureRequestTimerHandle = CHRE_TIMER_INVALID;

  //! True if a flush request is pending for this sensor.
  AtomicBool mFlushRequestPending;

  //! The timestamp of the last sample received.
  uint64_t mLastSampleTimestamp = 0;

#if CHRE_ASYNC_SENSOR_CONFIG_ENABLED
  //! A queue of sensor requests that are awaiting to be applied asynchronously.
  DynamicVector<SensorRequestWithCookie> mPendingSensorRequests;
#endif
};

}  // namespace chre

#endif  // CHRE_CORE_SENSOR_H_
