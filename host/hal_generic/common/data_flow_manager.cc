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

#include "data_flow_manager.h"

#include <sys/eventfd.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <android-base/thread_annotations.h>
#include <chre_host/log.h>

#include "android/binder_auto_utils.h"
#include "data_flow/data_flow_inspection_util.h"
#include "data_flow_epoll_waiter.h"
#include "pw_allocator/libc_allocator.h"
#include "pw_result/result.h"
#include "pw_status/status.h"
#include "pw_status/try.h"
#include "region_allocator.h"
#include "wakelock_manager.h"

namespace android::hardware::contexthub::common::implementation {
namespace {

using ::android::contexthub::data_flow::BlockHeaderDebugInfo;
using ::android::contexthub::data_flow::DataFlowDebugInfo;
using ::android::contexthub::data_flow::extractDataFlowDebugInfo;
using ::android::contexthub::data_flow::extractSinkMetadataDebugInfo;
using ::android::contexthub::data_flow::extractSourceMetadataDebugInfo;
using ::android::contexthub::data_flow::fromOffsetSafe;
using ::android::contexthub::data_flow::SinkMetadataDebugInfo;
using ::android::contexthub::data_flow::SourceMetadataDebugInfo;

std::string sourceFlagsToString(int32_t flags) {
  using SourceFlags = ::aidl::android::hardware::contexthub::SharedDataRegion::
      DataFlowSinkMetadata::SourceFlags;
  std::string s;
  if (flags & static_cast<int32_t>(SourceFlags::PENDING_INIT)) {
    s += "PENDING_INIT|";
  }
  if (flags & static_cast<int32_t>(SourceFlags::BLOCKING)) {
    s += "BLOCKING|";
  }
  if (flags & static_cast<int32_t>(SourceFlags::OVERWRITE)) {
    s += "OVERWRITE|";
  }
  if (flags & static_cast<int32_t>(SourceFlags::FINISHED)) {
    s += "FINISHED|";
  }
  if (flags & static_cast<int32_t>(SourceFlags::DISCONNECTED)) {
    s += "DISCONNECTED|";
  }
  if (!s.empty()) {
    s.pop_back();
  } else {
    s = "NONE";
  }
  return s;
}

std::string sinkFlagsToString(int32_t flags) {
  using SinkFlags = ::aidl::android::hardware::contexthub::SharedDataRegion::
      DataFlowSinkMetadata::SinkFlags;
  if (flags & static_cast<int32_t>(SinkFlags::FINISHED)) {
    return "FINISHED";
  }
  return "CLEARED";
}

pw::Result<DataFlowAlertFds> createAlertFds(bool isHostEndpoint) {
  DataFlowAlertFds fds{
      .waking = ndk::ScopedFileDescriptor(eventfd(0, EFD_NONBLOCK)),
      .nonWaking = ndk::ScopedFileDescriptor(eventfd(0, EFD_NONBLOCK)),
      .halAck = ndk::ScopedFileDescriptor(
          isHostEndpoint ? eventfd(0, EFD_NONBLOCK) : -1)};
  if (fds.waking.get() < 0 || fds.nonWaking.get() < 0 ||
      (isHostEndpoint && fds.halAck.get() < 0)) {
    LOGE("Failed to create alert fds with code %d", errno);
    return pw::Status::Internal();
  }
  return fds;
}

DataFlowAlertFds dupAlertFds(const DataFlowAlertFds &fds, bool isHostEndpoint) {
  DataFlowAlertFds dupFds{
      .waking =
          ndk::ScopedFileDescriptor(TEMP_FAILURE_RETRY(dup(fds.waking.get()))),
      .nonWaking = ndk::ScopedFileDescriptor(
          TEMP_FAILURE_RETRY(dup(fds.nonWaking.get()))),
      .halAck = isHostEndpoint ? ndk::ScopedFileDescriptor(
                                     TEMP_FAILURE_RETRY(dup(fds.halAck.get())))
                               : ndk::ScopedFileDescriptor(-1)};
  if (dupFds.waking.get() < 0 || dupFds.nonWaking.get() < 0 ||
      (isHostEndpoint && dupFds.halAck.get() < 0)) {
    LOG_ALWAYS_FATAL("Failed to dup alert fds");
  }
  return dupFds;
}

pw::Status sendAlert(const DataFlowAlertFds &alertFds, bool isWaking) {
  const uint64_t kOne = 1;
  ssize_t result = TEMP_FAILURE_RETRY(
      write(isWaking ? alertFds.waking.get() : alertFds.nonWaking.get(), &kOne,
            sizeof(kOne)));
  if (result != sizeof(kOne)) {
    LOGE("Failed to send alert with code %d", errno);
    return pw::Status::Internal();
  }
  return pw::OkStatus();
}

class ScopedMmap {
 public:
  static pw::Result<ScopedMmap> map(const SharedDataRegion &region,
                                    int prot = PROT_READ,
                                    int flags = MAP_SHARED) {
    if (region.sharedMemory.get() < 0 || region.sizeBytes <= 0) {
      LOGE("Invalid shared memory region %" PRId32 " (fd=%d, size=%" PRId64 ")",
           region.id, region.sharedMemory.get(), region.sizeBytes);
      return pw::Status::InvalidArgument();
    }
    size_t size = static_cast<size_t>(region.sizeBytes);
    void *addr = mmap(nullptr, size, prot, flags, region.sharedMemory.get(), 0);
    if (addr == MAP_FAILED) {
      int err = errno;
      LOGE("mmap failed for region %" PRId32 " (size %zu): %s (errno %d)",
           region.id, size, strerror(err), err);
      return pw::Status::Internal();
    }
    return ScopedMmap(addr, size);
  }

  ScopedMmap() = default;
  ~ScopedMmap() {
    if (isValid()) {
      munmap(mAddr, mSize);
    }
  }

  ScopedMmap(ScopedMmap &&other) noexcept
      : mAddr(std::exchange(other.mAddr, MAP_FAILED)),
        mSize(std::exchange(other.mSize, 0)) {}

  ScopedMmap &operator=(ScopedMmap &&other) noexcept {
    if (this != &other) {
      if (isValid()) {
        munmap(mAddr, mSize);
      }
      mAddr = std::exchange(other.mAddr, MAP_FAILED);
      mSize = std::exchange(other.mSize, 0);
    }
    return *this;
  }

  ScopedMmap(const ScopedMmap &) = delete;
  ScopedMmap &operator=(const ScopedMmap &) = delete;

  bool isValid() const { return mAddr != MAP_FAILED && mAddr != nullptr; }
  uintptr_t base() const { return reinterpret_cast<uintptr_t>(mAddr); }
  size_t size() const { return mSize; }

 private:
  ScopedMmap(void *addr, size_t size) : mAddr(addr), mSize(size) {}

  void *mAddr = MAP_FAILED;
  size_t mSize = 0;
};

uint16_t dumpDataFlowDebugInfo(
    int fd, const SharedDataRegion::DataFlowMetadata &metadata) {
  DataFlowDebugInfo config = extractDataFlowDebugInfo(metadata);

  std::string elementSizeStr;
  if (config.isFixedSize) {
    elementSizeStr = std::to_string(config.elementSizeBytes);
  } else if (config.isVariableSize) {
    elementSizeStr = "Variable";
  } else {
    elementSizeStr = "Corrupted/Unknown";
  }

  dprintf(fd,
          "  DataFlow Config: Version=%" PRId8 ".%" PRId8 ".%" PRIu16
          ", ElementSize=%s, Alignment=%" PRIu16
          ", BlockCapacity=%" PRId32
          " bytes, BlockListEpoch=0x%" PRIx32 " (Epoch: %" PRIu16
          ", BlockCount: %" PRIu16 "), LocalNotify=%s\n",
          config.version.major, config.version.minor,
          static_cast<uint16_t>(config.version.patch),
          elementSizeStr.c_str(), config.elementAlignmentBytes,
          config.blockCapacityBytes,
          config.blockListEpoch,
          config.blockListEpochCounter, config.expectedBlockCount,
          config.localNotify ? "true" : "false");

  return config.expectedBlockCount;
}

void dumpSourceMetadataDebugInfo(int fd, uintptr_t shmemRegionBase,
                                  size_t shmemRegionSize,
                                  uint32_t sourceMetadataOffset,
                                  uint16_t expectedBlockCount) {
  constexpr size_t kMaxRetries = 3;
  constexpr useconds_t kEpochRetryDelayUs = 100;

  SourceMetadataDebugInfo snapshot(pw::allocator::GetLibCAllocator());
  for (size_t retry = 0; retry < kMaxRetries; ++retry) {
    snapshot = extractSourceMetadataDebugInfo(
        shmemRegionBase, shmemRegionSize, sourceMetadataOffset,
        expectedBlockCount, pw::allocator::GetLibCAllocator());
    if (snapshot.isCorrupted) {
      dprintf(fd, "  Source Metadata: [CORRUPTED OFFSET: 0x%" PRIx32 "]\n",
              sourceMetadataOffset);
      return;
    }
    if (snapshot.isConsistent) {
      break;
    }
    usleep(kEpochRetryDelayUs);
  }

  dprintf(fd,
          "  Source Metadata: WriteIndex=%" PRIu32
          ", IndexCorrection=%" PRId32 ", TailBlockOffset=0x%" PRIx32
          ", Epoch=%" PRIu32 " [%s]\n",
          snapshot.writeIndex, snapshot.indexCorrection,
          snapshot.tailBlockOffset, snapshot.startEpoch,
          snapshot.isConsistent ? "CONSISTENT" : "INCONSISTENT / PRODUCER ACTIVE");

  dprintf(
      fd, "  Block List (Expected Blocks: %" PRIu16 ", Traversed: %zu)%s:\n",
      expectedBlockCount, static_cast<size_t>(snapshot.traversedBlocks.size()),
      (expectedBlockCount != snapshot.traversedBlocks.size())
          ? " [POSSIBLE CYCLE OR BROKEN CHAIN]"
          : "");

  for (size_t blockIdx = 0; blockIdx < snapshot.traversedBlocks.size();
       ++blockIdx) {
    const auto &blk = snapshot.traversedBlocks[blockIdx];
    if (blk.isCorrupted) {
      dprintf(fd,
              "    [Block %zu] Offset: 0x%" PRIx32
              " [CORRUPTED BLOCK HEADER]\n",
              blockIdx, blk.offset);
    } else {
      dprintf(fd,
              "    [Block %zu] Offset: 0x%" PRIx32
              " | BaseIdx: %" PRId32 " | SkipIdx: %" PRId32
              " | WriteIdxOnSkip: %" PRIu32 " | Next: 0x%" PRIx32 "\n",
              blockIdx, blk.offset, blk.baseIndex, blk.skipIndex,
              blk.writeIndexOnSkip,
              static_cast<uint32_t>(blk.nextBlockOffset));
    }
  }
}

void dumpSinkMetadataDebugInfo(
    int fd, RegionAllocator &allocator, size_t sinkIdx, EndpointId sinkId,
    bool isHost, const DataFlowManager::SinkMetadataLocation &sinkLoc,
    int32_t primaryRegionId, uintptr_t primaryRegionBase,
    size_t primaryRegionSize) {
  dprintf(fd,
          "    [Sink %zu] Endpoint ID: (0x%" PRIx64 ", 0x%" PRIx64 ") (%s)\n",
          sinkIdx, sinkId.hubId, sinkId.id,
          isHost ? "Host Sink" : "Offload Sink");
  dprintf(fd,
          "      Metadata Location: Region ID %" PRId32
          " | Offset 0x%" PRIx32 "\n",
          sinkLoc.regionId, sinkLoc.metadataOffsetBytes);

  uintptr_t sinkRegionBase = primaryRegionBase;
  size_t sinkRegionSize = primaryRegionSize;
  std::optional<ScopedMmap> sinkMmap;

  if (sinkLoc.regionId != primaryRegionId) {
    auto sinkRegionResult = allocator.getRegionInfo(sinkLoc.regionId);
    if (!sinkRegionResult.ok()) {
      dprintf(fd,
              "      Shared Memory Metadata: [REGION LOOKUP FAILED: %d]\n",
              sinkRegionResult.status().code());
      return;
    }
    auto mmapResult = ScopedMmap::map(*sinkRegionResult);
    if (!mmapResult.ok()) {
      dprintf(fd, "      Shared Memory Metadata: [MMAP FAILED]\n");
      return;
    }
    sinkMmap = std::move(*mmapResult);
    sinkRegionBase = sinkMmap->base();
    sinkRegionSize = sinkMmap->size();
  }

  const auto *sinkMetadata =
      fromOffsetSafe<SharedDataRegion::DataFlowSinkMetadata>(
          sinkRegionBase, sinkRegionSize, sinkLoc.metadataOffsetBytes);
  if (sinkMetadata == nullptr) {
    dprintf(fd,
            "      Shared Memory Metadata: [CORRUPTED OFFSET: 0x%" PRIx32 "]\n",
            sinkLoc.metadataOffsetBytes);
  } else {
    SinkMetadataDebugInfo info = extractSinkMetadataDebugInfo(*sinkMetadata);
    dprintf(fd,
            "      Shared Memory Metadata: Version=%" PRId8 ".%" PRId8
            ".%" PRIu16 ", ReadIndex=%" PRId32 ", IndexCorrection=%" PRId32
            ", InitialHeadBlockOffset=0x%" PRIx32
            ", InitialBlockListEpoch=0x%" PRIx32 "\n",
            info.version.major, info.version.minor,
            static_cast<uint16_t>(info.version.patch),
            info.readIndex, info.indexCorrection,
            info.initialHeadBlockOffsetBytes,
            info.initialBlockListEpoch);
    dprintf(fd,
            "      Notification Policy & Flags: Overwritable=%s"
            ", SourceFlags=0x%" PRIx32 " (%s), SinkFlags=0x%" PRIx32
            " (%s)\n",
            info.isOverwritable ? "true" : "false",
            info.sourceFlags,
            sourceFlagsToString(info.sourceFlags).c_str(),
            info.sinkFlags,
            sinkFlagsToString(info.sinkFlags).c_str());
  }
}

}  // namespace

DataFlowManager::DataFlowManager(
    const std::shared_ptr<RegionAllocator> &regionAllocator,
    const std::shared_ptr<WakelockManager> &wakelockManager,
    SendAlertFn sendAlertFn)
    : mRegionAllocator(regionAllocator),
      mWakelockManager(wakelockManager),
      mSendAlertFn(sendAlertFn) {
  auto epollWaiter = DataFlowEpollWaiterReal::create(*this);
  if (!epollWaiter.ok()) {
    LOG_ALWAYS_FATAL("Failed to create DataFlowEpollWaiter: %d",
                     epollWaiter.status().code());
  }
  mEpollWaiter = std::move(*epollWaiter);
}

pw::Result<SharedDataRegion> DataFlowManager::allocateRegion(
    int64_t hubId, const SharedDataRegionRequirements &requirements) {
  std::lock_guard lock(mLock);
  PW_TRY_ASSIGN(auto region, mRegionAllocator->allocateRegion(requirements));
  LOGI("Allocated region %" PRId32 " for hub 0x%" PRIx64, region.id, hubId);
  // Initialize the use count to 0.
  mIdToHostHubData[hubId].regionToUseCount[region.id] = 0;
  return region;
}

pw::Status DataFlowManager::releaseRegion(int64_t hubId, int32_t regionId) {
  std::lock_guard lock(mLock);
  auto it = mIdToHostHubData.find(hubId);
  if (it == mIdToHostHubData.end()) {
    LOGE("Hub 0x%" PRIx64 " has no allocated regions", hubId);
    return pw::Status::NotFound();
  }
  auto regionIt = it->second.regionToUseCount.find(regionId);
  if (regionIt == it->second.regionToUseCount.end()) {
    LOGE("Region %" PRId32 " not found for hub 0x%" PRIx64, regionId, hubId);
    return pw::Status::NotFound();
  } else if (regionIt->second > 0) {
    LOGE("Region %" PRId32 " is still in use by hub 0x%" PRIx64, regionId,
         hubId);
    return pw::Status::FailedPrecondition();
  }
  it->second.regionToUseCount.erase(regionIt);
  if (it->second.regionToUseCount.empty()) {
    mIdToHostHubData.erase(it);
  }
  return mRegionAllocator->releaseRegion(regionId);
}

pw::Result<DataFlowId> DataFlowManager::addHostSourceDataFlow(
    EndpointId source, const DataFlowInfo &info) {
  std::lock_guard lock(mLock);
  auto hubIt = mIdToHostHubData.find(source.hubId);
  if (hubIt == mIdToHostHubData.end()) {
    LOGE("Hub 0x%" PRIx64 " has no allocated regions", source.hubId);
    return pw::Status::NotFound();
  }
  auto regionIt = hubIt->second.regionToUseCount.find(info.region.id);
  if (regionIt == hubIt->second.regionToUseCount.end()) {
    LOGE("Region %" PRId32 " not found for hub 0x%" PRIx64, info.region.id,
         source.hubId);
    return pw::Status::NotFound();
  }
  DataFlowId dataFlowId = {.hubId = source.hubId,
                           .id = hubIt->second.nextDataFlowId};
  PW_TRY(mEpollWaiter->addTriggers(dataFlowId, source, info.alertFds));
  hubIt->second.nextDataFlowId++;
  regionIt->second++;
  auto &dataFlow = mIdToDataFlow[dataFlowId] = std::make_unique<DataFlow>(
      dataFlowId, source, info, /* isHostSource= */ true);
  auto endpointIt = mIdToEndpoint.find(source);
  if (endpointIt == mIdToEndpoint.end()) {
    mIdToEndpoint.emplace(
        std::piecewise_construct, std::forward_as_tuple(source),
        std::forward_as_tuple(
            dataFlow.get(),
            dupAlertFds(info.alertFds, /* isHostEndpoint= */ true)));
  } else {
    endpointIt->second.dataFlows.insert(dataFlow.get());
    std::get<Endpoint::AlertFdAndWakeCountMap>(endpointIt->second.map)
        .emplace(
            std::piecewise_construct, std::forward_as_tuple(dataFlowId),
            std::forward_as_tuple(
                dupAlertFds(info.alertFds, /* isHostEndpoint= */ true), 0));
  }
  return dataFlowId;
}

pw::Result<std::pair<DataFlowInfo, std::optional<SharedDataRegion>>>
DataFlowManager::addOffloadSink(const DataFlowSinkRegistrationParams &params) {
  std::lock_guard lock(mLock);
  const auto &dataFlowId = params.context.id;
  auto dataFlowIt = mIdToDataFlow.find(dataFlowId);
  if (dataFlowIt == mIdToDataFlow.end()) {
    LOGE("Data flow (0x%" PRIx64 ", %" PRId32 ") not found", dataFlowId.hubId,
         dataFlowId.id);
    return pw::Status::NotFound();
  }
  auto &dataFlow = dataFlowIt->second;
  if (dataFlow->source != params.sourceId) {
    LOGE("Source ID mismatch for data flow (0x%" PRIx64 ", %" PRId32 ")",
         dataFlowId.hubId, dataFlowId.id);
    return pw::Status::InvalidArgument();
  } else if (dataFlow->sinks.contains(params.sinkId)) {
    LOGE("Sink (0x%" PRIx64 ", 0x%" PRIx64
         ") already registered on data flow (0x%" PRIx64 ", %" PRId32 ")",
         params.sinkId.hubId, params.sinkId.id, dataFlowId.hubId,
         dataFlowId.id);
    return pw::Status::AlreadyExists();
  }
  PW_TRY(mEpollWaiter->addTriggers(dataFlowId, params.sinkId,
                                   params.context.alertFds));
  auto endpointIt = mIdToEndpoint.find(params.sinkId);
  std::optional<Endpoint> tempNewEndpoint;
  if (endpointIt == mIdToEndpoint.end()) {
    tempNewEndpoint.emplace(dataFlow.get());
  }
  auto &endpoint =
      endpointIt != mIdToEndpoint.end() ? endpointIt->second : *tempNewEndpoint;

  PW_TRY_ASSIGN(auto region,
                getOffloadSinkMetadataRegionLocked(params.sinkId,
                                                   dataFlow.get(), endpoint)
                    .or_else([this, &dataFlowId, &params](pw::Status status) {
                      base::ScopedLockAssertion lockAssertion(mLock);
                      mEpollWaiter->removeTriggers(dataFlowId, params.sinkId)
                          .IgnoreError();
                      return status;
                    }));
  if (endpointIt == mIdToEndpoint.end()) {
    mIdToEndpoint.emplace(params.sinkId, std::move(*tempNewEndpoint));
  } else {
    endpointIt->second.dataFlows.insert(dataFlow.get());
  }

  int32_t sinkRegionId =
      region.has_value() ? region->id : dataFlow->info.region.id;
  dataFlow->sinks[params.sinkId] = SinkMetadataLocation{
      .regionId = sinkRegionId,
      .metadataOffsetBytes =
          static_cast<uint32_t>(params.context.metadataOffsetBytes)};
  return std::make_pair(
      DataFlowInfo{.region = {.id = dataFlow->info.region.id},
                   .metadataOffsetBytes = dataFlow->info.metadataOffsetBytes},
      std::move(region));
}

pw::Status DataFlowManager::updateOffloadSinkMetadataOffset(
    DataFlowId dataFlowId, EndpointId sink, uint32_t metadataOffsetBytes) {
  std::lock_guard lock(mLock);
  auto dataFlowIt = mIdToDataFlow.find(dataFlowId);
  if (dataFlowIt == mIdToDataFlow.end()) {
    LOGE("Data flow (0x%" PRIx64 ", %" PRId32 ") not found", dataFlowId.hubId,
         dataFlowId.id);
    return pw::Status::NotFound();
  }
  auto sinkIt = dataFlowIt->second->sinks.find(sink);
  if (sinkIt == dataFlowIt->second->sinks.end()) {
    LOGE("Sink (0x%" PRIx64 ", 0x%" PRIx64
         ") not registered on data flow (0x%" PRIx64 ", %" PRId32 ")",
         sink.hubId, sink.id, dataFlowId.hubId, dataFlowId.id);
    return pw::Status::NotFound();
  }
  sinkIt->second.metadataOffsetBytes = metadataOffsetBytes;
  return pw::OkStatus();
}

pw::Result<DataFlowSinkContext> DataFlowManager::addHostSink(
    DataFlowId dataFlowId, EndpointId source, EndpointId sink,
    int32_t primaryRegionId, int32_t sinkMetadataRegionId,
    uint32_t metadataOffset, uint32_t sinkMetadataOffset) {
  if (dataFlowId.hubId != source.hubId) {
    LOGE("Data flow hub ID (0x%" PRIx64
         ") does not match source hub ID (0x%" PRIx64 ")",
         dataFlowId.hubId, source.hubId);
    return pw::Status::InvalidArgument();
  }
  std::lock_guard lock(mLock);
  PW_TRY_ASSIGN(auto primaryRegion,
                mRegionAllocator->getRegionInfo(primaryRegionId));
  PW_TRY_ASSIGN(auto sinkMetadataRegion,
                mRegionAllocator->getRegionInfo(sinkMetadataRegionId));
  DataFlowSinkContext context = {
      .id = dataFlowId,
      .sinkMetadataRegion = std::move(sinkMetadataRegion),
      .metadataOffsetBytes = sinkMetadataOffset};
  PW_TRY_ASSIGN(context.alertFds, createAlertFds(/* isHostEndpoint= */ true));
  context.info = DataFlowInfo{.region = std::move(primaryRegion),
                              .metadataOffsetBytes = metadataOffset};
  auto dataFlowIt = mIdToDataFlow.find(dataFlowId);
  if (dataFlowIt == mIdToDataFlow.end()) {
    PW_TRY_ASSIGN(dataFlowIt, addOffloadSourceDataFlowLocked(dataFlowId, source,
                                                             *context.info));
  } else {
    if (source != dataFlowIt->second->source) {
      LOGE("Source ID mismatch for data flow (0x%" PRIx64 ", %" PRId32 ")",
           dataFlowId.hubId, dataFlowId.id);
      return pw::Status::AlreadyExists();
    } else if (dataFlowIt->second->sinks.contains(sink)) {
      LOGE("Sink (0x%" PRIx64 ", 0x%" PRIx64
           ") already registered on data flow (0x%" PRIx64 ", %" PRId32 ")",
           sink.hubId, sink.id, dataFlowId.hubId, dataFlowId.id);
      return pw::Status::AlreadyExists();
    } else if (dataFlowIt->second->info.metadataOffsetBytes != metadataOffset) {
      LOGE("Metadata offset mismatch for data flow (0x%" PRIx64 ", %" PRId32
           ")",
           dataFlowId.hubId, dataFlowId.id);
      return pw::Status::AlreadyExists();
    }
    context.info->alertFds = dupAlertFds(dataFlowIt->second->info.alertFds,
                                         /* isHostEndpoint= */ false);
  }
  auto &dataFlow = *dataFlowIt->second;
  auto status = mEpollWaiter->addTriggers(dataFlowId, sink, context.alertFds);
  if (!status.ok()) {
    if (dataFlow.sinks.empty()) {
      // Clear the state for the new data flow as there are no host sinks.
      removeDataFlowLocked(dataFlowIt).IgnoreError();
    }
    return status;
  }
  dataFlow.sinks[sink] = SinkMetadataLocation{
      .regionId = sinkMetadataRegionId,
      .metadataOffsetBytes = sinkMetadataOffset};
  auto endpointIt = mIdToEndpoint.find(sink);
  if (endpointIt == mIdToEndpoint.end()) {
    mIdToEndpoint.emplace(
        std::piecewise_construct, std::forward_as_tuple(sink),
        std::forward_as_tuple(&dataFlow,
                              dupAlertFds(context.alertFds,
                                          /* isHostEndpoint= */ true)));
  } else {
    endpointIt->second.dataFlows.insert(&dataFlow);
    std::get<Endpoint::AlertFdAndWakeCountMap>(endpointIt->second.map)
        .emplace(
            std::piecewise_construct, std::forward_as_tuple(dataFlowId),
            std::forward_as_tuple(
                dupAlertFds(context.alertFds, /* isHostEndpoint= */ true), 0));
  }
  return context;
}

pw::Status DataFlowManager::verifyEndpointOnDataFlow(DataFlowId dataFlowId,
                                                     EndpointId endpointId,
                                                     bool isHost) {
  std::lock_guard lock(mLock);
  PW_TRY_ASSIGN(auto dataFlowAndEndpoint,
                lookupDataFlowAndEndpointLocked(dataFlowId, endpointId));
  if (dataFlowAndEndpoint.second->isHost != isHost) {
    LOGE("Endpoint (0x%" PRIx64 ", 0x%" PRIx64 ") is not a %s endpoint",
         endpointId.hubId, endpointId.id, isHost ? "host" : "offload");
    return pw::Status::NotFound();
  }
  return pw::OkStatus();
}

pw::Status DataFlowManager::alertHostEndpointLocked(EndpointId endpointId,
                                                    DataFlowId dataFlowId,
                                                    bool isWaking) {
  auto endpointIt = getEndpointLocked(endpointId);
  if (!endpointIt->second.isHost) {
    LOGE("Endpoint (0x%" PRIx64 ", 0x%" PRIx64 ") is not a host endpoint",
         endpointId.hubId, endpointId.id);
    return pw::Status::InvalidArgument();
  }
  auto &endpoint = endpointIt->second;
  auto &[alertFds, outstandingWakeCount] =
      getAlertFdsAndWakeCountMapLocked(endpointId, endpoint, dataFlowId);
  bool decrementWakeCountOnFailure =
      isWaking &&
      incrementWakeCountLocked(endpointId, dataFlowId, outstandingWakeCount);
  if (auto status = sendAlert(alertFds, isWaking); !status.ok()) {
    LOGE("Failed to send alert for data flow (0x%" PRIx64 ", %" PRId32
         ") to endpoint (0x%" PRIx64 ", 0x%" PRIx64 ") with %d",
         dataFlowId.hubId, dataFlowId.id, endpointId.hubId, endpointId.id,
         status.code());
    if (decrementWakeCountOnFailure) {
      decreaseWakeCountLocked(endpointId, dataFlowId, outstandingWakeCount,
                              /*decrease=*/1);
    }
  }
  return pw::OkStatus();
}

pw::Status DataFlowManager::alertHostEndpoints(
    DataFlowId dataFlowId, const std::vector<EndpointId> &endpointIds,
    bool isWaking) {
  std::lock_guard lock(mLock);
  auto dataFlowIt = mIdToDataFlow.find(dataFlowId);
  if (dataFlowIt == mIdToDataFlow.end()) {
    LOGE("Data flow (0x%" PRIx64 ", %" PRId32 ") not found", dataFlowId.hubId,
         dataFlowId.id);
    return pw::Status::NotFound();
  }

  const auto &dataFlow = *dataFlowIt->second;
  auto sourceIt = mIdToEndpoint.find(dataFlow.source);
  bool isHostSource =
      (sourceIt != mIdToEndpoint.end() && sourceIt->second.isHost);

  if (isHostSource) {
    EndpointId targetSourceId = dataFlow.source;
    if (!endpointIds.empty() &&
        (endpointIds.size() > 1 || endpointIds[0] != targetSourceId)) {
      LOGE("Invalid endpoint(s) specified for host source alert on data flow (0x%" PRIx64
           ", %" PRId32 ")",
           dataFlowId.hubId, dataFlowId.id);
      return pw::Status::InvalidArgument();
    }
    return alertHostEndpointLocked(targetSourceId, dataFlowId, isWaking);
  }

  for (const auto &endpointId : endpointIds) {
    if (!dataFlow.sinks.contains(endpointId)) {
      LOGW("Endpoint (0x%" PRIx64 ", 0x%" PRIx64
           ") not found on data flow (0x%" PRIx64 ", %" PRId32 ")",
           endpointId.hubId, endpointId.id, dataFlowId.hubId, dataFlowId.id);
      continue;
    }
    PW_TRY(alertHostEndpointLocked(endpointId, dataFlowId, isWaking));
  }
  return pw::OkStatus();
}

pw::Result<std::pair<EndpointId, std::vector<EndpointId>>>
DataFlowManager::removeDataFlow(DataFlowId id) {
  std::lock_guard lock(mLock);
  auto it = mIdToDataFlow.find(id);
  if (it == mIdToDataFlow.end()) {
    LOGE("Data flow (0x%" PRIx64 ", %" PRId32 ") not found", id.hubId, id.id);
    return pw::Status::NotFound();
  }
  auto source = it->second->source;
  return removeDataFlowLocked(it).transform(
      [&source](std::vector<EndpointId> endpoints) {
        return std::make_pair(source, std::move(endpoints));
      });
}

pw::Result<EndpointId> DataFlowManager::removeSink(DataFlowId dataFlowId,
                                                   EndpointId sink) {
  std::lock_guard lock(mLock);
  auto dataFlowIt = mIdToDataFlow.find(dataFlowId);
  if (dataFlowIt == mIdToDataFlow.end()) {
    LOGE("Data flow (0x%" PRIx64 ", %" PRId32 ") not found", dataFlowId.hubId,
         dataFlowId.id);
    return pw::Status::NotFound();
  } else if (!dataFlowIt->second->sinks.contains(sink)) {
    LOGE("Sink (0x%" PRIx64 ", 0x%" PRIx64
         ") not found on data flow (0x%" PRIx64 ", %" PRId32 ")",
         sink.hubId, sink.id, dataFlowId.hubId, dataFlowId.id);
    return pw::Status::NotFound();
  }
  return removeSinkLocked(dataFlowIt, getEndpointLocked(sink));
}

pw::Result<std::vector<DataFlowManager::PrunedEndpointDataFlowEntry>>
DataFlowManager::pruneEndpoint(EndpointId endpointId) {
  std::lock_guard lock(mLock);
  auto endpointIt = mIdToEndpoint.find(endpointId);
  if (endpointIt == mIdToEndpoint.end()) {
    LOGE("Endpoint (0x%" PRIx64 ", 0x%" PRIx64 ") not found", endpointId.hubId,
         endpointId.id);
    return pw::Status::NotFound();
  }
  std::vector<PrunedEndpointDataFlowEntry> prunedDataFlows;
  for (auto *dataFlow : endpointIt->second.dataFlows) {
    prunedDataFlows.emplace_back(dataFlow->id, dataFlow->source == endpointId);
  }
  for (auto &entry : prunedDataFlows) {
    auto dataFlowIt = mIdToDataFlow.find(entry.dataFlowId);
    if (dataFlowIt == mIdToDataFlow.end()) {
      LOG_ALWAYS_FATAL("Data flow (0x%" PRIx64 ", %" PRId32
                       ") associated with endpoint (0x%" PRIx64 ", 0x%" PRIx64
                       ") not found",
                       entry.dataFlowId.hubId, entry.dataFlowId.id,
                       endpointId.hubId, endpointId.id);
    }
    if (entry.isSource) {
      PW_TRY_ASSIGN(entry.endpoints, removeDataFlowLocked(dataFlowIt));
    } else {
      PW_TRY_ASSIGN(entry.endpoints.emplace_back(),
                    removeSinkLocked(dataFlowIt, endpointIt));
    }
  }
  return prunedDataFlows;
}

DataFlowManager::DataFlow::DataFlow(DataFlowId _id, EndpointId _source,
                                    const DataFlowInfo &_info,
                                    bool _isHostSource)
    : info{.region = {.id = _info.region.id},
           .metadataOffsetBytes = _info.metadataOffsetBytes},
      source(_source),
      id(_id),
      isHostSource(_isHostSource) {
  // Store the alert fds if this is an offload source data flow so they can be
  // duplicated when host sinks are added.
  if (!_isHostSource) {
    info.alertFds = dupAlertFds(_info.alertFds, /* isHostEndpoint= */ false);
  }
}

void DataFlowManager::onAlert(DataFlowId dataFlowId, EndpointId endpointId,
                              bool waking) {
  {
    std::lock_guard lock(mLock);
    if (!lookupDataFlowAndEndpointLocked(dataFlowId, endpointId).ok()) {
      LOGW("Could not find data flow and/or endpoint for alert");
      return;
    }
  }
  if (auto status = mSendAlertFn(dataFlowId, endpointId, waking);
      !status.ok()) {
    LOGW("Failed to send alert for data flow (0x%" PRIx64 ", %" PRId32
         ") to endpoint (0x%" PRIx64 ", 0x%" PRIx64 ") with %d",
         dataFlowId.hubId, dataFlowId.id, endpointId.hubId, endpointId.id,
         status.code());
  }
}

void DataFlowManager::onWakingAck(DataFlowId dataFlowId, EndpointId endpointId,
                                  uint64_t wakeCount) {
  std::lock_guard lock(mLock);
  auto result = lookupDataFlowAndEndpointLocked(dataFlowId, endpointId);
  if (!result.ok()) {
    LOGW("Could not find data flow and/or endpoint for waking ack");
    return;
  }
  auto &endpoint = *result.value().second;
  if (!endpoint.isHost) {
    LOGW("Waking ack for non-host endpoint (0x%" PRIx64 ", 0x%" PRIx64 ")",
         endpointId.hubId, endpointId.id);
    return;
  }
  auto &outstandingWakeCount =
      getAlertFdsAndWakeCountMapLocked(endpointId, endpoint, dataFlowId).second;
  decreaseWakeCountLocked(
      endpointId, dataFlowId, outstandingWakeCount,
      /*decrease=*/std::min(outstandingWakeCount, wakeCount));
}

pw::Result<DataFlowManager::DataFlowMap::iterator>
DataFlowManager::addOffloadSourceDataFlowLocked(DataFlowId dataFlowId,
                                                EndpointId source,
                                                DataFlowInfo &info) {
  PW_TRY_ASSIGN(info.alertFds, createAlertFds(/* isHostEndpoint= */ false));
  PW_TRY(mEpollWaiter->addTriggers(dataFlowId, source, info.alertFds));
  auto [dataFlowIt, _] = mIdToDataFlow.insert(
      {dataFlowId, std::make_unique<DataFlow>(dataFlowId, source, info,
                                              /* isHostSource= */ false)});
  auto endpointIt = mIdToEndpoint.find(source);
  if (endpointIt == mIdToEndpoint.end()) {
    mIdToEndpoint.emplace(source, dataFlowIt->second.get());
  } else {
    endpointIt->second.dataFlows.insert(dataFlowIt->second.get());
  }
  return dataFlowIt;
}

pw::Result<std::vector<EndpointId>> DataFlowManager::removeDataFlowLocked(
    DataFlowMap::iterator it) {
  auto &[dataFlowId, dataFlow] = *it;
  if (dataFlow->isHostSource) {
    decrementHostRegionUseCountLocked(dataFlowId, it->second->info.region.id);
  }
  removeEndpointDataFlowAssociationLocked(getEndpointLocked(dataFlow->source),
                                          dataFlow.get());
  std::vector<EndpointId> endpointsToNotify;
  for (const auto &[sinkId, _] : dataFlow->sinks) {
    auto sinkIt = getEndpointLocked(sinkId);
    releaseEndpointResourcesLocked(sinkIt, dataFlow.get());
    endpointsToNotify.push_back(sinkId);
    removeEndpointDataFlowAssociationLocked(sinkIt, dataFlow.get());
  }
  if (auto status =
          mEpollWaiter->removeTriggers(dataFlowId, /* endpointId= */ {});
      !status.ok()) {
    LOGE("Failed to remove triggers for data flow (0x%" PRIx64 ", %" PRId32
         ") with %d",
         dataFlowId.hubId, dataFlowId.id, status.code());
  }
  mIdToDataFlow.erase(it);
  return endpointsToNotify;
}

pw::Result<EndpointId> DataFlowManager::removeSinkLocked(
    DataFlowMap::iterator dataFlowIt, EndpointMap::iterator sinkIt) {
  auto &[dataFlowId, dataFlow] = *dataFlowIt;
  // If this is the only sink remaining for an offload data flow, remove it.
  if (!dataFlow->isHostSource && dataFlow->sinks.size() == 1) {
    auto source = dataFlow->source;
    PW_TRY(removeDataFlowLocked(dataFlowIt).status());
    return source;
  }
  releaseEndpointResourcesLocked(sinkIt, dataFlow.get());
  auto &sinkId = sinkIt->first;
  auto status = mEpollWaiter->removeTriggers(dataFlowId, sinkId);
  if (!status.ok()) {
    LOGE("Failed to remove triggers for sink (0x%" PRIx64 ", 0x%" PRIx64
         ") on data flow (0x%" PRIx64 ", %" PRId32 ") with %d",
         sinkId.hubId, sinkId.id, dataFlowId.hubId, dataFlowId.id,
         status.code());
  }
  dataFlow->sinks.erase(sinkId);
  removeEndpointDataFlowAssociationLocked(sinkIt, dataFlow.get());
  return dataFlow->source;
}

void DataFlowManager::removeEndpointDataFlowAssociationLocked(
    EndpointMap::iterator endpointIt, DataFlow *dataFlow) {
  auto &endpoint = endpointIt->second;
  endpoint.dataFlows.erase(dataFlow);
  if (endpoint.isHost) {
    std::get<Endpoint::AlertFdAndWakeCountMap>(endpoint.map)
        .erase(dataFlow->id);
  } else {
    std::get<Endpoint::MetadataRegionMap>(endpoint.map).erase(dataFlow->id);
  }

  if (endpoint.dataFlows.empty()) {
    mIdToEndpoint.erase(endpointIt);
  }
}

pw::Result<std::optional<SharedDataRegion>>
DataFlowManager::getOffloadSinkMetadataRegionLocked(EndpointId sinkId,
                                                    DataFlow *dataFlow,
                                                    Endpoint &sink) {
  if (!mRegionAllocator->consumerRequiresSeparateRegion(sinkId.hubId)) {
    return std::nullopt;
  }
  SharedDataRegion region;
  auto &metadataRegionMap = std::get<Endpoint::MetadataRegionMap>(sink.map);
  auto it = metadataRegionMap.find(dataFlow->id);
  if (it != metadataRegionMap.end()) {
    PW_TRY_ASSIGN(region, mRegionAllocator->getRegionInfo(it->second.first));
    it->second.second++;
  } else {
    // Allocate a region of page size for sink metadata. This should be
    // sufficient given that this region is only used for sink metadata with
    // data flows that have the same source and this specific sink.
    PW_TRY_ASSIGN(
        region,
        mRegionAllocator->allocateRegion(SharedDataRegionRequirements{
            .sizeBytes = getpagesize(), .targetHubIds = {sinkId.hubId}}));
    metadataRegionMap[dataFlow->id] = {region.id, 1};
  }
  return region;
}

void DataFlowManager::releaseEndpointResourcesLocked(
    EndpointMap::iterator endpointIt, DataFlow *dataFlow) {
  auto &[endpointId, endpoint] = *endpointIt;
  if (endpoint.isHost) {
    auto &outstandingWakeCount =
        getAlertFdsAndWakeCountMapLocked(endpointId, endpoint, dataFlow->id)
            .second;
    decreaseWakeCountLocked(endpointId, dataFlow->id, outstandingWakeCount,
                            outstandingWakeCount);
  } else {
    unlinkOffloadSinkMetadataRegionLocked(endpoint, dataFlow);
  }
}

void DataFlowManager::unlinkOffloadSinkMetadataRegionLocked(
    Endpoint &sink, DataFlow *dataFlow) {
  auto &metadataRegionMap = std::get<Endpoint::MetadataRegionMap>(sink.map);
  auto regionIt = metadataRegionMap.find(dataFlow->id);
  if (regionIt != metadataRegionMap.end()) {
    regionIt->second.second--;
    if (regionIt->second.second == 0) {
      auto status = mRegionAllocator->releaseRegion(regionIt->second.first);
      if (!status.ok()) {
        LOGE("Failed to release sink metadata region %" PRId32
             " for data flow (0x%" PRIx64 ", %" PRId32 "): %d",
             regionIt->second.first, dataFlow->id.hubId, dataFlow->id.id,
             status.code());
      }
      metadataRegionMap.erase(regionIt);
    }
  }
}

void DataFlowManager::decrementHostRegionUseCountLocked(DataFlowId dataFlowId,
                                                        int32_t regionId) {
  auto hubIt = mIdToHostHubData.find(dataFlowId.hubId);
  if (hubIt == mIdToHostHubData.end()) {
    LOG_ALWAYS_FATAL("Hub 0x%" PRIx64 " has no allocated regions",
                     dataFlowId.hubId);
  }
  auto regionIt = hubIt->second.regionToUseCount.find(regionId);
  if (regionIt == hubIt->second.regionToUseCount.end()) {
    LOG_ALWAYS_FATAL("Region %" PRId32 " not found for hub 0x%" PRIx64,
                     regionId, dataFlowId.hubId);
  }
  regionIt->second--;
}

pw::Result<std::pair<DataFlowManager::DataFlow *, DataFlowManager::Endpoint *>>
DataFlowManager::lookupDataFlowAndEndpointLocked(DataFlowId dataFlowId,
                                                 EndpointId endpointId) {
  auto dataFlowIt = mIdToDataFlow.find(dataFlowId);
  if (dataFlowIt == mIdToDataFlow.end()) {
    LOGW("Could not find data flow (0x%" PRIx64 ", %" PRId32 ") on callback",
         dataFlowId.hubId, dataFlowId.id);
    return pw::Status::NotFound();
  }
  auto *dataFlow = dataFlowIt->second.get();
  auto endpointIt = mIdToEndpoint.find(endpointId);
  if (endpointIt == mIdToEndpoint.end()) {
    LOGW("Could not find endpoint (0x%" PRIx64 ", 0x%" PRIx64 ") on callback",
         endpointId.hubId, endpointId.id);
    return pw::Status::NotFound();
  } else if (!endpointIt->second.dataFlows.contains(dataFlow)) {
    LOGW("Cannot find association between endpoint (0x%" PRIx64 ", 0x%" PRIx64
         ") and data flow (0x%" PRIx64 ", %" PRId32 ") on callback",
         endpointId.hubId, endpointId.id, dataFlowId.hubId, dataFlowId.id);
    return pw::Status::NotFound();
  }
  return std::make_pair(dataFlow, &endpointIt->second);
}

DataFlowManager::EndpointMap::iterator DataFlowManager::getEndpointLocked(
    EndpointId endpointId) {
  auto endpointIt = mIdToEndpoint.find(endpointId);
  if (endpointIt == mIdToEndpoint.end()) {
    LOG_ALWAYS_FATAL("Endpoint (0x%" PRIx64 ", 0x%" PRIx64 ") not found",
                     endpointId.hubId, endpointId.id);
  }
  return endpointIt;
}

std::pair<DataFlowAlertFds, uint64_t> &
DataFlowManager::getAlertFdsAndWakeCountMapLocked(EndpointId endpointId,
                                                  Endpoint &endpoint,
                                                  DataFlowId dataFlowId) {
  auto &alertFdAndWakeCountMap =
      std::get<Endpoint::AlertFdAndWakeCountMap>(endpoint.map);
  auto it = alertFdAndWakeCountMap.find(dataFlowId);
  if (it == alertFdAndWakeCountMap.end()) {
    LOG_ALWAYS_FATAL(
        "Could not find alert fds for data flow (0x%" PRIx64 ", %" PRId32
        ") on endpoint (0x%" PRIx64 ", 0x%" PRIx64 ")",
        dataFlowId.hubId, dataFlowId.id, endpointId.hubId, endpointId.id);
  }
  return it->second;
}

bool DataFlowManager::incrementWakeCountLocked(EndpointId endpointId,
                                               DataFlowId dataFlowId,
                                               uint64_t &wakeCount) {
  auto status =
      mWakelockManager->increaseWakeCount(WakelockManager::Usage::kDataFlow, 1);
  if (!status.ok()) {
    LOGW(
        "Failed to increase wake count for waking alert to endpoint (0x%" PRIx64
        ", 0x%" PRIx64 ") on data flow (0x%" PRIx64 ", %" PRId32 ") with %d",
        endpointId.hubId, endpointId.id, dataFlowId.hubId, dataFlowId.id,
        status.code());
  } else {
    wakeCount++;
  }
  return status.ok();
}

void DataFlowManager::decreaseWakeCountLocked(EndpointId endpointId,
                                              DataFlowId dataFlowId,
                                              uint64_t &wakeCount,
                                              size_t decrease) {
  if (decrease == 0) {
    return;
  }
  auto status = mWakelockManager->decreaseWakeCount(
      WakelockManager::Usage::kDataFlow, decrease);
  if (!status.ok()) {
    LOGE(
        "Failed to decrease wake count for waking alert to endpoint (0x%" PRIx64
        ", 0x%" PRIx64 ") on data flow (0x%" PRIx64 ", %" PRId32 ") with %d",
        endpointId.hubId, endpointId.id, dataFlowId.hubId, dataFlowId.id,
        status.code());
  } else {
    wakeCount -= decrease;
  }
}

void DataFlowManager::dump(int fd) {
  std::lock_guard lock(mLock);
  dprintf(fd,
          "\n=================== CONTEXT HUB DATA FLOWS (HAL) "
          "===================\n");
  if (mIdToDataFlow.empty()) {
    dprintf(fd, "No active Data Flows.\n");
    return;
  }

  for (const auto &[dataFlowId, dataFlow] : mIdToDataFlow) {
    dprintf(fd, "DataFlow ID: %" PRId32 " (Hub Scoped: 0x%" PRIx64 ")\n",
            dataFlowId.id, dataFlowId.hubId);
    dprintf(fd, "  Source Endpoint ID: (0x%" PRIx64 ", 0x%" PRIx64 ") (%s)\n",
            dataFlow->source.hubId, dataFlow->source.id,
            dataFlow->isHostSource ? "Host Sourced" : "Offload Sourced");

    auto regionResult =
        mRegionAllocator->getRegionInfo(dataFlow->info.region.id);
    if (!regionResult.ok()) {
      dprintf(fd, "  Region ID: %" PRId32 " [FAILED TO GET REGION INFO: %d]\n",
              dataFlow->info.region.id, regionResult.status().code());
      continue;
    }

    const auto &primaryRegion = regionResult.value();
    auto mmapResult = ScopedMmap::map(primaryRegion);
    if (!mmapResult.ok()) {
      dprintf(fd,
              "  Region ID: %" PRId32
              " | Memory Base: [MMAP FAILED] | Size: %" PRId64 " bytes\n",
              primaryRegion.id, primaryRegion.sizeBytes);
      continue;
    }
    ScopedMmap mmapGuard = std::move(*mmapResult);

    uintptr_t shmemRegionBase = mmapGuard.base();
    size_t shmemRegionSize = mmapGuard.size();
    dprintf(fd,
            "  Region ID: %" PRId32
            " | Memory Base: 0x%" PRIxPTR " | Size: %zu bytes\n",
            primaryRegion.id, shmemRegionBase, shmemRegionSize);

    const auto *metadata = fromOffsetSafe<SharedDataRegion::DataFlowMetadata>(
        shmemRegionBase, shmemRegionSize,
        static_cast<uint32_t>(dataFlow->info.metadataOffsetBytes));

    if (metadata == nullptr) {
      dprintf(fd, "  DataFlow Config: [CORRUPTED OFFSET: 0x%" PRIx64 "]\n",
              dataFlow->info.metadataOffsetBytes);
    } else {
      uint16_t expectedBlockCount = dumpDataFlowDebugInfo(fd, *metadata);
      dumpSourceMetadataDebugInfo(
          fd, shmemRegionBase, shmemRegionSize,
          static_cast<uint32_t>(metadata->sourceMetadataOffsetBytes),
          expectedBlockCount);
    }

    dprintf(fd, "  Registered Sinks (%zu):\n", dataFlow->sinks.size());
    size_t sinkIdx = 0;
    for (const auto &[sinkId, sinkLoc] : dataFlow->sinks) {
      auto epIt = mIdToEndpoint.find(sinkId);
      bool isHost = (epIt != mIdToEndpoint.end()) ? epIt->second.isHost : false;
      dumpSinkMetadataDebugInfo(fd, *mRegionAllocator, sinkIdx++, sinkId,
                                isHost, sinkLoc, primaryRegion.id,
                                shmemRegionBase, shmemRegionSize);
    }
  }
}

}  // namespace android::hardware::contexthub::common::implementation