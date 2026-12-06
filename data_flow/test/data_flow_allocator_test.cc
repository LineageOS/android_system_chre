#include "data_flow/data_flow_allocator.h"
#include "data_flow/internal/queue_internal.h"

#include <gtest/gtest.h>
#include <cmath>
#include <vector>
#include "pw_status/status.h"

namespace android::contexthub::data_flow {
namespace {

class DataFlowAllocatorTest : public ::testing::Test {
 protected:
  void SetUp() override {
    // 64KB backing memory
    mBackingMemory.resize(64 * 1024);
  }

  void verifyConfig(size_t elementSize, size_t minElements, size_t maxElements,
                    size_t expectedBlockSize, size_t expectedMaxBlockCount,
                    size_t expectedMinBlockCount, size_t elementAlign = 8) {
    auto result = DataFlowAllocator::calculateConfig(
        elementSize, elementAlign, minElements, maxElements,
        ::pw::allocator::Layout::Of<internal::BlockHeader>());
    ASSERT_TRUE(result.ok())
        << "calculateConfig failed for elementSize=" << elementSize
        << ", min=" << minElements << ", max=" << maxElements;
    const auto &config = *result;
    EXPECT_EQ(config.blockLayout.size(), expectedBlockSize)
        << "Mismatch blockSize for elementSize=" << elementSize
        << ", min=" << minElements << ", max=" << maxElements;
    EXPECT_EQ(config.blockLayout.alignment(),
              std::max(elementAlign, alignof(internal::BlockHeader)))
        << "Mismatch alignment for elementSize=" << elementSize
        << ", min=" << minElements << ", max=" << maxElements;
    EXPECT_EQ(config.maxBlockCount, expectedMaxBlockCount)
        << "Mismatch maxBlockCount for elementSize=" << elementSize
        << ", min=" << minElements << ", max=" << maxElements;
    EXPECT_EQ(config.minBlockCount, expectedMinBlockCount)
        << "Mismatch minBlockCount for elementSize=" << elementSize
        << ", min=" << minElements << ", max=" << maxElements;
  }

  std::vector<std::byte> mBackingMemory;
};

TEST_F(DataFlowAllocatorTest, MetadataSlotAllocationAndFree) {
  DataFlowAllocator allocator(mBackingMemory);

  // Allocate one slot
  void *slot1 = allocator.Allocate(::pw::allocator::Layout(64, 8));
  ASSERT_NE(slot1, nullptr);

  // Allocate second slot
  void *slot2 = allocator.Allocate(::pw::allocator::Layout(64, 8));
  ASSERT_NE(slot2, nullptr);

  // They should be different and within the same 1KB block.
  uintptr_t addr1 = reinterpret_cast<uintptr_t>(slot1);
  uintptr_t addr2 = reinterpret_cast<uintptr_t>(slot2);
  EXPECT_NE(addr1, addr2);
  EXPECT_LT(std::abs(static_cast<long>(addr1 - addr2)), 1024);

  // Free slot 1
  allocator.Deallocate(slot1);

  // Allocate again, it should reuse slot 1
  void *slot3 = allocator.Allocate(::pw::allocator::Layout(64, 8));
  ASSERT_NE(slot3, nullptr);
  EXPECT_EQ(slot3, slot1);

  allocator.Deallocate(slot2);
  allocator.Deallocate(slot3);
}

TEST_F(DataFlowAllocatorTest, MetadataMultipleSlots) {
  DataFlowAllocator allocator(mBackingMemory);

  // Allocate 13 slots (13th should trigger 2nd block allocation since 1 block
  // holds 12)
  std::vector<void *> slots;
  for (int i = 0; i < 13; ++i) {
    void *slot = allocator.Allocate(::pw::allocator::Layout(72, 8));
    ASSERT_NE(slot, nullptr) << "Failed at index " << i;
    slots.push_back(slot);
  }

  // Verify 13th slot is far away from 1st slot (not in the same 1KB block)
  uintptr_t addr0 = reinterpret_cast<uintptr_t>(slots[0]);
  uintptr_t addr12 = reinterpret_cast<uintptr_t>(slots[12]);
  EXPECT_GE(std::abs(static_cast<long>(addr12 - addr0)), 1024);

  // Free all slots
  for (void *ptr : slots) {
    allocator.Deallocate(ptr);
  }

  // Re-allocate to ensure reuse works after freeing blocks
  slots.clear();
  for (int i = 0; i < 13; ++i) {
    void *slot = allocator.Allocate(::pw::allocator::Layout(72, 8));
    ASSERT_NE(slot, nullptr);
    slots.push_back(slot);
  }
  for (void *ptr : slots) {
    allocator.Deallocate(ptr);
  }
}

TEST_F(DataFlowAllocatorTest, DestructorDeallocatesDynamicMetadataPools) {
  {
    DataFlowAllocator allocator(mBackingMemory);

    // Allocate 25 slots to trigger 3 metadata pool allocations (each block
    // holds 12)
    for (int i = 0; i < 25; ++i) {
      void *slot = allocator.Allocate(::pw::allocator::Layout(72, 8));
      ASSERT_NE(slot, nullptr) << "Failed at index " << i;
    }
    // Allocator goes out of scope and its destructor is invoked here.
  }
}

TEST_F(DataFlowAllocatorTest, CostModelTinyPayloadTable) {
  // Tiny Payloads: Element Size 10B
  // verifyConfig(elementSize, minElements, maxElements, expectedBlockSize,
  // expectedMaxBlockCount, expectedMinBlockCount)

  // Min = 1
  // Max = 1 -> 1x256B (cFinal:20, maxBlock:1, minBlock:1)
  verifyConfig(10, 1, 1, 256, 1, 1);
  // Max = 2 -> 1x256B (cFinal:20, maxBlock:1, minBlock:1)
  verifyConfig(10, 1, 2, 256, 1, 1);
  // Max = 4 -> 1x256B (cFinal:20, maxBlock:1, minBlock:1)
  verifyConfig(10, 1, 4, 256, 1, 1);
  // Max = 8 -> 1x256B (cFinal:20, maxBlock:1, minBlock:1)
  verifyConfig(10, 1, 8, 256, 1, 1);
  // Max = 16 -> 1x256B (cFinal:20, maxBlock:1, minBlock:1)
  verifyConfig(10, 1, 16, 256, 1, 1);
  // Max = 32 -> 2x256B (cFinal:20, maxBlock:2, minBlock:1)
  verifyConfig(10, 1, 32, 256, 2, 1);
  // Max = 64 -> 4x256B (cFinal:20, maxBlock:4, minBlock:1)
  verifyConfig(10, 1, 64, 256, 4, 1);
  // Max = 128 -> 7x256B (cFinal:20, maxBlock:7, minBlock:1)
  verifyConfig(10, 1, 128, 256, 7, 1);

  // Min = 4
  // Max = 4 -> 1x256B (cFinal:20, maxBlock:1, minBlock:1)
  verifyConfig(10, 4, 4, 256, 1, 1);
  // Max = 8 -> 1x256B (cFinal:20, maxBlock:1, minBlock:1)
  verifyConfig(10, 4, 8, 256, 1, 1);
  // Max = 16 -> 1x256B (cFinal:20, maxBlock:1, minBlock:1)
  verifyConfig(10, 4, 16, 256, 1, 1);
  // Max = 32 -> 2x256B (cFinal:20, maxBlock:2, minBlock:1)
  verifyConfig(10, 4, 32, 256, 2, 1);
  // Max = 64 -> 4x256B (cFinal:20, maxBlock:4, minBlock:1)
  verifyConfig(10, 4, 64, 256, 4, 1);
  // Max = 128 -> 7x256B (cFinal:20, maxBlock:7, minBlock:1)
  verifyConfig(10, 4, 128, 256, 7, 1);
  // Max = 256 -> 13x256B (cFinal:20, maxBlock:13, minBlock:1)
  verifyConfig(10, 4, 256, 256, 13, 1);
  // Max = 512 -> 26x256B (cFinal:20, maxBlock:26, minBlock:1)
  verifyConfig(10, 4, 512, 256, 26, 1);

  // Min = 16
  // Max = 16 -> 1x256B (cFinal:20, maxBlock:1, minBlock:1)
  verifyConfig(10, 16, 16, 256, 1, 1);
  // Max = 32 -> 2x256B (cFinal:20, maxBlock:2, minBlock:1)
  verifyConfig(10, 16, 32, 256, 2, 1);
  // Max = 64 -> 4x256B (cFinal:20, maxBlock:4, minBlock:1)
  verifyConfig(10, 16, 64, 256, 4, 1);
  // Max = 128 -> 7x256B (cFinal:20, maxBlock:7, minBlock:1)
  verifyConfig(10, 16, 128, 256, 7, 1);
  // Max = 256 -> 13x256B (cFinal:20, maxBlock:13, minBlock:1)
  verifyConfig(10, 16, 256, 256, 13, 1);
  // Max = 512 -> 26x256B (cFinal:20, maxBlock:26, minBlock:1)
  verifyConfig(10, 16, 512, 256, 26, 1);
  // Max = 1024 -> 23x512B (cFinal:46, maxBlock:23, minBlock:1)
  verifyConfig(10, 16, 1024, 512, 23, 1);
  // Max = 2048 -> 45x512B (cFinal:46, maxBlock:45, minBlock:1)
  verifyConfig(10, 16, 2048, 512, 45, 1);

  // Min = 64
  // Max = 64 -> 1x1024B (cFinal:97, maxBlock:1, minBlock:1)
  verifyConfig(10, 64, 64, 1024, 1, 1);
  // Max = 128 -> 3x512B (cFinal:46, maxBlock:3, minBlock:2)
  verifyConfig(10, 64, 128, 512, 3, 2);
  // Max = 256 -> 3x1024B (cFinal:97, maxBlock:3, minBlock:1)
  verifyConfig(10, 64, 256, 1024, 3, 1);
  // Max = 512 -> 6x1024B (cFinal:97, maxBlock:6, minBlock:1)
  verifyConfig(10, 64, 512, 1024, 6, 1);
  // Max = 1024 -> 11x1024B (cFinal:97, maxBlock:11, minBlock:1)
  verifyConfig(10, 64, 1024, 1024, 11, 1);
  // Max = 2048 -> 22x1024B (cFinal:97, maxBlock:22, minBlock:1)
  verifyConfig(10, 64, 2048, 1024, 22, 1);
  // Max = 4096 -> 43x1024B (cFinal:97, maxBlock:43, minBlock:1)
  verifyConfig(10, 64, 4096, 1024, 43, 1);
  // Max = 8192 -> 41x2048B (cFinal:199, maxBlock:41, minBlock:1)
  verifyConfig(10, 64, 8192, 2048, 41, 1);

  // Min = 256
  // Max = 256 -> 3x1024B (cFinal:97, maxBlock:3, minBlock:3)
  verifyConfig(10, 256, 256, 1024, 3, 3);
  // Max = 512 -> 6x1024B (cFinal:97, maxBlock:6, minBlock:3)
  verifyConfig(10, 256, 512, 1024, 6, 3);
  // Max = 1024 -> 11x1024B (cFinal:97, maxBlock:11, minBlock:3)
  verifyConfig(10, 256, 1024, 1024, 11, 3);
  // Max = 2048 -> 22x1024B (cFinal:97, maxBlock:22, minBlock:3)
  verifyConfig(10, 256, 2048, 1024, 22, 3);
  // Max = 4096 -> 43x1024B (cFinal:97, maxBlock:43, minBlock:3)
  verifyConfig(10, 256, 4096, 1024, 43, 3);
  // Max = 8192 -> 41x2048B (cFinal:199, maxBlock:41, minBlock:2)
  verifyConfig(10, 256, 8192, 2048, 41, 2);
  // Max = 16384 -> 41x4096B (cFinal:404, maxBlock:41, minBlock:1)
  verifyConfig(10, 256, 16384, 4096, 41, 1);
  // Max = 32768 -> 41x8192B (cFinal:814, maxBlock:41, minBlock:1)
  verifyConfig(10, 256, 32768, 8192, 41, 1);
}

TEST_F(DataFlowAllocatorTest, CostModelMediumPayloadTable) {
  // Medium Payloads: Element Size 200B
  // verifyConfig(elementSize, minElements, maxElements, expectedBlockSize,
  // expectedMaxBlockCount, expectedMinBlockCount)

  // Row 1: Min = 1
  // Max = 1 -> 1x256B (cFinal:1, maxBlock:1, minBlock:1)
  verifyConfig(200, 1, 1, 256, 1, 1);
  // Max = 2 -> 2x256B (cFinal:1, maxBlock:2, minBlock:1)
  verifyConfig(200, 1, 2, 256, 2, 1);
  // Max = 4 -> 4x256B (cFinal:1, maxBlock:4, minBlock:1)
  verifyConfig(200, 1, 4, 256, 4, 1);
  // Max = 8 -> 8x256B (cFinal:1, maxBlock:8, minBlock:1)
  verifyConfig(200, 1, 8, 256, 8, 1);
  // Max = 16 -> 16x256B (cFinal:1, maxBlock:16, minBlock:1)
  verifyConfig(200, 1, 16, 256, 16, 1);
  // Max = 32 -> 32x256B (cFinal:1, maxBlock:32, minBlock:1)
  verifyConfig(200, 1, 32, 256, 32, 1);
  // Max = 64 -> 64x256B (cFinal:1, maxBlock:64, minBlock:1)
  verifyConfig(200, 1, 64, 256, 64, 1);
  // Max = 128 -> 64x512B (cFinal:2, maxBlock:64, minBlock:1)
  verifyConfig(200, 1, 128, 512, 64, 1);

  // Row 2: Min = 4
  // Max = 4 -> 1x1024B (cFinal:4, maxBlock:1, minBlock:1)
  verifyConfig(200, 4, 4, 1024, 1, 1);
  // Max = 8 -> 2x1024B (cFinal:4, maxBlock:2, minBlock:1)
  verifyConfig(200, 4, 8, 1024, 2, 1);
  // Max = 16 -> 4x1024B (cFinal:4, maxBlock:4, minBlock:1)
  verifyConfig(200, 4, 16, 1024, 4, 1);
  // Max = 32 -> 8x1024B (cFinal:4, maxBlock:8, minBlock:1)
  verifyConfig(200, 4, 32, 1024, 8, 1);
  // Max = 64 -> 16x1024B (cFinal:4, maxBlock:16, minBlock:1)
  verifyConfig(200, 4, 64, 1024, 16, 1);
  // Max = 128 -> 13x2048B (cFinal:10, maxBlock:13, minBlock:1)
  verifyConfig(200, 4, 128, 2048, 13, 1);
  // Max = 256 -> 26x2048B (cFinal:10, maxBlock:26, minBlock:1)
  verifyConfig(200, 4, 256, 2048, 26, 1);
  // Max = 512 -> 52x2048B (cFinal:10, maxBlock:52, minBlock:1)
  verifyConfig(200, 4, 512, 2048, 52, 1);

  // Row 3: Min = 16
  // Max = 16 -> 1x4096B (cFinal:20, maxBlock:1, minBlock:1)
  verifyConfig(200, 16, 16, 4096, 1, 1);
  // Max = 32 -> 2x4096B (cFinal:20, maxBlock:2, minBlock:1)
  verifyConfig(200, 16, 32, 4096, 2, 1);
  // Max = 64 -> 7x2048B (cFinal:10, maxBlock:7, minBlock:2)
  verifyConfig(200, 16, 64, 2048, 7, 2);
  // Max = 128 -> 13x2048B (cFinal:10, maxBlock:13, minBlock:2)
  verifyConfig(200, 16, 128, 2048, 13, 2);
  // Max = 256 -> 13x4096B (cFinal:20, maxBlock:13, minBlock:1)
  verifyConfig(200, 16, 256, 4096, 13, 1);
  // Max = 512 -> 26x4096B (cFinal:20, maxBlock:26, minBlock:1)
  verifyConfig(200, 16, 512, 4096, 26, 1);
  // Max = 1024 -> 52x4096B (cFinal:20, maxBlock:52, minBlock:1)
  verifyConfig(200, 16, 1024, 4096, 52, 1);
  // Max = 2048 -> 52x8192B (cFinal:40, maxBlock:52, minBlock:1)
  verifyConfig(200, 16, 2048, 8192, 52, 1);

  // Row 4: Min = 64
  // Max = 64 -> 7x2048B (cFinal:10, maxBlock:7, minBlock:7)
  verifyConfig(200, 64, 64, 2048, 7, 7);
  // Max = 128 -> 13x2048B (cFinal:10, maxBlock:13, minBlock:7)
  verifyConfig(200, 64, 128, 2048, 13, 7);
  // Max = 256 -> 26x2048B (cFinal:10, maxBlock:26, minBlock:7)
  verifyConfig(200, 64, 256, 2048, 26, 7);
  // Max = 512 -> 52x2048B (cFinal:10, maxBlock:52, minBlock:7)
  verifyConfig(200, 64, 512, 2048, 52, 7);
  // Max = 1024 -> 13x16384B (cFinal:81, maxBlock:13, minBlock:1)
  verifyConfig(200, 64, 1024, 16384, 13, 1);
  // Max = 2048 -> 26x16384B (cFinal:81, maxBlock:26, minBlock:1)
  verifyConfig(200, 64, 2048, 16384, 26, 1);
  // Max = 4096 -> 51x16384B (cFinal:81, maxBlock:51, minBlock:1)
  verifyConfig(200, 64, 4096, 16384, 51, 1);
  // Max = 8192 -> 51x32768B (cFinal:163, maxBlock:51, minBlock:1)
  verifyConfig(200, 64, 8192, 32768, 51, 1);
}

TEST_F(DataFlowAllocatorTest, CostModelLargePayloadTable) {
  // Large Payloads: Element Size 1200B
  // verifyConfig(elementSize, minElements, maxElements, expectedBlockSize,
  // expectedMaxBlockCount, expectedMinBlockCount)

  // Min = 1
  // Max = 1 -> 1x2048B (cFinal:1, maxBlock:1, minBlock:1)
  verifyConfig(1200, 1, 1, 2048, 1, 1);
  // Max = 2 -> 2x2048B (cFinal:1, maxBlock:2, minBlock:1)
  verifyConfig(1200, 1, 2, 2048, 2, 1);
  // Max = 4 -> 4x2048B (cFinal:1, maxBlock:4, minBlock:1)
  verifyConfig(1200, 1, 4, 2048, 4, 1);
  // Max = 8 -> 8x2048B (cFinal:1, maxBlock:8, minBlock:1)
  verifyConfig(1200, 1, 8, 2048, 8, 1);
  // Max = 16 -> 6x4096B (cFinal:3, maxBlock:6, minBlock:1)
  verifyConfig(1200, 1, 16, 4096, 6, 1);
  // Max = 32 -> 11x4096B (cFinal:3, maxBlock:11, minBlock:1)
  verifyConfig(1200, 1, 32, 4096, 11, 1);
  // Max = 64 -> 22x4096B (cFinal:3, maxBlock:22, minBlock:1)
  verifyConfig(1200, 1, 64, 4096, 22, 1);
  // Max = 128 -> 43x4096B (cFinal:3, maxBlock:43, minBlock:1)
  verifyConfig(1200, 1, 128, 4096, 43, 1);

  // Min = 4
  // Max = 4 -> 1x8192B (cFinal:6, maxBlock:1, minBlock:1)
  verifyConfig(1200, 4, 4, 8192, 1, 1);
  // Max = 8 -> 3x4096B (cFinal:3, maxBlock:3, minBlock:2)
  verifyConfig(1200, 4, 8, 4096, 3, 2);
  // Max = 16 -> 3x8192B (cFinal:6, maxBlock:3, minBlock:1)
  verifyConfig(1200, 4, 16, 8192, 3, 1);
  // Max = 32 -> 11x4096B (cFinal:3, maxBlock:11, minBlock:2)
  verifyConfig(1200, 4, 32, 4096, 11, 2);
  // Max = 64 -> 11x8192B (cFinal:6, maxBlock:11, minBlock:1)
  verifyConfig(1200, 4, 64, 8192, 11, 1);
  // Max = 128 -> 43x4096B (cFinal:3, maxBlock:43, minBlock:2)
  verifyConfig(1200, 4, 128, 4096, 43, 2);
  // Max = 256 -> 43x8192B (cFinal:6, maxBlock:43, minBlock:1)
  verifyConfig(1200, 4, 256, 8192, 43, 1);
  // Max = 512 -> 40x16384B (cFinal:13, maxBlock:40, minBlock:1)
  verifyConfig(1200, 4, 512, 16384, 40, 1);

  // Min = 16
  // Max = 16 -> 3x8192B (cFinal:6, maxBlock:3, minBlock:3)
  verifyConfig(1200, 16, 16, 8192, 3, 3);
  // Max = 32 -> 11x4096B (cFinal:3, maxBlock:11, minBlock:6)
  verifyConfig(1200, 16, 32, 4096, 11, 6);
  // Max = 64 -> 11x8192B (cFinal:6, maxBlock:11, minBlock:3)
  verifyConfig(1200, 16, 64, 8192, 11, 3);
  // Max = 128 -> 43x4096B (cFinal:3, maxBlock:43, minBlock:6)
  verifyConfig(1200, 16, 128, 4096, 43, 6);
  // Max = 256 -> 43x8192B (cFinal:6, maxBlock:43, minBlock:3)
  verifyConfig(1200, 16, 256, 8192, 43, 3);
  // Max = 512 -> 19x32768B (cFinal:27, maxBlock:19, minBlock:1)
  verifyConfig(1200, 16, 512, 32768, 19, 1);
  // Max = 1024 -> 38x32768B (cFinal:27, maxBlock:38, minBlock:1)
  verifyConfig(1200, 16, 1024, 32768, 38, 1);
  // Max = 2048 -> 38x65536B (cFinal:54, maxBlock:38, minBlock:1)
  verifyConfig(1200, 16, 2048, 65536, 38, 1);

  // Min = 64
  // Max = 64 -> 5x16384B (cFinal:13, maxBlock:5, minBlock:5)
  verifyConfig(1200, 64, 64, 16384, 5, 5);
  // Max = 128 -> 10x16384B (cFinal:13, maxBlock:10, minBlock:5)
  verifyConfig(1200, 64, 128, 16384, 10, 5);
  // Max = 256 -> 20x16384B (cFinal:13, maxBlock:20, minBlock:5)
  verifyConfig(1200, 64, 256, 16384, 20, 5);
  // Max = 512 -> 40x16384B (cFinal:13, maxBlock:40, minBlock:5)
  verifyConfig(1200, 64, 512, 16384, 40, 5);
  // Max = 1024 -> 38x32768B (cFinal:27, maxBlock:38, minBlock:3)
  verifyConfig(1200, 64, 1024, 32768, 38, 3);
  // Max = 2048 -> 19x131072B (cFinal:109, maxBlock:19, minBlock:1)
  verifyConfig(1200, 64, 2048, 131072, 19, 1);
  // Max = 4096 -> 38x131072B (cFinal:109, maxBlock:38, minBlock:1)
  verifyConfig(1200, 64, 4096, 131072, 38, 1);
  // Max = 8192 -> 38x262144B (cFinal:218, maxBlock:38, minBlock:1)
  verifyConfig(1200, 64, 8192, 262144, 38, 1);
}

TEST_F(DataFlowAllocatorTest, CostModelHugePayloadTable) {
  // Huge Payloads: Element Size 50KB (51200B)
  // verifyConfig(elementSize, minElements, maxElements, expectedBlockSize,
  // expectedMaxBlockCount, expectedMinBlockCount)

  // Min = 1
  // Max = 1 -> 1x65536B (cFinal:1, maxBlock:1, minBlock:1)
  verifyConfig(51200, 1, 1, 65536, 1, 1);
  // Max = 2 -> 2x65536B (cFinal:1, maxBlock:2, minBlock:1)
  verifyConfig(51200, 1, 2, 65536, 2, 1);
  // Max = 4 -> 4x65536B (cFinal:1, maxBlock:4, minBlock:1)
  verifyConfig(51200, 1, 4, 65536, 4, 1);
  // Max = 8 -> 8x65536B (cFinal:1, maxBlock:8, minBlock:1)
  verifyConfig(51200, 1, 8, 65536, 8, 1);
  // Max = 16 -> 16x65536B (cFinal:1, maxBlock:16, minBlock:1)
  verifyConfig(51200, 1, 16, 65536, 16, 1);
  // Max = 32 -> 32x65536B (cFinal:1, maxBlock:32, minBlock:1)
  verifyConfig(51200, 1, 32, 65536, 32, 1);
  // Max = 64 -> 64x65536B (cFinal:1, maxBlock:64, minBlock:1)
  verifyConfig(51200, 1, 64, 65536, 64, 1);
  // Max = 128 -> 26x262144B (cFinal:5, maxBlock:26, minBlock:1)
  verifyConfig(51200, 1, 128, 262144, 26, 1);

  // Min = 4
  // Max = 4 -> 1x262144B (cFinal:5, maxBlock:1, minBlock:1)
  verifyConfig(51200, 4, 4, 262144, 1, 1);
  // Max = 8 -> 2x262144B (cFinal:5, maxBlock:2, minBlock:1)
  verifyConfig(51200, 4, 8, 262144, 2, 1);
  // Max = 16 -> 4x262144B (cFinal:5, maxBlock:4, minBlock:1)
  verifyConfig(51200, 4, 16, 262144, 4, 1);
  // Max = 32 -> 7x262144B (cFinal:5, maxBlock:7, minBlock:1)
  verifyConfig(51200, 4, 32, 262144, 7, 1);
  // Max = 64 -> 13x262144B (cFinal:5, maxBlock:13, minBlock:1)
  verifyConfig(51200, 4, 64, 262144, 13, 1);
  // Max = 128 -> 26x262144B (cFinal:5, maxBlock:26, minBlock:1)
  verifyConfig(51200, 4, 128, 262144, 26, 1);
  // Max = 256 -> 52x262144B (cFinal:5, maxBlock:52, minBlock:1)
  verifyConfig(51200, 4, 256, 262144, 52, 1);
  // Max = 512 -> 52x524288B (cFinal:10, maxBlock:52, minBlock:1)
  verifyConfig(51200, 4, 512, 524288, 52, 1);

  // Min = 16
  // Max = 16 -> 1x1048576B (cFinal:20, maxBlock:1, minBlock:1)
  verifyConfig(51200, 16, 16, 1048576, 1, 1);
  // Max = 32 -> 7x262144B (cFinal:5, maxBlock:7, minBlock:4)
  verifyConfig(51200, 16, 32, 262144, 7, 4);
  // Max = 64 -> 13x262144B (cFinal:5, maxBlock:13, minBlock:4)
  verifyConfig(51200, 16, 64, 262144, 13, 4);
  // Max = 128 -> 13x524288B (cFinal:10, maxBlock:13, minBlock:2)
  verifyConfig(51200, 16, 128, 524288, 13, 2);
  // Max = 256 -> 13x1048576B (cFinal:20, maxBlock:13, minBlock:1)
  verifyConfig(51200, 16, 256, 1048576, 13, 1);
  // Max = 512 -> 26x1048576B (cFinal:20, maxBlock:26, minBlock:1)
  verifyConfig(51200, 16, 512, 1048576, 26, 1);
  // Max = 1024 -> 52x1048576B (cFinal:20, maxBlock:52, minBlock:1)
  verifyConfig(51200, 16, 1024, 1048576, 52, 1);
  // Max = 2048 -> 52x2097152B (cFinal:40, maxBlock:52, minBlock:1)
  verifyConfig(51200, 16, 2048, 2097152, 52, 1);

  // Min = 64
  // Max = 64 -> 13x262144B (cFinal:5, maxBlock:13, minBlock:13)
  verifyConfig(51200, 64, 64, 262144, 13, 13);
  // Max = 128 -> 26x262144B (cFinal:5, maxBlock:26, minBlock:13)
  verifyConfig(51200, 64, 128, 262144, 26, 13);
  // Max = 256 -> 52x262144B (cFinal:5, maxBlock:52, minBlock:13)
  verifyConfig(51200, 64, 256, 262144, 52, 13);
  // Max = 512 -> 52x524288B (cFinal:10, maxBlock:52, minBlock:7)
  verifyConfig(51200, 64, 512, 524288, 52, 7);
  // Max = 1024 -> 13x4194304B (cFinal:81, maxBlock:13, minBlock:1)
  verifyConfig(51200, 64, 1024, 4194304, 13, 1);
  // Max = 2048 -> 26x4194304B (cFinal:81, maxBlock:26, minBlock:1)
  verifyConfig(51200, 64, 2048, 4194304, 26, 1);
  // Max = 4096 -> 51x4194304B (cFinal:81, maxBlock:51, minBlock:1)
  verifyConfig(51200, 64, 4096, 4194304, 51, 1);
  // Max = 8192 -> 51x8388608B (cFinal:163, maxBlock:51, minBlock:1)
  verifyConfig(51200, 64, 8192, 8388608, 51, 1);
}

TEST_F(DataFlowAllocatorTest, CostModelBoundaryPayloadTable) {
  // Boundary Payloads: Element Size 64KB (65536B) - Exactly power of 2
  // verifyConfig(elementSize, minElements, maxElements, expectedBlockSize,
  // expectedMaxBlockCount, expectedMinBlockCount)

  // Min = 1
  // Max = 1 -> 1x131072B (cFinal:1, maxBlock:1, minBlock:1)
  verifyConfig(65536, 1, 1, 131072, 1, 1);
  // Max = 2 -> 2x131072B (cFinal:1, maxBlock:2, minBlock:1)
  verifyConfig(65536, 1, 2, 131072, 2, 1);
  // Max = 4 -> 4x131072B (cFinal:1, maxBlock:4, minBlock:1)
  verifyConfig(65536, 1, 4, 131072, 4, 1);
  // Max = 8 -> 8x131072B (cFinal:1, maxBlock:8, minBlock:1)
  verifyConfig(65536, 1, 8, 131072, 8, 1);
  // Max = 16 -> 6x262144B (cFinal:3, maxBlock:6, minBlock:1)
  verifyConfig(65536, 1, 16, 262144, 6, 1);
  // Max = 32 -> 11x262144B (cFinal:3, maxBlock:11, minBlock:1)
  verifyConfig(65536, 1, 32, 262144, 11, 1);
  // Max = 64 -> 22x262144B (cFinal:3, maxBlock:22, minBlock:1)
  verifyConfig(65536, 1, 64, 262144, 22, 1);
  // Max = 128 -> 19x524288B (cFinal:7, maxBlock:19, minBlock:1)
  verifyConfig(65536, 1, 128, 524288, 19, 1);

  // Min = 4
  // Max = 4 -> 1x524288B (cFinal:7, maxBlock:1, minBlock:1)
  verifyConfig(65536, 4, 4, 524288, 1, 1);
  // Max = 8 -> 3x262144B (cFinal:3, maxBlock:3, minBlock:2)
  verifyConfig(65536, 4, 8, 262144, 3, 2);
  // Max = 16 -> 3x524288B (cFinal:7, maxBlock:3, minBlock:1)
  verifyConfig(65536, 4, 16, 524288, 3, 1);
  // Max = 32 -> 5x524288B (cFinal:7, maxBlock:5, minBlock:1)
  verifyConfig(65536, 4, 32, 524288, 5, 1);
  // Max = 64 -> 10x524288B (cFinal:7, maxBlock:10, minBlock:1)
  verifyConfig(65536, 4, 64, 524288, 10, 1);
  // Max = 128 -> 19x524288B (cFinal:7, maxBlock:19, minBlock:1)
  verifyConfig(65536, 4, 128, 524288, 19, 1);
  // Max = 256 -> 37x524288B (cFinal:7, maxBlock:37, minBlock:1)
  verifyConfig(65536, 4, 256, 524288, 37, 1);
  // Max = 512 -> 35x1048576B (cFinal:15, maxBlock:35, minBlock:1)
  verifyConfig(65536, 4, 512, 1048576, 35, 1);

  // Min = 16
  // Max = 16 -> 3x524288B (cFinal:7, maxBlock:3, minBlock:3)
  verifyConfig(65536, 16, 16, 524288, 3, 3);
  // Max = 32 -> 5x524288B (cFinal:7, maxBlock:5, minBlock:3)
  verifyConfig(65536, 16, 32, 524288, 5, 3);
  // Max = 64 -> 10x524288B (cFinal:7, maxBlock:10, minBlock:3)
  verifyConfig(65536, 16, 64, 524288, 10, 3);
  // Max = 128 -> 19x524288B (cFinal:7, maxBlock:19, minBlock:3)
  verifyConfig(65536, 16, 128, 524288, 19, 3);
  // Max = 256 -> 37x524288B (cFinal:7, maxBlock:37, minBlock:3)
  verifyConfig(65536, 16, 256, 524288, 37, 3);
  // Max = 512 -> 17x2097152B (cFinal:31, maxBlock:17, minBlock:1)
  verifyConfig(65536, 16, 512, 2097152, 17, 1);
  // Max = 1024 -> 34x2097152B (cFinal:31, maxBlock:34, minBlock:1)
  verifyConfig(65536, 16, 1024, 2097152, 34, 1);
  // Max = 2048 -> 33x4194304B (cFinal:63, maxBlock:33, minBlock:1)
  verifyConfig(65536, 16, 2048, 4194304, 33, 1);

  // Min = 64
  // Max = 64 -> 5x1048576B (cFinal:15, maxBlock:5, minBlock:5)
  verifyConfig(65536, 64, 64, 1048576, 5, 5);
  // Max = 128 -> 9x1048576B (cFinal:15, maxBlock:9, minBlock:5)
  verifyConfig(65536, 64, 128, 1048576, 9, 5);
  // Max = 256 -> 18x1048576B (cFinal:15, maxBlock:18, minBlock:5)
  verifyConfig(65536, 64, 256, 1048576, 18, 5);
  // Max = 512 -> 35x1048576B (cFinal:15, maxBlock:35, minBlock:5)
  verifyConfig(65536, 64, 512, 1048576, 35, 5);
  // Max = 1024 -> 34x2097152B (cFinal:31, maxBlock:34, minBlock:3)
  verifyConfig(65536, 64, 1024, 2097152, 34, 3);
  // Max = 2048 -> 33x4194304B (cFinal:63, maxBlock:33, minBlock:2)
  verifyConfig(65536, 64, 2048, 4194304, 33, 2);
  // Max = 4096 -> 33x8388608B (cFinal:127, maxBlock:33, minBlock:1)
  verifyConfig(65536, 64, 4096, 8388608, 33, 1);
  // Max = 8192 -> 33x16777216B (cFinal:255, maxBlock:33, minBlock:1)
  verifyConfig(65536, 64, 8192, 16777216, 33, 1);
}

TEST_F(DataFlowAllocatorTest, AlignmentPadding) {
  DataFlowAllocator allocator(mBackingMemory);

  // Element size = 200, Alignment = 64.
  // Header size = 48.
  // Effective header size = alignUp(48, 64) = 64.
  // Min elements = 1, Max elements = 1.
  // minBlockSizeReq = 64 + 200 = 264.
  // Physical block size = nextPowerOf2(264 + 1) = 512.
  auto result = DataFlowAllocator::calculateConfig(
      200 /* elementSize */, 64 /* elementAlign */, 1 /* minElements */,
      1 /* maxElements */,
      ::pw::allocator::Layout::Of<internal::BlockHeader>());
  ASSERT_TRUE(result.ok());
  const auto &config = *result;
  EXPECT_EQ(config.blockLayout.size(), 512U);
  EXPECT_EQ(config.blockLayout.alignment(), 64U);

  // Directly allocate using config.blockLayout!
  void *block = allocator.Allocate(config.blockLayout);
  EXPECT_NE(block, nullptr);
  if (block != nullptr) {
    allocator.Deallocate(block);
  }
}

TEST_F(DataFlowAllocatorTest, PwAllocatorInterface) {
  DataFlowAllocator allocator(mBackingMemory);

  // 1. Calculate config for a dataflow: elementSize = 100, min = 1, max = 5.
  auto configResult = DataFlowAllocator::calculateConfig(
      100 /* elementSize */, 8 /* elementAlign */, 1 /* minElements */,
      5 /* maxElements */,
      ::pw::allocator::Layout::Of<internal::BlockHeader>());
  ASSERT_TRUE(configResult.ok());
  const auto &config = *configResult;

  // 2. Test metadata allocation via pw::Allocator interface
  // Request size < kMetadataSlotSize (e.g. kMetadataSlotSize - 8)
  size_t metaSize1 = DataFlowAllocator::kMetadataSlotSize - 8;
  void *meta1 = allocator.Allocate(::pw::allocator::Layout(metaSize1, 8));
  ASSERT_NE(meta1, nullptr);

  size_t metaSize2 = DataFlowAllocator::kMetadataSlotSize - 20;
  void *meta2 = allocator.Allocate(::pw::allocator::Layout(metaSize2, 8));
  ASSERT_NE(meta2, nullptr);

  // 3. Test data block allocation via pw::Allocator interface
  // Request exactly config.blockLayout (which is >= kMetadataSlotSize)
  ASSERT_GE(config.blockLayout.size(), DataFlowAllocator::kMetadataSlotSize);
  void *data1 = allocator.Allocate(config.blockLayout);
  ASSERT_NE(data1, nullptr);

  void *data2 = allocator.Allocate(config.blockLayout);
  ASSERT_NE(data2, nullptr);

  // 4. Test deallocation via pw::Allocator interface
  allocator.Deallocate(meta1);
  allocator.Deallocate(meta2);
  allocator.Deallocate(data1);
  allocator.Deallocate(data2);
}

TEST_F(DataFlowAllocatorTest, CalculateConfigInvalidArguments) {
  // 1. elementSize == 0
  auto result = DataFlowAllocator::calculateConfig(
      0 /* elementSize */, 8 /* elementAlign */, 1 /* minElements */,
      5 /* maxElements */,
      ::pw::allocator::Layout::Of<internal::BlockHeader>());
  EXPECT_EQ(result.status(), ::pw::Status::InvalidArgument());

  // 2. maxElements == 0
  result = DataFlowAllocator::calculateConfig(
      100 /* elementSize */, 8 /* elementAlign */, 1 /* minElements */,
      0 /* maxElements */,
      ::pw::allocator::Layout::Of<internal::BlockHeader>());
  EXPECT_EQ(result.status(), ::pw::Status::InvalidArgument());

  // 3. minElements > maxElements
  result = DataFlowAllocator::calculateConfig(
      100 /* elementSize */, 8 /* elementAlign */, 10 /* minElements */,
      5 /* maxElements */,
      ::pw::allocator::Layout::Of<internal::BlockHeader>());
  EXPECT_EQ(result.status(), ::pw::Status::InvalidArgument());
}

TEST_F(DataFlowAllocatorTest, DeallocateAfterPlacementNew) {
  DataFlowAllocator allocator(mBackingMemory);

  // Dummy payload of 64 bytes to ensure we completely overwrite the 8-byte
  // FreeSlot header inside the 80-byte slot.
  struct DummyPayload {
    std::array<uint64_t, 8> data;
  };
  static_assert(sizeof(DummyPayload) <= DataFlowAllocator::kMetadataSlotSize);

  // 1. Allocate and construct DummyPayload (placement new is called internally)
  DummyPayload *payload = allocator.New<DummyPayload>();
  ASSERT_NE(payload, nullptr);

  // 2. Overwrite the slot memory with dirty data to corrupt the FreeSlot header
  for (size_t i = 0; i < payload->data.size(); ++i) {
    payload->data[i] = 0xDEADBEEFCAFEBABEU;
  }

  // 3. Deallocate the payload. Should not crash because we re-construct
  // FreeSlot.
  allocator.Delete(payload);

  // 4. Allocate again to verify the slot was successfully returned to the
  // free list and is fully reusable.
  DummyPayload *payload2 = allocator.New<DummyPayload>();
  ASSERT_NE(payload2, nullptr);
  EXPECT_EQ(payload2, payload);  // Should reuse the exact same slot
  allocator.Delete(payload2);
}

TEST_F(DataFlowAllocatorTest, MultipleMetadataPoolsAndLocalAllocator) {
  DataFlowAllocator allocator(mBackingMemory);

  // 1KB metadata block / 80B slot = 12 slots per pool.
  constexpr size_t kSlotsPerBlock = 12;
  std::vector<void *> slots;
  slots.reserve(kSlotsPerBlock * 2);

  // Allocate all 12 slots from the default pool
  for (size_t i = 0; i < kSlotsPerBlock; ++i) {
    void *ptr = allocator.Allocate(::pw::allocator::Layout(48, 8));
    ASSERT_NE(ptr, nullptr) << "Failed at slot " << i;
    slots.push_back(ptr);
  }

  // Allocate 13th slot - forces creation of 2nd pool node via mLocalAllocator (mBuddyAllocator)
  void *slot13 = allocator.Allocate(::pw::allocator::Layout(48, 8));
  ASSERT_NE(slot13, nullptr);
  slots.push_back(slot13);

  // Free all slots
  for (void *ptr : slots) {
    allocator.Deallocate(ptr);
  }

  // Verification: Can allocate again after all pools were freed
  void *newSlot = allocator.Allocate(::pw::allocator::Layout(48, 8));
  ASSERT_NE(newSlot, nullptr);
  allocator.Deallocate(newSlot);
}

TEST_F(DataFlowAllocatorTest, SharedMemoryCorruptionResilience) {
  DataFlowAllocator allocator(mBackingMemory);

  // Allocate metadata slots
  void *slot1 = allocator.Allocate(::pw::allocator::Layout(48, 8));
  void *slot2 = allocator.Allocate(::pw::allocator::Layout(48, 8));
  ASSERT_NE(slot1, nullptr);
  ASSERT_NE(slot2, nullptr);

  // Simulate a malicious/buggy consumer overwriting 100% of the shared memory region with garbage
  std::memset(mBackingMemory.data(), 0xA5, mBackingMemory.size());

  // Deallocating slot1 and slot2 should NOT follow corrupted pointers in shared memory,
  // because NonIntrusivePool tracking structures are entirely in local memory!
  allocator.Deallocate(slot1);
  allocator.Deallocate(slot2);

  // Verify allocator is still functional and uncorrupted
  void *slot3 = allocator.Allocate(::pw::allocator::Layout(48, 8));
  ASSERT_NE(slot3, nullptr);
  allocator.Deallocate(slot3);
}

}  // namespace
}  // namespace android::contexthub::data_flow
