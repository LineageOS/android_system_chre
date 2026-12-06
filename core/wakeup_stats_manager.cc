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

#include "chre/core/wakeup_stats_manager.h"

#include <cstdint>
#include <cstring>

#include "chre/core/event_loop_manager.h"
#include "chre/platform/assert.h"
#include "chre/platform/log.h"
#include "chre/platform/system_time.h"

namespace chre {

WakeupStatsManager::WakeupStatsManager() {
  initializeBucket(0);
}

void WakeupStatsManager::blameWakeup(Nanoapp *nanoapp, WakeupReason reason) {
  CHRE_ASSERT(nanoapp != nullptr);

  if (!mHostWakeupBlamed.exchange(true)) {
    nanoapp->blameHostWakeup(reason);
  }
}

void WakeupStatsManager::blameWakeup(FrameworkWakeupReason reason) {
  if (!mHostWakeupBlamed.exchange(true)) {
    incrementFrameworkWakeupCount(reason);
  }
}

bool WakeupStatsManager::willWakeupHost() const {
  return !EventLoopManagerSingleton::get()
              ->getPowerControlManager()
              .hostIsAwake() &&
         !mHostWakeupBlamed;
}

void WakeupStatsManager::resetBlameForHostWakeup() {
  mHostWakeupBlamed = false;
}

void WakeupStatsManager::handleCycleWakeupBuckets() {
  mCurrentBucketIndex = (mCurrentBucketIndex + 1) % kNumBuckets;
  initializeBucket(mCurrentBucketIndex);
}

void WakeupStatsManager::initializeBucket(uint8_t index) {
  CHRE_ASSERT(index < kNumBuckets);
  WakeupBucket &bucket = mBuckets[index];
  bucket.creationTimestamp = SystemTime::getMonotonicTime();
  std::memset(bucket.counts, 0, sizeof(bucket.counts));
}

void WakeupStatsManager::incrementFrameworkWakeupCount(
    FrameworkWakeupReason reason) {
  size_t reasonIndex = static_cast<size_t>(reason);
  if (reasonIndex < kNumReasons) {
    uint16_t &count = mBuckets[mCurrentBucketIndex].counts[reasonIndex];
    if (count < UINT16_MAX) {
      count++;
    }

    if (mWakeupCountSinceBoot[reasonIndex] < UINT32_MAX) {
      mWakeupCountSinceBoot[reasonIndex]++;
    }
  }
}

uint32_t WakeupStatsManager::getWakeupCountSinceBoot(
    FrameworkWakeupReason reason) const {
  size_t reasonIndex = static_cast<size_t>(reason);
  return (reasonIndex < kNumReasons) ? mWakeupCountSinceBoot[reasonIndex] : 0;
}

void WakeupStatsManager::logStateToBuffer(DebugDumpWrapper &debugDump) const {
  size_t validCount = 0;
  for (const auto &bucket : mBuckets) {
    if (bucket.creationTimestamp.toRawNanoseconds() != 0) {
      validCount++;
    }
  }

  debugDump.print("\n%32s | %10s | %19s\n", "Framework Wakeup Reason",
                  "Wakeups", "Wakeup Histogram");
  debugDump.print("%32s | %10s |", "", "");
  // Print column headers [A], [B], ... for each bucket.
  for (size_t j = 0; j < kNumBuckets; ++j) {
    debugDump.print(" [%c]", static_cast<char>('A' + j));
  }
  debugDump.print("\n");

  // Print wakeup counts for each reason.
  for (size_t r = 1; r < kNumReasons; ++r) {
    FrameworkWakeupReason reason = static_cast<FrameworkWakeupReason>(r);
    debugDump.print("%32s | %10" PRIu32 " |", getReasonString(reason),
                    mWakeupCountSinceBoot[r]);
    // Print histogram buckets from newest to oldest.
    for (size_t j = 0; j < kNumBuckets; ++j) {
      size_t i = kNumBuckets - 1 - j;
      if (i >= validCount) {
        // Empty slot.
        debugDump.print(" --");
      } else {
        // Calculate relative age index (0 = newest).
        size_t idx = j - (kNumBuckets - validCount);
        // Map relative age to actual bucket index in rolling buffer.
        size_t bucketIdx =
            (mCurrentBucketIndex + kNumBuckets - idx) % kNumBuckets;
        const WakeupBucket &bucket = mBuckets[bucketIdx];
        debugDump.print(" %2" PRIu16, bucket.counts[r]);
      }
      if (j < kNumBuckets - 1) {
        debugDump.print(",");
      }
    }
    debugDump.print("\n");
  }
}

const char *WakeupStatsManager::getReasonString(FrameworkWakeupReason reason) {
  switch (reason) {
    case FrameworkWakeupReason::UNSPECIFIED:
      return "Unspecified";
    case FrameworkWakeupReason::METRIC_LOG:
      return "Metric Log";
    default:
      return "Unknown";
  }
}

}  // namespace chre
