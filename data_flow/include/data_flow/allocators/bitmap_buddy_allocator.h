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
#include <cstddef>
#include <cstdint>

#include "pw_allocator/abstract_allocator.h"
#include "pw_assert/assert.h"
#include "pw_bytes/span.h"
#include "pw_span/span.h"

namespace android::contexthub::data_flow {

/**
 * A buddy allocator which uses provided external storage to track allocations
 * and free blocks rather than using intrusive constructs. This is suitable for
 * allocations in shared memory regions which could be corrupted.
 */
class GenericBitmapBuddyAllocator : public pw::allocator::AbstractAllocator {
 public:
  static constexpr Capabilities kCapabilities = Capabilities{0};

  /**
   * Constructs the allocator with external tracking storage.
   *
   * @param region The managed memory region. Must be aligned to the maximum of
   * minBlockSize and alignof(std::max_align_t).
   * @param minBlockSize The minimum allocation unit (must be a power of 2)
   * @param numLevels Number of levels (buckets) in the tree. Max capacity =
   * minBlockSize << (numLevels - 1)
   * @param mapStorage External buffer for the bitmap. Must be at least
   * (1 << numLevels) / 64 words
   * @param freeCountsStorage External buffer for the free block counts. Must
   * have at least numLevels entries
   */
  GenericBitmapBuddyAllocator(pw::ByteSpan region, size_t minBlockSize,
                              size_t numLevels, pw::span<uint64_t> mapStorage,
                              pw::span<uint32_t> freeCountsStorage);

  /** Returns the maximum guaranteed alignment for allocations. */
  size_t getMaxAlignment() const;

 protected:
  void *DoAllocate(Layout layout) override;
  void DoDeallocate(void *ptr) override;

 private:
  /** Constants representing the meaning of a bit in the map. */
  enum class NodeState : bool {
    // 1: The node is free or is descended from a whole free or allocated node
    kFreeOrWholeAncestor = true,
    // 0: The node is allocated or split
    kSplitOrAllocated = false,
  };

  /** Initializes the bitmap storage and free block counts for the allocator. */
  void initializeBitmap();

  /** Gets the state of the given node. */
  NodeState getState(size_t node) const;

  /** Sets the state of the given node. */
  void setState(size_t node, NodeState state);

  /** Sets the state of a range of nodes [startNode, endNode]. */
  void setState(size_t startNode, size_t endNode, NodeState state);

  /** Returns the level of the given node index. */
  size_t getLevel(size_t node) const;

  /** Returns the offset of the block represented by a node. */
  size_t getBlockOffsetAtNode(size_t node) const;

  /** Scans a tree level known to contain a free node for the first one. */
  size_t scanLevelForFreeNode(size_t level) const;

  /**
   * Finds the nearest node in the ancestor tree of the given node (including
   * itself) that is either allocated or split, returning the node if allocated
   * and 0 if split.
   *
   * Assumes that either node is the root (1) or some node in its ancestry tree
   * (possibly itself) has been allocated or split.
   */
  size_t findAllocatedAncestor(size_t node) const;

  /**
   * Finds the nearest node in the ancestor tree of the given node (including
   * itself) that is whole (either free or allocated). Assumes that the node
   * state is kNodeState::kFreeOrWholeAncestor.
   */
  size_t findWholeAncestor(size_t node) const;

  /**
   * Returns a node within the subtree whose root is the given node at the
   * target level.
   */
  size_t splitAndAllocate(size_t node, size_t targetLevel);

  /** Iteratively coalesces free buddy blocks upwards starting from node. */
  void coalesceBuddies(size_t node);

  pw::ByteSpan mRegion;
  const size_t kMinBlockSize;
  const size_t kNumLevels;

  pw::span<uint64_t> mMap;
  pw::span<uint32_t> mFreeCounts;
};

/**
 * Variant templated on the maximum order of the tree which contains the
 * metadata storage, the size of which depends only on the template parameter.
 */
template <size_t kMaxOrder>
class BitmapBuddyAllocator : public GenericBitmapBuddyAllocator {
 public:
  static constexpr size_t kNumLevels = kMaxOrder + 1;

  /**
   * Constructs the allocator.
   *
   * @param region The managed memory region. Must be at least
   * minBlockSize << kMaxOrder
   * @param minBlockSize The minimum allocation unit (must be a power of 2)
   */
  BitmapBuddyAllocator(pw::ByteSpan region, size_t minBlockSize)
      : GenericBitmapBuddyAllocator(region, minBlockSize, kNumLevels,
                                    mMapStorage, mFreeCountsStorage) {
    PW_ASSERT(region.size() >= minBlockSize);
  }

 private:
  static constexpr size_t kMapBits = 1ULL << kNumLevels;
  static constexpr size_t kMapWords = (kMapBits + 63) / 64;

  std::array<uint64_t, kMapWords> mMapStorage;
  std::array<uint32_t, kNumLevels> mFreeCountsStorage;
};

}  // namespace android::contexthub::data_flow
