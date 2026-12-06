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

#ifndef CHRE_CORE_EVENT_LOOP_MANAGER_H_
#define CHRE_CORE_EVENT_LOOP_MANAGER_H_

#include "chre/core/audio_request_manager.h"
#include "chre/core/ble_request_manager.h"
#include "chre/core/ble_socket_manager.h"
#include "chre/core/chre_message_hub_manager.h"
#include "chre/core/data_flow_manager.h"
#include "chre/core/debug_dump_manager.h"
#include "chre/core/event_loop.h"
#include "chre/core/gnss_manager.h"
#include "chre/core/host_comms_manager.h"
#include "chre/core/host_endpoint_manager.h"
#include "chre/core/host_message_hub_manager.h"
#include "chre/core/sensor_request_manager.h"
#include "chre/core/settings.h"
#include "chre/core/shared_data_region_manager.h"
#include "chre/core/system_health_monitor.h"
#include "chre/core/telemetry_manager.h"
#include "chre/core/timer_pool.h"
#include "chre/core/wakeup_stats_manager.h"
#include "chre/core/wifi_request_manager.h"
#include "chre/core/wwan_request_manager.h"
#include "chre/platform/assert.h"
#include "chre/platform/atomic.h"
#include "chre/platform/fatal_error.h"
#include "chre/platform/memory_manager.h"
#include "chre/platform/mutex.h"
#include "chre/platform/system_time.h"
#include "chre/util/always_false.h"
#include "chre/util/fixed_size_vector.h"
#include "chre/util/lock_guard.h"
#include "chre/util/non_copyable.h"
#include "chre/util/singleton.h"
#include "chre/util/system/system_callback_type.h"
#include "chre/util/unique_ptr.h"
#include "chre/util/unlock_guard.h"
#include "chre_api/chre/event.h"
#include "pw_span/span.h"

#include <cstddef>

namespace chre {

template <typename T>
using TypedSystemEventCallbackFunction = void(SystemCallbackType type,
                                              UniquePtr<T> &&data);

/**
 * Returns the smallest number of bits needed to represent the given value.
 *
 * @param x The value to calculate the bit width for.
 * @return The bit width of x.
 */
inline constexpr size_t bit_width(size_t x) {
  size_t width = 0;
  while (x > 0) {
    width++;
    x >>= 1;
  }
  return width;
}

// These Manager classes are forward declared because not every platform will
// support their implementation. If a platform does support their
// implementation, it must enable the corresponding build flag and pass in a
// non-null value to the EventLoopManager constructor.
class BleSocketManager;
class GnssManager;
class WifiRequestManager;
class WwanRequestManager;
class ChreMessageHubManager;
class HostMessageHubManager;
class DataFlowManager;
class SharedDataRegionManager;

/**
 * A class that keeps track of all event loops in the system. This class
 * represents the top-level object in CHRE, providing a centralized access point
 * to the components that implement CHRE.
 *
 * NOTE: The platform implementation must perform initialization of this object
 * and its dependencies in this order:
 *
 *  1. SystemTime::init()
 *  2. Construct the *Manager objects accepted in the EventLoopManager
 *     constructor.
 *  3. EventLoopManagerSingleton::init()
 *  4. Start the thread that will run the EventLoop
 *
 * After this point, it is safe for other threads to access CHRE, e.g. incoming
 * requests from the host can be posted to the EventLoop. Then within the CHRE
 * thread:
 *
 *  5. EventLoopManager::lateInit() (this typically involves blocking on
 *     readiness of other subsystems as part of PAL initialization)
 *  6. loadStaticNanoapps()
 *  7. EventLoopManagerSingleton::get()->getEventLoop().run()
 *
 * Platforms may also perform additional platform-specific initialization steps
 * at any point along the way as needed.
 */
class EventLoopManager : public NonCopyable {
 public:
  EventLoopManager(pw::span<EventLoop> eventLoops,
                   BleSocketManager *bleSocketManager, GnssManager *gnssManager,
                   WifiRequestManager *wifiRequestManager,
                   WwanRequestManager *wwanRequestManager,
                   ChreMessageHubManager *chreMessageHubManager,
                   HostMessageHubManager *hostMessageHubManager,
                   SharedDataRegionManager *sharedDataRegionManager,
                   DataFlowManager *dataFlowManager)
      : mInitTimeNs(SystemTime::getMonotonicTime().toRawNanoseconds()),
        mEventLoops(checkEventLoops(eventLoops)),
        mBleSocketManager(bleSocketManager),
        mGnssManager(gnssManager),
        mWifiRequestManager(wifiRequestManager),
        mWwanRequestManager(wwanRequestManager),
        mChreMessageHubManager(chreMessageHubManager),
        mHostMessageHubManager(hostMessageHubManager),
        mSharedDataRegionManager(sharedDataRegionManager),
        mDataFlowManager(dataFlowManager) {
    CHRE_ASSERT(mEventLoops.size() <=
                NanoappInstanceId::kMaxEventLoopIndex + 1);
#ifdef CHRE_BLE_SOCKET_SUPPORT_ENABLED
    CHRE_ASSERT(mBleSocketManager != nullptr);
#endif  // CHRE_BLE_SOCKET_SUPPORT_ENABLED
#ifdef CHRE_GNSS_SUPPORT_ENABLED
    CHRE_ASSERT(mGnssManager != nullptr);
#endif  // CHRE_GNSS_SUPPORT_ENABLED
#ifdef CHRE_WIFI_SUPPORT_ENABLED
    CHRE_ASSERT(mWifiRequestManager != nullptr);
#endif  // CHRE_WIFI_SUPPORT_ENABLED
#ifdef CHRE_WWAN_SUPPORT_ENABLED
    CHRE_ASSERT(mWwanRequestManager != nullptr);
#endif  // CHRE_WWAN_SUPPORT_ENABLED
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
    CHRE_ASSERT(mChreMessageHubManager != nullptr);
    CHRE_ASSERT(mHostMessageHubManager != nullptr);
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
    CHRE_ASSERT(mSharedDataRegionManager != nullptr);
    CHRE_ASSERT(mDataFlowManager != nullptr);
#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED
  }

  /**
   * Validates that a CHRE API is invoked from a valid nanoapp context and
   * returns a pointer to the currently executing nanoapp. This should be
   * called by most CHRE API methods that require accessing details about the
   * event loop or the nanoapp itself. If the current event loop or nanoapp are
   * null, this is an assertion error.
   *
   * @param functionName The name of the CHRE API. This should be __func__.
   * @param eventLoop Optional output parameter, which will be populated with
   *        the EventLoop that is currently executing if this function is
   *        successful
   * @return A pointer to the currently executing nanoapp or null if outside
   *         the context of a nanoapp.
   */
  static Nanoapp *validateChreApiCall(const char *functionName);

  /**
   * Validates that the current thread is running the event loop for the given
   * nanoapp and returns true if so.
   *
   * @param appId ID of the nanoapp to validate the context of
   * @return true if the current thread is running the event loop for the given
   *         nanoapp; false otherwise
   */
  static bool inEventLoopForNanoapp(uint64_t appId);

  /**
   * Returns a pointer to the EventLoop that manages the nanoapp with the given
   * app ID.
   *
   * @param appId The app ID of the nanoapp to search for.
   * @return A pointer to the EventLoop that manages the nanoapp, or nullptr if
   *         no such nanoapp is found.
   */
  EventLoop *getEventLoopByAppId(uint64_t appId);

  /**
   * Returns a pointer to the EventLoop that manages the nanoapp with the given
   * instance ID.
   *
   * @param nanoappInstanceId The instance ID of the nanoapp to search for.
   * @return A pointer to the EventLoop that manages the nanoapp, or nullptr if
   *         no such nanoapp is found.
   */
  EventLoop *getEventLoopByInstanceId(uint16_t instanceId);

  /**
   * Posts an event to a nanoapp that is currently running (or all nanoapps if
   * the target instance ID is kBroadcastInstanceId). A senderInstanceId cannot
   * be provided to this method because it must only be used to post events
   * sent by the system. If the event fails to post and the event loop thread is
   * running, this is considered a fatal error. If the thread is not running
   * (e.g. CHRE is shutting down), the event is silently dropped and the free
   * callback is invoked prior to returning (if not null).
   *
   * Safe to call from any thread.
   *
   * @param eventType Event type identifier, which implies the type of eventData
   * @param eventData The data being posted
   * @param freeCallback Function to invoke to when the event has been processed
   *        by all recipients; this must be safe to call immediately, to handle
   *        the case where CHRE is shutting down
   * @param targetInstanceId The instance ID of the destination of this event
   * @param targetGroupMask Mask used to limit the recipients that are
   *        registered to receive this event
   *
   * @see postLowPriorityEventOrFree
   */
  void postEventOrDie(uint16_t eventType, void *eventData,
                      chreEventCompleteFunction *freeCallback,
                      uint16_t targetInstanceId = kBroadcastInstanceId,
                      uint16_t targetGroupMask = kDefaultTargetGroupMask);

  /**
   * Posts an event for processing by the system from within the context of the
   * CHRE thread. Uses the same underlying event queue as is used for nanoapp
   * events, but gives the ability to provide an additional data pointer. If the
   * event loop is running and the system event can't be posted (i.e. queue is
   * full), then a fatal error is raised.
   *
   * Safe to call from any thread.
   *
   * @param eventType Event type identifier, which is forwarded to the callback
   * @param eventData Arbitrary data to pass to the callback
   * @param callback Function to invoke from the context of the CHRE thread
   * @param extraData Additional arbitrary data to provide to the callback
   * @param eventLoop An optional pointer to specify the event loop to post to.
   * If null, the event will be posted on the default event loop.
   *
   * @return true if successfully posted; false ONLY IF the CHRE event loop is
   *         shutting down and not accepting any new events - in this case,
   *         the callback will not be invoked and any allocated memory must be
   *         cleaned up
   *
   * @see postEventOrDie
   * @see deferCallback
   *
   * TODO(b/435246073): Avoid default override by requiring caller to specify
   * the eventLoop argument.
   */
  bool postSystemEvent(uint16_t eventType, void *eventData,
                       SystemEventCallbackFunction *callback, void *extraData,
                       EventLoop *eventLoop = nullptr);

  /**
   * Posts an event to a nanoapp that is currently running (or all nanoapps if
   * the target instance ID is kBroadcastInstanceId). If the event fails to
   * post, freeCallback is invoked prior to returning (if not null).
   *
   * Safe to call from any thread.
   *
   * @param eventType Event type identifier, which implies the type of eventData
   * @param eventData The data being posted
   * @param freeCallback Function to invoke to when the event has been processed
   *        by all recipients; this must be safe to call immediately, to handle
   *        the case where CHRE is shutting down
   * @param senderInstanceId The instance ID of the sender of this event
   * @param targetInstanceId The instance ID of the destination of this event
   * @param targetGroupMask Mask used to limit the recipients that are
   *        registered to receive this event
   *
   * @return true if the event was successfully added to the queue.
   *
   * @see chreSendEvent
   */
  bool postLowPriorityEventOrFree(
      uint16_t eventType, void *eventData,
      chreEventCompleteFunction *freeCallback,
      uint16_t senderInstanceId = kSystemInstanceId,
      uint16_t targetInstanceId = kBroadcastInstanceId,
      uint16_t targetGroupMask = kDefaultTargetGroupMask);

  /**
   * Posts an event to a nanoapp that is currently running (or all nanoapps if
   * the target instance ID is kBroadcastInstanceId). If the event fails to
   * post, freeCallback is invoked prior to returning (if not null).
   *
   * Safe to call from any thread.
   *
   * @param eventType Event type identifier, which implies the type of eventData
   * @param eventData The data being posted
   * @param freeCallback Function to invoke to when the event has been processed
   *        by all recipients; this must be safe to call immediately, to handle
   *        the case where CHRE is shutting down
   * @param isLowPriority true if the event is low priority
   * @param senderInstanceId The instance ID of the sender of this event
   * @param targetInstanceId The instance ID of the destination of this event
   * @param targetGroupMask Mask used to limit the recipients that are
   *        registered to receive this event
   *
   * @return true if the event was successfully added to the queue.
   *
   * @see chreSendEvent
   */
  bool postEvent(uint16_t eventType, void *eventData,
                 chreEventCompleteFunction *freeCallback, bool isLowPriority,
                 uint16_t senderInstanceId = kSystemInstanceId,
                 uint16_t targetInstanceId = kBroadcastInstanceId,
                 uint16_t targetGroupMask = kDefaultTargetGroupMask);

  /**
   * Leverages the event queue mechanism to schedule a CHRE system callback to
   * be invoked at some point in the future from within the context of the
   * "main" EventLoop. Which EventLoop is considered to be the "main" one is
   * currently not specified, but it is required to be exactly one EventLoop
   * that does not change at runtime.
   *
   * This function is safe to call from any thread.
   *
   * @param type An identifier for the callback, which is passed through to the
   *        callback as a uint16_t, and can also be useful for debugging
   * @param data Arbitrary data to provide to the callback
   * @param callback Function to invoke from within the main CHRE thread
   * @param extraData Additional arbitrary data to provide to the callback
   * @param eventLoop An optional pointer to specify the event loop to post to.
   * If null, the event will be posted on the default event loop.
   * @return If true, the callback was deferred successfully; false otherwise.
   */
  bool deferCallback(SystemCallbackType type, void *data,
                     SystemEventCallbackFunction *callback,
                     void *extraData = nullptr,
                     EventLoop *eventLoop = nullptr) {
    return postSystemEvent(static_cast<uint16_t>(type), data, callback,
                           extraData, eventLoop);
  }

  /**
   * Alternative version of deferCallback which accepts a UniquePtr for the data
   * passed to the callback. This overload helps ensure that type continuity is
   * maintained with the callback, and also helps to ensure that the memory is
   * not leaked, including when CHRE is shutting down.
   *
   * Safe to call from any thread.
   *
   * @param type An identifier for the callback, which is passed through as
   *        uint16_t, and can also be useful for debugging
   * @param data Pointer to arbitrary data to provide to the callback
   * @param callback Function to invoke from within the main CHRE thread
   * @param eventLoop An optional pointer to specify the event loop to post to.
   * If null, the event will be posted on the default event loop.
   * @return If true, the callback was deferred successfully; false otherwise.
   */
  template <typename T>
  bool deferCallback(SystemCallbackType type, UniquePtr<T> &&data,
                     TypedSystemEventCallbackFunction<T> *callback,
                     EventLoop *eventLoop = nullptr) {
    auto outerCallback = [](uint16_t callbackType, void *eventData,
                            void *extraData) {
      // Re-wrap eventData in UniquePtr so its destructor will get called and
      // the memory will be freed once we leave this scope
      UniquePtr<T> dataWrapped = UniquePtr<T>(static_cast<T *>(eventData));
      auto *innerCallback =
          reinterpret_cast<TypedSystemEventCallbackFunction<T> *>(extraData);
      innerCallback(static_cast<SystemCallbackType>(callbackType),
                    std::move(dataWrapped));
    };
    // Pass the "inner" callback (the caller's callback) through to the "outer"
    // callback using the extraData parameter. Note that we're leveraging the
    // C++11 ability to cast a function pointer to void*
    bool status =
        postSystemEvent(static_cast<uint16_t>(type), data.get(), outerCallback,
                        reinterpret_cast<void *>(callback), eventLoop);
    if (status) {
      data.release();
    }
    return status;
  }

  //! Override that allows passing a lambda for the callback
  template <typename T, typename LambdaT>
  bool deferCallback(SystemCallbackType type, UniquePtr<T> &&data,
                     LambdaT callback, EventLoop *eventLoop = nullptr) {
    return deferCallback(
        type, std::move(data),
        static_cast<TypedSystemEventCallbackFunction<T> *>(callback),
        eventLoop);
  }

  //! Disallows passing a null callback, as we don't include a null check in the
  //! outer callback to reduce code size. Note that this doesn't prevent the
  //! caller from passing a variable which is set to nullptr at runtime, but
  //! generally the callback is always known at compile time.
  template <typename T>
  void deferCallback(SystemCallbackType /*type*/, UniquePtr<T> && /*data*/,
                     std::nullptr_t /*callback*/) {
    static_assert(AlwaysFalse<T>::value,
                  "deferCallback(SystemCallbackType, UniquePtr<T>, nullptr) is "
                  "not allowed");
  }

  /**
   * Deallocates an event from the event pool.
   *
   * @param event The event to deallocate
   */
  void deallocateEvent(Event *event) {
    mEventPool.deallocate(event);
  }

  /**
   * @return true if there is an event pending to be processed.
   */
  bool isEventPending();

  /**
   * Schedules a CHRE system callback to be invoked at some point in the future
   * after a specified amount of time, in the context of the "main" CHRE
   * EventLoop.
   *
   * This function is safe to call from any thread.
   *
   * @param type An identifier for the callback, which is passed through to the
   *        callback as a uint16_t, and can also be useful for debugging
   * @param data Arbitrary data to provide to the callback
   * @param callback Function to invoke from within the main CHRE event loop -
   *        note that extraData is always passed back as nullptr
   * @param delay The delay to postpone posting the event
   * @param index An optional parameter to specify the index of the event loop
   * to post to.
   * @param eventLoop An optional pointer to specify the event loop to schedule
   * the callback. If null, the timer will be scheduled on the default event
   * loop.
   * @return TimerHandle of the requested timer.
   *
   * @see deferCallback
   */
  TimerHandle setDelayedCallback(SystemCallbackType type, void *data,
                                 SystemEventCallbackFunction *callback,
                                 Nanoseconds delay,
                                 EventLoop *eventLoop = nullptr) {
    if (eventLoop == nullptr) {
      eventLoop = &getEventLoop();
    }
    return getTimerPool().setSystemTimer(delay, callback, type, data,
                                         eventLoop);
  }

  /**
   * Cancels a delayed callback previously scheduled by setDelayedCallback.
   *
   * This function is safe to call from any thread.
   *
   * @param timerHandle The TimerHandle returned by setDelayedCallback
   * @param index An optional parameter to specify the index of the event loop
   * to cancel delayed callback for.
   *
   * @return true if the callback was successfully cancelled
   */
  bool cancelDelayedCallback(TimerHandle timerHandle) {
    return getTimerPool().cancelSystemTimer(timerHandle);
  }

  /**
   * Returns a guaranteed unique instance identifier to associate with a newly
   * constructed nanoapp.
   *
   * @return a unique instance ID
   */
  uint16_t getNextInstanceId();

#ifdef CHRE_AUDIO_SUPPORT_ENABLED
  /**
   * @return A reference to the audio request manager. This allows interacting
   *         with the audio subsystem and manages requests from various
   *         nanoapps.
   */
  AudioRequestManager &getAudioRequestManager() {
    return mAudioRequestManager;
  }
#endif  // CHRE_AUDIO_SUPPORT_ENABLED

#ifdef CHRE_BLE_SUPPORT_ENABLED
  /**
   * @return A reference to the ble request manager. This allows interacting
   *         with the ble subsystem and manages requests from various
   *         nanoapps.
   */
  BleRequestManager &getBleRequestManager() {
    return mBleRequestManager;
  }
#endif  // CHRE_BLE_SUPPORT_ENABLED

  /**
   * @return A reference to the BLE socket manager. This allows interacting
   *         with the BLE socket subsystem and manages requests from various
   *         nanoapps.
   */
  BleSocketManager &getBleSocketManager() {
    return *mBleSocketManager;
  }

  /**
   * @return The default event loop managed by this event loop manager.
   */
  EventLoop &getEventLoop() {
    return mEventLoops[0];
  }

  /**
   * Returns the "next" event loop after the provided event loop based on the
   * EventLoopManager's internal storage of event loops. This can be useful if
   * the user wishes to operate for each event loop in a round-robin way given
   * the default event loop as a starting point.
   *
   * @param current The current event loop.
   * @return The "next" event loop in the internal event loop list.
   */
  EventLoop *getNextEventLoop(EventLoop *current) {
    for (size_t i = 0; i < mEventLoops.size(); ++i) {
      if (&mEventLoops[i] == current && i < mEventLoops.size() - 1) {
        return &mEventLoops[i + 1];
      }
    }
    return nullptr;
  }

  /**
   * @return A reference to the GNSS request manager. This allows interacting
   *         with the platform GNSS subsystem and manages requests from various
   *         nanoapps.
   */
  GnssManager &getGnssManager() {
    return *mGnssManager;
  }

  /**
   * @return A reference to the host communications manager that enables
   *         transferring arbitrary data between the host processor and CHRE.
   */
  HostCommsManager &getHostCommsManager() {
    return mHostCommsManager;
  }

  HostEndpointManager &getHostEndpointManager() {
    return mHostEndpointManager;
  }

#ifdef CHRE_SENSORS_SUPPORT_ENABLED
  /**
   * @return Returns a reference to the sensor request manager. This allows
   *         interacting with the platform sensors and managing requests from
   *         various nanoapps.
   */
  SensorRequestManager &getSensorRequestManager() {
    return mSensorRequestManager;
  }
#endif  // CHRE_SENSORS_SUPPORT_ENABLED

  /**
   * @return Returns a reference to the wifi request manager. This allows
   *         interacting with the platform wifi subsystem and manages the
   *         requests from various nanoapps.
   */
  WifiRequestManager &getWifiRequestManager() {
    return *mWifiRequestManager;
  }

  /**
   * @return A reference to the WWAN request manager. This allows interacting
   *         with the platform WWAN subsystem and manages requests from various
   *         nanoapps.
   */
  WwanRequestManager &getWwanRequestManager() {
    return *mWwanRequestManager;
  }

  /**
   * @return A reference to the wakeup stats manager.
   */
  WakeupStatsManager &getWakeupStatsManager() {
    return mWakeupStatsManager;
  }

  /**
   * @return A reference to the memory manager. This allows central control of
   *         the heap space allocated by nanoapps.
   */
  MemoryManager &getMemoryManager() {
    return mMemoryManager;
  }

  /**
   * @return A reference to the debug dump manager. This allows central control
   *         of the debug dump process.
   */
  DebugDumpManager &getDebugDumpManager() {
    return mDebugDumpManager;
  }

#ifdef CHRE_TELEMETRY_SUPPORT_ENABLED
  /**
   * @return A reference to the telemetry manager.
   */
  TelemetryManager &getTelemetryManager() {
    return mTelemetryManager;
  }
#endif  // CHRE_TELEMETRY_SUPPORT_ENABLED

  /**
   * @return A reference to the setting manager.
   */
  SettingManager &getSettingManager() {
    return mSettingManager;
  }

  SystemHealthMonitor &getSystemHealthMonitor() {
    return mSystemHealthMonitor;
  }

  ChreMessageHubManager &getChreMessageHubManager() {
    return *mChreMessageHubManager;
  }

  HostMessageHubManager &getHostMessageHubManager() {
    return *mHostMessageHubManager;
  }

  SharedDataRegionManager &getSharedDataRegionManager() {
    return *mSharedDataRegionManager;
  }

  DataFlowManager &getDataFlowManager() {
    return *mDataFlowManager;
  }

  /**
   * @return The global timer pool.
   */
  TimerPool &getTimerPool() {
    return mTimerPool;
  }

  /**
   * @return The global power control manager.
   */
  PowerControlManager &getPowerControlManager() {
    return mPowerControlManager;
  }

  /**
   * @return The initial time at which this EventLoopManager was constructed, in
   * nanoseconds.
   */
  uint64_t getInitTimeNs() const {
    return mInitTimeNs;
  }

  /**
   * Performs second-stage initialization of things that are not necessarily
   * required at construction time but need to be completed prior to executing
   * any nanoapps.
   */
  void lateInit();

  /**
   * An internal representation of a nanoapp's instance ID, incorporating the
   * event loop index.
   *
   * This struct is used to pack both the nanoapp's unique instance ID and the
   * index of the EventLoop it belongs to into a single uint16_t. This allows
   * for efficient routing of events to the correct EventLoop and nanoapp.
   *
   * The instanceId field uniquely identifies a nanoapp within its EventLoop.
   * The eventLoopIndex field identifies which EventLoop the nanoapp is
   * associated with in a multi-threaded CHRE environment.
   */
  struct NanoappInstanceId {
    static constexpr size_t kEventLoopIndexBits =
        chre::bit_width(static_cast<unsigned int>(CHRE_MAX_EVENT_LOOPS - 1));
    static constexpr size_t kInstanceIdBits = 16 - kEventLoopIndexBits;
    static constexpr uint16_t kMaxPureInstanceId =
        (kInstanceIdBits == 16) ? 0xFFFF : (1 << kInstanceIdBits) - 1;
    static constexpr uint16_t kMaxEventLoopIndex =
        (kEventLoopIndexBits == 0) ? 0 : (1 << kEventLoopIndexBits) - 1;

    uint16_t instanceIdAndEventLoopIndex;

    uint16_t getInstanceId() const {
      return instanceIdAndEventLoopIndex & kMaxPureInstanceId;
    }

    void setInstanceId(uint16_t id) {
      CHRE_ASSERT(id <= kMaxPureInstanceId);
      instanceIdAndEventLoopIndex = static_cast<uint16_t>(
          (instanceIdAndEventLoopIndex & ~kMaxPureInstanceId) |
          (id & kMaxPureInstanceId));
    }

    uint16_t getEventLoopIndex() const {
      if constexpr (kEventLoopIndexBits == 0) {
        return 0;
      } else {
        return instanceIdAndEventLoopIndex >> kInstanceIdBits;
      }
    }

    void setEventLoopIndex(uint16_t index) {
      CHRE_ASSERT(index <= kMaxEventLoopIndex);
      if constexpr (kEventLoopIndexBits > 0) {
        instanceIdAndEventLoopIndex = static_cast<uint16_t>(
            (instanceIdAndEventLoopIndex & kMaxPureInstanceId) |
            (index << kInstanceIdBits));
      }
    }
  };

  /**
   * @return The global API mutex used to synchronizes resources for CHRE API
   * calls from multiple threads, or no-op if multi-threading is not enabled.
   */
  MultiThreadingApiMutex *getGlobalApiMutex() {
    return &mGlobalApiMutex;
  }

  /**
   * @return The BLE capabilities. This function must be called with the global
   * API mutex locked.
   */
  uint32_t getBleCapabilitiesLocked();

  /**
   * Same as chreBleGetFilterCapabilities, but must be called with the global API
   * mutex locked.
   *
   * @return The BLE filter capabilities.
   */
  uint32_t getBleFilterCapabilitiesLocked();

  /**
   * Same as chreWifiGetCapabilities, but must be called with the global API
   * mutex locked.
   *
   * @return The WiFi capabilities.
   */
  uint32_t getWifiCapabilitiesLocked();

  /**
   * Same as chreGnssGetCapabilities, but must be called with the global API
   * mutex locked.
   *
   * @return The GNSS capabilities.
   */
  uint32_t getGnssCapabilitiesLocked();

  /**
   * Same as chreWwanGetCapabilities, but must be called with the global API
   * mutex locked.
   *
   * @return The WWAN capabilities.
   */
  uint32_t getWwanCapabilitiesLocked();

  /**
   * Iterates through all nanoapps in all event loops and calls the provided
   * function for each nanoapp's endpoint.
   *
   * @param function The function to call for each endpoint. Return true to stop
   *     iteration.
   */
  void onMatchingNanoappEndpoint(
      const pw::Function<bool(const message::EndpointInfo &)> &function);

  /**
   * Gets the endpoint info for a given endpoint ID by searching through all
   * event loops.
   *
   * @param endpointId The endpoint ID to search for.
   * @return The endpoint info if found, otherwise std::nullopt.
   */
  std::optional<message::EndpointInfo> getEndpointInfo(
      message::EndpointId endpointId);

  /**
   * Checks if a nanoapp has a legacy RPC service.
   *
   * @param nanoappId The app ID of the nanoapp.
   * @param serviceId The service ID to check for.
   * @return true if the nanoapp has the service, false otherwise.
   */
  bool doesNanoappHaveLegacyService(uint64_t nanoappId, uint64_t serviceId);

  /**
   * Iterates through all nanoapps in all event loops and calls the provided
   * function for each nanoapp's service.
   *
   * @param function The function to call for each service. Return true to stop
   *     iteration.
   */
  void onMatchingNanoappService(
      const pw::Function<bool(const message::EndpointInfo &,
                              const message::ServiceInfo &)> &function);

 private:
  /**
   * Posts an event to a specific event loop.
   *
   * @param loop The EventLoop to post the event to.
   * @param event The event to post. The ownership of the event is transferred
   *        to the event loop if successfully posted.
   * @param isLowPriority true if the event is low priority, false otherwise.
   *
   * @return true if the event was successfully added to the queue of the
   *         specified event loop, false otherwise.
   */
  bool postEventToLoop(EventLoop &loop, Event *event, bool isLowPriority);

  /**
   * Static function to check the event loop argument.
   */
  static pw::span<EventLoop> checkEventLoops(pw::span<EventLoop> eventLoops) {
#ifdef CHRE_MULTI_THREADING_ENABLED
    CHRE_ASSERT(eventLoops.size() > 0);
#else
    CHRE_ASSERT(eventLoops.size() == 1);
#endif  // CHRE_MULTI_THREADING_ENABLED
    return eventLoops;
  }

  //! The initial timestamp in nanoseconds when this object was constructed.
  const uint64_t mInitTimeNs;

  //! The global timer pool used schedule timed events.
  //! Note: the TimerPool must be initialized first to allow any other members
  //! of the EventLoopManager to access it during initialization.
  TimerPool mTimerPool;

#ifdef CHRE_STATIC_EVENT_LOOP
  //! The maximum number of events that can be active in the system.
  static constexpr size_t kMaxEventCount = CHRE_MAX_EVENT_COUNT;

  //! The memory pool to allocate incoming events from.
  SynchronizedMemoryPool<Event, kMaxEventCount> mEventPool;

#else
  //! The maximum number of event that can be stored in a block in mEventPool.
  static constexpr size_t kEventPerBlock = CHRE_EVENT_PER_BLOCK;

  //! The maximum number of event blocks that mEventPool can hold.
  static constexpr size_t kMaxEventBlock = CHRE_MAX_EVENT_BLOCKS;

  //! The memory pool to allocate incoming events from.
  SynchronizedExpandableMemoryPool<Event, kEventPerBlock, kMaxEventBlock>
      mEventPool;
#endif

  //! The event loops managed by this event loop manager.
  pw::span<EventLoop> mEventLoops;

#ifdef CHRE_AUDIO_SUPPORT_ENABLED
  //! The audio request manager handles requests for all nanoapps and manages
  //! the state of the audio subsystem that the runtime subscribes to.
  AudioRequestManager mAudioRequestManager;
#endif

#ifdef CHRE_BLE_SUPPORT_ENABLED
  //! The BLE request manager handles requests for all nanoapps and manages
  //! the state of the BLE subsystem that the runtime subscribes to.
  BleRequestManager mBleRequestManager;
#endif  // CHRE_BLE_SUPPORT_ENABLED

  //! The BLE socket manager tracks offloaded sockets and handles sending
  //! packets between nanoapps and offloaded sockets.
  BleSocketManager *mBleSocketManager = nullptr;

  //! The GnssManager that handles requests for all nanoapps. This manages the
  //! state of the GNSS subsystem that the runtime subscribes to.
  GnssManager *mGnssManager = nullptr;

  //! Handles communications with the host processor.
  HostCommsManager mHostCommsManager;

  //! Central manager for host wakeup attribution.
  WakeupStatsManager mWakeupStatsManager;

  HostEndpointManager mHostEndpointManager;

  SystemHealthMonitor mSystemHealthMonitor;

#ifdef CHRE_SENSORS_SUPPORT_ENABLED
  //! The SensorRequestManager that handles requests for all nanoapps. This
  //! manages the state of all sensors that runtime subscribes to.
  SensorRequestManager mSensorRequestManager;
#endif  // CHRE_SENSORS_SUPPORT_ENABLED

  //! The WifiRequestManager that handles requests for nanoapps. This manages
  //! the state of the wifi subsystem that the runtime subscribes to.
  WifiRequestManager *mWifiRequestManager = nullptr;

  //! The WwanRequestManager that handles requests for nanoapps. This manages
  //! the state of the WWAN subsystem that the runtime subscribes to.
  WwanRequestManager *mWwanRequestManager = nullptr;

  //! The MemoryManager that handles malloc/free call from nanoapps and also
  //! controls upper limits on the heap allocation amount.
  MemoryManager mMemoryManager;

  //! The DebugDumpManager that handles the debug dump process.
  DebugDumpManager mDebugDumpManager;

#ifdef CHRE_TELEMETRY_SUPPORT_ENABLED
  //! The TelemetryManager that handles metric collection/reporting.
  TelemetryManager mTelemetryManager;
#endif  // CHRE_TELEMETRY_SUPPORT_ENABLED

  //! The SettingManager that manages setting states.
  SettingManager mSettingManager;

  //! The ChreMessageHubManager that manages the CHRE Message Hub.
  ChreMessageHubManager *mChreMessageHubManager = nullptr;

  //! The HostMessageHubManager handling communication with host message hubs.
  HostMessageHubManager *mHostMessageHubManager = nullptr;

  //! The SharedDataRegionManager handling management of shared data regions.
  SharedDataRegionManager *mSharedDataRegionManager = nullptr;

  //! The DataFlowManager handling data flow support.
  DataFlowManager *mDataFlowManager = nullptr;

  //! A global mutex used to synchronize concurrent CHRE API calls across
  //! potentially multiple threads, or no-op if multi-threading is not enabled.
  MultiThreadingApiMutex mGlobalApiMutex;

  //! The object which manages power related controls.
  PowerControlManager mPowerControlManager;
};

//! Provide an alias to the EventLoopManager singleton.
typedef Singleton<EventLoopManager> EventLoopManagerSingleton;

//! Extern the explicit EventLoopManagerSingleton to force non-inline method
//! calls. This reduces codesize considerably.
extern template class Singleton<EventLoopManager>;

#ifdef CHRE_SENSORS_SUPPORT_ENABLED
inline SensorRequestManager &getSensorRequestManager() {
  return EventLoopManagerSingleton::get()->getSensorRequestManager();
}
#endif  // CHRE_SENSORS_SUPPORT_ENABLED

/**
 * A convenience class to acquire and release the global API mutex.
 * This is useful for synchronizing access to CHRE resources when multiple
 * threads might be calling CHRE APIs.
 * The lock is acquired upon construction and released upon destruction.
 */
class GlobalApiLockGuard : public LockGuard<MultiThreadingApiMutex> {
 public:
  GlobalApiLockGuard()
      : LockGuard<MultiThreadingApiMutex>(
            *EventLoopManagerSingleton::get()->getGlobalApiMutex()) {}
};

/**
 * A convenience class to release and re-acquire the global API mutex.
 * This is useful for temporarily releasing the global lock to call a function
 * that may re-acquire it.
 * The lock is released upon construction and re-acquired upon destruction.
 */
class GlobalApiUnlockGuard : public UnlockGuard<MultiThreadingApiMutex> {
 public:
  GlobalApiUnlockGuard()
      : UnlockGuard<MultiThreadingApiMutex>(
            *EventLoopManagerSingleton::get()->getGlobalApiMutex()) {}
};
}  // namespace chre

#endif  // CHRE_CORE_EVENT_LOOP_MANAGER_H_
