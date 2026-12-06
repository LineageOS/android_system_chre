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

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <tuple>

#include "pw_assert/assert.h"
#include "pw_bytes/bit.h"  // IWYU pragma: keep for bit_width and countr_zero
#include "pw_bytes/span.h"

namespace android::contexthub::data_flow {

namespace {

/** Returns a bitmask over the range [startBit, endBit]. */
constexpr uint64_t getBitmask(size_t startBit, size_t endBit) {
  return endBit - startBit + 1 < 64
             ? ((1ULL << (endBit - startBit + 1)) - 1) << startBit
             : ~0ULL;
}

/**
 * Returns a tuple containing (wordIdx, endNodeInWord, mask) for the word
 * covering the given node up to endNode:
 * - wordIdx is the index of the word containing the given node in the bitmap
 * - endNodeInWord is last node in the same word that is within the range of
 *   [node, endNode].
 * - mask is a bitmask which when applied to the word containing node will
 *   select nodes in the range [node, endNodeInWord].
 */
constexpr std::tuple<size_t, size_t, uint64_t> getWordMask(size_t node,
                                                           size_t endNode) {
  size_t wordIdx = node / 64;
  size_t bitStart = node % 64;
  size_t lastNodeInWord = wordIdx * 64 + 63;
  size_t endNodeInWord = std::min(lastNodeInWord, endNode);
  size_t bitEnd = endNodeInWord % 64;
  uint64_t mask = getBitmask(bitStart, bitEnd);
  return {wordIdx, endNodeInWord, mask};
}

/** Returns the maximum alignment given a minimum power of 2 block size. */
constexpr size_t getMaxAlignment(size_t minBlockSize) {
  return std::max(alignof(std::max_align_t), minBlockSize);
}

/** Returns the usable aligned memory region for the allocator. */
pw::ByteSpan getUsableRegion(pw::ByteSpan region, size_t minBlockSize,
                             size_t numLevels) {
  PW_ASSERT(minBlockSize > 0);
  PW_ASSERT((minBlockSize & (minBlockSize - 1)) == 0);
  PW_ASSERT(numLevels > 0);

  // Align the start of the region to ensure that any allocation will be able to
  // satisfy the maximum alignment requirement.
  const size_t kMaxAlignment = getMaxAlignment(minBlockSize);
  uintptr_t startAddr = reinterpret_cast<uintptr_t>(region.data());
  size_t misalignment = startAddr % kMaxAlignment;
  if (misalignment != 0) {
    size_t pad = kMaxAlignment - misalignment;
    PW_ASSERT(region.size() >= pad + minBlockSize);
    region = region.subspan(pad);
  }

  // Cap the usable size of the region based on the tracking bitmap capacity and
  // minimum block size.
  size_t maxCapacity = minBlockSize << (numLevels - 1);
  size_t usableSize = std::min(region.size(), maxCapacity);
  usableSize = (usableSize / minBlockSize) * minBlockSize;
  return region.first(usableSize);
}

}  // namespace

GenericBitmapBuddyAllocator::GenericBitmapBuddyAllocator(
    pw::ByteSpan region, size_t minBlockSize, size_t numLevels,
    pw::span<uint64_t> mapStorage, pw::span<uint32_t> freeCountsStorage)
    : pw::allocator::AbstractAllocator(kCapabilities),
      mRegion(getUsableRegion(region, minBlockSize, numLevels)),
      kMinBlockSize(minBlockSize),
      kNumLevels(numLevels),
      mMap(mapStorage),
      mFreeCounts(freeCountsStorage) {
  PW_ASSERT(mapStorage.size() >= ((1ULL << numLevels) + 63) / 64);
  PW_ASSERT(freeCountsStorage.size() >= numLevels);
  initializeBitmap();
}

void GenericBitmapBuddyAllocator::initializeBitmap() {
  // Initialize the bitmap to all free (or whole ancestor) and the free counts
  // to zero.
  std::fill(mMap.begin(), mMap.end(), ~0ULL);
  std::fill(mFreeCounts.begin(), mFreeCounts.end(), 0U);

  // Determine which blocks are actually available at the start. Starting at the
  // first leaf node, identify the largest allocatable block starting at the
  // same offset and increment the free count at the corresponding level. Move
  // to the leaf node at the offset right after that block and repeat the
  // process.
  const size_t kNumMinBlocks = mRegion.size() / kMinBlockSize;
  size_t blockIndex = 0, alignOrder = kNumLevels - 1;
  while (blockIndex < kNumMinBlocks) {
    size_t remainingBlocks = kNumMinBlocks - blockIndex;
    size_t sizeOrder =
        static_cast<size_t>(cpp20::bit_width(remainingBlocks) - 1);
    size_t order = std::min({alignOrder, sizeOrder, kNumLevels - 1});
    size_t level = (kNumLevels - 1) - order;
    mFreeCounts[level]++;

    blockIndex += (1ULL << order);
    alignOrder = static_cast<size_t>(cpp20::countr_zero(blockIndex));
  }

  // At each level, mark nodes beyond the end of the region as allocated so they
  // won't be mistaken for free nodes.
  for (size_t level = 0; level < kNumLevels; ++level) {
    size_t blockSize = kMinBlockSize << (kNumLevels - 1 - level);
    size_t blocksInside = mRegion.size() / blockSize;
    size_t startNode = (1ULL << level) + blocksInside;
    size_t endNode = (1ULL << (level + 1)) - 1;
    // Check that the first out-of-bounds node is actually within the level.
    if (startNode <= endNode) {
      setState(startNode, endNode, NodeState::kSplitOrAllocated);
    }
  }
}

size_t GenericBitmapBuddyAllocator::getMaxAlignment() const {
  return ::android::contexthub::data_flow::getMaxAlignment(kMinBlockSize);
}

void *GenericBitmapBuddyAllocator::DoAllocate(Layout layout) {
  const auto kMaxBlockSize = kMinBlockSize << (kNumLevels - 1);
  if (layout.size() == 0 || layout.size() > kMaxBlockSize ||
      layout.alignment() > getMaxAlignment()) {
    return nullptr;
  }

  // Determine the order of block required to satisfy the request. Bump up to a
  // block size that is large enough to guarantee the requested alignment.
  size_t effectiveSize = std::max(layout.size(), layout.alignment());
  size_t blockSize = kMinBlockSize;
  size_t order = 0;
  while (blockSize < effectiveSize) {
    blockSize <<= 1;
    order++;
  }
  PW_ASSERT(order < kNumLevels);

  // Find the smallest level containing a free block to allocate or split.
  size_t baseLevel = (kNumLevels - 1) - order;
  size_t level = baseLevel;
  while (level > 0 && mFreeCounts[level] == 0) {
    level--;
  }
  if (mFreeCounts[level] == 0) {
    return nullptr;
  }

  size_t freeNode = scanLevelForFreeNode(level);
  size_t allocatedNode = splitAndAllocate(freeNode, baseLevel);
  size_t offset = getBlockOffsetAtNode(allocatedNode);
  PW_ASSERT(offset + layout.size() <= mRegion.size());
  return mRegion.data() + offset;
}

void GenericBitmapBuddyAllocator::DoDeallocate(void *ptr) {
  // Calculate and validate the offset of the provided pointer.
  if (ptr == nullptr || mFreeCounts[0] == 1) {
    return;
  }
  const auto *bytePtr = static_cast<const std::byte *>(ptr);
  if (bytePtr < mRegion.data() || bytePtr >= mRegion.data() + mRegion.size()) {
    return;
  }
  auto offset = static_cast<size_t>(bytePtr - mRegion.data());
  if (offset % kMinBlockSize != 0) {
    return;
  }

  // Find the leaf node corresponding to the pointer offset.
  size_t leafIndex = offset / kMinBlockSize;
  size_t leafNode = leafIndex + (1ULL << (kNumLevels - 1));
  // Find the ancestor (possibly the same node) which was allocated.
  size_t node = findAllocatedAncestor(leafNode);
  PW_ASSERT(node);
  // Mark the node free.
  setState(node, NodeState::kFreeOrWholeAncestor);
  mFreeCounts[getLevel(node)]++;
  // Attempt to coalesce free buddies up the tree, starting at this node.
  coalesceBuddies(node);
}

GenericBitmapBuddyAllocator::NodeState GenericBitmapBuddyAllocator::getState(
    size_t node) const {
  size_t wordIdx = node / 64;
  PW_ASSERT(wordIdx < mMap.size());
  size_t bitIdx = node % 64;
  return static_cast<NodeState>((mMap[wordIdx] & (1ULL << bitIdx)) != 0);
}

void GenericBitmapBuddyAllocator::setState(size_t node, NodeState state) {
  size_t wordIdx = node / 64;
  PW_ASSERT(wordIdx < mMap.size());
  size_t bitIdx = node % 64;
  if (state == NodeState::kFreeOrWholeAncestor) {
    mMap[wordIdx] |= (1ULL << bitIdx);
  } else {
    mMap[wordIdx] &= ~(1ULL << bitIdx);
  }
}

void GenericBitmapBuddyAllocator::setState(size_t startNode, size_t endNode,
                                           NodeState state) {
  PW_ASSERT(startNode <= endNode);
  PW_ASSERT(startNode / 64 < mMap.size());
  PW_ASSERT(endNode / 64 < mMap.size());
  while (startNode <= endNode) {
    auto [wordIdx, endNodeInWord, mask] = getWordMask(startNode, endNode);
    if (state == NodeState::kFreeOrWholeAncestor) {
      mMap[wordIdx] |= mask;
    } else {
      mMap[wordIdx] &= ~mask;
    }
    startNode = endNodeInWord + 1;
  }
}

size_t GenericBitmapBuddyAllocator::getLevel(size_t node) const {
  return cpp20::bit_width(node) - 1;
}

size_t GenericBitmapBuddyAllocator::getBlockOffsetAtNode(size_t node) const {
  size_t level = getLevel(node);
  size_t blockSize = kMinBlockSize << (kNumLevels - 1 - level);
  return (node - (1ULL << level)) * blockSize;
}

size_t GenericBitmapBuddyAllocator::scanLevelForFreeNode(size_t level) const {
  size_t node = 1ULL << level;
  size_t endNode = (1ULL << (level + 1)) - 1;
  while (node <= endNode) {
    // Find the word containing the starting node, masking it for bits within
    // the given level.
    auto [wordIdx, endNodeInWord, mask] = getWordMask(node, endNode);
    uint64_t word = mMap[wordIdx] & mask;

    // Find and validate a candidate free node. On failure, skip the subtree of
    // its allocated or free ancestor and retry as long as there are more
    // candidate nodes in the current word.
    do {
      if (word == 0) {
        node = endNodeInWord + 1;
        break;  // Skip this word if there are no more candidate free nodes.
      }
      size_t firstSetBit = cpp20::countr_zero(word);
      node = wordIdx * 64 + firstSetBit;

      // If the nearest whole ancestor is the node itself, it is free.
      size_t ancestor = findWholeAncestor(node);
      if (ancestor == node) {
        return node;
      }

      // Skip the subtree below the whole ancestor. Clear any associated
      // bits in the mask.
      node = (ancestor + 1) << (level - getLevel(ancestor));
      size_t unmaskEndBit = std::min(node - 1, endNodeInWord) % 64;
      word &= ~getBitmask(firstSetBit, unmaskEndBit);
    } while (node <= endNodeInWord);
  }
  [[unlikely]];
  PW_ASSERT(node <= endNode);
  return 0;
}

size_t GenericBitmapBuddyAllocator::findAllocatedAncestor(size_t node) const {
  if (getState(node) == NodeState::kSplitOrAllocated) {
    // We will only call this on a potential free node (therefore getState(node)
    // is true) or on a potential allocated node (i.e. not split), therefore the
    // node must be allocated.
    return node;
  } else if (node == 1) {
    return 0;  // The root node is necessarily available as it has no parents.
  }
  do {
    // Move up the tree until we hit the split or allocated ancestor.
    node /= 2;
  } while (getState(node) == NodeState::kFreeOrWholeAncestor && node > 1);
  PW_ASSERT(node >= 1);
  PW_ASSERT(getState(node) != NodeState::kFreeOrWholeAncestor);
  // If both children are not split or allocated, the node was allocated,
  // otherwise it has been split.
  if (getState(node * 2) == NodeState::kFreeOrWholeAncestor &&
      getState(node * 2 + 1) == NodeState::kFreeOrWholeAncestor) {
    return node;
  }
  return 0;
}

size_t GenericBitmapBuddyAllocator::findWholeAncestor(size_t node) const {
  PW_ASSERT(getState(node) == NodeState::kFreeOrWholeAncestor);
  // If a node and its buddy are both kFreeOrWholeAncestor, then their parent or
  // some higher ancestor must be whole.
  while (node > 1 && getState(node) == NodeState::kFreeOrWholeAncestor &&
         getState(node ^ 1) == NodeState::kFreeOrWholeAncestor) {
    node /= 2;
  }
  return node;
}

size_t GenericBitmapBuddyAllocator::splitAndAllocate(size_t node,
                                                     size_t targetLevel) {
  PW_ASSERT(targetLevel < kNumLevels);
  auto level = getLevel(node);
  do {
    setState(node, NodeState::kSplitOrAllocated);
    mFreeCounts[level]--;
    if (level++ < targetLevel) {
      // If we haven't yet reached the target level, move down the tree and
      // increase the free count at the next level.
      node *= 2;
      mFreeCounts[level] += 2;
    }
  } while (level <= targetLevel);
  return node;
}

void GenericBitmapBuddyAllocator::coalesceBuddies(size_t node) {
  auto level = getLevel(node);
  while (node > 1) {
    size_t buddy = node ^ 1;
    if (getState(buddy) == NodeState::kSplitOrAllocated) {
      return;  // The buddy isn't free, can't coalesce.
    }
    // Remove the buddies from the free count and add the parent.
    mFreeCounts[level] -= 2;
    mFreeCounts[--level]++;
    node /= 2;
    setState(node, NodeState::kFreeOrWholeAncestor);
  }
}

}  // namespace android::contexthub::data_flow
