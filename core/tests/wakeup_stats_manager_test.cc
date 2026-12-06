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

#include "gtest/gtest.h"

#include "chre/core/nanoapp.h"
#include "chre/core/wakeup_stats_manager.h"

using chre::FrameworkWakeupReason;
using chre::Nanoapp;
using chre::WakeupReason;
using chre::WakeupStatsManager;

namespace {
constexpr uint16_t kNanoappInstanceId = 0x1234;
}  // namespace

TEST(WakeupStatsManager, InitialState) {
  WakeupStatsManager manager;
  EXPECT_FALSE(manager.isHostWakeupBlamed());
  EXPECT_EQ(manager.getCurrentBucketIndex(), 0u);

  const auto *buckets = manager.getBuckets();
  for (size_t b = 0; b < WakeupStatsManager::kNumBuckets; ++b) {
    for (size_t r = 0; r < WakeupStatsManager::kNumReasons; ++r) {
      EXPECT_EQ(buckets[b].counts[r], 0u);
    }
  }

  for (size_t r = 0; r < WakeupStatsManager::kNumReasons; ++r) {
    EXPECT_EQ(
        manager.getWakeupCountSinceBoot(static_cast<FrameworkWakeupReason>(r)),
        0u);
  }
}

TEST(WakeupStatsManager, BlameNanoappAttribution) {
  WakeupStatsManager manager;
  Nanoapp nanoapp(kNanoappInstanceId);

  manager.blameWakeup(&nanoapp, WakeupReason::NANOAPP_MESSAGE);

  EXPECT_EQ(nanoapp.getWakeupCountSinceBoot(), 1u);

  // Framework buckets should remain empty when a nanoapp is blamed
  const auto *buckets = manager.getBuckets();
  for (size_t r = 0; r < WakeupStatsManager::kNumReasons; ++r) {
    EXPECT_EQ(buckets[0].counts[r], 0u);
  }
}

TEST(WakeupStatsManager, BlameFrameworkAttribution) {
  WakeupStatsManager manager;
  FrameworkWakeupReason reason = FrameworkWakeupReason::METRIC_LOG;

  manager.blameWakeup(reason);

  const auto *buckets = manager.getBuckets();
  size_t idx = static_cast<size_t>(reason);
  EXPECT_EQ(buckets[0].counts[idx], 1u);
  EXPECT_EQ(manager.getWakeupCountSinceBoot(reason), 1u);
}

TEST(WakeupStatsManager, BlameLatchPreventsDuplicateAttributionNanoappFirst) {
  WakeupStatsManager manager;
  Nanoapp nanoapp(kNanoappInstanceId);

  // First blame wins
  manager.blameWakeup(&nanoapp, WakeupReason::NANOAPP_MESSAGE);

  // Second blame (framework reason) should be ignored
  manager.blameWakeup(FrameworkWakeupReason::METRIC_LOG);

  EXPECT_EQ(nanoapp.getWakeupCountSinceBoot(), 1u);
  EXPECT_EQ(manager.getWakeupCountSinceBoot(FrameworkWakeupReason::METRIC_LOG),
            0u);
}

TEST(WakeupStatsManager, BlameLatchPreventsDuplicateAttributionFrameworkFirst) {
  WakeupStatsManager manager;
  Nanoapp nanoapp(kNanoappInstanceId);

  // First blame wins
  manager.blameWakeup(FrameworkWakeupReason::METRIC_LOG);

  // Second blame (nanoapp) should be ignored
  manager.blameWakeup(&nanoapp, WakeupReason::NANOAPP_MESSAGE);

  EXPECT_EQ(manager.getWakeupCountSinceBoot(FrameworkWakeupReason::METRIC_LOG),
            1u);
  EXPECT_EQ(nanoapp.getWakeupCountSinceBoot(), 0u);
}

TEST(WakeupStatsManager, ResetBlameClearsLatch) {
  WakeupStatsManager manager;
  manager.blameWakeup(FrameworkWakeupReason::METRIC_LOG);
  EXPECT_TRUE(manager.isHostWakeupBlamed());

  manager.resetBlameForHostWakeup();
  EXPECT_FALSE(manager.isHostWakeupBlamed());

  manager.blameWakeup(FrameworkWakeupReason::METRIC_LOG);
  EXPECT_EQ(manager.getWakeupCountSinceBoot(FrameworkWakeupReason::METRIC_LOG),
            2u);
}

TEST(WakeupStatsManager, HandleCycleWakeupBuckets) {
  WakeupStatsManager manager;
  FrameworkWakeupReason reason = FrameworkWakeupReason::METRIC_LOG;

  manager.blameWakeup(reason);

  manager.handleCycleWakeupBuckets();
  EXPECT_EQ(manager.getCurrentBucketIndex(), 1u);

  // New bucket should be empty
  const auto *buckets = manager.getBuckets();
  EXPECT_EQ(buckets[1].counts[static_cast<size_t>(reason)], 0u);

  // Old bucket data preserved
  EXPECT_EQ(buckets[0].counts[static_cast<size_t>(reason)], 1u);
}

TEST(WakeupStatsManager, WakeupCountSinceBootPersistence) {
  WakeupStatsManager manager;
  FrameworkWakeupReason reason = FrameworkWakeupReason::METRIC_LOG;

  manager.blameWakeup(reason);
  manager.handleCycleWakeupBuckets();
  manager.resetBlameForHostWakeup();
  manager.blameWakeup(reason);

  EXPECT_EQ(manager.getWakeupCountSinceBoot(reason), 2u);
}

TEST(WakeupStatsManager, CounterOverflowProtection) {
  WakeupStatsManager manager;
  FrameworkWakeupReason reason = FrameworkWakeupReason::METRIC_LOG;

  for (uint32_t i = 0; i < 70000; ++i) {
    manager.resetBlameForHostWakeup();
    manager.blameWakeup(reason);
  }

  const auto *buckets = manager.getBuckets();
  EXPECT_EQ(buckets[0].counts[static_cast<size_t>(reason)], UINT16_MAX);
  EXPECT_EQ(manager.getWakeupCountSinceBoot(reason), 70000u);
}
