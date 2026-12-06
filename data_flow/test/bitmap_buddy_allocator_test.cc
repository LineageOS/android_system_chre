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

#include "data_flow/allocators/bitmap_buddy_allocator.h"

#include <cstddef>
#include <cstdint>

#include "gtest/gtest.h"
#include "pw_allocator/layout.h"
#include "pw_bytes/span.h"

using ::pw::allocator::Layout;

namespace android::contexthub::data_flow {
namespace {

constexpr size_t kMinBlockSize = 256;
// Orders 0 to 9 (Leaves = 512 blocks, total capacity = 131072 bytes)
constexpr size_t kMaxOrder = 9;
constexpr size_t kNumLevels = kMaxOrder + 1;
constexpr size_t kCapacity = kMinBlockSize << kMaxOrder;
constexpr size_t kNumMinBlocks = kCapacity / kMinBlockSize;

class BitmapBuddyAllocatorTest : public ::testing::Test {
 protected:
  alignas(kMinBlockSize) uint8_t mBuffer[kCapacity];
};

TEST_F(BitmapBuddyAllocatorTest, SingleAllocationAndDeallocation) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  void *ptr = allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize));
  EXPECT_NE(ptr, nullptr);
  EXPECT_GE(ptr, mBuffer);
  EXPECT_LT(ptr, mBuffer + sizeof(mBuffer));

  allocator.Deallocate(ptr);
}

TEST_F(BitmapBuddyAllocatorTest, MultipleAllocations) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  void *ptr1 = allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize));
  void *ptr2 = allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize));

  EXPECT_NE(ptr1, nullptr);
  EXPECT_NE(ptr2, nullptr);
  EXPECT_NE(ptr1, ptr2);

  allocator.Deallocate(ptr1);
  allocator.Deallocate(ptr2);
}

TEST_F(BitmapBuddyAllocatorTest, FullCapacityAllocation) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  void *ptr = allocator.Allocate(Layout(kCapacity, kMinBlockSize));
  EXPECT_NE(ptr, nullptr);

  // Second allocation should fail
  void *ptr2 = allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize));
  EXPECT_EQ(ptr2, nullptr);

  allocator.Deallocate(ptr);
}

TEST_F(BitmapBuddyAllocatorTest, SplittingAndCoalescing) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  // Allocate all 512 min blocks
  void *ptrs[kNumMinBlocks];
  for (size_t i = 0; i < kNumMinBlocks; ++i) {
    ptrs[i] = allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize));
    EXPECT_NE(ptrs[i], nullptr);
  }

  // Next allocation should fail
  EXPECT_EQ(allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize)), nullptr);

  // Deallocate all blocks
  for (size_t i = 0; i < kNumMinBlocks; ++i) {
    allocator.Deallocate(ptrs[i]);
  }

  // After coalescing, we should be able to allocate the full capacity again
  void *fullPtr = allocator.Allocate(Layout(kCapacity, kMinBlockSize));
  EXPECT_NE(fullPtr, nullptr);
  allocator.Deallocate(fullPtr);
}

TEST_F(BitmapBuddyAllocatorTest, RejectAlignmentAboveMaximum) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  const size_t kMaxAlignment = allocator.getMaxAlignment();
  EXPECT_EQ(kMaxAlignment, kMinBlockSize);
  void *ptr = allocator.Allocate(Layout(kMinBlockSize, kMaxAlignment));
  EXPECT_NE(ptr, nullptr);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(ptr) % kMaxAlignment, 0U);
  allocator.Deallocate(ptr);

  EXPECT_EQ(allocator.Allocate(Layout(kMinBlockSize, kMaxAlignment << 1)),
            nullptr);
}

TEST_F(BitmapBuddyAllocatorTest, HigherLevelsBitmaskScanning) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  // Allocate half capacity (level 1, size 2048)
  void *halfPtr1 = allocator.Allocate(Layout(kCapacity / 2, kMinBlockSize));
  EXPECT_NE(halfPtr1, nullptr);

  // Allocate quarter capacity (level 2, size 1024)
  void *quarterPtr = allocator.Allocate(Layout(kCapacity / 4, kMinBlockSize));
  EXPECT_NE(quarterPtr, nullptr);

  // Allocate remaining quarter capacity in two eighth capacity blocks (level 3,
  // size 512 each)
  void *eighthPtr1 = allocator.Allocate(Layout(kCapacity / 8, kMinBlockSize));
  void *eighthPtr2 = allocator.Allocate(Layout(kCapacity / 8, kMinBlockSize));
  EXPECT_NE(eighthPtr1, nullptr);
  EXPECT_NE(eighthPtr2, nullptr);

  // Further allocations should fail
  EXPECT_EQ(allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize)), nullptr);

  allocator.Deallocate(halfPtr1);
  allocator.Deallocate(quarterPtr);
  allocator.Deallocate(eighthPtr1);
  allocator.Deallocate(eighthPtr2);
}

TEST_F(BitmapBuddyAllocatorTest,
       PotentialFreeNodeValidationWithAllocatedAncestor) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  // Allocate half capacity (level 1, 2048 bytes), which occupies the first half
  // of mBuffer
  void *halfPtr = allocator.Allocate(Layout(kCapacity / 2, kMinBlockSize));
  EXPECT_NE(halfPtr, nullptr);
  EXPECT_EQ(halfPtr, mBuffer);

  // Allocate 8 min blocks (256 bytes each)
  void *ptrs[8];
  for (size_t i = 0; i < 8; ++i) {
    ptrs[i] = allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize));
    EXPECT_NE(ptrs[i], nullptr);
    // Verify every allocated block is in the SECOND half of mBuffer
    EXPECT_GE(ptrs[i], mBuffer + (kCapacity / 2));
  }

  // Deallocate the first half
  allocator.Deallocate(halfPtr);

  // Verify we can re-allocate the first half
  void *reallocHalfPtr =
      allocator.Allocate(Layout(kCapacity / 2, kMinBlockSize));
  EXPECT_NE(reallocHalfPtr, nullptr);

  allocator.Deallocate(reallocHalfPtr);
  for (size_t i = 0; i < 8; ++i) {
    allocator.Deallocate(ptrs[i]);
  }
}

/// The following unit tests were adapted from the testcases for
/// pw::allocator::BuddyAllocator.

TEST_F(BitmapBuddyAllocatorTest, AllocateSmall) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  void *ptr = allocator.Allocate(Layout(16, 1));
  EXPECT_NE(ptr, nullptr);
  allocator.Deallocate(ptr);
}

TEST_F(BitmapBuddyAllocatorTest, AllocateExcessiveSize) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  void *ptr = allocator.Allocate(Layout(kCapacity * 2, 1));
  EXPECT_EQ(ptr, nullptr);
}

TEST_F(BitmapBuddyAllocatorTest, AllocateExcessiveAlignment) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  void *ptr = allocator.Allocate(Layout(kMinBlockSize, kCapacity * 2));
  EXPECT_EQ(ptr, nullptr);
}

TEST_F(BitmapBuddyAllocatorTest, CoalesceRightThenLeftDeallocation) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  void *p1 = allocator.Allocate(Layout(512, kMinBlockSize));
  void *p2 = allocator.Allocate(Layout(512, kMinBlockSize));
  ASSERT_NE(p1, nullptr);
  ASSERT_NE(p2, nullptr);

  // Free order: Right (p2) then Left (p1)
  allocator.Deallocate(p2);
  allocator.Deallocate(p1);

  // Verify coalescing into 1024 block
  void *p3 = allocator.Allocate(Layout(1024, kMinBlockSize));
  EXPECT_NE(p3, nullptr);
  allocator.Deallocate(p3);
}

TEST_F(BitmapBuddyAllocatorTest, InvalidDeallocation) {
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer)), kMinBlockSize);

  allocator.Deallocate(nullptr);
  allocator.Deallocate(reinterpret_cast<void *>(0x12345678));
  allocator.Deallocate(mBuffer + 1);
}

TEST_F(BitmapBuddyAllocatorTest, PartialCapacityPowerOfTwoAllocation) {
  // Initialize with half of the maximum capacity (65536 bytes when kCapacity is 131072)
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer, kCapacity / 2)), kMinBlockSize);

  void *ptr = allocator.Allocate(Layout(kCapacity / 2, kMinBlockSize));
  EXPECT_NE(ptr, nullptr);
  EXPECT_GE(ptr, mBuffer);
  EXPECT_LT(ptr, mBuffer + (kCapacity / 2));

  // Any further allocation should fail since we exhausted the partial capacity
  EXPECT_EQ(allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize)), nullptr);

  allocator.Deallocate(ptr);

  // Verify we can re-allocate after freeing
  void *ptr2 = allocator.Allocate(Layout(kCapacity / 2, kMinBlockSize));
  EXPECT_NE(ptr2, nullptr);
  allocator.Deallocate(ptr2);
}

TEST_F(BitmapBuddyAllocatorTest, PartialCapacityNonPowerOfTwoAllocation) {
  // Initialize with 3/4 of the maximum capacity (98304 bytes when kCapacity is 131072)
  const size_t kPartialSize = (kCapacity / 2) + (kCapacity / 4);
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer, kPartialSize)), kMinBlockSize);

  // We should be able to allocate one block of kCapacity / 2 and one block of kCapacity / 4
  void *ptr1 = allocator.Allocate(Layout(kCapacity / 2, kMinBlockSize));
  void *ptr2 = allocator.Allocate(Layout(kCapacity / 4, kMinBlockSize));
  EXPECT_NE(ptr1, nullptr);
  EXPECT_NE(ptr2, nullptr);

  // Any further allocation should fail since we exhausted the 3/4 partial capacity
  EXPECT_EQ(allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize)), nullptr);

  allocator.Deallocate(ptr1);
  allocator.Deallocate(ptr2);

  // Verify we can re-allocate both blocks after freeing
  void *ptr3 = allocator.Allocate(Layout(kCapacity / 2, kMinBlockSize));
  void *ptr4 = allocator.Allocate(Layout(kCapacity / 4, kMinBlockSize));
  EXPECT_NE(ptr3, nullptr);
  EXPECT_NE(ptr4, nullptr);
  allocator.Deallocate(ptr3);
  allocator.Deallocate(ptr4);
}

TEST_F(BitmapBuddyAllocatorTest, UnalignedRegionStart) {
  // Pass a region starting at an unaligned offset within a buffer.
  alignas(kMinBlockSize) uint8_t buffer[kCapacity + kMinBlockSize];
  const size_t kUnalignedOffset = 7;
  pw::ByteSpan unalignedRegion =
      pw::as_writable_bytes(pw::span(buffer + kUnalignedOffset, kCapacity));

  BitmapBuddyAllocator<kMaxOrder> allocator(unalignedRegion, kMinBlockSize);

  const size_t kMaxAlignment = allocator.getMaxAlignment();
  void *ptr = allocator.Allocate(Layout(kMinBlockSize, kMaxAlignment));
  EXPECT_NE(ptr, nullptr);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(ptr) % kMaxAlignment, 0U);
  EXPECT_GE(ptr, buffer + kUnalignedOffset);
  allocator.Deallocate(ptr);
}

TEST_F(BitmapBuddyAllocatorTest, SmallerNonPowerOfTwoRegion) {
  // Region smaller than bitmap capacity (kCapacity) and not a power of 2, with
  // trailing non-multiple bytes.
  const size_t kNumBlocks = 3;
  const size_t kExtraBytes = 57;
  const size_t kRegionSize = kNumBlocks * kMinBlockSize + kExtraBytes;

  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(mBuffer, kRegionSize)), kMinBlockSize);

  // We should be able to allocate 3 minimum blocks (usable size is capped to 3 * kMinBlockSize).
  void *ptr1 = allocator.Allocate(Layout(2 * kMinBlockSize, kMinBlockSize));
  void *ptr2 = allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize));
  EXPECT_NE(ptr1, nullptr);
  EXPECT_NE(ptr2, nullptr);

  // Any further allocation should fail since 3 * kMinBlockSize capacity is exhausted.
  EXPECT_EQ(allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize)), nullptr);

  allocator.Deallocate(ptr1);
  allocator.Deallocate(ptr2);
}

TEST_F(BitmapBuddyAllocatorTest, LargerNonPowerOfTwoRegion) {
  // Region larger than bitmap capacity (kCapacity) and not a power of 2.
  alignas(kMinBlockSize) uint8_t largeBuffer[kCapacity + 3 * kMinBlockSize + 42];
  BitmapBuddyAllocator<kMaxOrder> allocator(
      pw::as_writable_bytes(pw::span(largeBuffer)), kMinBlockSize);

  // Allocating full capacity should succeed.
  void *fullPtr = allocator.Allocate(Layout(kCapacity, kMinBlockSize));
  EXPECT_NE(fullPtr, nullptr);

  // Any additional allocation beyond kCapacity must fail.
  EXPECT_EQ(allocator.Allocate(Layout(kMinBlockSize, kMinBlockSize)), nullptr);

  allocator.Deallocate(fullPtr);
}

TEST_F(BitmapBuddyAllocatorTest, OddBlockCountNoCollision) {
  // Proves that when region size has an odd number of minimum blocks,
  // subsequent allocations do not return overlapping addresses due to
  // buddy tree tracking state bugs.
  constexpr size_t kNumBlocks = 4095;
  constexpr size_t kRegionSize = kNumBlocks * kMinBlockSize;
  alignas(kMinBlockSize) static uint8_t buffer[kRegionSize];

  BitmapBuddyAllocator<12> allocator(
      pw::as_writable_bytes(pw::span(buffer, kRegionSize)), kMinBlockSize);

  void *ptr1 = allocator.Allocate(Layout(1024, 16));
  void *ptr2 = allocator.Allocate(Layout(176, 4));
  void *ptr3 = allocator.Allocate(Layout(80, 8));

  EXPECT_NE(ptr1, nullptr);
  EXPECT_NE(ptr2, nullptr);
  EXPECT_NE(ptr3, nullptr);
  EXPECT_NE(ptr1, ptr2);
  EXPECT_NE(ptr2, ptr3);
  EXPECT_NE(ptr1, ptr3);

  allocator.Deallocate(ptr1);
  allocator.Deallocate(ptr2);
  allocator.Deallocate(ptr3);
}

}  // namespace
}  // namespace android::contexthub::data_flow
