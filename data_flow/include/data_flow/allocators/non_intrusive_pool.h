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

#pragma once

#include <array>
#include <cstdint>

#include "chre/util/non_copyable.h"
#include "pw_allocator/pool.h"
#include "pw_bytes/span.h"

namespace android::contexthub::data_flow {

/**
 * A non-intrusive pool allocator that implements the pw::allocator::Pool
 * interface.
 *
 * Unlike typical pool allocators (like pw::allocator::TypedPool) which may
 * store free list pointers or other metadata inside the unallocated blocks
 * within the managed memory itself (intrusive), this implementation stores all
 * allocation metadata in a separate bitmap.
 *
 * To prevent dynamic allocation from the heap, the storage for the bitmap
 * must be provided to the constructor (e.g., from a std::array in a derived
 * class).
 *
 * This non-intrusive design is critical when the managed memory is shared with
 * a less trusted entity (e.g., a host processor in a CHRE data flow setup) that
 * has write access to the shared memory. By keeping the allocator metadata in
 * CHRE's private memory, we prevent the host from corrupting the allocator
 * state.
 */
class NonIntrusivePool : public ::pw::allocator::Pool,
                         public ::chre::NonCopyable {
 public:
  /**
   * Constructs a NonIntrusivePool.
   *
   * @param sharedMemory The shared memory region to manage.
   * @param blockLayout The layout of the blocks to allocate.
   * @param bitmapStorage The storage to use for the allocation tracking bitmap.
   */
  NonIntrusivePool(pw::ByteSpan sharedMemory,
                   ::pw::allocator::Layout blockLayout,
                   pw::span<uint64_t> bitmapStorage);
  virtual ~NonIntrusivePool() = default;

  /** Returns true if no blocks are allocated. */
  bool isEmpty() const {
    return mAllocatedCount == 0;
  }

  /** Returns the number of currently allocated blocks. */
  size_t allocatedCount() const {
    return mAllocatedCount;
  }

 private:
  // From pw::allocator::Pool
  void *DoAllocate() override;

  // From pw::Deallocator (via Pool)
  void DoDeallocate(void *ptr) override;

  bool isAllocated(size_t index) const;
  void setAllocated(size_t index, bool allocated);

  //! The raw shared memory region managed by this pool.
  pw::ByteSpan mSharedMemory;

  //! The base address aligned to the block layout alignment.
  const uintptr_t kAlignedBase;

  //! The total number of blocks that can fit in the aligned shared memory.
  const size_t kTotalBlocks;

  //! Number of currently allocated blocks.
  size_t mAllocatedCount = 0;

  //! Bitmap to track allocation status. 1 bit per block.
  //! 0 indicates the block is free, 1 indicates it is allocated.
  pw::span<uint64_t> mBitmap;
};

/**
 * A derived NonIntrusivePool that allocates its bitmap storage as a static
 * std::array internally.
 */
template <size_t kNumBlocks>
class InlineNonIntrusivePool : public NonIntrusivePool {
 public:
  static constexpr size_t kBitmapSize = (kNumBlocks + 63) / 64;

  InlineNonIntrusivePool(pw::ByteSpan sharedMemory,
                         ::pw::allocator::Layout blockLayout)
      : NonIntrusivePool(sharedMemory, blockLayout, mBitmapStorage) {}

 private:
  std::array<uint64_t, kBitmapSize> mBitmapStorage{};
};

/**
 * A typed NonIntrusivePool that derives its block layout and bitmap size
 * from the template parameters.
 */
template <typename T, size_t kBlockCount>
class TypedInlineNonIntrusivePool : public InlineNonIntrusivePool<kBlockCount> {
 public:
  TypedInlineNonIntrusivePool(pw::ByteSpan sharedMemory)
      : InlineNonIntrusivePool<kBlockCount>(sharedMemory,
                                            ::pw::allocator::Layout::Of<T>()) {}
};

}  // namespace android::contexthub::data_flow
