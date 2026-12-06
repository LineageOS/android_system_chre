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

#define PW_LOG_MODULE_NAME "DATA_FLOW.Allocator"

#include "data_flow/data_flow_allocator.h"

#include <algorithm>
#include <cstddef>

#include "pw_assert/assert.h"
#include "pw_log/log.h"

namespace android::contexthub::data_flow {
namespace {

constexpr uint32_t nextPowerOf2(uint32_t v) {
  if (v == 0) {
    return 1;
  }
  v--;
  v |= v >> 1;
  v |= v >> 2;
  v |= v >> 4;
  v |= v >> 8;
  v |= v >> 16;
  v++;
  return v;
}

constexpr size_t alignUp(size_t val, size_t alignment) {
  return (val + alignment - 1) & ~(alignment - 1);
}

}  // namespace

DataFlowAllocator::DataFlowAllocator(pw::ByteSpan region,
                                     pw::Allocator *localAllocator)
    : pw::allocator::AbstractAllocator(pw::allocator::Capabilities()),
      mBuddyAllocator(region, kMinBlockSize),
      mLocalAllocator(localAllocator != nullptr ? localAllocator
                                                : &mBuddyAllocator) {
  PW_ASSERT(region.size() >= kMinBlockSize + kMetadataBlockSize);
  PW_LOG_INFO(
      "Initialized DataFlowAllocator managing %zu bytes (localAllocator=%s)",
      region.size(), localAllocator != nullptr ? "custom" : "mBuddyAllocator");
}

DataFlowAllocator::~DataFlowAllocator() {
  // Clean up all of the metadata pools if any are still active.
  if (auto poolCount = mMetadataPools.size(); poolCount > 0) {
    PW_LOG_ERROR("%zu active metadata pools at destruction time", poolCount);
  }
  while (!mMetadataPools.empty()) {
    MetadataPoolNode &node = mMetadataPools.front();
    mMetadataPools.pop_front();
    if (!mDefaultPoolNode.has_value() || &node != &*mDefaultPoolNode) {
      mLocalAllocator->Delete(&node);
    }
  }
}

pw::Result<void *> DataFlowAllocator::allocateMetadata() {
  // Try allocating from existing pools
  for (auto &node : mMetadataPools) {
    void *ptr = node.pool.Allocate();
    if (ptr != nullptr) {
      return ptr;
    }
  }

  // Allocate a new metadata block from shared memory
  void *sharedBlock = mBuddyAllocator.Allocate(kMetadataBlockLayout);
  if (sharedBlock == nullptr) {
    PW_LOG_ERROR(
        "Failed to allocate a new metadata block (1KB) from buddy allocator: "
        "out of memory");
    return pw::Status::ResourceExhausted();
  }

  // Initialize the NonIntrusivePool for managing the new metadata block
  MetadataPoolNode *node = nullptr;
  if (!mDefaultPoolNode.has_value()) {
    node = &mDefaultPoolNode.emplace(sharedBlock);
    PW_LOG_DEBUG("Initialized default metadata pool");
  } else {
    node = mLocalAllocator->New<MetadataPoolNode>(sharedBlock);
    if (node == nullptr) {
      mBuddyAllocator.Deallocate(sharedBlock);
      PW_LOG_ERROR("Failed to allocate metadata pool from the local allocator");
      return pw::Status::ResourceExhausted();
    }
    PW_LOG_DEBUG("Dynamically allocated metadata pool");
  }

  mMetadataPools.push_front(*node);
  return node->pool.Allocate();
}

bool DataFlowAllocator::deallocateMetadata(void *ptr) {
  PW_ASSERT(ptr != nullptr);
  for (auto it = mMetadataPools.begin(); it != mMetadataPools.end(); ++it) {
    if (!it->contains(ptr)) {
      continue;
    }
    it->pool.Deallocate(ptr);
    PW_LOG_DEBUG("Deallocated metadata slot: ptr=%p", ptr);
    if (it->pool.isEmpty()) {
      // If the pool is now empty, return the storage to the backing allocator
      MetadataPoolNode &node = *it;
      mMetadataPools.remove(node);
      mBuddyAllocator.Deallocate(
          reinterpret_cast<void *>(node.sharedBlockAddr));

      // Deinitialize/deallocate the tracking structure
      if (mDefaultPoolNode.has_value() && &*mDefaultPoolNode == &node) {
        mDefaultPoolNode.reset();
        PW_LOG_DEBUG("Deinitialized default metadata pool");
      } else {
        mLocalAllocator->Delete(&node);
        PW_LOG_DEBUG("Deallocated dynamic metadata pool");
      }
    }
    return true;
  }
  return false;  // Not a metadata slot
}

pw::Result<DataFlowAllocator::AllocConfig> DataFlowAllocator::calculateConfig(
    size_t elementSize, size_t elementAlign, size_t minElements,
    size_t maxElements, ::pw::allocator::Layout blockHeaderLayout) {
  if (elementSize == 0 || maxElements == 0 || minElements > maxElements) {
    PW_LOG_ERROR(
        "Invalid arguments to calculateConfig: elementSize=%zu, "
        "minElements=%zu, maxElements=%zu",
        elementSize, minElements, maxElements);
    return pw::Status::InvalidArgument();
  }

  size_t selectedBlockSize = 0;
  size_t selectedMinBlockCount = 0;
  size_t selectedMaxBlockCount = 0;
  size_t selectedBlockCapacity = 0;
  float minCost = -1.0f;

  // Determine the maximum number of blocks (k) to split maxElements into.
  // We cap this at kMaxBlocksPerDataFlow to prevent excessive traversal
  // overhead.
  size_t maxK = std::min(maxElements, kMaxBlocksPerDataFlow);
  if (maxK == 0) {
    maxK = 1;
  }

  // Iterate through all possible block counts (k) to evaluate their memory
  // costs.
  for (size_t k = 1; k <= maxK; ++k) {
    // 1. Calculate the target elements per block and minimum block size
    // requirement.
    size_t cTarget = (maxElements + k - 1) / k;  // ceil(maxElements / k)

    // Account for padding between header and first element due to element
    // alignment.
    size_t effectiveHeaderSize =
        alignUp(blockHeaderLayout.size(), elementAlign);
    size_t minBlockSizeReq = effectiveHeaderSize + cTarget * elementSize;
    if (minBlockSizeReq < kMetadataSlotSize) {
      minBlockSizeReq = kMetadataSlotSize;
    }

    // 2. Align the block size to the nearest power of 2 (Physical block size).
    size_t blockSize =
        std::max<size_t>(nextPowerOf2(minBlockSizeReq), kMinBlockSize);

    // 3. Calculate the actual maximized capacity of the block.
    // Note: Mathematically guaranteed that usableBlockSize >=
    // effectiveHeaderSize and cFinal >= 1.
    size_t usableBlockSize = blockSize;
    size_t cFinal = (usableBlockSize - effectiveHeaderSize) / elementSize;

    // 4. Calculate memory waste at minimum load.
    size_t blocksNeededAtMin = (minElements + cFinal - 1) / cFinal;
    float wMin = static_cast<float>(blocksNeededAtMin * blockSize) -
                 static_cast<float>(minElements * elementSize);

    // 5. Calculate memory waste at maximum load.
    float wMax = static_cast<float>(k * blockSize) -
                 static_cast<float>(maxElements * elementSize);

    // 6. Compute total cost as a weighted sum of waste at minimum and maximum
    // loads. We assume the queue operates at or near its minimum capacity
    // (minElements) for the vast majority of its lifetime (e.g., 80% of the
    // time), only expanding to maxElements during transient traffic spikes (20%
    // of the time). Thus, we heavily penalize waste at minimum load to optimize
    // for the common case.
    // TODO(b/500044217): Consider making these weights configurable parameters
    // with these defaults.
    float cost = 0.8f * wMin + 0.2f * wMax;

    // 7. Track the configuration with the minimum cost.
    if (minCost < 0.0f || cost < minCost) {
      minCost = cost;
      selectedBlockSize = blockSize;
      selectedMinBlockCount = blocksNeededAtMin;
      selectedMaxBlockCount = k;
      selectedBlockCapacity = cFinal;
    }
  }

  if (selectedBlockSize == 0) {
    PW_LOG_ERROR(
        "Failed to find a valid block configuration for elementSize=%zu, "
        "minElements=%zu, maxElements=%zu",
        elementSize, minElements, maxElements);
    return pw::Status::Internal();
  }

  // The blockLayout returned represents the USABLE layout of the block,
  // which is (physical block size - buddy overhead). This can be passed
  // directly to Allocate().
  size_t minRequiredBytes =
      selectedMaxBlockCount * selectedBlockSize + kMetadataBlockSize;
  return AllocConfig{
      .blockLayout = ::pw::allocator::Layout(
          selectedBlockSize,
          std::max(elementAlign, blockHeaderLayout.alignment())),
      .blockCapacity = selectedBlockCapacity,
      .minBlockCount = selectedMinBlockCount,
      .maxBlockCount = selectedMaxBlockCount,
      .minRequiredBytes = minRequiredBytes,
  };
}

void *DataFlowAllocator::DoAllocate(::pw::allocator::Layout layout) {
  if (layout.size() < kMetadataSlotSize) {
    auto result = allocateMetadata();
    if (result.ok()) {
      PW_LOG_DEBUG("Allocated metadata slot: ptr=%p, size=%zu", *result,
                   layout.size());
      return *result;
    }
    PW_LOG_ERROR("Metadata slot allocation failed for size=%zu: status=%d",
                 layout.size(), static_cast<int>(result.status().code()));
    return nullptr;
  } else {
    void *allocated = mBuddyAllocator.Allocate(layout);
    if (allocated != nullptr) {
      PW_LOG_DEBUG("Allocated data block: ptr=%p, size=%zu, alignment=%zu",
                   allocated, layout.size(), layout.alignment());
    } else {
      PW_LOG_ERROR(
          "Data block allocation failed from buddy allocator: size=%zu, "
          "alignment=%zu",
          layout.size(), layout.alignment());
    }
    return allocated;
  }
}

void DataFlowAllocator::DoDeallocate(void *ptr) {
  if (ptr == nullptr) {
    return;
  }
  if (!deallocateMetadata(ptr)) {
    PW_LOG_INFO("Deallocating data block: ptr=%p", ptr);
    mBuddyAllocator.Deallocate(ptr);
  }
}

}  // namespace android::contexthub::data_flow
