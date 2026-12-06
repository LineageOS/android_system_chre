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

#include <cstring>
#include "pw_assert/assert.h"
#include "pw_bytes/bit.h"  // IWYU pragma: keep for countr_zero

namespace android::contexthub::data_flow {

namespace {

/**
 * Aligns a value up to the specified alignment.
 *
 * @param val The value to align.
 * @param alignment The alignment boundary. Must be a power of 2.
 * @return The aligned value.
 */
constexpr uintptr_t alignUp(uintptr_t val, size_t alignment) {
  PW_ASSERT((alignment & (alignment - 1)) == 0);  // Must be power of 2
  return (val + alignment - 1) & ~(alignment - 1);
}

/**
 * Calculates the aligned base address for the shared memory.
 *
 * @param sharedMemory The shared memory span.
 * @param blockLayout The layout of the blocks.
 * @return The aligned base address.
 */
uintptr_t calculateAlignedBase(pw::ByteSpan sharedMemory,
                               ::pw::allocator::Layout blockLayout) {
  uintptr_t start = reinterpret_cast<uintptr_t>(sharedMemory.data());
  return alignUp(start, blockLayout.alignment());
}

/**
 * Calculates the total number of blocks that can fit in the aligned shared
 * memory.
 *
 * @param alignedBase The aligned base address.
 * @param sharedMemory The shared memory span.
 * @param blockLayout The layout of the blocks.
 * @param bitmapStorage The bitmap storage span.
 * @return The total number of blocks.
 */
size_t calculateTotalBlocks(uintptr_t alignedBase, pw::ByteSpan sharedMemory,
                            ::pw::allocator::Layout blockLayout,
                            pw::span<uint64_t> bitmapStorage) {
  uintptr_t start = reinterpret_cast<uintptr_t>(sharedMemory.data());
  uintptr_t end = start + sharedMemory.size();
  size_t totalBlocks = 0;
  if (alignedBase < end) {
    size_t availableSize = end - alignedBase;
    totalBlocks = availableSize / blockLayout.size();
  }
  // Limit the number of blocks by the capacity of the provided bitmap.
  size_t maxBlocksFromBitmap = bitmapStorage.size() * 64;
  if (totalBlocks > maxBlocksFromBitmap) {
    totalBlocks = maxBlocksFromBitmap;
  }

  return totalBlocks;
}

}  // anonymous namespace

NonIntrusivePool::NonIntrusivePool(pw::ByteSpan sharedMemory,
                                   ::pw::allocator::Layout blockLayout,
                                   pw::span<uint64_t> bitmapStorage)
    : ::pw::allocator::Pool(::pw::allocator::Capabilities{}, blockLayout),
      mSharedMemory(sharedMemory),
      kAlignedBase(calculateAlignedBase(sharedMemory, blockLayout)),
      kTotalBlocks(calculateTotalBlocks(kAlignedBase, sharedMemory, blockLayout,
                                        bitmapStorage)),
      mBitmap(bitmapStorage) {
  // Initialize the bitmap to 0 (all blocks free).
  if (!mBitmap.empty()) {
    std::memset(mBitmap.data(), 0, mBitmap.size() * sizeof(uint64_t));
  }
}

void *NonIntrusivePool::DoAllocate() {
  if (kTotalBlocks == 0 || mBitmap.empty()) {
    return nullptr;
  }

  size_t numWords = mBitmap.size();
  for (size_t i = 0; i < numWords; ++i) {
    uint64_t word = mBitmap[i];
    if (word != ~0ULL) {
      uint64_t freeBits = ~word;
      size_t firstFreeBit = cpp20::countr_zero(freeBits);
      size_t globalIndex = i * 64 + firstFreeBit;

      if (globalIndex < kTotalBlocks) {
        setAllocated(globalIndex, true);
        mAllocatedCount++;
        return reinterpret_cast<void *>(kAlignedBase +
                                        globalIndex * layout().size());
      }
    }
  }

  return nullptr;
}

void NonIntrusivePool::DoDeallocate(void *ptr) {
  if (ptr == nullptr || kTotalBlocks == 0 || mBitmap.empty()) {
    return;
  }
  uintptr_t addr = reinterpret_cast<uintptr_t>(ptr);
  size_t offset = addr - kAlignedBase;
  size_t index = offset / layout().size();
  // In order, check whether the address is within the managed and aligned
  // range, is aligned to the block boundary, and is actually allocated.
  if (addr < kAlignedBase || index >= kTotalBlocks ||
      offset % layout().size() != 0 || !isAllocated(index)) {
    return;
  }

  setAllocated(index, false);
  mAllocatedCount--;
}

bool NonIntrusivePool::isAllocated(size_t index) const {
  size_t wordIndex = index / 64;
  size_t bitIndex = index % 64;
  return (mBitmap[wordIndex] & (1ULL << bitIndex)) != 0;
}

void NonIntrusivePool::setAllocated(size_t index, bool allocated) {
  size_t wordIndex = index / 64;
  size_t bitIndex = index % 64;
  if (allocated) {
    mBitmap[wordIndex] |= (1ULL << bitIndex);
  } else {
    mBitmap[wordIndex] &= ~(1ULL << bitIndex);
  }
}

}  // namespace android::contexthub::data_flow
