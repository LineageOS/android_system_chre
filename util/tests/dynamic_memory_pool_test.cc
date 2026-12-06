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

#include "chre/util/dynamic_memory_pool.h"
#include "pw_allocator/allocator.h"
#include "pw_allocator/layout.h"

#include <cstddef>
#include <random>
#include <vector>

using ::chre::DynamicMemoryPool;

namespace {
bool gDestructorCalled = false;
}  // anonymous namespace

TEST(DynamicMemoryPool, ExhaustPool) {
  DynamicMemoryPool<int> memoryPool(3);
  EXPECT_NE(memoryPool.allocate(), nullptr);
  EXPECT_NE(memoryPool.allocate(), nullptr);
  EXPECT_NE(memoryPool.allocate(), nullptr);
  EXPECT_EQ(memoryPool.allocate(), nullptr);
}

TEST(DynamicMemoryPool, OwnershipDeallocation) {
  DynamicMemoryPool<int> firstMemoryPool(3);
  DynamicMemoryPool<int> secondMemoryPool(3);

  int *firstMemoryElement = firstMemoryPool.allocate();
  EXPECT_TRUE(firstMemoryPool.containsAddress(firstMemoryElement));
  EXPECT_FALSE(secondMemoryPool.containsAddress(firstMemoryElement));

  EXPECT_DEATH(secondMemoryPool.deallocate(firstMemoryElement), "");
  firstMemoryPool.deallocate(firstMemoryElement);
}

TEST(DynamicMemoryPool, ExhaustPoolThenDeallocateOneAndAllocateOne) {
  DynamicMemoryPool<int> memoryPool(3);

  // Exhaust the pool.
  int *element1 = memoryPool.allocate();
  int *element2 = memoryPool.allocate();
  int *element3 = memoryPool.allocate();

  *element1 = 0xcafe;
  *element2 = 0xbeef;
  *element3 = 0xface;

  // Free one element and then allocate another.
  memoryPool.deallocate(element1);
  element1 = memoryPool.allocate();
  EXPECT_NE(element1, nullptr);

  // Ensure that the pool remains exhausted.
  EXPECT_EQ(memoryPool.allocate(), nullptr);

  *element1 = 0xfade;

  EXPECT_EQ(*element1, 0xfade);
  EXPECT_EQ(*element2, 0xbeef);
  EXPECT_EQ(*element3, 0xface);
}

struct AllocationExpectedValuePair {
  size_t *allocation;
  size_t expectedValue;
};

TEST(DynamicMemoryPool, ExhaustPoolThenRandomDeallocate) {
  const size_t kStressTestCount = 64;
  const size_t kMemoryPoolSize = 64;
  DynamicMemoryPool<size_t> memoryPool(kMemoryPoolSize);
  std::vector<AllocationExpectedValuePair> allocations;

  for (size_t i = 0; i < kStressTestCount; i++) {
    for (size_t j = 0; j < kMemoryPoolSize; j++) {
      AllocationExpectedValuePair allocation = {
          .allocation = memoryPool.allocate(),
          .expectedValue = j,
      };

      *allocation.allocation = j;
      allocations.push_back(allocation);
    }

    std::mt19937 randomGenerator(i);

    while (!allocations.empty()) {
      std::uniform_int_distribution<> distribution(0, allocations.size() - 1);
      size_t deallocateIndex = distribution(randomGenerator);

      EXPECT_EQ(*allocations[deallocateIndex].allocation,
                allocations[deallocateIndex].expectedValue);
      memoryPool.deallocate(allocations[deallocateIndex].allocation);
      allocations.erase(allocations.begin() + deallocateIndex);
    }
  }
}

TEST(DynamicMemoryPool, ZeroSizePool) {
  DynamicMemoryPool<int> memoryPool(0);
  EXPECT_EQ(memoryPool.allocate(), nullptr);
}

namespace {
class ItemWithDestructor {
 public:
  ItemWithDestructor() = default;
  ~ItemWithDestructor() {
    gDestructorCalled = true;
  }
};
}  // anonymous namespace

TEST(DynamicMemoryPool, CallDestructorOnPoolDestroy) {
  gDestructorCalled = false;
  {
    DynamicMemoryPool<ItemWithDestructor> pool(1);
    pool.allocate();
    // Allow the pool to go out of scope.
  }
  EXPECT_TRUE(gDestructorCalled);
}

namespace {
class MockAllocator : public pw::Allocator {
 public:
  static constexpr pw::allocator::Capabilities kCapabilities = 0;

  constexpr MockAllocator() : Allocator(kCapabilities) {}

  size_t mAllocatedBytes = 0;
  size_t mDeallocatedCount = 0;

 private:
  void *DoAllocate(pw::allocator::Layout layout) override {
    mAllocatedBytes += layout.size();
    return chre::memoryAlloc(layout.size());
  }

  void DoDeallocate(void *ptr) override {
    mDeallocatedCount++;
    chre::memoryFree(ptr);
  }
};
}  // anonymous namespace

TEST(DynamicMemoryPool, CustomAllocator) {
  MockAllocator mockAllocator;
  {
    DynamicMemoryPool<int> pool(10, mockAllocator);
    EXPECT_EQ(mockAllocator.mAllocatedBytes,
              10 * sizeof(DynamicMemoryPool<int>::MemoryPoolBlock) +
                  sizeof(uint32_t));
  }
  // 2 deallocations: one for mBlocks and one for mActiveTrackerBlocks.
  EXPECT_EQ(mockAllocator.mDeallocatedCount, 2);
}
