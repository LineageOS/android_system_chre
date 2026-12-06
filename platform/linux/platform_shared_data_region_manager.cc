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

#include "chre/platform/platform_shared_data_region_manager.h"

#include "chre/core/event_loop_manager.h"
#include "chre/core/shared_data_region_manager.h"
#include "data_flow/data_flow_allocator.h"
#include "data_flow/queue.h"
#include "pw_result/result.h"
#include "pw_status/status.h"

using ::android::contexthub::data_flow::AllocatorRegion;

namespace chre {

namespace {

//! The default region ID.
constexpr int32_t kDefaultRegionId = 0;

//! The region size.
constexpr size_t kRegionSize = 1024 * 1024;

//! The minimum alignment required by region allocators (matches minimum block size).
constexpr size_t kMinRegionAlignment = 256;

//! The region buffer.
alignas(kMinRegionAlignment) std::byte gRegionBuffer[kRegionSize];

//! The region for testing. If set, the region is from a test.
std::optional<android::contexthub::data_flow::Region> gRegion = std::nullopt;

}  // anonymous namespace

pw::Result<uintptr_t>
PlatformSharedDataRegionManager::allocateDataFlowRegionAsync(
    uint32_t /*domains*/, uint32_t size, uint64_t /*minAverageWriteIntervalNs*/,
    uint32_t /*maxAverageWriteBandwidthBytesPerSecond*/) {
  if (size > kRegionSize) {
    return pw::Status::ResourceExhausted();
  }

  uintptr_t cookie = mCookie++;
  int32_t regionId = mUseNewRegionEachTime ? mNextRegionId++ : kDefaultRegionId;
  if (mUseNewRegionEachTime) {
    void *buf = std::aligned_alloc(kMinRegionAlignment, kRegionSize);
    if (buf == nullptr) {
      return pw::Status::ResourceExhausted();
    }
    mAllocatedBuffers[regionId] = buf;
  }

  auto callback = [](uint16_t /*type*/, void *data, void *extraData) {
    auto cookieValue = reinterpret_cast<uintptr_t>(data);
    auto regionIdValue =
        static_cast<int32_t>(reinterpret_cast<uintptr_t>(extraData));
    android::contexthub::data_flow::Region region;
    auto &manager =
        EventLoopManagerSingleton::get()->getSharedDataRegionManager();
    void *buf = manager.getAllocatedBuffer(regionIdValue);
    if (buf != nullptr) {
      region.base = reinterpret_cast<uintptr_t>(buf);
      region.size = kRegionSize;
    } else {
      region.base = reinterpret_cast<uintptr_t>(gRegionBuffer);
      region.size = kRegionSize;
    }
    EventLoopManagerSingleton::get()
        ->getSharedDataRegionManager()
        .handleAllocateDataFlowRegionAsyncResult(
            cookieValue, pw::OkStatus(), regionIdValue,
            gRegion.has_value() ? *gRegion : region,
            /* memoryAccess= */ nullptr);
    LOGD("Allocated region %" PRId32, regionIdValue);
  };

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::AllocateDataFlowRegionAsyncResult,
      reinterpret_cast<void *>(cookie), callback,
      reinterpret_cast<void *>(regionId));
  ++mNumCallsToAllocateRegion;
  mLastAllocatedRegionId = regionId;
  return cookie;
}

pw::Status PlatformSharedDataRegionManager::deallocateRegion(int32_t regionId) {
  LOGD("Deallocating region %" PRId32, regionId);
  ++mNumCallsToDeallocateRegion;
  auto it = mAllocatedBuffers.find(regionId);
  if (it != mAllocatedBuffers.end()) {
    std::free(it->second);
    mAllocatedBuffers.erase(it);
  }
  return pw::OkStatus();
}

pw::Result<std::pair<android::contexthub::data_flow::Region,
                     android::contexthub::data_flow::MemoryAccess *>>
PlatformSharedDataRegionManager::incrementRegionRefCount(int32_t regionId) {
  if (gRegion.has_value()) {
    std::pair<android::contexthub::data_flow::Region,
              android::contexthub::data_flow::MemoryAccess *>
        retVal = {*gRegion, nullptr};
    return retVal;
  }
  void *buf = getAllocatedBuffer(regionId);
  if (buf != nullptr) {
    std::pair<android::contexthub::data_flow::Region,
              android::contexthub::data_flow::MemoryAccess *>
        retVal = {
            {.base = reinterpret_cast<uintptr_t>(buf), .size = kRegionSize},
            nullptr};
    return retVal;
  }
  std::pair<android::contexthub::data_flow::Region,
            android::contexthub::data_flow::MemoryAccess *>
      retVal = {{.base = reinterpret_cast<uintptr_t>(gRegionBuffer),
                 .size = kRegionSize},
                nullptr};
  return retVal;
}

pw::Status PlatformSharedDataRegionManager::decrementRegionRefCount(
    int32_t /* regionId */) {
  return pw::OkStatus();
}

bool PlatformSharedDataRegionManager::sinkOnHubRequiresSeparateMetadataRegion(
    message::MessageHubId /* hubId */) {
  return mSinkOnHubRequiresSeparateMetadataRegion;
}

void PlatformSharedDataRegionManagerBase::setRegion(
    const android::contexthub::data_flow::Region &region) {
  gRegion = region;
}

void PlatformSharedDataRegionManagerBase::clearRegion() {
  gRegion = std::nullopt;
}

void PlatformSharedDataRegionManagerBase::invalidateRegion(int32_t regionId) {
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .handleRegionInvalidated(regionId);
}

}  // namespace chre