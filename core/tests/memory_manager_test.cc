/*
 * Copyright (C) 2017 The Android Open Source Project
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

#include "chre/core/event.h"
#include "chre/platform/log.h"
#include "chre/platform/memory.h"
#include "chre/platform/memory_manager.h"

using chre::MemoryManager;
using chre::Nanoapp;

namespace {
//! Instance ID to be used to assign to the nanoapp for this test
constexpr uint16_t kNanoappInstanceId = 0xbeef;

struct node {
  node *next;
};
}  // namespace

TEST(MemoryManager, DefaultTotalMemoryAllocatedIsZero) {
  MemoryManager manager;
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 0u);
}

TEST(MemoryManager, BasicAllocationFree) {
  MemoryManager manager;
  Nanoapp app(kNanoappInstanceId);
  void *ptr = manager.nanoappAlloc(&app, 1u);
  EXPECT_NE(ptr, nullptr);
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 1u);
  EXPECT_EQ(manager.getAllocationCount(), 1u);
  manager.nanoappFree(&app, ptr);
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 0u);
  EXPECT_EQ(manager.getAllocationCount(), 0u);
}

TEST(MemoryManager, NullPointerFree) {
  MemoryManager manager;
  Nanoapp app(kNanoappInstanceId);
  manager.nanoappFree(&app, nullptr);
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 0u);
  EXPECT_EQ(manager.getAllocationCount(), 0u);
}

TEST(MemoryManager, ZeroAllocationFails) {
  MemoryManager manager;
  Nanoapp app(kNanoappInstanceId);
  void *ptr = manager.nanoappAlloc(&app, 0u);
  EXPECT_EQ(ptr, nullptr);
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 0u);
  EXPECT_EQ(manager.getAllocationCount(), 0u);
}

TEST(MemoryManager, HugeAllocationFails) {
  MemoryManager manager;
  Nanoapp app(kNanoappInstanceId);
  void *ptr = manager.nanoappAlloc(&app, manager.getMaxAllocationBytes() + 1);
  EXPECT_EQ(ptr, nullptr);
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 0u);
}

TEST(MemoryManager, ManyAllocationsTest) {
  MemoryManager manager;
  Nanoapp app(kNanoappInstanceId);
  size_t maxCount = manager.getMaxAllocationCount();
  node *head = static_cast<node *>(manager.nanoappAlloc(&app, sizeof(node)));
  node *curr = nullptr, *prev = head;
  for (size_t i = 0; i < maxCount - 1; i++) {
    curr = static_cast<node *>(manager.nanoappAlloc(&app, sizeof(node)));
    EXPECT_NE(curr, nullptr);
    prev->next = curr;
    prev = curr;
  }
  EXPECT_EQ(manager.getTotalAllocatedBytes(), maxCount * sizeof(node));
  EXPECT_EQ(manager.getAllocationCount(), maxCount);
  EXPECT_EQ(manager.nanoappAlloc(&app, 1u), nullptr);

  curr = head;
  for (size_t i = 0; i < maxCount; i++) {
    node *temp = curr->next;
    manager.nanoappFree(&app, curr);
    curr = temp;
  }
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 0u);
  EXPECT_EQ(manager.getAllocationCount(), 0u);
}

TEST(MemoryManager, NegativeAllocationFails) {
  MemoryManager manager;
  Nanoapp app(kNanoappInstanceId);
  void *ptr = manager.nanoappAlloc(&app, -1u);
  EXPECT_EQ(ptr, nullptr);
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 0u);
  EXPECT_EQ(manager.getAllocationCount(), 0u);
}

TEST(MemoryManager, FreeAllBasic) {
  MemoryManager manager;
  Nanoapp app(kNanoappInstanceId);

  // Allocate multiple blocks of varying sizes
  void *ptr1 = manager.nanoappAlloc(&app, 10u);
  void *ptr2 = manager.nanoappAlloc(&app, 20u);
  void *ptr3 = manager.nanoappAlloc(&app, 30u);

  EXPECT_NE(ptr1, nullptr);
  EXPECT_NE(ptr2, nullptr);
  EXPECT_NE(ptr3, nullptr);

  EXPECT_EQ(manager.getAllocationCount(), 3u);
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 60u);

  // Free all blocks for the nanoapp and verify the count
  uint32_t freedCount = manager.nanoappFreeAll(&app);

  EXPECT_EQ(freedCount, 3u);
  EXPECT_EQ(manager.getAllocationCount(), 0u);
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 0u);
}

TEST(MemoryManager, FreeAllIsolation) {
  MemoryManager manager;
  Nanoapp app1(kNanoappInstanceId);
  Nanoapp app2(kNanoappInstanceId + 1);

  // Allocate memory for two different nanoapps
  void *ptr1 = manager.nanoappAlloc(&app1, 10u);
  void *ptr2 = manager.nanoappAlloc(&app2, 20u);

  EXPECT_NE(ptr1, nullptr);
  EXPECT_NE(ptr2, nullptr);

  EXPECT_EQ(manager.getAllocationCount(), 2u);
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 30u);

  // Free all blocks for the first nanoapp
  uint32_t freedCount = manager.nanoappFreeAll(&app1);

  // Verify only the first nanoapp's memory was freed
  EXPECT_EQ(freedCount, 1u);
  EXPECT_EQ(manager.getAllocationCount(), 1u);
  EXPECT_EQ(manager.getTotalAllocatedBytes(), 20u);

  // Clean up the second nanoapp
  manager.nanoappFree(&app2, ptr2);
}
