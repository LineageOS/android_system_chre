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

#if __has_include(<aidl/android/hardware/contexthub/SharedDataRegion.h>)
#include <aidl/android/hardware/contexthub/SharedDataRegion.h>
#else  // __has_include(<aidl/android/hardware/contexthub/SharedDataRegion.h>)
#include "data_flow/internal/SharedDataRegion.h"
#endif  // __has_include(<aidl/android/hardware/contexthub/SharedDataRegion.h>)

#include "data_flow/internal/queue_internal.h"
#include "pw_allocator/allocator.h"
#include "pw_containers/dynamic_vector.h"

namespace android::contexthub::data_flow {

// Reuse descriptor and offset accessors defined in queue_internal.h.
using internal::fromOffsetSafe;
using internal::getPendingWrite;
using internal::getProducerDescEpoch;
using internal::getWriteIndexOnSkip;

/**
 * Extracted diagnostic debug info of a DataFlow queue.
 */
struct DataFlowDebugInfo {
  ::aidl::android::hardware::contexthub::SharedDataRegion::Version version;
  bool isFixedSize = false;
  bool isVariableSize = false;
  bool isCorruptedConfig = false;
  uint32_t elementSizeBytes = 0;
  uint16_t elementAlignmentBytes = 0;
  uint32_t blockCapacityBytes = 0;
  uint32_t blockListEpoch = 0;
  uint16_t blockListEpochCounter = 0;
  uint16_t expectedBlockCount = 0;
  bool localNotify = false;
};

/**
 * Extracts diagnostic debug info from DataFlowMetadata.
 */
DataFlowDebugInfo extractDataFlowDebugInfo(
    const ::aidl::android::hardware::contexthub::SharedDataRegion::DataFlowMetadata &metadata);

/**
 * Extracted diagnostic debug info for a single block header in the ring.
 */
struct BlockHeaderDebugInfo {
  uint32_t offset = 0;
  uint32_t baseIndex = 0;
  uint32_t skipIndex = 0;
  uint32_t writeIndexOnSkip = 0;
  uint32_t nextBlockOffset = 0;
  bool isCorrupted = false;
};

/**
 * Extracted diagnostic snapshot of DataFlowSourceMetadata.
 */
struct SourceMetadataDebugInfo {
  uint32_t startEpoch = 0;
  uint32_t endEpoch = 0;
  bool isConsistent = false;
  bool isCorrupted = false;
  uint32_t writeIndex = 0;
  uint32_t indexCorrection = 0;
  uint32_t tailBlockOffset = 0;
  pw::DynamicVector<BlockHeaderDebugInfo> traversedBlocks;

  explicit SourceMetadataDebugInfo(pw::Allocator &allocator)
      : traversedBlocks(allocator) {}
};

/**
 * Extracts a diagnostic snapshot of DataFlowSourceMetadata and traverses block headers,
 * verifying Seqlock consistency and recording traversed block header debug info.
 *
 * @param shmemRegionBase Base address of the shared memory mapping.
 * @param shmemRegionSize Size in bytes of the shared memory mapping.
 * @param sourceMetadataOffset Byte offset of DataFlowSourceMetadata from base.
 * @param expectedBlockCount Expected number of blocks in the queue ring.
 * @param allocator Allocator for DynamicVector in SourceMetadataDebugInfo.
 * @return SourceMetadataDebugInfo containing parsed fields and consistency status.
 */
SourceMetadataDebugInfo extractSourceMetadataDebugInfo(
    uintptr_t shmemRegionBase, size_t shmemRegionSize,
    uint32_t sourceMetadataOffset, uint16_t expectedBlockCount,
    pw::Allocator &allocator);

/**
 * Extracted diagnostic debug info of DataFlowSinkMetadata.
 */
struct SinkMetadataDebugInfo {
  ::aidl::android::hardware::contexthub::SharedDataRegion::Version version;
  uint32_t readIndex = 0;
  uint32_t indexCorrection = 0;
  uint32_t initialHeadBlockOffsetBytes = 0;
  uint32_t initialBlockListEpoch = 0;
  bool isOverwritable = false;
  uint32_t sourceFlags = 0;
  uint32_t sinkFlags = 0;
};

/**
 * Extracts diagnostic debug info from DataFlowSinkMetadata using atomic loads.
 */
SinkMetadataDebugInfo extractSinkMetadataDebugInfo(
    const ::aidl::android::hardware::contexthub::SharedDataRegion::
        DataFlowSinkMetadata &sinkMetadata);

}  // namespace android::contexthub::data_flow
