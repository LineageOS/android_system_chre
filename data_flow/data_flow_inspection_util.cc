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

#include "data_flow/data_flow_inspection_util.h"

#include <cstdint>

#include "chre/platform/atomic_ref.h"

namespace android::contexthub::data_flow {

DataFlowDebugInfo extractDataFlowDebugInfo(
    const ::aidl::android::hardware::contexthub::SharedDataRegion::
        DataFlowMetadata &metadata) {
  using ElementConfig = ::aidl::android::hardware::contexthub::SharedDataRegion::
      DataFlowElementConfig;

  DataFlowDebugInfo info;
  info.version = metadata.version;
  info.blockCapacityBytes = static_cast<uint32_t>(metadata.blockCapacityBytes);
  info.blockListEpoch = static_cast<uint32_t>(metadata.blockListEpoch);
  info.blockListEpochCounter = static_cast<uint16_t>(metadata.blockListEpoch);
  info.expectedBlockCount = static_cast<uint16_t>(
      static_cast<uint32_t>(metadata.blockListEpoch) >> 16);
  info.localNotify = metadata.localNotify;

  if (metadata.elementConfig.getTag() == ElementConfig::Tag::fixedSize) {
    const auto &fixed =
        metadata.elementConfig.get<ElementConfig::Tag::fixedSize>();
    info.isFixedSize = true;
    info.elementSizeBytes = static_cast<uint32_t>(fixed.elementSizeBytes);
    info.elementAlignmentBytes =
        static_cast<uint16_t>(fixed.elementAlignmentBytes);
  } else if (metadata.elementConfig.getTag() ==
             ElementConfig::Tag::variableSize) {
    const auto &var =
        metadata.elementConfig.get<ElementConfig::Tag::variableSize>();
    info.isVariableSize = true;
    info.elementSizeBytes = 0;
    info.elementAlignmentBytes =
        static_cast<uint16_t>(var.elementAlignmentBytes);
  } else {
    info.isCorruptedConfig = true;
    info.elementSizeBytes = 0;
    info.elementAlignmentBytes = 0;
  }

  return info;
}

SourceMetadataDebugInfo extractSourceMetadataDebugInfo(
    uintptr_t shmemRegionBase, size_t shmemRegionSize,
    uint32_t sourceMetadataOffset, uint16_t expectedBlockCount,
    pw::Allocator &allocator) {
  using DataFlowSourceMetadata =
      ::aidl::android::hardware::contexthub::SharedDataRegion::
          DataFlowSourceMetadata;
  using DataFlowBlockHeader =
      ::aidl::android::hardware::contexthub::SharedDataRegion::
          DataFlowBlockHeader;

  SourceMetadataDebugInfo snapshot(allocator);
  const auto *sourceMetadata = fromOffsetSafe<DataFlowSourceMetadata>(
      shmemRegionBase, shmemRegionSize, sourceMetadataOffset);

  if (sourceMetadata == nullptr) {
    snapshot.isCorrupted = true;
    return snapshot;
  }

  snapshot.startEpoch = getProducerDescEpoch(*sourceMetadata);
  if ((snapshot.startEpoch % 2) != 0) {
    snapshot.isConsistent = false;
    return snapshot;
  }

  snapshot.writeIndex =
      ::chre::AtomicUint32Ref(sourceMetadata->writeIndex).load();
  snapshot.indexCorrection =
      ::chre::AtomicUint32Ref(sourceMetadata->indexCorrection).load();
  snapshot.tailBlockOffset =
      ::chre::AtomicUint32Ref(sourceMetadata->tailBlockOffsetBytes).load();

  uint32_t currBlockOffset = snapshot.tailBlockOffset;

  for (size_t b = 0; b < expectedBlockCount; ++b) {
    bool cycleDetected = false;
    for (const auto &prevBlock : snapshot.traversedBlocks) {
      if (prevBlock.offset == currBlockOffset) {
        cycleDetected = true;
        break;
      }
    }
    if (cycleDetected) {
      break;
    }

    const auto *blockHeader = fromOffsetSafe<DataFlowBlockHeader>(
        shmemRegionBase, shmemRegionSize, currBlockOffset);
    if (blockHeader == nullptr) {
      snapshot.traversedBlocks.push_back(
          BlockHeaderDebugInfo{.offset = currBlockOffset, .isCorrupted = true});
      break;
    }

    BlockHeaderDebugInfo blockInfo{
        .offset = currBlockOffset,
        .baseIndex = ::chre::AtomicUint32Ref(blockHeader->baseIndex).load(),
        .skipIndex = ::chre::AtomicUint32Ref(blockHeader->skipIndex).load(),
        .writeIndexOnSkip = getWriteIndexOnSkip(*blockHeader),
        .nextBlockOffset =
            ::chre::AtomicUint32Ref(blockHeader->nextBlockOffsetBytes).load(),
        .isCorrupted = false,
    };

    snapshot.traversedBlocks.push_back(blockInfo);

    currBlockOffset = blockInfo.nextBlockOffset;
  }

  snapshot.endEpoch = getProducerDescEpoch(*sourceMetadata);
  if (snapshot.endEpoch == snapshot.startEpoch &&
      (snapshot.startEpoch % 2) == 0) {
    snapshot.isConsistent = true;
  }

  return snapshot;
}

SinkMetadataDebugInfo extractSinkMetadataDebugInfo(
    const ::aidl::android::hardware::contexthub::SharedDataRegion::
        DataFlowSinkMetadata &sinkMetadata) {
  return SinkMetadataDebugInfo{
      .version = sinkMetadata.version,
      .readIndex = ::chre::AtomicUint32Ref(sinkMetadata.readIndex).load(),
      .indexCorrection =
          ::chre::AtomicUint32Ref(sinkMetadata.indexCorrection).load(),
      .initialHeadBlockOffsetBytes =
          static_cast<uint32_t>(sinkMetadata.initialHeadBlockOffsetBytes),
      .initialBlockListEpoch =
          static_cast<uint32_t>(sinkMetadata.initialBlockListEpoch),
      .isOverwritable = sinkMetadata.isOverwritable,
      .sourceFlags =
          ::chre::AtomicUint32Ref(sinkMetadata.sourceFlags).load(),
      .sinkFlags =
          ::chre::AtomicUint32Ref(sinkMetadata.sinkFlags).load(),
  };
}

}  // namespace android::contexthub::data_flow
