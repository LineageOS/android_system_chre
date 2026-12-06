/*
 * Copyright (C) 2022 The Android Open Source Project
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

#include "chre/util/system/synchronized_expandable_memory_pool.h"

#include "gtest/gtest.h"

using chre::SynchronizedExpandableMemoryPool;

namespace {

class ConstructorCount {
 public:
  ConstructorCount(int value_) : value(value_) {
    sConstructedCounter++;
  }
  ~ConstructorCount() {
    sConstructedCounter--;
  }
  int getValue() {
    return value;
  }

  static ssize_t sConstructedCounter;

 private:
  const int value;
};

ssize_t ConstructorCount::sConstructedCounter = 0;

}  // namespace

TEST(SynchronizedExpandAbleMemoryPool, InitStateTest) {
  constexpr uint8_t blockSize = 3;
  constexpr uint8_t maxBlockCount = 5;
  constexpr uint8_t staticBlockCount = 3;
  SynchronizedExpandableMemoryPool<int, blockSize, maxBlockCount>
      testMemoryPool(staticBlockCount);

  ASSERT_EQ(testMemoryPool.getFreeSpaceCount(), blockSize * maxBlockCount);
  ASSERT_EQ(testMemoryPool.getBlockCount(), staticBlockCount);
}

TEST(SynchronizedExpandAbleMemoryPool, OneAllocateAndDeallocate) {
  constexpr uint8_t blockSize = 3;
  constexpr uint8_t maxBlockCount = 5;

  SynchronizedExpandableMemoryPool<ConstructorCount, blockSize, maxBlockCount>
      testMemoryPool;
  ASSERT_EQ(testMemoryPool.getBlockCount(), 1);

  ConstructorCount *temp = testMemoryPool.allocate(10);
  ASSERT_NE(temp, nullptr);
  ASSERT_EQ(ConstructorCount::sConstructedCounter, 1);
  ASSERT_EQ(testMemoryPool.getFreeSpaceCount(), blockSize * maxBlockCount - 1);
  testMemoryPool.deallocate(temp);
  ASSERT_EQ(ConstructorCount::sConstructedCounter, 0);
  ASSERT_EQ(testMemoryPool.getFreeSpaceCount(), blockSize * maxBlockCount);
}

TEST(SynchronizedExpandAbleMemoryPool, HysteresisDeallocation) {
  constexpr uint8_t blockSize = 3;
  constexpr uint8_t maxBlockCount = 4;
  constexpr uint8_t staticBlockCount = 2;

  SynchronizedExpandableMemoryPool<int, blockSize, maxBlockCount>
      testMemoryPool(staticBlockCount);
  int *tempDataPtrs[blockSize * maxBlockCount];

  for (int i = 0; i < blockSize * maxBlockCount; i++) {
    tempDataPtrs[i] = testMemoryPool.allocate(i);
  }
  EXPECT_EQ(testMemoryPool.getBlockCount(), maxBlockCount);

  for (int i = blockSize * maxBlockCount - 1;
       i >= (maxBlockCount - 1) * blockSize; i--) {
    testMemoryPool.deallocate(tempDataPtrs[i]);
  }

  // Should not remove the last block if it just got empty.
  EXPECT_EQ(testMemoryPool.getBlockCount(), maxBlockCount);

  for (int i = 0; i < (maxBlockCount - 1) * blockSize; i++) {
    testMemoryPool.deallocate(tempDataPtrs[i]);
  }

  // Once it is empty, it should not still hold maxBlockCount as before.
  EXPECT_EQ(testMemoryPool.getFreeSpaceCount(), blockSize * maxBlockCount);
  EXPECT_EQ(testMemoryPool.getBlockCount(), staticBlockCount);
}

TEST(SynchronizedExpandAbleMemoryPool, FindTest) {
  constexpr uint8_t blockSize = 3;
  constexpr uint8_t maxBlockCount = 5;

  SynchronizedExpandableMemoryPool<int, blockSize, maxBlockCount>
      testMemoryPool;

  testMemoryPool.allocate(10);
  testMemoryPool.allocate(20);
  testMemoryPool.allocate(30);
  testMemoryPool.allocate(40);

  auto matchingFunction = [](int *element, void *data) {
    return *element == *static_cast<int *>(data);
  };

  int target = 30;
  int *found = testMemoryPool.find(matchingFunction, &target);
  ASSERT_NE(found, nullptr);
  EXPECT_EQ(*found, 30);

  target = 50;
  found = testMemoryPool.find(matchingFunction, &target);
  EXPECT_EQ(found, nullptr);
}

TEST(SynchronizedExpandAbleMemoryPool, DynamicExtentTest) {
  constexpr uint8_t blockSize = 3;
  // Use kDynamicExtent for kMaxMemoryPoolCount
  SynchronizedExpandableMemoryPool<int, blockSize, chre::kDynamicExtent>
      testMemoryPool;

  // Allocate more than a typical small static limit (e.g., 10 blocks)
  constexpr size_t numBlocksToAllocate = 10;
  constexpr size_t numElements = blockSize * numBlocksToAllocate;
  int *tempDataPtrs[numElements];

  for (size_t i = 0; i < numElements; i++) {
    tempDataPtrs[i] = testMemoryPool.allocate(static_cast<int>(i));
    ASSERT_NE(tempDataPtrs[i], nullptr);
  }

  EXPECT_EQ(testMemoryPool.getBlockCount(), numBlocksToAllocate);
  EXPECT_FALSE(testMemoryPool.full());
  EXPECT_EQ(testMemoryPool.getFreeSpaceCount(), chre::kDynamicExtent);

  for (size_t i = 0; i < numElements; i++) {
    testMemoryPool.deallocate(tempDataPtrs[i]);
  }

  EXPECT_TRUE(testMemoryPool.empty());
}

TEST(SynchronizedExpandAbleMemoryPool, CapacityLimitTest) {
  constexpr uint8_t blockSize = 2;
  constexpr uint8_t maxBlockCount = 2;
  SynchronizedExpandableMemoryPool<int, blockSize, maxBlockCount>
      testMemoryPool;

  ASSERT_NE(testMemoryPool.allocate(1), nullptr);
  ASSERT_NE(testMemoryPool.allocate(2), nullptr);
  ASSERT_NE(testMemoryPool.allocate(3), nullptr);
  ASSERT_NE(testMemoryPool.allocate(4), nullptr);

  EXPECT_TRUE(testMemoryPool.full());
  EXPECT_EQ(testMemoryPool.getFreeSpaceCount(), 0);
  EXPECT_EQ(testMemoryPool.allocate(5), nullptr);

  // Deallocate one and check if we can allocate again
  int target = 1;
  testMemoryPool.deallocate(testMemoryPool.find(
      [](int *el, void *data) { return *el == *static_cast<int *>(data); },
      &target));

  EXPECT_FALSE(testMemoryPool.full());
  EXPECT_EQ(testMemoryPool.getFreeSpaceCount(), 1);
  ASSERT_NE(testMemoryPool.allocate(5), nullptr);
}

TEST(SynchronizedExpandAbleMemoryPool, DynamicStaticBlockCountPersistence) {
  constexpr uint8_t blockSize = 2;
  constexpr uint8_t staticBlockCount = 3;
  SynchronizedExpandableMemoryPool<int, blockSize, chre::kDynamicExtent>
      testMemoryPool(staticBlockCount);

  EXPECT_EQ(testMemoryPool.getBlockCount(), staticBlockCount);

  // Allocate enough to trigger more blocks (blockSize * staticBlockCount = 6)
  int *ptrs[7];
  for (size_t i = 0; i < 7; i++) {
    ptrs[i] = testMemoryPool.allocate(static_cast<int>(i));
    ASSERT_NE(ptrs[i], nullptr);
  }

  EXPECT_EQ(testMemoryPool.getBlockCount(), 4);

  // Deallocate all
  for (size_t i = 0; i < 7; i++) {
    testMemoryPool.deallocate(ptrs[i]);
  }

  // Should shrink back but NOT below staticBlockCount
  EXPECT_EQ(testMemoryPool.getBlockCount(), staticBlockCount);
  EXPECT_TRUE(testMemoryPool.empty());
}
