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

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED

#include "chre/core/data_flow_notifier.h"

#include "chre/core/event_loop_manager.h"
#include "chre/platform/atomic_ref.h"
#include "chre/platform/fatal_error.h"
#include "chre/platform/log.h"
#include "chre/platform/system_time.h"
#include "chre/util/dynamic_vector.h"
#include "chre/util/system/system_callback_type.h"

namespace chre {
namespace {

using ::android::contexthub::data_flow::NotificationPolicy;
using ::android::contexthub::data_flow::internal::ConsumerNode;
using ::android::contexthub::data_flow::internal::NotifierListNode;
using ::pw::containers::future::IntrusiveList;

}  // namespace

DataFlowNotifier::~DataFlowNotifier() {
  if (mTimerHandle != CHRE_TIMER_INVALID) {
    EventLoopManagerSingleton::get()->cancelDelayedCallback(mTimerHandle);
    mTimerHandle = CHRE_TIMER_INVALID;
  }
}

void DataFlowNotifier::updatePeriod(ConsumerNode &sink) {
  // Remove the node from the queue if already linked (erase is a NOP if not).
  mPeriodicQueue.erase(sink);
  // If the new policy is also periodic, re-add it to the queue.
  if (sink.policy.notification == NotificationPolicy::kPeriodic &&
      sink.policy.periodMs > 0) {
    sink.deadlineNs =
        (SystemTime::getMonotonicTime() + Milliseconds(sink.policy.periodMs))
            .toRawNanoseconds();
    auto pos = mPeriodicQueue.end();
    for (auto it = mPeriodicQueue.begin(); it != mPeriodicQueue.end(); ++it) {
      auto &node = static_cast<ConsumerNode &>(*it);
      if (node.policy.periodMs == sink.policy.periodMs) {
        // If another consumer has the same period, just give them the same
        // deadline since we don't care necessarily about the time of the first
        // notification and can avoid an unnecessary handler execution.
        sink.deadlineNs = node.deadlineNs;
        pos = it;
        break;
      } else if (pos == mPeriodicQueue.end() &&
                 node.deadlineNs > sink.deadlineNs) {
        // Keep track of the first node with a deadline greater than the new
        // deadline. If there isn't a matching period, we'll insert the new sink
        // before that node (possibly end()).
        pos = it;
      }
    }
    mPeriodicQueue.insert(pos, sink);
  }
  rescheduleTimer();
}

void DataFlowNotifier::handleTimerCallback(uint16_t /*type*/, void *data,
                                           void * /*extraData*/) {
  static_cast<DataFlowNotifier *>(data)->handleTimerExpired();
}

void DataFlowNotifier::handleTimerExpired() {
  if (mPeriodicQueue.empty()) {
    return;
  }
  // Iterate through the ready sinks, notifying the ones with pending writes and
  // updating deadlines.
  auto now = SystemTime::getMonotonicTime().toRawNanoseconds();
  for (auto &it : mPeriodicQueue) {
    auto &node = static_cast<ConsumerNode &>(it);
    if (node.deadlineNs > now) {
      break;
    }
    if (::chre::AtomicUint32Ref(node.writesSinceLastNotify).exchange(0) > 0) {
      notifyConsumer(node);
    }
    do {
      node.deadlineNs += Milliseconds(node.policy.periodMs).toRawNanoseconds();
    } while (node.deadlineNs <= now);
  }
  // Re-sort the queue given the updated deadlines.
  mPeriodicQueue.sort([](const NotifierListNode &a, const NotifierListNode &b) {
    return static_cast<const ConsumerNode &>(a).deadlineNs <
           static_cast<const ConsumerNode &>(b).deadlineNs;
  });
  rescheduleTimer();
}

void DataFlowNotifier::rescheduleTimer() {
  if (mTimerHandle != CHRE_TIMER_INVALID) {
    EventLoopManagerSingleton::get()->cancelDelayedCallback(mTimerHandle);
    mTimerHandle = CHRE_TIMER_INVALID;
  }
  if (mPeriodicQueue.empty()) {
    return;
  }
  uint64_t now = SystemTime::getMonotonicTime().toRawNanoseconds();
  uint64_t deadline =
      static_cast<ConsumerNode &>(mPeriodicQueue.front()).deadlineNs;
  auto delay = (deadline > now) ? Nanoseconds(deadline - now) : Nanoseconds(0);
  mTimerHandle = EventLoopManagerSingleton::get()->setDelayedCallback(
      SystemCallbackType::DataFlowNotifierEvent, this, handleTimerCallback,
      delay);
}

}  // namespace chre

#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED
