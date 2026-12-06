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

#ifndef CHRE_CORE_TIMER_POOL_H_
#define CHRE_CORE_TIMER_POOL_H_

#include <cstdint>
#include "chre_api/chre/re.h"

#include "chre/core/event_loop.h"
#include "chre/core/multi_threading_api_mutex.h"
#include "chre/core/nanoapp.h"
#include "chre/core/timer_handle.h"
#include "chre/platform/mutex.h"
#include "chre/platform/system_timer.h"
#include "chre/util/non_copyable.h"
#include "chre/util/priority_queue.h"
#include "chre/util/system/system_callback_type.h"
#include "chre/util/thread_annotations.h"

namespace chre {

// Forward declaration needed to friend TimerPool.
class TimerTest;

/**
 * Tracks requests from CHRE apps for timed events.
 */
class TimerPool : public NonCopyable {
 public:
  /**
   * Sets up the timer instance initial conditions.
   */
  TimerPool();

  /**
   * Requests a timer for a nanoapp given a cookie to pass to the nanoapp when
   * the timer event is published.
   *
   * @param nanoapp The nanoapp for which this timer is being requested.
   * @param duration The duration of the timer.
   * @param cookie A cookie to pass to the app when the timer elapses.
   * @param isOneShot false if the timer is expected to auto-reload.
   * @return TimerHandle of the requested timer. Returns CHRE_TIMER_INVALID if
   *         not successful.
   */
  TimerHandle setNanoappTimer(const Nanoapp *nanoapp, Nanoseconds duration,
                              const void *cookie, bool isOneShot)
      CHRE_EXCLUDES(mMutex);

  /**
   * Requests a timer for a system callback. When the timer expires, the
   * specified SystemCallbackFunction will be processed in the context of the
   * main CHRE event loop. Note that it is not immediately invoked when the
   * timer expires. If no system timers are available, this method will trigger
   * a fatal error.
   *
   * Safe to invoke from any thread.
   *
   * @param duration The duration to set the timer for.
   * @param callback The callback to invoke when the timer expires.
   * @param callbackType The type of this callback.
   * @param data Arbitrary data to pass to the callback. Note that extraData is
   *        always given to the callback as nullptr.
   * @param eventLoop The event loop to post the timer callback to.
   * @return TimerHandle of the requested timer.
   */
  TimerHandle setSystemTimer(Nanoseconds duration,
                             SystemEventCallbackFunction *callback,
                             SystemCallbackType callbackType, void *data,
                             EventLoop *eventLoop) CHRE_EXCLUDES(mMutex);

  /**
   * Cancels a timer given a handle.
   *
   * @param nanoapp The nanoapp requesting a timer to be cancelled.
   * @param timerHandle The handle for a timer to be cancelled.
   * @return false if the timer handle is invalid or is not owned by the nanoapp
   */
  bool cancelNanoappTimer(const Nanoapp *nanoapp, TimerHandle timerHandle) {
    CHRE_ASSERT(nanoapp != nullptr);
    return cancelTimer(nanoapp->getInstanceId(), timerHandle);
  }

  /**
   * Cancels all timers held by a nanoapp.
   *
   * @param nanoapp The nanoapp requesting timers to be cancelled.
   * @return The number of timers cancelled.
   */
  uint32_t cancelAllNanoappTimers(const Nanoapp *nanoapp)
      CHRE_EXCLUDES(mMutex);

  /**
   * Cancels a timer created by setSystemTimer() given a handle.
   *
   * @param timerHandle The handle for a timer to be cancelled.
   * @return false if the timer handle is invalid or is not owned by the system
   */
  bool cancelSystemTimer(TimerHandle timerHandle) {
    return cancelTimer(kSystemInstanceId, timerHandle);
  }

 private:
  // Allows TimerTest to access hasNanoappTimers.
  friend class TimerTest;

  /**
   * Tracks metadata associated with a request for a timed event.
   */
  struct TimerRequest {
    Nanoseconds expirationTime;
    Nanoseconds duration;

    //! The cookie pointer to be passed as an event to the requesting nanoapp,
    //! or data pointer for system callbacks.
    const void *cookie;

    //! If a system timer (instanceId == kSystemInstanceId), callback to invoke
    //! after the timer expires, otherwise nullptr
    SystemEventCallbackFunction *systemCallback;

    //! The pointer to the event loop to post the timer callback to.
    EventLoop *eventLoop;

    TimerHandle timerHandle;

    //! Only relevant if this is a system timer
    SystemCallbackType callbackType;

    //! The instance ID from which this request was made
    uint16_t instanceId;

    //! Whether or not the request is a one shot or should be rescheduled.
    bool isOneShot;

    /**
     * Returns whether the current request expires after the passed one.
     *
     * @param request The other request.
     * @return Returns whether this request expires after the provided
     *         request.
     */
    bool operator>(const TimerRequest &request) const;
  };

  //! The queue of outstanding timer requests.
  PriorityQueue<TimerRequest, std::greater<TimerRequest>> mTimerRequests
      CHRE_GUARDED_BY(mMutex);

  //! The underlying system timer used to schedule delayed callbacks.
  SystemTimer mSystemTimer CHRE_GUARDED_BY(mMutex);

  //! The next timer handle for generateTimerHandleLocked() to return.
  TimerHandle mLastTimerHandle CHRE_GUARDED_BY(mMutex) = CHRE_TIMER_INVALID;

  //! Max number of timers that can be requested.
  static constexpr size_t kMaxTimerRequests = 64;

  //! The number of timers that must be available for all nanoapps
  //! (per CHRE API).
  static constexpr size_t kNumReservedNanoappTimers = 32;

  //! Max number of timers that can be allocated for nanoapps. Must be at least
  //! as large as kNumReservedNanoappTimers.
  static constexpr size_t kMaxNanoappTimers = 32;

  static_assert(kMaxNanoappTimers >= kNumReservedNanoappTimers,
                "Max number of nanoapp timers is too small");

  //! Whether or not the timer handle generation logic needs to perform a
  //! search for a vacant timer handle.
  bool mGenerateTimerHandleMustCheckUniqueness CHRE_GUARDED_BY(mMutex) = false;

  //! The mutex to lock when using this class.
  Mutex mMutex;

  //! The number of active nanoapp timers.
  size_t mNumNanoappTimers CHRE_GUARDED_BY(mMutex) = 0;

  /**
   * Requests a timer given a cookie to pass to the CHRE event loop when the
   * timer event is published.
   *
   * @param instanceId The instance ID of the caller.
   * @param duration The duration of the timer.
   * @param cookie A cookie to pass to the app when the timer elapses.
   * @param systemCallback Callback to invoke (only for system-started timers).
   * @param callbackType Identifier to pass to the callback.
   * @param isOneShot false if the timer is expected to auto-reload.
   * @param eventLoop The pointer to the event loop to post the timer callback
   * to.
   * @return TimerHandle of the requested timer. Returns CHRE_TIMER_INVALID if
   *         not successful.
   */
  TimerHandle setTimer(uint16_t instanceId, Nanoseconds duration,
                       const void *cookie,
                       SystemEventCallbackFunction *systemCallback,
                       SystemCallbackType callbackType, bool isOneShot,
                       EventLoop *eventLoop) CHRE_EXCLUDES(mMutex);

  /**
   * Cancels a timer given a handle.
   *
   * @param instanceId The instance ID of the caller.
   * @param timerHandle The handle for a timer to be cancelled.
   * @return false if the timer handle is invalid or is not owned by the caller
   */
  bool cancelTimer(uint16_t instanceId, TimerHandle timerHandle)
      CHRE_EXCLUDES(mMutex);

  /**
   * Looks up a timer request given a timer handle. mMutex must be acquired
   * prior to calling this function.
   *
   * @param timerHandle The timer handle referring to a given request.
   * @param index A pointer to the index of the handle. If the handle is found
   *        this will be populated with the index of the request from the list
   *        of requests. This is optional and will only be populated if not
   *        nullptr.
   * @return A pointer to a TimerRequest or nullptr if no match is found.
   */
  TimerRequest *getTimerRequestByTimerHandleLocked(TimerHandle timerHandle,
                                                   size_t *index = nullptr)
      CHRE_REQUIRES(mMutex);

  /**
   * Obtains a unique timer handle to return to an app requesting a timer.
   * mMutex must be acquired prior to calling this function.
   *
   * @return The guaranteed unique timer handle.
   */
  TimerHandle generateTimerHandleLocked() CHRE_REQUIRES(mMutex);

  /**
   * Obtains a unique timer handle by searching through the list of timer
   * requests. This is a fallback for once the timer handles have been
   * exhausted. mMutex must be acquired prior to calling this function.
   *
   * @return A guaranteed unique timer handle.
   */
  TimerHandle generateUniqueTimerHandleLocked() CHRE_REQUIRES(mMutex);

  /**
   * Helper function to determine whether a new timer of the specified type
   * can be allocated. mMutex must be acquired prior to calling this function.
   *
   * @param isNanoappTimer true if invoked for a nanoapp timer.
   * @return true if a new timer of the given type is allowed to be allocated.
   */
  bool isNewTimerAllowedLocked(bool isNanoappTimer) const CHRE_REQUIRES(mMutex);

  /**
   * Inserts a TimerRequest into the list of active timer requests. The order of
   * mTimerRequests is always maintained such that the timer request with the
   * closest expiration time is at the front of the list. mMutex must be
   * acquired prior to calling this function.
   *
   * @param timerRequest The timer request being inserted into the list.
   * @return true if insertion of timer succeeds.
   */
  bool insertTimerRequestLocked(const TimerRequest &timerRequest)
      CHRE_REQUIRES(mMutex);

  /**
   * Pops the TimerRequest at the front of the list. mMutex must be acquired
   * prior to calling this function.
   */
  void popTimerRequestLocked() CHRE_REQUIRES(mMutex);

  /**
   * Removes the TimerRequest at the specified index of the list. mMutex must be
   * acquired prior to calling this function.
   *
   * @param index The index of the TimerRequest to remove.
   */
  void removeTimerRequestLocked(size_t index) CHRE_REQUIRES(mMutex);

  /**
   * Sets the underlying system timer to the next timer in the timer list if
   * available.
   *
   * @return true if at least one timer had expired
   */
  bool handleExpiredTimersAndScheduleNext() CHRE_EXCLUDES(mMutex);

  /**
   * Same as handleExpiredTimersAndScheduleNext(), except mMutex must be
   * acquired prior to calling this function.
   *
   * @return true if at least one timer had expired
   */
  bool handleExpiredTimersAndScheduleNextLocked() CHRE_REQUIRES(mMutex);

  /**
   * Reschedules the expired timer if it is a periodic timer, otherwise marks
   * the timer as fired.
   *
   * @param request The timer request.
   */
  void rescheduleOrMarkTimerFiredLocked(const TimerRequest &request)
      CHRE_REQUIRES(mMutex);

  /**
   * Returns whether the nanoapp holds timers.
   *
   * @param instanceId The instance id of the nanoapp.
   * @return whether the nanoapp hold timers.
   */
  bool hasNanoappTimers(uint16_t instanceId);

  /**
   * This static method handles the callback from the system timer. The data
   * pointer here is the TimerPool instance.
   *
   * @param data A pointer to the timer pool.
   */
  static void handleSystemTimerCallback(void *timerPoolPtr);

  /**
   * This callback is called when a timer fires and synchronously delivers the
   * method to the nanoapp.
   *
   * @param type The type of the callback.
   * @param data The data pointer passed to the callback.
   * @param extraData The extra data pointer passed to the callback.
   */
  static void handleTimerExpiredCallback(uint16_t type, void *data,
                                         void *extraData)
      CHRE_REQUIRES(getMultiThreadingApiMutex());
};

}  // namespace chre

#endif  // CHRE_CORE_TIMER_POOL_H_
