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

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <cstdint>

#include "pw_allocator/libc_allocator.h"

namespace android::contexthub::data_flow {
namespace {

using ::aidl::android::hardware::contexthub::SharedDataRegion;

// Tests that fromOffsetSafe returns a valid typed pointer on valid aligned
// offsets, and returns nullptr on misaligned, out-of-bounds, invalid, or null base.
TEST(DataFlowInspectionUtilTest, FromOffsetSafeValidAndInvalid) {
  alignas(64) uint8_t buffer[256] = {};
  uintptr_t base = reinterpret_cast<uintptr_t>(buffer);
  size_t size = sizeof(buffer);

  // 1. Valid offset aligned to 8 bytes for a 16-byte struct -> succeeds
  const auto *ep =
      fromOffsetSafe<SharedDataRegion::EndpointIdFixedSize>(base, size, 16);
  EXPECT_NE(ep, nullptr);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(ep), base + 16);

  // 2. Misaligned offset (offset 1 is not aligned to 8 bytes) -> nullptr
  EXPECT_EQ(
      fromOffsetSafe<SharedDataRegion::EndpointIdFixedSize>(base, size, 1),
      nullptr);

  // 3. Offset exceeds buffer size -> nullptr
  EXPECT_EQ(
      fromOffsetSafe<SharedDataRegion::EndpointIdFixedSize>(base, size, 300),
      nullptr);

  // 4. Partial out of bounds: offset is within buffer, but offset + sizeof(T) > size -> nullptr
  size_t oobOffset =
      sizeof(buffer) - sizeof(SharedDataRegion::EndpointIdFixedSize) + 8;
  EXPECT_EQ(fromOffsetSafe<SharedDataRegion::EndpointIdFixedSize>(base, size,
                                                                 oobOffset),
            nullptr);

  // 5. OFFSET_INVALID sentinel -> nullptr
  EXPECT_EQ(fromOffsetSafe<SharedDataRegion::EndpointIdFixedSize>(
                base, size,
                static_cast<uint32_t>(SharedDataRegion::OFFSET_INVALID)),
            nullptr);

  // 6. Base == 0 (null base address) -> nullptr
  EXPECT_EQ(fromOffsetSafe<SharedDataRegion::EndpointIdFixedSize>(0, size, 16),
            nullptr);
}

// Tests atomic extraction helpers for reserved fields in source metadata and block headers.
TEST(DataFlowInspectionUtilTest, ProducerDescAndBlockHeaderAtomicHelpers) {
  SharedDataRegion::DataFlowSourceMetadata desc{};
  *reinterpret_cast<uint32_t *>(desc.reserved.data()) = 0x12345678;
  *reinterpret_cast<uint32_t *>(desc.reserved.data() + 4) = 42;

  EXPECT_EQ(getPendingWrite(desc), 0x12345678u);
  EXPECT_EQ(getProducerDescEpoch(desc), 42u);

  SharedDataRegion::DataFlowBlockHeader block{};
  *reinterpret_cast<uint32_t *>(block.reserved.data()) = 999;

  EXPECT_EQ(getWriteIndexOnSkip(block), 999u);
}

// Tests extracting DataFlowDebugInfo for fixed-size element configs.
TEST(DataFlowInspectionUtilTest, ExtractDataFlowDebugInfoFixedSize) {
  SharedDataRegion::DataFlowMetadata metadata{};
  metadata.version = SharedDataRegion::Version{.major = 1, .minor = 0};
  metadata.blockCapacityBytes = 4096;
  metadata.blockListEpoch = (2u << 16) | 5u;
  metadata.localNotify = true;

  SharedDataRegion::DataFlowElementConfig::FixedSize fixed{};
  fixed.elementSizeBytes = 64;
  fixed.elementAlignmentBytes = 8;
  metadata.elementConfig.set<
      SharedDataRegion::DataFlowElementConfig::Tag::fixedSize>(fixed);

  DataFlowDebugInfo info = extractDataFlowDebugInfo(metadata);
  EXPECT_EQ(info.version, (SharedDataRegion::Version{.major = 1, .minor = 0}));
  EXPECT_TRUE(info.isFixedSize);
  EXPECT_FALSE(info.isVariableSize);
  EXPECT_FALSE(info.isCorruptedConfig);
  EXPECT_EQ(info.elementSizeBytes, 64u);
  EXPECT_EQ(info.elementAlignmentBytes, 8u);
  EXPECT_EQ(info.blockCapacityBytes, 4096u);
  EXPECT_EQ(info.blockListEpoch, (2u << 16) | 5u);
  EXPECT_EQ(info.blockListEpochCounter, 5u);
  EXPECT_EQ(info.expectedBlockCount, 2u);
  EXPECT_TRUE(info.localNotify);
}

// Tests extracting DataFlowDebugInfo for variable-size element configs.
TEST(DataFlowInspectionUtilTest, ExtractDataFlowDebugInfoVariableSize) {
  SharedDataRegion::DataFlowMetadata metadata{};
  metadata.version = SharedDataRegion::Version{.major = 1, .minor = 0};
  metadata.blockCapacityBytes = 8192;
  metadata.blockListEpoch = (4u << 16) | 12u;
  metadata.localNotify = false;

  SharedDataRegion::DataFlowElementConfig::VariableSize var{};
  var.elementAlignmentBytes = 4;
  metadata.elementConfig.set<
      SharedDataRegion::DataFlowElementConfig::Tag::variableSize>(var);

  DataFlowDebugInfo info = extractDataFlowDebugInfo(metadata);
  EXPECT_FALSE(info.isFixedSize);
  EXPECT_TRUE(info.isVariableSize);
  EXPECT_FALSE(info.isCorruptedConfig);
  EXPECT_EQ(info.elementSizeBytes, 0u);
  EXPECT_EQ(info.elementAlignmentBytes, 4u);
  EXPECT_EQ(info.blockCapacityBytes, 8192u);
  EXPECT_EQ(info.expectedBlockCount, 4u);
  EXPECT_EQ(info.blockListEpochCounter, 12u);
  EXPECT_FALSE(info.localNotify);
}

// Tests extracting SinkMetadataDebugInfo with signed/unsigned field conversions.
TEST(DataFlowInspectionUtilTest, ExtractSinkMetadataDebugInfo) {
  SharedDataRegion::DataFlowSinkMetadata sink{};
  sink.version = SharedDataRegion::Version{.major = 1, .minor = 0};
  sink.readIndex = 128;
  sink.indexCorrection = -4;
  sink.initialHeadBlockOffsetBytes = 512;
  sink.initialBlockListEpoch = 7;
  sink.isOverwritable = true;
  sink.sourceFlags =
      static_cast<int32_t>(SharedDataRegion::DataFlowSinkMetadata::SourceFlags::BLOCKING);
  sink.sinkFlags =
      static_cast<int32_t>(SharedDataRegion::DataFlowSinkMetadata::SinkFlags::FINISHED);

  SinkMetadataDebugInfo info = extractSinkMetadataDebugInfo(sink);
  EXPECT_EQ(info.version, (SharedDataRegion::Version{.major = 1, .minor = 0}));
  EXPECT_EQ(info.readIndex, 128u);
  EXPECT_EQ(info.indexCorrection, static_cast<uint32_t>(-4));
  EXPECT_EQ(info.initialHeadBlockOffsetBytes, 512u);
  EXPECT_EQ(info.initialBlockListEpoch, 7u);
  EXPECT_TRUE(info.isOverwritable);
  EXPECT_EQ(info.sourceFlags,
            static_cast<uint32_t>(
                SharedDataRegion::DataFlowSinkMetadata::SourceFlags::BLOCKING));
  EXPECT_EQ(info.sinkFlags,
            static_cast<uint32_t>(
                SharedDataRegion::DataFlowSinkMetadata::SinkFlags::FINISHED));
}

// Tests extracting SourceMetadataDebugInfo from a simulated consistent shared memory region.
TEST(DataFlowInspectionUtilTest, ExtractSourceMetadataDebugInfoConsistent) {
  alignas(64) uint8_t buffer[1024] = {};
  uintptr_t base = reinterpret_cast<uintptr_t>(buffer);
  size_t size = sizeof(buffer);

  uint32_t srcOffset = 64;
  auto *src = reinterpret_cast<SharedDataRegion::DataFlowSourceMetadata *>(
      buffer + srcOffset);
  src->writeIndex = 256;
  src->indexCorrection = 0;
  src->tailBlockOffsetBytes = 128;
  // Epoch = 2 (even -> not being written)
  *reinterpret_cast<uint32_t *>(src->reserved.data() + 4) = 2;

  // Block 0 at offset 128
  uint32_t b0Offset = 128;
  auto *b0 = reinterpret_cast<SharedDataRegion::DataFlowBlockHeader *>(buffer +
                                                                       b0Offset);
  b0->baseIndex = 0;
  b0->skipIndex = -1;
  b0->nextBlockOffsetBytes = 256;
  *reinterpret_cast<uint32_t *>(b0->reserved.data()) = 100;

  // Block 1 at offset 256
  uint32_t b1Offset = 256;
  auto *b1 = reinterpret_cast<SharedDataRegion::DataFlowBlockHeader *>(buffer +
                                                                       b1Offset);
  b1->baseIndex = 128;
  b1->skipIndex = 200;
  b1->nextBlockOffsetBytes = 128;  // loops back
  *reinterpret_cast<uint32_t *>(b1->reserved.data()) = 200;

  SourceMetadataDebugInfo snapshot =
      extractSourceMetadataDebugInfo(base, size, srcOffset, /*expectedBlockCount=*/2,
                                     pw::allocator::GetLibCAllocator());

  EXPECT_FALSE(snapshot.isCorrupted);
  EXPECT_TRUE(snapshot.isConsistent);
  EXPECT_EQ(snapshot.startEpoch, 2u);
  EXPECT_EQ(snapshot.endEpoch, 2u);
  EXPECT_EQ(snapshot.writeIndex, 256u);
  EXPECT_EQ(snapshot.indexCorrection, 0u);
  EXPECT_EQ(snapshot.tailBlockOffset, 128u);
  ASSERT_EQ(snapshot.traversedBlocks.size(), 2u);

  EXPECT_EQ(snapshot.traversedBlocks[0].offset, 128u);
  EXPECT_EQ(snapshot.traversedBlocks[0].baseIndex, 0u);
  EXPECT_EQ(snapshot.traversedBlocks[0].skipIndex, static_cast<uint32_t>(-1));
  EXPECT_EQ(snapshot.traversedBlocks[0].writeIndexOnSkip, 100u);
  EXPECT_EQ(snapshot.traversedBlocks[0].nextBlockOffset, 256u);
  EXPECT_FALSE(snapshot.traversedBlocks[0].isCorrupted);

  EXPECT_EQ(snapshot.traversedBlocks[1].offset, 256u);
  EXPECT_EQ(snapshot.traversedBlocks[1].baseIndex, 128u);
  EXPECT_EQ(snapshot.traversedBlocks[1].skipIndex, 200u);
  EXPECT_EQ(snapshot.traversedBlocks[1].writeIndexOnSkip, 200u);
  EXPECT_EQ(snapshot.traversedBlocks[1].nextBlockOffset, 128u);
  EXPECT_FALSE(snapshot.traversedBlocks[1].isCorrupted);
}

// Tests extracting SourceMetadataDebugInfo when the producer is actively writing (odd epoch).
TEST(DataFlowInspectionUtilTest, ExtractSourceMetadataDebugInfoActiveProducer) {
  alignas(64) uint8_t buffer[512] = {};
  uintptr_t base = reinterpret_cast<uintptr_t>(buffer);
  size_t size = sizeof(buffer);

  uint32_t srcOffset = 64;
  auto *src = reinterpret_cast<SharedDataRegion::DataFlowSourceMetadata *>(
      buffer + srcOffset);
  // Epoch = 3 (odd -> mid-mutation)
  *reinterpret_cast<uint32_t *>(src->reserved.data() + 4) = 3;

  SourceMetadataDebugInfo snapshot =
      extractSourceMetadataDebugInfo(base, size, srcOffset, /*expectedBlockCount=*/2,
                                     pw::allocator::GetLibCAllocator());

  EXPECT_FALSE(snapshot.isCorrupted);
  EXPECT_FALSE(snapshot.isConsistent);
  EXPECT_EQ(snapshot.startEpoch, 3u);
}

// Tests extracting SourceMetadataDebugInfo with an out-of-bounds block offset.
TEST(DataFlowInspectionUtilTest, ExtractSourceMetadataDebugInfoCorruptedBlockOffset) {
  alignas(64) uint8_t buffer[512] = {};
  uintptr_t base = reinterpret_cast<uintptr_t>(buffer);
  size_t size = sizeof(buffer);

  uint32_t srcOffset = 64;
  auto *src = reinterpret_cast<SharedDataRegion::DataFlowSourceMetadata *>(
      buffer + srcOffset);
  src->tailBlockOffsetBytes = 9000;  // Invalid / OOB offset
  *reinterpret_cast<uint32_t *>(src->reserved.data() + 4) = 4;

  SourceMetadataDebugInfo snapshot =
      extractSourceMetadataDebugInfo(base, size, srcOffset, /*expectedBlockCount=*/2,
                                     pw::allocator::GetLibCAllocator());

  EXPECT_FALSE(snapshot.isCorrupted);
  ASSERT_EQ(snapshot.traversedBlocks.size(), 1u);
  EXPECT_EQ(snapshot.traversedBlocks[0].offset, 9000u);
  EXPECT_TRUE(snapshot.traversedBlocks[0].isCorrupted);
}

}  // namespace
}  // namespace android::contexthub::data_flow
