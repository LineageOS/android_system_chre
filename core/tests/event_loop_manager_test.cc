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

#include <bit>

#include "chre/core/event_loop.h"
#include "chre/core/event_loop_manager.h"
#include "chre/variant/config.h"
#include "gtest/gtest.h"

namespace chre {
namespace {

/**
 * Verifies that the NanoappInstanceId struct layout correctly reflects the
 * compile-time configuration CHRE_EVENT_LOOP_INDEX_BITS, and that packing
 * and unpacking of the union fields works as expected.
 */
TEST(EventLoopManagerTest, NanoappInstanceIdLayout) {
  constexpr size_t kExpectedEventLoopIndexBits =
      std::bit_width(static_cast<unsigned int>(CHRE_MAX_EVENT_LOOPS - 1));

  EXPECT_EQ(EventLoopManager::NanoappInstanceId::kEventLoopIndexBits,
            kExpectedEventLoopIndexBits);
  EXPECT_EQ(EventLoopManager::NanoappInstanceId::kInstanceIdBits,
            16 - kExpectedEventLoopIndexBits);

  EventLoopManager::NanoappInstanceId id;
  id.instanceIdAndEventLoopIndex = 0;

  if constexpr (kExpectedEventLoopIndexBits > 0) {
    uint16_t targetInstanceId =
        0x5A5A & ((1 << (16 - kExpectedEventLoopIndexBits)) - 1);
    uint16_t targetEventLoopIndex =
        0x5 & ((1 << kExpectedEventLoopIndexBits) - 1);

    id.setInstanceId(targetInstanceId);
    id.setEventLoopIndex(targetEventLoopIndex);

    EXPECT_EQ(id.getInstanceId(), targetInstanceId);
    EXPECT_EQ(id.getEventLoopIndex(), targetEventLoopIndex);
  } else {
    id.setInstanceId(0x5A5A);
    EXPECT_EQ(id.getInstanceId(), 0x5A5A);
    EXPECT_EQ(id.instanceIdAndEventLoopIndex, 0x5A5A);
  }
}

/**
 * Verifies that EventLoop::getNextNanoappInstanceId() correctly generates
 * unique instance IDs and that they do not exceed the configured maximum
 * value (kMaxPureInstanceId).
 */
TEST(EventLoopManagerTest, GetNextNanoappInstanceId) {
  EventLoop eventLoop;
  uint16_t id1 = eventLoop.getNextNanoappInstanceId();
  uint16_t id2 = eventLoop.getNextNanoappInstanceId();

  EXPECT_NE(id1, id2);

  constexpr uint16_t kMaxInstanceId =
      EventLoopManager::NanoappInstanceId::kMaxPureInstanceId;

  EXPECT_LT(id1, kMaxInstanceId);
  EXPECT_LT(id2, kMaxInstanceId);
}

/**
 * Verifies that EventLoop::getNextNanoappInstanceId() correctly wraps around
 * and reuses IDs when it reaches the maximum limit, assuming those IDs are
 * not in use.
 */
TEST(EventLoopManagerTest, GetNextNanoappInstanceIdWrapAround) {
  EventLoop eventLoop;
  constexpr uint16_t kMaxInstanceId =
      EventLoopManager::NanoappInstanceId::kMaxPureInstanceId;

  // The number of valid IDs is kMaxInstanceId - 1 (since 0 and kMaxInstanceId
  // are reserved).
  uint16_t firstId = eventLoop.getNextNanoappInstanceId();
  EXPECT_EQ(firstId, 1);

  for (size_t i = 2; i < kMaxInstanceId; ++i) {
    uint16_t id = eventLoop.getNextNanoappInstanceId();
    EXPECT_EQ(id, i);
  }

  // Next call should wrap around to 1.
  uint16_t wrappedId = eventLoop.getNextNanoappInstanceId();
  EXPECT_EQ(wrappedId, 1);

  // And continue to 2.
  uint16_t nextId = eventLoop.getNextNanoappInstanceId();
  EXPECT_EQ(nextId, 2);
}

}  // namespace
}  // namespace chre
