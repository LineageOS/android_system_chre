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

#if defined(CHRE_DATA_FLOW_SUPPORT_ENABLED)

#include "chre/core/shared_data_region_manager.h"

#include "chre/core/event_loop_manager.h"
#include "chre/util/lock_guard.h"
#include "chre/util/nested_data_ptr.h"
#include "chre/util/unique_ptr.h"

namespace chre {

SharedDataRegionManager::RegionGuard::RegionGuard(int32_t regionId)
    : mRegionId(regionId), mIsValid(false) {
  pw::Result<std::pair<android::contexthub::data_flow::Region,
                       android::contexthub::data_flow::MemoryAccess *>>
      result = EventLoopManagerSingleton::get()
                   ->getSharedDataRegionManager()
                   .incrementRegionRefCount(regionId);
  if (result.ok()) {
    mRegion = result->first;
    mMemoryAccess = result->second;
    mIsValid = true;
  } else {
    LOGE("Failed to get existing region with ID: %" PRId32 " and status: %s",
         regionId, result.status().str());
  }
}

SharedDataRegionManager::RegionGuard::~RegionGuard() {
  if (isValid()) {
    EventLoopManagerSingleton::get()
        ->getSharedDataRegionManager()
        .decrementRegionRefCount(mRegionId);
  }
}

SharedDataRegionManager::RegionGuard::RegionGuard(RegionGuard &&other) {
  mRegionId = other.mRegionId;
  mRegion = other.mRegion;
  mMemoryAccess = other.mMemoryAccess;
  mIsValid = other.mIsValid;
  other.mIsValid = false;
}

SharedDataRegionManager::RegionGuard &
SharedDataRegionManager::RegionGuard::operator=(RegionGuard &&other) {
  if (this != &other) {
    mRegionId = other.mRegionId;
    mRegion = other.mRegion;
    mMemoryAccess = other.mMemoryAccess;
    mIsValid = other.mIsValid;
    other.mIsValid = false;
  }
  return *this;
}

void SharedDataRegionManager::incrementAllocatedRegionRefCount(
    int32_t regionId) {
  LockGuard lock(mMutex);
  for (RegionRefCounter &regionRef : mRegions) {
    if (regionRef.regionId == regionId) {
      ++regionRef.refCount;
      return;
    }
  }
  LOGE("incrementAllocatedRegionRefCount called on unknown region: %" PRId32,
       regionId);
}

bool SharedDataRegionManager::decrementAllocatedRegionRefCount(
    int32_t regionId) {
  LockGuard lock(mMutex);
  for (RegionRefCounter &regionRef : mRegions) {
    if (regionRef.regionId == regionId) {
      if (regionRef.refCount <= 1) {
        CHRE_ASSERT(regionRef.refCount == 1);  // ref count cannot be zero
        regionRef.allocator = std::monostate{};
        if (pw::Status status = deallocateRegion(regionId); !status.ok()) {
          LOGE("Cannot deallocate region with ID: %" PRId32 " and status: %s",
               regionId, status.str());
        }
        mRegions.erase(&regionRef);
        return true;
      }
      --regionRef.refCount;
      return false;
    }
  }
  LOGE("decrementAllocatedRegionRefCount called on unknown region: %" PRId32,
       regionId);
  return false;
}

void SharedDataRegionManager::setAllocator(int32_t regionId,
                                           UniquePtr<pw::Allocator> allocator) {
  LockGuard lock(mMutex);
  for (RegionRefCounter &regionRef : mRegions) {
    if (regionRef.regionId == regionId) {
      LOGI("SharedDataRegionManager::setAllocator: regionId %" PRId32 " to %p",
           regionId, allocator.get());
      regionRef.allocator = std::move(allocator);
      return;
    }
  }
  LOGE("setAllocator called on unknown region: %" PRId32, regionId);
}

void SharedDataRegionManager::setPool(int32_t regionId,
                                      UniquePtr<pw::allocator::Pool> pool) {
  LockGuard lock(mMutex);
  for (RegionRefCounter &regionRef : mRegions) {
    if (regionRef.regionId == regionId) {
      LOGI("SharedDataRegionManager::setPool: regionId %" PRId32 " to %p",
           regionId, pool.get());
      regionRef.allocator = std::move(pool);
      return;
    }
  }
  LOGE("setPool called on unknown region: %" PRId32, regionId);
}

pw::Allocator *SharedDataRegionManager::getAllocator(int32_t regionId) {
  LockGuard lock(mMutex);
  for (RegionRefCounter &regionRef : mRegions) {
    if (regionRef.regionId == regionId) {
      if (auto *val =
              std::get_if<UniquePtr<pw::Allocator>>(&regionRef.allocator)) {
        LOGI("SharedDataRegionManager::getAllocator: regionId %" PRId32
             " returned %p",
             regionId, val->get());
        return val->get();
      }
      return nullptr;
    }
  }
  LOGI("SharedDataRegionManager::getAllocator: regionId %" PRId32 " not found",
       regionId);
  return nullptr;
}

pw::allocator::Pool *SharedDataRegionManager::getPool(int32_t regionId) {
  LockGuard lock(mMutex);
  for (RegionRefCounter &regionRef : mRegions) {
    if (regionRef.regionId == regionId) {
      if (auto *val = std::get_if<UniquePtr<pw::allocator::Pool>>(
              &regionRef.allocator)) {
        LOGI("SharedDataRegionManager::getPool: regionId %" PRId32
             " returned %p",
             regionId, val->get());
        return val->get();
      }
      return nullptr;
    }
  }
  LOGI("SharedDataRegionManager::getPool: regionId %" PRId32 " not found",
       regionId);
  return nullptr;
}

void SharedDataRegionManager::handleAllocateDataFlowRegionAsyncResult(
    uintptr_t cookie, pw::Status status, int32_t regionId,
    const android::contexthub::data_flow::Region &region,
    android::contexthub::data_flow::MemoryAccess *memoryAccess) {
  if (status.ok()) {
    LockGuard lock(mMutex);
    bool found = false;
    for (RegionRefCounter &regionRef : mRegions) {
      if (regionRef.regionId == regionId) {
        ++regionRef.refCount;
        found = true;
        break;
      }
    }

    if (!found) {
      if (mRegions.full()) {
        FATAL_ERROR_OOM();
      }
      mRegions.push_back({.regionId = regionId, .refCount = 1});
    }
  }

  auto result = MakeUnique<DataFlowAllocationResult>();
  if (result == nullptr) {
    FATAL_ERROR_OOM();
    return;
  }

  result->cookie = cookie;
  result->status = status;
  result->regionId = regionId;
  result->region = region;
  result->memoryAccess = memoryAccess;

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::SharedDataRegionAllocation, std::move(result),
      [](SystemCallbackType /*type*/,
         UniquePtr<DataFlowAllocationResult> &&data) {
        EventLoopManagerSingleton::get()
            ->getDataFlowManager()
            .handleAllocateDataFlowRegionAsyncResult(
                data->cookie, data->status, data->regionId, data->region,
                data->memoryAccess);
      });
}

void SharedDataRegionManager::handleRegionInvalidated(int32_t regionId) {
  struct InvalidatedRegionData {
    int32_t regionId;
    std::variant<std::monostate, UniquePtr<pw::Allocator>,
                 UniquePtr<pw::allocator::Pool>>
        allocator;
  };

  auto data = MakeUnique<InvalidatedRegionData>();
  if (data.isNull()) {
    FATAL_ERROR_OOM();
    return;
  }
  data->regionId = regionId;

  {
    LockGuard lock(mMutex);
    for (RegionRefCounter &regionRef : mRegions) {
      if (regionRef.regionId == regionId) {
        data->allocator = std::move(regionRef.allocator);
        mRegions.erase(&regionRef);
        break;
      }
    }
  }

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::SharedDataRegionInvalidated, std::move(data),
      [](SystemCallbackType /*type*/, UniquePtr<InvalidatedRegionData> &&data) {
        EventLoopManagerSingleton::get()
            ->getDataFlowManager()
            .handleAllocatedRegionInvalidated(data->regionId);
        // data contains the allocator for the region, and will be used during
        // cleanup when the reference count goes to zero. Once the above
        // returns, the allocator will be destroyed.
      });
}

}  // namespace chre

#endif  // defined(CHRE_DATA_FLOW_SUPPORT_ENABLED)
