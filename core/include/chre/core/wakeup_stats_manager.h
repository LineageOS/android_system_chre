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

#ifndef CHRE_CORE_WAKEUP_STATS_MANAGER_H_
#define CHRE_CORE_WAKEUP_STATS_MANAGER_H_

#include "chre/core/nanoapp.h"
#include "chre/core/wakeup_reason.h"
#include "chre/platform/atomic.h"
#include "chre/util/non_copyable.h"
#include "chre/util/optional.h"

namespace chre {

/**
 * Central manager for host wakeup attribution and framework-level statistics.
 */
class WakeupStatsManager : public NonCopyable {
 public:
  static constexpr size_t kNumBuckets = 5;
  static constexpr size_t kNumReasons =
      static_cast<size_t>(FrameworkWakeupReason::COUNT);

  /**
   * Represents a discrete time-window of framework-triggered wakeup statistics.
   */
  struct WakeupBucket {
    Nanoseconds creationTimestamp;
    uint16_t counts[kNumReasons];
  };

  /**
   * Initializes the manager and its initial history bucket.
   */
  WakeupStatsManager();

  /**
   * Records a host wakeup and attributes it to a nanoapp.
   *
   * @param nanoapp Pointer to the nanoapp that triggered the wakeup.
   * @param reason The reason for the host wakeup.
   */
  void blameWakeup(Nanoapp *nanoapp, WakeupReason reason);

  /**
   * Records a host wakeup and attributes it to the framework.
   *
   * @param reason The reason for the host wakeup.
   */
  void blameWakeup(FrameworkWakeupReason reason);

  /**
   * Resets the host wakeup blame latch. This should be called when the host
   * is known to be suspended.
   */
  void resetBlameForHostWakeup();

  /**
   * Advances the rolling window, clearing the oldest bucket for reuse.
   */
  void handleCycleWakeupBuckets();

  /**
   * @return true if the host wakeup has already been blamed in the current
   *         cycle.
   */
  bool isHostWakeupBlamed() const {
    return mHostWakeupBlamed;
  }

  /**
   * @return true if the current action will trigger a host wakeup that will be
   *         attributed (blamed).
   */
  bool willWakeupHost() const;

  /**
   * @return A reference to the rolling history of framework-triggered wakeup
   *         statistics.
   */
  const WakeupBucket *getBuckets() const {
    return mBuckets;
  }

  /**
   * @return The index of the current active bucket.
   */
  uint8_t getCurrentBucketIndex() const {
    return mCurrentBucketIndex;
  }

  /**
   * @return The total number of framework-triggered wakeups since boot for the
   *         given reason.
   */
  uint32_t getWakeupCountSinceBoot(FrameworkWakeupReason reason) const;

  /**
   * Prints state in a string buffer. Must only be called from the context of
   * the main CHRE thread.
   *
   * @param debugDump The object that is printed into for debug dump logs.
   */
  void logStateToBuffer(DebugDumpWrapper &debugDump) const;

  /**
   * @param reason The reason for the host wakeup.
   * @return A string representation of the wakeup reason.
   */
  static const char *getReasonString(FrameworkWakeupReason reason);

 private:
  //! The rolling history of framework-triggered wakeup events.
  WakeupBucket mBuckets[kNumBuckets] = {};

  //! Total framework-triggered wakeups since boot grouped by reason.
  uint32_t mWakeupCountSinceBoot[kNumReasons] = {};

  //! Index of the bucket currently receiving new data.
  uint8_t mCurrentBucketIndex = 0;

  //! Ensures that we do not blame more than once per host wakeup.
  AtomicBool mHostWakeupBlamed{false};

  /**
   * Initializes a bucket in the history ring.
   *
   * @param index The index of the bucket to initialize.
   */
  void initializeBucket(uint8_t index);

  /**
   * Increments the framework-triggered wakeup count for the given reason in the
   * current bucket, with overflow protection.
   *
   * @param reason The reason for the framework-triggered wakeup.
   */
  void incrementFrameworkWakeupCount(FrameworkWakeupReason reason);
};

}  // namespace chre

#endif  // CHRE_CORE_WAKEUP_STATS_MANAGER_H_
