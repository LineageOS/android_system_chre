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

#pragma once

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED

#include <cstdint>
#include <optional>

#include "chre/core/timer_handle.h"
#include "chre/util/non_copyable.h"
#include "chre/util/time.h"
#include "data_flow/queue.h"
#include "pw_containers/intrusive_list.h"

namespace chre {

/**
 * An implementation of android::contexthub::data_flow::DataNotifier that
 * supports periodic data notifications driven by EventLoopManager delayed
 * callbacks and ordered by deadline using an intrusive list.
 *
 * Note: All operations and delayed callbacks in this class are synchronized
 * by the CHRE global API lock (EventLoopManager::getGlobalApiMutex()).
 */
class DataFlowNotifier
    : public ::android::contexthub::data_flow::DataNotifier,
      public ::chre::NonCopyable {
 public:
  DataFlowNotifier() = default;
  ~DataFlowNotifier() override;

 protected:
  /** Returns true to indicate periodic notifications are supported. */
  bool supportsPeriodic() const override {
    return true;
  }

  /**
   * Updates or removes a sink's periodic notification schedule.
   *
   * @param sink The sink node.
   */
  void updatePeriod(
      ::android::contexthub::data_flow::internal::ConsumerNode &sink) override;

 private:
  friend class DataFlowNotifierPeer;

  //! Callback invoked when the delayed timer elapses.
  static void handleTimerCallback(uint16_t type, void *data, void *extraData);

  //! Handles expired periodic timers on the deferred callback thread.
  void handleTimerExpired();

  //! Evaluates the priority queue and arms or cancels mTimerHandle.
  void rescheduleTimer();

  //! Intrusive list tracking all active periodic sinks ordered by earliest
  //! deadline.
  pw::containers::future::IntrusiveList<
      ::android::contexthub::data_flow::internal::NotifierListNode>
      mPeriodicQueue;

  //! Delayed callback timer handle tracking the earliest deadline.
  TimerHandle mTimerHandle = CHRE_TIMER_INVALID;
};

}  // namespace chre

#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED
