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

#include "gtest/gtest.h"

#include "chre/util/blocking_segmented_queue.h"
#include "chre/util/dynamic_vector.h"
#include "chre/util/system/fixed_size_blocking_queue.h"
#include "chre/util/unique_ptr.h"

using chre::BlockingSegmentedQueue;
using chre::DynamicVector;
using chre::FixedSizeBlockingQueue;
using chre::MakeUnique;
using chre::UniquePtr;

namespace {
class ConstructorCount {
 public:
  ConstructorCount(int value_, ssize_t *constructedCount)
      : sConstructedCounter(constructedCount), value(value_) {
    (*sConstructedCounter)++;
  }
  ~ConstructorCount() {
    (*sConstructedCounter)--;
  }
  int getValue() {
    return value;
  }

  ssize_t *sConstructedCounter;

 private:
  int value;
};

}  // namespace

TEST(BlockingQueue, IsEmptyByDefault) {
  FixedSizeBlockingQueue<int, 16> blockingQueue;
  ASSERT_TRUE(blockingQueue.empty());
}

TEST(BlockingQueue, PushPopVerifyOrder) {
  FixedSizeBlockingQueue<int, 16> blockingQueue;

  ASSERT_TRUE(blockingQueue.push(0x1337));
  ASSERT_TRUE(blockingQueue.push(0xcafe));

  ASSERT_EQ(blockingQueue.pop(), 0x1337);
  ASSERT_EQ(blockingQueue.pop(), 0xcafe);
}

TEST(BlockingQueue, PushPopMove) {
  static constexpr int kVal = 0xbeef;
  UniquePtr<int> ptr = MakeUnique<int>();
  *ptr = kVal;

  FixedSizeBlockingQueue<UniquePtr<int>, 16> blockingQueue;

  ASSERT_TRUE(blockingQueue.push(std::move(ptr)));
  ASSERT_TRUE(ptr.isNull());
  ASSERT_EQ(*(blockingQueue.pop()), kVal);
}

TEST(FixedSizeBlockingQueue, RemoveMatched) {
  FixedSizeBlockingQueue<int, 4> q;
  q.push(1);
  q.push(2);
  q.push(3);

  auto matchEven = [](const int &element, void * /*data*/) -> bool {
    return element % 2 == 0;
  };

  DynamicVector<int> removed;
  EXPECT_TRUE(q.removeMatched(matchEven, nullptr, &removed));
  EXPECT_EQ(removed.size(), 1);
  EXPECT_EQ(removed[0], 2);

  EXPECT_EQ(q.size(), 2);
  EXPECT_EQ(q[0], 1);
  EXPECT_EQ(q[1], 3);
}

TEST(FixedSizeBlockingQueue, PopWithCallback) {
  FixedSizeBlockingQueue<int, 4> q;
  q.push(42);

  bool callbackInvoked = false;
  int poppedValue = 0;

  auto callback = [&](const int &element) {
    callbackInvoked = true;
    poppedValue = element;
  };

  int result = q.pop(callback);
  EXPECT_TRUE(callbackInvoked);
  EXPECT_EQ(poppedValue, 42);
  EXPECT_EQ(result, 42);
  EXPECT_TRUE(q.empty());
}

TEST(BlockingSegmentedQueue, InitState) {
  constexpr uint8_t blockSize = 16;
  constexpr uint8_t maxBlockCount = 3;
  constexpr uint8_t staticBlockCount = 2;
  BlockingSegmentedQueue<int, blockSize> blockingQueue(maxBlockCount,
                                                       staticBlockCount);
  ASSERT_TRUE(blockingQueue.empty());
  ASSERT_EQ(blockingQueue.block_count(), staticBlockCount);
}
