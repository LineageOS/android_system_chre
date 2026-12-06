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
#include <cstdlib>
#include <unordered_map>

#include "data_flow/queue_defs.h"

namespace chre {

/** Fake implementation of PlatformSharedDataRegionManagerBase for testing. */
class PlatformSharedDataRegionManagerBase {
 public:
  PlatformSharedDataRegionManagerBase() = default;
  virtual ~PlatformSharedDataRegionManagerBase() {
    for (auto &pair : mAllocatedBuffers) {
      std::free(pair.second);
    }
  }

  /**
   * Sets the allocator region for a region with the given ID. Visible for
   * testing.
   *
   * @param allocatorRegion The allocator region to set for the region.
   */
  void setRegion(const ::android::contexthub::data_flow::Region &region);

  /**
   * Clears the region. Visible for testing.
   */
  void clearRegion();

  /** Visible for testing. */
  size_t getNumCallsToAllocateRegion() const {
    return mNumCallsToAllocateRegion;
  }

  /** Visible for testing. */
  void resetNumCallsToAllocateRegion() {
    mNumCallsToAllocateRegion = 0;
  }

  /** Visible for testing. */
  size_t getNumCallsToDeallocateRegion() const {
    return mNumCallsToDeallocateRegion;
  }

  /** Visible for testing. */
  void resetNumCallsToDeallocateRegion() {
    mNumCallsToDeallocateRegion = 0;
  }

  /**
   * Sets whether sink endpoints on the given hub need a separate metadata
   * region. Visible for testing.
   *
   * @param sinkOnHubRequiresSeparateMetadataRegion Whether sink endpoints on
   * the given hub need a separate metadata region.
   */
  void setSinkOnHubRequiresSeparateMetadataRegion(
      bool sinkOnHubRequiresSeparateMetadataRegion) {
    mSinkOnHubRequiresSeparateMetadataRegion =
        sinkOnHubRequiresSeparateMetadataRegion;
  }

  /**
   * Sets whether to use a new region each time. Visible for testing.
   *
   * @param useNewRegionEachTime Whether to use a new region each time.
   */
  void setUseNewRegionEachTime(bool useNewRegionEachTime) {
    mUseNewRegionEachTime = useNewRegionEachTime;
  }

  /**
   * Invalidates a region with the given ID. Visible for testing.
   *
   * @param regionId The ID of the region to invalidate.
   */
  void invalidateRegion(int32_t regionId);

  /**
   * Returns the last allocated region ID. Visible for testing.
   *
   * @return The last allocated region ID.
   */
  int32_t getLastAllocatedRegionId() const {
    return mLastAllocatedRegionId;
  }

  /**
   * Gets the allocated buffer for the region. Visible for testing.
   *
   * @param regionId The ID of the region.
   * @return The buffer, or nullptr if not found.
   */
  void *getAllocatedBuffer(int32_t regionId) const {
    auto it = mAllocatedBuffers.find(regionId);
    return (it != mAllocatedBuffers.end()) ? it->second : nullptr;
  }

 protected:
  //! The current cookie for async allocation requests.
  uintptr_t mCookie = 0xDEADBEEF;

  //! The number of calls to allocateDataFlowRegionAsync. Visible for testing.
  size_t mNumCallsToAllocateRegion = 0;

  //! The number of calls to deallocateRegion. Visible for testing.
  size_t mNumCallsToDeallocateRegion = 0;

  //! The next region ID to use for a region.
  int32_t mNextRegionId = 1;

  //! The last allocated region ID.
  int32_t mLastAllocatedRegionId = -1;

  //! Whether sink endpoints on the given hub need a separate metadata region.
  bool mSinkOnHubRequiresSeparateMetadataRegion = false;

  //! Whether to use a new region each time. Visible for testing.
  bool mUseNewRegionEachTime = false;

  //! Map of allocated buffers by region ID.
  std::unordered_map<int32_t, void *> mAllocatedBuffers;
};

}  // namespace chre
