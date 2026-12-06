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

#include "data_flow/allocators/non_intrusive_pool.h"
#include "gtest/gtest.h"
#include "pw_allocator/layout.h"

namespace android::contexthub::data_flow {
namespace {

TEST(NonIntrusivePoolTest, Construction) {
  std::byte buffer[128];
  pw::ByteSpan memory(buffer);

  // Layout of 16 bytes, aligned to 8
  auto layout = ::pw::allocator::Layout(16, 8);

  std::array<uint64_t, 1> bitmapStorage{};
  NonIntrusivePool pool(memory, layout, bitmapStorage);
  // 128 / 16 = 8 blocks
  // Since buffer is likely aligned to at least 8 (on stack), we should get 8
  // blocks. We can't guarantee stack alignment, but we can check if it is at
  // least 7.
  void *blocks[8];
  size_t allocated = 0;
  for (size_t i = 0; i < 8; ++i) {
    void *ptr = pool.Allocate();
    if (ptr != nullptr) {
      blocks[i] = ptr;
      allocated++;
    }
  }
  EXPECT_GE(allocated, 7U);
  EXPECT_LE(allocated, 8U);

  for (size_t i = 0; i < allocated; ++i) {
    pool.Deallocate(blocks[i]);
  }
}

TEST(NonIntrusivePoolTest, AllocationAndDeallocation) {
  alignas(16) std::byte buffer[128];
  pw::ByteSpan memory(buffer);

  auto layout = ::pw::allocator::Layout(16, 8);
  std::array<uint64_t, 1> bitmapStorage{};
  NonIntrusivePool pool(memory, layout, bitmapStorage);

  EXPECT_TRUE(pool.isEmpty());
  EXPECT_EQ(pool.allocatedCount(), 0U);

  // Allocate all blocks
  void *blocks[8];
  for (size_t i = 0; i < 8; ++i) {
    blocks[i] = pool.Allocate();
    ASSERT_NE(blocks[i], nullptr);
    EXPECT_EQ(pool.allocatedCount(), i + 1);
    EXPECT_FALSE(pool.isEmpty());
    // Check alignment
    EXPECT_EQ(reinterpret_cast<uintptr_t>(blocks[i]) % 8, 0U);
    // Check distinct
    for (size_t j = 0; j < i; ++j) {
      EXPECT_NE(blocks[i], blocks[j]);
    }
  }

  // Pool should be full
  EXPECT_EQ(pool.Allocate(), nullptr);
  EXPECT_EQ(pool.allocatedCount(), 8U);

  // Deallocate one block
  pool.Deallocate(blocks[3]);
  EXPECT_EQ(pool.allocatedCount(), 7U);
  EXPECT_FALSE(pool.isEmpty());

  // Should be able to allocate it again
  void *newBlock = pool.Allocate();
  EXPECT_EQ(newBlock, blocks[3]);
  EXPECT_EQ(pool.allocatedCount(), 8U);

  // Pool should be full again
  EXPECT_EQ(pool.Allocate(), nullptr);

  // Deallocate all
  for (size_t i = 0; i < 8; ++i) {
    pool.Deallocate(blocks[i]);
    EXPECT_EQ(pool.allocatedCount(), 7 - i);
  }
  EXPECT_TRUE(pool.isEmpty());
  EXPECT_EQ(pool.allocatedCount(), 0U);
}

TEST(NonIntrusivePoolTest, InvalidDeallocateDoesNotDecrementCount) {
  alignas(16) std::byte buffer[128];
  pw::ByteSpan memory(buffer);

  auto layout = ::pw::allocator::Layout(16, 8);
  std::array<uint64_t, 1> bitmapStorage{};
  NonIntrusivePool pool(memory, layout, bitmapStorage);

  // Initial state
  EXPECT_TRUE(pool.isEmpty());
  EXPECT_EQ(pool.allocatedCount(), 0U);

  // Deallocate nullptr on empty pool
  pool.Deallocate(nullptr);
  EXPECT_TRUE(pool.isEmpty());
  EXPECT_EQ(pool.allocatedCount(), 0U);

  // Allocate 2 blocks
  void *block0 = pool.Allocate();
  void *block1 = pool.Allocate();
  ASSERT_NE(block0, nullptr);
  ASSERT_NE(block1, nullptr);
  EXPECT_FALSE(pool.isEmpty());
  EXPECT_EQ(pool.allocatedCount(), 2U);

  // 1. Deallocate nullptr
  pool.Deallocate(nullptr);
  EXPECT_EQ(pool.allocatedCount(), 2U);

  // 2. Deallocate pointer outside range (before buffer)
  pool.Deallocate(buffer - 16);
  EXPECT_EQ(pool.allocatedCount(), 2U);

  // 3. Deallocate pointer outside range (after buffer)
  pool.Deallocate(buffer + 200);
  EXPECT_EQ(pool.allocatedCount(), 2U);

  // 4. Deallocate misaligned pointer (offset by 4 bytes into block0)
  pool.Deallocate(static_cast<std::byte *>(block0) + 4);
  EXPECT_EQ(pool.allocatedCount(), 2U);

  // 5. Deallocate an unallocated block (block 2 address, which hasn't been allocated)
  void *block2Address = static_cast<std::byte *>(block0) + 32;
  pool.Deallocate(block2Address);
  EXPECT_EQ(pool.allocatedCount(), 2U);

  // 6. Double deallocate block0
  pool.Deallocate(block0);
  EXPECT_EQ(pool.allocatedCount(), 1U);
  pool.Deallocate(block0);  // Second deallocate should be a no-op
  EXPECT_EQ(pool.allocatedCount(), 1U);

  // Deallocate block1
  pool.Deallocate(block1);
  EXPECT_EQ(pool.allocatedCount(), 0U);
  EXPECT_TRUE(pool.isEmpty());
}

TEST(NonIntrusivePoolTest, AlignmentPadding) {
  std::byte buffer[135];  // 128 + 7 bytes padding
  // Force misalignment by starting the span at offset 1 if buffer is aligned
  uintptr_t addr = reinterpret_cast<uintptr_t>(buffer);
  size_t offset = (addr % 8 == 0) ? 1 : 0;

  pw::ByteSpan memory(buffer + offset, 128);

  auto layout = ::pw::allocator::Layout(16, 8);
  std::array<uint64_t, 1> bitmapStorage{};
  NonIntrusivePool pool(memory, layout, bitmapStorage);

  // Even with misalignment, we should be able to allocate some blocks.
  // Base will be aligned up, so we lose at most 7 bytes.
  // Available size will be at least 121 bytes.
  // 121 / 16 = 7 blocks.
  void *blocks[8];
  size_t allocated = 0;
  for (size_t i = 0; i < 8; ++i) {
    void *ptr = pool.Allocate();
    if (ptr != nullptr) {
      blocks[i] = ptr;
      allocated++;
      EXPECT_EQ(reinterpret_cast<uintptr_t>(ptr) % 8, 0U);
    }
  }

  EXPECT_GE(allocated, 7U);
  EXPECT_LE(allocated, 8U);

  for (size_t i = 0; i < allocated; ++i) {
    pool.Deallocate(blocks[i]);
  }
}

TEST(NonIntrusivePoolTest, TypedPoolTest) {
  alignas(16) std::byte buffer[128];
  pw::ByteSpan memory(buffer);

  TypedInlineNonIntrusivePool<uint64_t[2], 8> pool(memory);

  void *blocks[8];
  for (size_t i = 0; i < 8; ++i) {
    blocks[i] = pool.Allocate();
    ASSERT_NE(blocks[i], nullptr);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(blocks[i]) % 8, 0U);
  }
  EXPECT_EQ(pool.Allocate(), nullptr);

  for (size_t i = 0; i < 8; ++i) {
    pool.Deallocate(blocks[i]);
  }
}

TEST(NonIntrusivePoolTest, InsufficientMemory) {
  alignas(16) std::byte buffer[8];  // Less than layout size (16)
  pw::ByteSpan memory(buffer);

  auto layout = ::pw::allocator::Layout(16, 8);
  std::array<uint64_t, 1> bitmapStorage{};
  NonIntrusivePool pool(memory, layout, bitmapStorage);

  EXPECT_EQ(pool.Allocate(), nullptr);
}

TEST(NonIntrusivePoolTest, EmptyBitmapStorage) {
  alignas(16) std::byte buffer[128];
  pw::ByteSpan memory(buffer);

  auto layout = ::pw::allocator::Layout(16, 8);
  pw::span<uint64_t> emptyBitmap{};
  NonIntrusivePool pool(memory, layout, emptyBitmap);

  EXPECT_EQ(pool.Allocate(), nullptr);
}

}  // namespace
}  // namespace android::contexthub::data_flow
