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

#include "chre/util/memory.h"

#include <cstdint>
#include <limits>

#include "chre/util/container_support.h"

#include "gtest/gtest.h"

namespace chre {
namespace {

struct alignas(16) AlignedStruct {
  uint64_t a;
  uint64_t b;
};

TEST(MemoryTest, MemoryAlignedAllocArrayNormal) {
  AlignedStruct *ptr = memoryAlignedAllocArray<AlignedStruct>(10);
  ASSERT_NE(ptr, nullptr);
  memoryFree(ptr);
}

TEST(MemoryTest, MemoryAlignedAllocArrayOverflowReturnsNull) {
  size_t overflowCount = (std::numeric_limits<size_t>::max() / sizeof(AlignedStruct)) + 1;
  AlignedStruct *ptr = memoryAlignedAllocArray<AlignedStruct>(overflowCount);
  EXPECT_EQ(ptr, nullptr);
}

TEST(MemoryTest, MemoryAllocArrayNormal) {
  uint64_t *ptr = memoryAllocArray<uint64_t[]>(10);
  ASSERT_NE(ptr, nullptr);
  memoryFree(ptr);
}

TEST(MemoryTest, MemoryAllocArrayOverflowReturnsNull) {
  size_t overflowCount = (std::numeric_limits<size_t>::max() / sizeof(uint64_t)) + 1;
  uint64_t *ptr = memoryAllocArray<uint64_t[]>(overflowCount);
  EXPECT_EQ(ptr, nullptr);
}

}  // namespace
}  // namespace chre
