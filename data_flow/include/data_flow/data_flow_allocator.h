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

#include <cstddef>
#include <cstdint>
#include <optional>

#include "data_flow/allocators/bitmap_buddy_allocator.h"
#include "data_flow/allocators/non_intrusive_pool.h"
#include "pw_allocator/abstract_allocator.h"
#include "pw_allocator/layout.h"
#include "pw_bytes/span.h"
#include "pw_containers/intrusive_list.h"
#include "pw_result/result.h"

namespace android::contexthub::data_flow {

/**
 * A specialized routing allocator optimized for the CHRE Data Flow framework.
 *
 * In CHRE Data Flow, multiple independent queues (dataflows) share a single
 * backing memory region. Traditional general-purpose allocators suffer from
 * severe fragmentation when mixing small, long-lived queue metadata allocations
 * with large, transient data block allocations.
 *
 * To solve this, DataFlowAllocator implements a size-based routing strategy:
 *
 * 1. **Co-located Metadata Allocation (< 80B)**:
 *    All small allocations (less than `kMetadataSlotSize`, i.e., 80B, which
 * covers all queue metadata structures) are routed to a custom block-based
 * allocator. This allocator groups these small allocations into contiguous
 * blocks of size `kMetadataBlockSize` (1024B) allocated from the backing
 * allocator. This co-location prevents small metadata slots from interleaving
 * with large data blocks, eliminating external fragmentation.
 *
 * 2. **Pre-calculated Data Allocation (>= 80B)**:
 *    Large data block allocations are routed directly to the backing Buddy
 * Allocator. The size and count of these data blocks are **pre-calculated** by
 * the cost model
 *    (`calculateConfig`) based on each dataflow's specific requirements
 * (element size, capacity limits, alignment). The cost model ensures that the
 * usable block size fits perfectly into power-of-2 physical blocks (aligned to
 * `kMinBlockSize`, i.e., 256B), minimizing both internal waste (within the
 * block) and external fragmentation (in the buddy allocator).
 *
 * By combining co-located metadata blocks with pre-calculated data block
 * layouts, DataFlowAllocator enables highly efficient, predictable, and
 * fragmentation-free memory sharing among multiple concurrent dataflows in
 * resource-constrained CHRE environments.
 */
class DataFlowAllocator : public ::pw::allocator::AbstractAllocator {
 public:
  /**
   * Configuration for a dataflow allocation calculated by the cost model.
   *
   * This structure defines the optimal block size and count constraints
   * for a queue.
   */
  struct AllocConfig {
    /**
     * The optimal layout of the data blocks to allocate.
     *
     * IMPORTANT: The caller (the queue) should pass this layout directly
     * to the allocator's `Allocate` function to allocate data blocks.
     * The size of this layout represents the USABLE block size (physical
     * block size minus buddy allocator overhead), which ensures that the
     * allocated physical block matches the power-of-2 size calculated
     * by the cost model without rounding up to the next power of 2.
     */
    ::pw::allocator::Layout blockLayout;

    /**
     * The optimized number of elements that fit in a single data block.
     * The queue should use this value as its block capacity.
     */
    size_t blockCapacity = 0;

    /**
     * The minimum number of blocks the queue should pre-allocate to satisfy
     * its minimum capacity requirement.
     */
    size_t minBlockCount = 0;

    /**
     * The maximum number of blocks the queue is allowed to allocate.
     * The queue should not expand beyond this limit.
     */
    size_t maxBlockCount = 0;

    /**
     * The minimum memory space (in bytes) required to support this
     * configuration (includes all allocator and block overhead).
     */
    size_t minRequiredBytes = 0;
  };

  // Fixed size for all metadata slots, also serves as the threshold
  // to distinguish metadata (< 80B) and data blocks (>= 80B)
  static constexpr size_t kMetadataSlotSize = 80;

  // --- Constructors and Destructors ---

  /**
   * Constructs a DataFlowAllocator managing the given memory region.
   *
   * @param region Writable span of memory to be managed by this allocator.
   *               Must be at least kMinBlockSize + kMetadataBlockSize bytes.
   * @param localAllocator Optional producer-local allocator for metadata
   * tracking. If nullptr, defaults to &mBuddyAllocator.
   */
  explicit DataFlowAllocator(pw::ByteSpan region,
                             pw::Allocator *localAllocator = nullptr);
  virtual ~DataFlowAllocator();

  // Disable copy and move
  DataFlowAllocator(const DataFlowAllocator &) = delete;
  DataFlowAllocator &operator=(const DataFlowAllocator &) = delete;
  DataFlowAllocator(DataFlowAllocator &&) = delete;
  DataFlowAllocator &operator=(DataFlowAllocator &&) = delete;

  // --- Static Methods ---

  /**
   * Calculates the optimal configuration for a dataflow.
   *
   * @param elementSize Size of each element in bytes.
   * @param elementAlign Alignment requirement for elements in bytes.
   * @param minElements Minimum number of elements the queue should hold.
   * @param maxElements Maximum number of elements the queue should hold.
   * @param blockHeaderSize Size of the queue's block header in bytes.
   * @return The calculated configuration, or error status.
   */
  static pw::Result<AllocConfig> calculateConfig(
      size_t elementSize, size_t elementAlign, size_t minElements,
      size_t maxElements, ::pw::allocator::Layout blockHeaderLayout);

 private:
  // Backing Buddy Allocator configuration:
  // The maximum order of the buddy allocator refers both to the maximum number
  // of smallest-sized blocks that can be allocated (2^kMaxBuddyOrder) and the
  // ratio of the maximum size block to the smallest size block. The buddy
  // allocator bitmap size is 2^(kMaxBuddyOrder + 1) bits, represented as
  // 2^(kMaxBuddyOrder - 5) 64-bit words. Given kMaxBuddyOrder = 14, the bitmap
  // is 2^15 bits (32K) in size, requiring 512B (+ minor overhead).
  static constexpr size_t kMaxBuddyOrder = 14;
  using BackingAllocator = BitmapBuddyAllocator<kMaxBuddyOrder>;

  // The minimum buddy block size. Given kMaxBuddyOrder, the buddy allocator can
  // support allocations from 256B to 4MB.
  static constexpr size_t kMinBlockSize = 256;

  // The size of metadata pools allocated from the backing allocator.
  static constexpr size_t kMetadataBlockSize = 1024;

  // Type representing a single metadata slot
  struct alignas(std::max_align_t) MetadataSlot {
    std::array<std::byte, kMetadataSlotSize> data;
  };

  // Pre-defined layout for a metadata block in shared memory
  static constexpr ::pw::allocator::Layout kMetadataBlockLayout{
      kMetadataBlockSize, alignof(MetadataSlot)};

  static constexpr size_t kMaxBlocksPerDataFlow = 64;
  static constexpr size_t kSlotsPerBlock =
      kMetadataBlockSize / kMetadataSlotSize;

  struct MetadataPoolNode
      : public ::pw::containers::future::IntrusiveList<MetadataPoolNode>::Item {
    InlineNonIntrusivePool<kSlotsPerBlock> pool;
    uintptr_t sharedBlockAddr = 0;

    explicit MetadataPoolNode(void *sharedBlock)
        : pool(pw::ByteSpan(static_cast<std::byte *>(sharedBlock),
                            kMetadataBlockSize),
               ::pw::allocator::Layout::Of<MetadataSlot>()),
          sharedBlockAddr(reinterpret_cast<uintptr_t>(sharedBlock)) {}

    bool contains(void *ptr) const {
      auto addr = reinterpret_cast<uintptr_t>(ptr);
      return addr >= sharedBlockAddr &&
             addr < sharedBlockAddr + kMetadataBlockSize;
    }
  };

  // pw::Allocator implementation
  void *DoAllocate(::pw::allocator::Layout layout) override;
  void DoDeallocate(void *ptr) override;

  // Helpers for metadata allocation
  pw::Result<void *> allocateMetadata();
  bool deallocateMetadata(void *ptr);

  BackingAllocator mBuddyAllocator;
  pw::Allocator *mLocalAllocator;

  // Storage for a single default metadata pool's state to avoid dynamic
  // allocation by default.
  std::optional<MetadataPoolNode> mDefaultPoolNode;

  // The list of all active metadata pools
  ::pw::containers::future::IntrusiveList<MetadataPoolNode> mMetadataPools;
};

}  // namespace android::contexthub::data_flow
