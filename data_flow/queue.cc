/*
 * Copyright (C) 2025 The Android Open Source Project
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

#define PW_LOG_MODULE_NAME "DATA_FLOW.Queue"

#include "data_flow/queue.h"

#include <inttypes.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <tuple>
#include <utility>

#include "chre/platform/atomic_ref.h"
#include "data_flow/internal/queue_internal.h"
#include "data_flow/queue_defs.h"
#include "data_flow/untyped_queue.h"
#include "pw_allocator/layout.h"
#include "pw_assert/assert.h"
#include "pw_bytes/span.h"
#include "pw_function/function.h"
#include "pw_log/log.h"
#include "pw_result/result.h"
#include "pw_span/span.h"
#include "pw_status/status.h"
#include "pw_status/try.h"

namespace android::contexthub::data_flow {

namespace internal {
namespace {

constexpr uint32_t kFlagCountInc = 0x10000;
constexpr uint32_t kFlagCountMask = 0xffff0000;

/**
 * Deallocates a block chain starting at the given head.
 *
 * @param region The region to deallocate the blocks from.
 * @param localAllocator The allocator to use for private shadow nodes.
 * @param head The head of the block ring to deallocate. May be nullptr.
 * @param stop [optional] The block at which to stop deallocating.
 */
void deallocateBlockChain(const AllocatorRegion &region,
                          pw::Allocator &localAllocator, ShadowBlockNode *head,
                          ShadowBlockNode *stop = nullptr) {
  if (!head) {
    return;
  }
  ShadowBlockNode *shadowNode = head;
  while (shadowNode) {
    ShadowBlockNode *tmpShadow = shadowNode;
    BlockHeader *blockToFree = shadowNode->blockHeader;
    shadowNode = shadowNode->next;
    region.allocator->Deallocate(blockToFree);
    localAllocator.Delete(tmpShadow);
    if ((stop && shadowNode == stop) || shadowNode == head) {
      break;
    }
  }
}

/**
 * Allocate a block in shared memory along with its parallel shadow node.
 *
 * @param region The region to allocate the block from.
 * @param localAllocator The allocator to use for private shadow nodes.
 * @param layout The layout of the block.
 * @param blockCapacity The capacity of the block.
 * @param initBlockFn Function used to initialize the block.
 * @return The allocated shadow node on success, nullptr on failure.
 */
ShadowBlockNode *allocateBlock(const AllocatorRegion &region,
                               pw::Allocator &localAllocator,
                               pw::allocator::Layout layout,
                               uint32_t blockCapacity,
                               InitBlockFn initBlockFn) {
  auto *block = static_cast<BlockHeader *>(region.allocator->Allocate(layout));
  if (!block) {
    return nullptr;
  }
  initBlockFn(region.base, *block, blockCapacity);
  auto *shadowNode = localAllocator.New<ShadowBlockNode>();
  if (!shadowNode) {
    region.allocator->Deallocate(block);
    return nullptr;
  }
  shadowNode->blockHeader = block;
  shadowNode->next = nullptr;
  shadowNode->baseIndex = 0;
  shadowNode->skipIndex = blockCapacity;
  return shadowNode;
}

/**
 * Allocates a parallel chain of blocks and shadow nodes, linking both.
 *
 * @param region The region to allocate the block(s) from.
 * @param localAllocator The allocator to use for private shadow nodes.
 * @param layout The layout of the block ring.
 * @param blockCapacity The capacity of the block ring.
 * @param count The number of blocks to allocate.
 * @param initBlockFn Function used to initialize each block.
 * @return A tuple of pointers to the first and last shadow nodes in the chain
 * and the number of blocks allocated.
 */
std::tuple<ShadowBlockNode *, ShadowBlockNode *, size_t> allocateBlockChain(
    const AllocatorRegion &region, pw::Allocator &localAllocator,
    pw::allocator::Layout layout, uint32_t blockCapacity, size_t count,
    InitBlockFn initBlockFn) {
  ShadowBlockNode *head = nullptr, *prev = nullptr;
  size_t allocatedCount = 0;
  for (; allocatedCount < count; ++allocatedCount) {
    if (auto *shadowNode = allocateBlock(region, localAllocator, layout,
                                         blockCapacity, initBlockFn);
        shadowNode) {
      if (!head) {
        head = shadowNode;
      } else {
        prev->next = shadowNode;
        prev->blockHeader->nextBlockOffsetBytes =
            toOffset(region.base, shadowNode->blockHeader);
        setPrevBlockOffsetBytes(*shadowNode->blockHeader,
                                toOffset(region.base, prev->blockHeader));
      }
      prev = shadowNode;
    } else {
      break;
    }
  }
  return std::make_tuple(head, prev, allocatedCount);
}

/**
 * Allocates a parallel ring of blocks and shadow nodes.
 *
 * @param region The region to allocate the block(s) from.
 * @param localAllocator The allocator to use for private shadow nodes.
 * @param layout The layout of the block ring.
 * @param blockCapacity The capacity of the block ring.
 * @param count The number of blocks to allocate.
 * @param initBlockFn Function used to initialize each block.
 * @return Pointer to the head shadow node in the ring on success.
 */
pw::Result<ShadowBlockNode *> allocateBlockRing(const AllocatorRegion &region,
                                                pw::Allocator &localAllocator,
                                                pw::allocator::Layout layout,
                                                uint32_t blockCapacity,
                                                size_t count,
                                                InitBlockFn initBlockFn) {
  if (count == 0) {
    PW_LOG_ERROR("allocateBlockRing: requested 0 blocks.");
    return pw::Status::InvalidArgument();
  }
  auto [head, tail, allocatedCount] = allocateBlockChain(
      region, localAllocator, layout, blockCapacity, count, initBlockFn);
  if (allocatedCount < count) {
    deallocateBlockChain(region, localAllocator, head);
    PW_LOG_ERROR("allocateBlockRing: Failed to allocate.");
    return pw::Status::ResourceExhausted();
  }
  tail->next = head;
  tail->blockHeader->nextBlockOffsetBytes =
      internal::toOffset(region.base, head->blockHeader);
  setPrevBlockOffsetBytes(*head->blockHeader,
                          internal::toOffset(region.base, tail->blockHeader));
  return head;
}

/**
 * Notifies an endpoint out-of-band.
 *
 * @param idOrNotifyFn Id for remote notification or local callback.
 * @param remoteNotifyFn Function for notifying Consumers out-of-band only for
 * remote queues.
 */
void notify(IdOrNotifyFn &idOrNotifyFn, const RemoteNotifyFn &remoteNotifyFn,
            bool waking) {
  if (remoteNotifyFn) {
    remoteNotifyFn(idOrNotifyFn.remoteId, waking);
  } else {
    idOrNotifyFn.localNotify.fn(idOrNotifyFn.localNotify.ctx);
  }
}

/** @return The counter value from the given flags. */
constexpr uint32_t getFlagsCounter(uint32_t flags) {
  return flags & kFlagCountMask;
}

/** @return The ProducerFlags value from the given flags. */
constexpr ProducerFlags getProducerFlags(uint32_t producerFlags) {
  return static_cast<ProducerFlags>(producerFlags & ~kFlagCountMask);
}

/**
 * Returns the current effective ProducerFlags state.
 *
 * @param producerFlags The raw producer flags value.
 * @param consumerFlags The raw consumer flags value. The counter is used to
 * determine if the consuemr has already cleared the ProducerFlags.
 * @return The effective ProducerFlags. This is kNone if the consumer has
 * already acked the flags.
 */
constexpr ProducerFlags getAndCheckProducerFlags(uint32_t producerFlags,
                                                 uint32_t consumerFlags) {
  auto value = getProducerFlags(producerFlags);
  if (value == ProducerFlags::kNone ||
      getFlagsCounter(producerFlags) == getFlagsCounter(consumerFlags)) {
    return internal::ProducerFlags::kNone;
  }
  return value;
}

/**
 * @return writeIndex - readIndex handling UINT32_MAX overflow.
 *
 * writeIndex is always at or ahead of readIndex.
 */
constexpr uint32_t writeReadDiff(uint32_t writeIndex, uint32_t readIndex) {
  return writeIndex >= readIndex ? writeIndex - readIndex
                                 : UINT32_MAX - readIndex + 1 + writeIndex;
}

/**
 * Calculates the difference between two ring buffer indices.
 *
 * @param end The ending index. May be less than the starting index.
 * @param begin The starting index.
 * @param size The size of the ring buffer.
 * @return The difference between the ending and starting index.
 */
constexpr uint32_t ringDiff(uint32_t end, uint32_t begin, uint32_t size) {
  return end > begin ? end - begin : size - begin + end;
}

/**
 * Calculates the difference between two ring buffer indices, assuming 0 if they
 * are the same.
 */
constexpr uint32_t ringDiffOrZero(uint32_t end, uint32_t begin, uint32_t size) {
  return end == begin ? 0 : ringDiff(end, begin, size);
}

/**
 * Initializes a ProducerDesc.
 *
 * @param desc The producer descriptor to initialize.
 * @param writeIndex The current write index.
 * @param correction The correction to the write index for calculating the index
 * within Block::data.
 */
void initProducerDesc(ProducerDesc &desc, uint32_t writeIndex,
                      uint32_t correction, uint32_t pendingWrite) {
  ::chre::AtomicUint32Ref(desc.writeIndex).store(writeIndex);
  ::chre::AtomicUint32Ref(desc.indexCorrection).store(correction);
  setPendingWrite(desc, pendingWrite);
}

/**
 * @return The data pointer within the given block.
 *
 * @param block The block header.
 * @param dataOffset The offset of the data within the block.
 */
std::byte *blockData(BlockHeader *block, uint32_t dataOffset) {
  return reinterpret_cast<std::byte *>(reinterpret_cast<uintptr_t>(block) +
                                       dataOffset);
}

/**
 * Advances a read or write index within a block.
 *
 * The advancement done is over a single contiguous region of a block of size up
 * to count. This helps break up a larger chunk of data to be copied into
 * non-contiguous regions of one or more blocks.
 *
 * @param blockBaseIndex The base index of the block.
 * @param blockSkipIndex The skip index of the block.
 * @param blockCapacity The capacity of the block.
 * @param blockIndex [in/out] The index to advance.
 * @param count [in/out] The number of elements to advance. Stores the actual
 * advance.
 * @return true if the index should move on to the next block (note this may
 * actually be the same block).
 */
bool advanceContiguous(uint32_t blockBaseIndex, uint32_t blockSkipIndex,
                       uint32_t blockCapacity, uint32_t &blockIndex,
                       uint32_t &count) {
  if (blockSkipIndex == blockCapacity + 1) {
    blockSkipIndex = blockCapacity;
  }
  PW_ASSERT(blockIndex < blockCapacity);
  PW_ASSERT(blockSkipIndex <= blockCapacity);
  PW_ASSERT(blockBaseIndex < blockCapacity);
  bool skipIndexSet = blockSkipIndex != blockCapacity;
  // Find the size of the next contiguous region (within count) by taking the
  // minimum with the distance to the end of the block, the distance to the skip
  // index (if set), and the distance to the base index of the block.
  auto diffToEnd = ringDiff(blockBaseIndex, blockIndex, blockCapacity);
  auto diffToSkip = blockCapacity;
  if (skipIndexSet) {
    diffToSkip = blockIndex == blockSkipIndex
                     ? 0
                     : ringDiff(blockSkipIndex, blockIndex, blockCapacity);
  }
  auto diffToWrap = blockCapacity - blockIndex;
  count = std::min({count, diffToEnd, diffToSkip, diffToWrap});
  // Advance the index, wrapping around the block if necessary.
  PW_ASSERT(blockIndex + count <= blockCapacity);
  blockIndex = blockIndex + count == blockCapacity ? 0 : blockIndex + count;
  // The end of the block is reached if one of the following is true:
  // * The skip index is set and the index has reached it.
  // * The skip index is unset and the index has reached the block's base index.
  return (blockIndex == blockBaseIndex && !skipIndexSet) ||
         blockIndex == blockSkipIndex;
}

/**
 * Combines block count and epoch into a single 32-bit value.
 *
 * @param blockCount The number of blocks in the queue.
 * @param epoch The block list epoch.
 */
uint32_t getBlockListEpoch(uint16_t blockCount, uint16_t epoch) {
  return (static_cast<uint32_t>(blockCount) << 16) |
         static_cast<uint32_t>(epoch);
}

/**
 * @return the block count for a producer epoch.
 * @param epoch The producer epoch.
 */
uint32_t blockCountForEpoch(uint32_t epoch) {
  return epoch >> 16;
}

/**
 * Calculates the increment to the index correction when entering a block.
 *
 * @param absIndex The absolute read or write index.
 * @param baseIndex The base index of the block.
 * @param capacity The block capacity.
 */
constexpr uint32_t getIndexCorrection(uint32_t absIndex, uint32_t baseIndex,
                                      uint32_t capacity) {
  uint32_t blockIndex = absIndex % capacity;
  auto correction = ringDiff(baseIndex, blockIndex, capacity);
  return correction == capacity ? 0 : correction;
}

/**
 * @return the offset of data within a block for a fixed-size element queue.
 * @param queue The queue metadata.
 */
size_t getDataOffset(internal::Queue &queue) {
  // Calculate the offset of data within the block based on the element
  // alignment. This must be equivalent to the offset of Block<T>.data for some
  // T of the same size and alignment.
  size_t elementAlignment =
      queue.elementConfig.get<ElementConfig::Tag::fixedSize>()
          .elementAlignmentBytes;
  return internal::alignTo(sizeof(internal::BlockHeader), elementAlignment);
}

/**
 * @return the offset of data within a block for a fixed-size element queue.
 * @param alignment The alignment of the element type.
 */
size_t getDataOffset(size_t elementAlignment) {
  return internal::alignTo(sizeof(internal::BlockHeader), elementAlignment);
}

/**
 * @return the base block layout for the given fixed-size element queue.
 * @param queue The queue metadata.
 */
pw::allocator::Layout getBlockBaseLayout(internal::Queue &queue) {
  size_t elementAlignment =
      queue.elementConfig.get<ElementConfig::Tag::fixedSize>()
          .elementAlignmentBytes;
  size_t blockAlignment =
      std::max(alignof(internal::BlockHeader), elementAlignment);
  return pw::allocator::Layout(getDataOffset(queue), blockAlignment);
}

/**
 * @return the block layout for the given fixed-size element queue.
 * @param blockCapacity The capacity of each block in elements.
 * @param elementSize The size of each element in bytes.
 * @param elementAlignment The alignment of the element type.
 */
pw::allocator::Layout getBlockLayout(size_t blockCapacity, size_t elementSize,
                                     size_t elementAlignment) {
  size_t blockAlignment =
      std::max(alignof(internal::BlockHeader), elementAlignment);
  return pw::allocator::Layout(
      getDataOffset(elementAlignment) + blockCapacity * elementSize,
      blockAlignment);
}

}  // namespace

void initFixedSizeDataBlock(uintptr_t shmemBase, BlockHeader &block,
                            uint32_t blockCapacity) {
  ::chre::AtomicUint32Ref(block.baseIndex).store(0);
  ::chre::AtomicUint32Ref(block.skipIndex).store(blockCapacity);
  block.sourceMetadata.tailBlockOffsetBytes = toOffset(shmemBase, &block);
  setProducerDescEpoch(block.sourceMetadata, /*epoch=*/0);
}

void initVariableDataBlock(uintptr_t shmemBase, internal::BlockHeader &block,
                           uint32_t blockCapacity) {
  initFixedSizeDataBlock(shmemBase, block, blockCapacity);
  auto &varDataBlock = reinterpret_cast<internal::VariableDataBlock &>(block);
  varDataBlock.header.firstElementIndex = blockCapacity;
}

ScopedMemoryAccess::ScopedMemoryAccess(MemoryAccess *memAccess, uint8_t &count)
    : mMemAccess(memAccess), mCount(&count) {
  if (mMemAccess && (*mCount)++ == 0) {
    mMemAccess->acquire();
  }
}

ScopedMemoryAccess::ScopedMemoryAccess(MemoryAccess *memAccess)
    : mMemAccess(memAccess), mCount(nullptr) {
  if (mMemAccess) {
    mMemAccess->acquire();
  }
}

ScopedMemoryAccess::~ScopedMemoryAccess() {
  // Release access if either there isn't a count (so no nested access) or if
  // the count decrements to zero.
  if (mMemAccess && (!mCount || --(*mCount) == 0)) {
    mMemAccess->release();
  }
}

pw::Status ProducerBase::checkArgs(const AllocatorRegion &region,
                                   size_t maxBlockCount, size_t minBlockCount) {
  if (region.size > UINT32_MAX || !region.allocator ||
      maxBlockCount < minBlockCount) {
    PW_LOG_ERROR("ProducerBase::checkArgs: Invalid arguments");
    return pw::Status::InvalidArgument();
  }
  return pw::OkStatus();
}

pw::Result<Queue *> ProducerBase::initQueue(const AllocatorRegion &region,
                                            size_t capacity, size_t elementSize,
                                            size_t elementAlignment,
                                            IdOrNotifyFn idOrNotifyFn,
                                            bool local) {
  if (!elementAlignment || (elementAlignment & (elementAlignment - 1)) != 0 ||
      elementAlignment > UINT16_MAX) {
    PW_LOG_ERROR("initQueue: invalid element alignment %zu", elementAlignment);
    return pw::Status::InvalidArgument();
  }
  auto *queue = region.allocator->New<internal::Queue>();
  if (!queue) {
    return pw::Status::ResourceExhausted();
  }
  queue->version = kVersion;
  queue->sourceMetadataOffsetBytes = internal::kOffsetInvalid;
  if (elementSize) {
    if (capacity % elementSize != 0) {
      PW_LOG_ERROR(
          "initQueue: capacity %zu is not a multiple of element size %zu",
          capacity, elementSize);
      region.allocator->Delete(queue);
      return pw::Status::InvalidArgument();
    }
    queue->blockCapacityBytes = capacity;
    queue->elementConfig.set<ElementConfig::Tag::fixedSize>(
        ElementConfig::FixedSize{
            .elementSizeBytes = static_cast<int32_t>(elementSize),
            .elementAlignmentBytes = static_cast<char16_t>(elementAlignment)});
  } else {
    queue->blockCapacityBytes =
        internal::variableDataBlockCapacity(capacity, elementAlignment);
    queue->elementConfig.set<ElementConfig::Tag::variableSize>(
        ElementConfig::VariableSize{
            .elementAlignmentBytes = static_cast<char16_t>(elementAlignment)});
  }
  std::memcpy(&queue->sourceId, &idOrNotifyFn, sizeof(IdOrNotifyFn));
  queue->localNotify = local;
  return queue;
}

ProducerBase::ProducerBase(const AllocatorRegion &region, Queue &queue,
                           pw::allocator::Layout blockLayout,
                           uint32_t blockCapacity, uint32_t dataOffset,
                           size_t minIncrement, size_t maxBlockCount,
                           size_t minBlockCount, DataNotifier &dataNotifier,
                           RemoteNotifyFn remoteNotifyFn,
                           MemoryAccess *memAccess,
                           pw::Allocator *localAllocator)
    : mRegion(region),
      mRemoteNotifyFn(std::move(remoteNotifyFn)),
      mQueue(&queue),
      mLocalAllocator(localAllocator ? localAllocator : region.allocator),
      mDataNotifier(&dataNotifier),
      mMemAccess(memAccess),
      kBlockLayout(blockLayout),
      kDataOffset(dataOffset),
      kBlockCapacity(blockCapacity),
      kOpportunisticBlockUnlinkingSlack(blockCapacity / 2),
      mMinBlockCountTarget(minBlockCount),
      mMaxBlockCountTarget(maxBlockCount),
      mBlockCount(minBlockCount),
      kMinIncrement(minIncrement) {
  mDefaultConsumerDescPool.emplace(*mRegion.allocator, getSinkMetadataLayout());
}

pw::Result<BlockHeader *> ProducerBase::blockFromOffset(const char *methodName,
                                                        const char *fieldName,
                                                        uint32_t offset,
                                                        bool allowNull) {
  return fromOffset<BlockHeader>(mRegion, offset, methodName, fieldName,
                                 kBlockLayout, allowNull)
      .or_else([this](pw::Status) { stop(); });
}

pw::Status ProducerBase::initialize(InitBlockFn initBlockFn) {
  PW_TRY_ASSIGN(mCurrBlock,
                allocateBlockRing(mRegion, *mLocalAllocator, kBlockLayout,
                                  kBlockCapacity, mBlockCount, initBlockFn));
  mTailBlock = mCurrBlock;
  mDesc = &mCurrBlock->blockHeader->sourceMetadata;
  initProducerDesc(*mDesc, mWriteIndex, mIndexCorrection, /*pendingWrite=*/0);
  ::chre::AtomicUint32Ref(mQueue->blockListEpoch)
      .store(getBlockListEpoch(mBlockCount, /*epoch=*/0));
  ::chre::AtomicUint32Ref(mQueue->sourceMetadataOffsetBytes)
      .store(toOffset(mRegion.base, mDesc));
  return pw::OkStatus();
}

ProducerBase::~ProducerBase() {
  clear();
}

uint32_t ProducerBase::getQueueOffset() const {
  return toOffset(mRegion.base, mQueue);
}

void ProducerBase::stop() {
  if (mState != State::kActive) {
    return;
  }
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  mState = State::kStopped;
  ::chre::AtomicUint32Ref(mQueue->sourceMetadataOffsetBytes)
      .store(kOffsetInvalid);
  // Mark the producer as torn down and notify all consumers.
  forAllConsumers(
      /*excludeMask=*/0,
      [this](internal::ConsumerNode &node, uint32_t producerFlags) {
        setConsumerFlag(node, producerFlags, ProducerFlags::kFinished,
                        /*forceNotify=*/true);
      });
}

pw::Status ProducerBase::setMaxBlockCountTarget(size_t count, bool /*force*/) {
  mMaxBlockCountTarget = count;
  if (mMinBlockCountTarget > mMaxBlockCountTarget) {
    mMinBlockCountTarget = mMaxBlockCountTarget;
  }
  mRecheckAvailable = true;
  // Check if any excess blocks need to be deallocated. Avoid making changes if
  // a dynamic resizing is in progress.
  // TODO(b/504743873): Implement force logic.
  if (mBlockCount <= mMaxBlockCountTarget || mUnavailableFromSkip > 0 ||
      mNoSkipBlock) {
    return pw::OkStatus();
  }
  auto diffToBlockBoundary =
      ringDiff(mCurrBlock->baseIndex, mCurrBlockIndex, kBlockCapacity);
  updateAvailable();
  if (mAvailable < diffToBlockBoundary + kBlockCapacity) {
    // We only deallocate when there's at least one full empty block following
    // the current write/reserve position.
    return pw::OkStatus();
  }
  count = std::min(mBlockCount - mMaxBlockCountTarget,
                   (mAvailable - diffToBlockBoundary) / kBlockCapacity);
  return unlinkAndDeallocateBlocks(mCurrBlock, count);
}

void ProducerBase::setMinBlockCountTarget(size_t count) {
  mMinBlockCountTarget = count;
  if (mMinBlockCountTarget > mMaxBlockCountTarget) {
    mMaxBlockCountTarget = mMinBlockCountTarget;
  }
  if (mBlockCount < mMinBlockCountTarget) {
    auto diff = mMinBlockCountTarget - mBlockCount;
    auto prev = mBlockCount;
    if (auto status = allocateAndInsertBlocks(diff); !status.ok()) {
      PW_LOG_WARN(
          "ProducerBase::setMinBlockCountTarget: Allocated %zu of %zu blocks, "
          "current block count: %zu",
          mBlockCount - prev, diff, mBlockCount);
    }
  }
}

pw::Result<pw::ByteSpan> ProducerBase::reserve(size_t count) {
  PW_TRY(checkActive());
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  ScopedPendingWrite pendingWrite(*this, count);
  PW_TRY_ASSIGN(uint32_t size, checkAvailable(count, /*allOrNothing=*/true));
  // Since allOrNothing is set, the returned size must be what we requested.
  PW_ASSERT(size == count);
  struct {
    ProducerBase *self;
    size_t count;
  } reserveContext{.self = this, .count = count};
  return reserveNoCheck(count).transform([&reserveContext](pw::ByteSpan span) {
    reserveContext.self->finalizeReservation(reserveContext.count, span.size());
    return span;
  });
}

pw::Status ProducerBase::truncate(size_t size) {
  PW_TRY(checkActive());
  // Check and update the size of the reservation.
  if (mReserved == 0) {
    PW_LOG_ERROR("ProducerBase::truncate: No reservation to truncate");
    return pw::Status::FailedPrecondition();
  } else if (size > mReserved) {
    PW_LOG_ERROR("ProducerBase::truncate: Size %zu exceeds reservation %zu",
                 size, mReserved);
    return pw::Status::OutOfRange();
  } else if (size == mReserved) {
    return pw::OkStatus();
  }

  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  mAvailable += mReserved - size;
  if (mExpansionCount) {
    mExpansionFreeAvailability += mReserved - size;
  }
  mReserved = size;
  setPendingWrite(*mDesc, mReserved);
  // Sync the current block and index back to the write index.
  mCurrBlock = mTailBlock;
  mCurrBlockIndex = getTailBlockIndex();
  // Advance to the new reservation size.
  advanceBlockIndexWithData(mCurrBlock, mCurrBlockIndex, /*correction=*/nullptr,
                            size, /*data=*/std::nullopt,
                            /*doOneTimeTransitionOps=*/false,
                            /*writeIndex=*/nullptr);
  return pw::OkStatus();
}

pw::Status ProducerBase::commit(size_t count) {
  PW_TRY(checkActive());
  if (count > mReserved) {
    PW_LOG_ERROR("ProducerBase::commit: Count %zu exceeds reservation %zu",
                 count, mReserved);
    return pw::Status::OutOfRange();
  }

  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  advanceWriteIndex(count, /*data=*/std::nullopt);
  mDataNotifier->onWrite(*this);
  return pw::OkStatus();
}

pw::Result<size_t> ProducerBase::push(pw::ConstByteSpan data,
                                      bool allOrNothing) {
  PW_TRY(checkActive());
  if (mReserved > 0) {  // push() is not allowed while a reservation is active.
    PW_LOG_ERROR("ProducerBase::push: Active reservation");
    return pw::Status::FailedPrecondition();
  }

  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  ScopedPendingWrite pendingWrite(*this, data.size());
  PW_TRY_ASSIGN(auto count, checkAvailable(data.size(), allOrNothing));
  PW_TRY(advanceWriteIndex(count, data));
  mDataNotifier->onWrite(*this);
  // Ensure the current block and index are up to date after the push.
  mCurrBlock = mTailBlock;
  mCurrBlockIndex = getTailBlockIndex();
  PW_ASSERT(mReserved == 0);
  return count;
}

size_t ProducerBase::size(bool includeReserved) {
  if (mState != State::kActive) {
    return 0;
  }

  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  // Recalculate the available space to capture updates from consumers in shared
  // state.
  updateAvailable();
  auto size = capacity() - mRawAvailable;
  // If requested, exclude reserved elements from the size.
  return includeReserved ? size : size - mReserved;
}

pw::Result<size_t> ProducerBase::checkAvailable(size_t count,
                                                bool allOrNothing) {
  const auto kMaxCapacity = capacity(/*maximum=*/true);
  if (count > kMaxCapacity) {
    PW_LOG_ERROR(
        "ProducerBase::checkAvailable: Count %zu exceeds maximum capacity %zu",
        count, kMaxCapacity);
    return pw::Status::OutOfRange();
  }
  // If the request exceeds the current cached available space, recalculate it
  // without causing consumers to be overwritten.
  if (count > mAvailable || mRecheckAvailable) {
    updateAvailable();
    mRecheckAvailable = false;
  }
  if (count > mAvailable) {
    if (allOrNothing) {
      // If possible, expand the queue to accommodate the request before
      // starting to overwrite consumers. Only allow one in progress expansion
      // at a time (it is in progress until the producer makes it all the way
      // around the expanded queue once). Also disallow expansion for one round
      // after deallocating blocks to allow the change to saturate.
      if (mBlockCount < mMaxBlockCountTarget && !mNoSkipBlock &&
          !mShouldNotSkipFromCurrBlock) {
        auto needed = count - mAvailable;
        auto request = std::min((needed + kBlockCapacity - 1) / kBlockCapacity,
                                mMaxBlockCountTarget - mBlockCount);
        if (auto status = allocateAndInsertBlocks(request); !status.ok()) {
          // If the allocation of all blocks failed due to insufficient memory,
          // but the current capacity is sufficient to handle the request,
          // ignore it and continue, since we can still overwrite consumers.
          // Otherwise, return the error.
          if (status != pw::Status::ResourceExhausted() || count > capacity()) {
            return status == pw::Status::ResourceExhausted()
                       ? pw::Status::Unavailable()
                       : status;
          }
        }
      }
      if (count > mAvailable) {
        // As a last resort, overwrite any overwritable consumers to fulfill
        // the request.
        updateAvailable(/*increment=*/count);
        if (count > mAvailable) {
          return pw::Status::Unavailable();
        }
      }
    } else {
      // If the request is not allOrNothing, just reduce the request to the
      // available space.
      count = mAvailable;
    }
  }
  PW_ASSERT(mPendingWrite);
  mPendingWrite->validate(count);
  mExpansionFreeAvailability = mExpansionFreeAvailability > count
                                   ? mExpansionFreeAvailability - count
                                   : 0;
  mAvailable -= count;
  return count;
}

pw::Result<pw::ByteSpan> ProducerBase::reserveNoCheck(size_t count) {
  PW_ASSERT(mPendingWrite);
  if (!count) {
    return pw::ByteSpan{};
  }
  do {
    // Return a span over the next available contiguous region.
    auto *begin =
        blockData(mCurrBlock->blockHeader, kDataOffset) + mCurrBlockIndex;
    uint32_t advance = count;
    if (advanceContiguous(mCurrBlock->baseIndex, mCurrBlock->skipIndex,
                          kBlockCapacity, mCurrBlockIndex, advance)) {
      PW_TRY(enterNextBlock(mCurrBlock, /*correction=*/nullptr, mCurrBlockIndex,
                            /*doOneTimeTransitionOps=*/true,
                            /*writeIndex=*/nullptr));
    }
    PW_ASSERT(advance <= count);
    if (advance > 0) {
      return pw::ByteSpan(begin, advance);
    }
  } while (true);
  return pw::Status::Internal();
}

void ProducerBase::finalizeReservation(size_t desired, size_t actual) {
  PW_ASSERT(actual <= desired);
  if (auto diff = desired - actual; diff) {
    mPendingWrite->update(actual);
    mAvailable += diff;
    if (mExpansionCount) {
      mExpansionFreeAvailability += diff;
    }
  }
}

pw::Status ProducerBase::allocateAndInsertBlocks(size_t count) {
  PW_ASSERT(mBlockCount + count <= mMaxBlockCountTarget);
  // Seek forward from the current write / reservation index to find where we
  // can insert the new block(s). Ideally this is the nearest block boundary,
  // but otherwise, a skip index will be set right before the position of a
  // consumer that would otherwise be overwritten.
  uint32_t blockIndex = mCurrBlockIndex;
  uint32_t distanceToConsumer = mAvailable;
  bool blockBoundary = false;
  while (distanceToConsumer > 0) {
    uint32_t advance = distanceToConsumer;
    // If we reach a block boundary, break and insert there.
    blockBoundary =
        advanceContiguous(mCurrBlock->baseIndex, mCurrBlock->skipIndex,
                          kBlockCapacity, blockIndex, advance);
    if (blockBoundary) {
      break;
    }
    distanceToConsumer -= advance;
  }
  PW_TRY_ASSIGN(ShadowBlockNode * nextBlock,
                getNextBlock(*mCurrBlock, "allocateAndInsertBlocks"));
  auto [head, tail, allocatedCount] =
      allocateBlockChain(mRegion, *mLocalAllocator, kBlockLayout,
                         kBlockCapacity, count, getInitBlockFn());
  if (!allocatedCount) {
    PW_LOG_WARN(
        "ProducerBase::allocateAndInsertBlocks: Failed to allocate block");
    return pw::Status::ResourceExhausted();
  }
  mNoSkipBlock = mCurrBlock;
  mSetNoSkipBlock = true;
  {
    ScopedEpochUpdate epochUpdate(*this, mBlockCount + allocatedCount);
    ::chre::AtomicUint32Ref(tail->blockHeader->nextBlockOffsetBytes)
        .store(toOffset(mRegion.base, nextBlock->blockHeader));
    tail->next = nextBlock;
    setPrevBlockOffsetBytes(*nextBlock->blockHeader,
                            toOffset(mRegion.base, tail->blockHeader));
    if (!blockBoundary) {
      // We are skipping from the middle of a block to the new block, so set
      // the skip index appropriately.
      PW_TRY(updateSkipIndex(mCurrBlock, blockIndex));
      // Store the write index at which the skip would occur to allow a consumer
      // to disambiguate when the skip index is set on their current block
      // index.
      setWriteIndexOnSkip(*mCurrBlock->blockHeader,
                          mWriteIndex + mReserved + mAvailable);
    } else {
      // Blocks were added at the boundary without skipping middle data.
      PW_TRY(updateSkipIndex(mCurrBlock, kBlockCapacity + 1));
    }
    ::chre::AtomicUint32Ref(mCurrBlock->blockHeader->nextBlockOffsetBytes)
        .store(toOffset(mRegion.base, head->blockHeader));
    mCurrBlock->next = head;
    setPrevBlockOffsetBytes(*head->blockHeader,
                            toOffset(mRegion.base, mCurrBlock->blockHeader));
  }
  if (!blockBoundary) {
    // Free availability for expansion due to adding new blocks, starting with
    // the distance to the skip index.
    mExpansionFreeAvailability = mAvailable + allocatedCount * kBlockCapacity;
    // Calculate the reduction to available space due to skipping from the
    // current block. This applies until the producer returns to the skipped
    // block, as it is blocked on the slowest non-overwritable consumers
    // actually moving through the skipped portion of that block.
    mUnavailableFromSkip =
        ringDiff(mCurrBlock->baseIndex, mCurrBlock->skipIndex, kBlockCapacity);
    mExpansionCount = allocatedCount;
  }
  mAvailable += allocatedCount * kBlockCapacity;
  PW_LOG_DEBUG(
      "ProducerBase::allocateAndInsertBlocks: Allocated %zu blocks at %u, "
      "skip %zu, count %zu",
      allocatedCount, mWriteIndex, mUnavailableFromSkip, mBlockCount);
  return pw::OkStatus();
}

pw::Status ProducerBase::advanceWriteIndex(
    uint32_t count, std::optional<pw::ConstByteSpan> data) {
  uint32_t writeIndex = mWriteIndex;
  uint32_t correction = mIndexCorrection;
  ShadowBlockNode *block = mTailBlock;
  uint32_t blockIndex = (writeIndex + correction) % kBlockCapacity;
  PW_TRY(advanceBlockIndexWithData(block, blockIndex, &correction, count, data,
                                   /*doOneTimeTransitionOps=*/data.has_value(),
                                   &writeIndex));
  // Update the write index in queue metadata.
  return updateWriteIndex(block, writeIndex, correction);
}

pw::Status ProducerBase::advanceBlockIndexWithData(
    ShadowBlockNode *&block, uint32_t &index, uint32_t *correction,
    uint32_t count, std::optional<pw::ConstByteSpan> data,
    bool doOneTimeTransitionOps, uint32_t *writeIndex) {
  auto pending = count;
  while (pending > 0) {
    uint32_t advance = pending;
    // Advance through the largest possible contiguous region from the current
    // index.
    auto *copyDst = blockData(block->blockHeader, kDataOffset) + index;
    bool toNextBlock = advanceContiguous(block->baseIndex, block->skipIndex,
                                         kBlockCapacity, index, advance);
    if (data) {
      std::memcpy(copyDst, data->data(), advance);
      data = data->subspan(advance);
    }
    if (writeIndex) {
      *writeIndex += advance;
    }
    pending -= advance;
    if (toNextBlock) {
      PW_TRY(enterNextBlock(block, correction, index, doOneTimeTransitionOps,
                            writeIndex));
    }
  }
  return pw::OkStatus();
}

pw::Status ProducerBase::enterNextBlock(ShadowBlockNode *&block,
                                        uint32_t *correction, uint32_t &index,
                                        bool doOneTimeTransitionOps,
                                        const uint32_t *writeIndex) {
  if (doOneTimeTransitionOps) {
    PW_TRY(updateBlockListAtBoundary(block));
  }
  PW_TRY_ASSIGN(ShadowBlockNode * nextBlock,
                getNextBlock(*block, "enterNextBlock"));
  // If the next block was skipped from on the last visit, set its base
  // index to that skip index and reset the skip index.
  if (doOneTimeTransitionOps && nextBlock->skipIndex < kBlockCapacity) {
    // Remove the unavailable count from the original skip.
    mUnavailableFromSkip = 0;
    PW_ASSERT(mExpansionCount == 0);
    // Update the indexes, updating the epoch around the operation.
    ScopedEpochUpdate epochUpdate(*this);
    PW_TRY(updateBaseIndex(nextBlock, nextBlock->skipIndex));
    PW_TRY(updateSkipIndex(nextBlock, kBlockCapacity));
  }
  if (correction) {
    // Update the index correction to be applied to the write index.
    *correction =
        getIndexCorrection(*writeIndex, nextBlock->baseIndex, kBlockCapacity);
  }
  // Check if we are skipping into the next block.
  if (block->skipIndex < kBlockCapacity) {
    if (doOneTimeTransitionOps) {
      // Start the countdown of the additional blocks. Once it hits zero, the
      // unavailable count will be applied to available space calculations.
      mExpansionCountCountdown = true;
    }
  } else if (mExpansionCountCountdown && doOneTimeTransitionOps) {
    // As we move through the blocks from the dynamic expansion, decrement the
    // fresh block count. Ensure that the free availability is set to zero when
    // we leave the last fresh block.
    if (--mExpansionCount == 0) {
      mExpansionCountCountdown = false;
      PW_ASSERT(mExpansionFreeAvailability == 0);
    }
  }
  block = nextBlock;
  index = block->baseIndex;
  return pw::OkStatus();
}

pw::Status ProducerBase::updateBlockListAtBoundary(ShadowBlockNode *currBlock) {
  // Check if block list modifications should be skipped.
  if (mNoSkipBlock || mShouldNotSkipFromCurrBlock) {
    if (mNoSkipBlock == currBlock && !mSetNoSkipBlock) {
      // Safely clear the marker that new blocks were added at this block
      // boundary without skipping.
      if (currBlock->skipIndex == kBlockCapacity + 1) {
        ScopedEpochUpdate epochUpdate(*this);
        PW_TRY(updateSkipIndex(currBlock, kBlockCapacity));
      }
      // We have wrapped back around to the no-skip block and are leaving it. It
      // is safe to skip from this block again (on the next pass).
      mNoSkipBlock = nullptr;
      // Delay block list modifications by one block to let consumers pass
      // through the current next block pointer safely.
      mShouldNotSkipFromCurrBlock = true;
    } else {
      mShouldNotSkipFromCurrBlock = false;
    }
    mSetNoSkipBlock = false;
    return pw::OkStatus();
  }
  if (mBlockCount < mMinBlockCountTarget) {
    PW_TRY_ASSIGN(ShadowBlockNode * nextBlock,
                  getNextBlock(*currBlock, "updateBlockListAtBoundary"));
    auto [head, tail, count] = allocateBlockChain(
        mRegion, *mLocalAllocator, kBlockLayout, kBlockCapacity,
        mMinBlockCountTarget - mBlockCount, getInitBlockFn());
    if (!count) {
      return pw::OkStatus();
    }
    mNoSkipBlock = currBlock;
    mAvailable += count * kBlockCapacity;
    ScopedEpochUpdate epochUpdate(*this, mBlockCount + count);
    ::chre::AtomicUint32Ref(tail->blockHeader->nextBlockOffsetBytes)
        .store(toOffset(mRegion.base, nextBlock->blockHeader));
    tail->next = nextBlock;
    setPrevBlockOffsetBytes(*nextBlock->blockHeader,
                            toOffset(mRegion.base, tail->blockHeader));
    ::chre::AtomicUint32Ref(currBlock->blockHeader->nextBlockOffsetBytes)
        .store(toOffset(mRegion.base, head->blockHeader));
    currBlock->next = head;
    setPrevBlockOffsetBytes(*head->blockHeader,
                            toOffset(mRegion.base, currBlock->blockHeader));
  } else if ((mBlockCount > mMaxBlockCountTarget &&
              mRawAvailable >= kBlockCapacity) ||
             (mBlockCount > mMinBlockCountTarget &&
              mAvailable >
                  kBlockCapacity + kOpportunisticBlockUnlinkingSlack)) {
    // Unlink blocks at the block boundary under two conditions:
    // 1. If the block count is above the maximum target and the available space
    //    exceeds the capacity of a single block. The raw available space is
    //    used since mAvailable is capped based on the maximum target.
    // 2. If the block count is above the minimum target and the free space
    //    exceeds the capacity of a single block plus the required slack for
    //    opportunistic block deallocation.
    size_t count = 1;
    if (mBlockCount > mMaxBlockCountTarget) {
      count = std::min(mRawAvailable / kBlockCapacity,
                       mBlockCount - mMaxBlockCountTarget);
    }
    PW_TRY(unlinkAndDeallocateBlocks(currBlock, count));
    // Ensure any overwritten consumers are correctly flagged.
    mRecheckAvailable = true;
  }
  return pw::OkStatus();
}

pw::Status ProducerBase::unlinkAndDeallocateBlocks(ShadowBlockNode *currBlock,
                                                   size_t count) {
  if (mSetNoSkipBlock || count == 0) {
    return pw::OkStatus();
  } else if (mNoSkipBlock) {
    PW_LOG_DEBUG(
        "ProducerBase::unlinkAndDeallocateBlocks: Skipping due to "
        "previous unlink in the same pass");
    return pw::OkStatus();
  }
  PW_LOG_DEBUG(
      "ProducerBase::unlinkAndDeallocatedBlocks: Removing %zu blocks at %u, "
      "count %zu",
      count, mWriteIndex, mBlockCount);
  mNoSkipBlock = currBlock;
  mSetNoSkipBlock = true;
  PW_TRY_ASSIGN(ShadowBlockNode * next,
                getNextBlock(*currBlock, "unlinkAndDeallocateBlocks"));
  auto *newNext = next;
  for (size_t i = 0; i < count; ++i) {
    if (mNoSkipBlock == newNext) {
      // Clear the no-skip block if it will be one of the deallocated blocks.
      mNoSkipBlock = nullptr;
    }
    PW_TRY_ASSIGN(newNext, getNextBlock(*newNext, "unlinkAndDeallocateBlocks"));
  }
  incrementEpoch(/*start=*/true);
  ::chre::AtomicUint32Ref(currBlock->blockHeader->nextBlockOffsetBytes)
      .store(toOffset(mRegion.base, newNext->blockHeader));
  currBlock->next = newNext;  // Update the shadow block list.
  setPrevBlockOffsetBytes(*newNext->blockHeader,
                          toOffset(mRegion.base, currBlock->blockHeader));
  mBlockCount -= count;
  incrementEpoch(/*start=*/false);
  mAvailable -= count * kBlockCapacity;
  deallocateBlockChain(mRegion, *mLocalAllocator, next, newNext);

  return pw::OkStatus();
}

pw::Status ProducerBase::updateWriteIndex(ShadowBlockNode *tailBlock,
                                          uint32_t writeIndex,
                                          uint32_t correction) {
  auto diff = writeReadDiff(writeIndex, mWriteIndex);
  PW_ASSERT(diff <= mReserved);
  mReserved -= diff;
  auto epoch = getProducerDescEpoch(*mDesc);
  if (tailBlock == mTailBlock) {
    PW_TRY(verifyField(mWriteIndex, mDesc->writeIndex, "updateWriteIndex",
                       "writeIndex"));
    PW_TRY(verifyField(toOffset(mRegion.base, mTailBlock->blockHeader),
                       mDesc->tailBlockOffsetBytes, "updateWriteIndex",
                       "tailBlockOffsetBytes"));
    if (diff >= kBlockCapacity) {
      setProducerDescEpoch(*mDesc, ++epoch);
    }
    ::chre::AtomicUint32Ref(mDesc->writeIndex).store(writeIndex);
    setPendingWrite(*mDesc, mReserved);
    ::chre::AtomicUint32Ref(mDesc->indexCorrection).store(correction);
    if (diff >= kBlockCapacity) {
      setProducerDescEpoch(*mDesc, ++epoch);
    }
  } else {
    PW_TRY(verifyField(toOffset(mRegion.base, mDesc),
                       mQueue->sourceMetadataOffsetBytes, "updateWriteIndex",
                       "sourceMetadataOffsetBytes"));
    auto &newDesc = tailBlock->blockHeader->sourceMetadata;
    setProducerDescEpoch(newDesc, ++epoch);
    initProducerDesc(newDesc, writeIndex, correction, mReserved);
    setProducerDescEpoch(newDesc, ++epoch);
    ::chre::AtomicUint32Ref(mQueue->sourceMetadataOffsetBytes)
        .store(toOffset(mRegion.base, &newDesc));
    mDesc = &newDesc;
    mTailBlock = tailBlock;
  }
  mWriteIndex = writeIndex;
  mIndexCorrection = correction;
  return pw::OkStatus();
}

void ProducerBase::updateAvailable(uint32_t increment) {
  mRawAvailable = mAvailable =
      capacity() - mReserved;  // Reset available counts.
  // Only consider consumers that are in a valid state or are overwritten.
  // Overwritten consumers should be considered because they may have synced or
  // fast-forwarded their read positions and so need to be accounted in the
  // available space calculation or overwritten again.
  auto excludeMask = ~(static_cast<uint16_t>(ProducerFlags::kBlocking) |
                       static_cast<uint16_t>(ProducerFlags::kPendingInit) |
                       static_cast<uint16_t>(ProducerFlags::kOverwrite));
  forAllConsumers(
      excludeMask,
      [this](internal::ConsumerNode &node, uint32_t producerFlags,
             uint32_t increment) {
        auto readIndex = ::chre::AtomicUint32Ref(node.desc->readIndex).load();
        auto baseDiff = writeReadDiff(mWriteIndex, readIndex);
        auto rem = baseDiff % kMinIncrement;
        auto diff =
            mReserved + (rem ? baseDiff + (kMinIncrement - rem) : baseDiff);
        bool overwritable = node.policy.overwrite == OverwritePolicy::kAllowed;
        bool overwritten = false;
        const auto kCapacity = capacity();
        if (overwritable) {
          if (diff + increment > kCapacity - mUnavailableFromSkip &&
              (!increment || increment > mExpansionFreeAvailability)) {
            // If the consumer is behind by more than the current capacity or
            // would be if the increment is applied, mark it overwritten.
            setConsumerFlag(node, producerFlags, ProducerFlags::kOverwrite);
            overwritten = true;
          }
        } else {
          PW_ASSERT(diff <= kCapacity);
          if (diff + increment >= kCapacity - mUnavailableFromSkip &&
              (!increment || increment >= mExpansionFreeAvailability)) {
            // If the queue is at capacity or would be if the increment is
            // applied and the consumer cannot be overwritten, indicate that the
            // producer is blocked.
            setConsumerFlag(node, producerFlags, ProducerFlags::kBlocking);
          }
        }
        // If this consumer is not overwritten, update the available space.
        if (!overwritten) {
          // The effective available space is reduced by the amount of space
          // remaining in the block if any that was skipped from. This is
          // because the producer cannot progress into the next block from the
          // expansion blocks until the slowest non-overwritable consumers leave
          // the skipped block and enter that next block.
          const auto kMaxAvailable = kCapacity > diff ? kCapacity - diff : 0;
          auto available = kMaxAvailable > mUnavailableFromSkip
                               ? kMaxAvailable - mUnavailableFromSkip
                               : 0;
          mAvailable = std::min(mAvailable, available);
          mRawAvailable = std::min(mRawAvailable, kMaxAvailable);
        }
      },
      increment);
  if (mExpansionCount) {
    // Before we have moved through the fresh blocks from an expansion, we get
    // free available space as no consumers could possibly block the producer.
    mAvailable = std::max(mAvailable, mExpansionFreeAvailability);
  }
  if (mMaxBlockCountTarget < mBlockCount) {
    // Cap the available count based on the maximum capacity target if it is now
    // below the current capacity.
    auto capacityDiff = kBlockCapacity * (mBlockCount - mMaxBlockCountTarget);
    mAvailable = mAvailable > capacityDiff ? mAvailable - capacityDiff : 0;
  }
  PW_ASSERT(mAvailable <= capacity());
}

void ProducerBase::setConsumerFlag(ConsumerNode &node, uint32_t current,
                                   ProducerFlags flag, bool forceNotify) {
  auto sinkFlags = ::chre::AtomicUint32Ref(node.desc->sinkFlags).load();
  auto currentFlags = internal::getAndCheckProducerFlags(current, sinkFlags);
  uint32_t flagCounter = getFlagsCounter(current) + kFlagCountInc;
  ::chre::AtomicUint32Ref(node.desc->sourceFlags)
      .store(static_cast<uint32_t>(flag) | flagCounter);
  // Notify the consumer if the flag is new, and if either forceNotify is set or
  // the consumer policy allows notifications.
  // Skip notification if the consumer is still in kPendingInit state. In this
  // state, the consumer's notification callback is not yet initialized and its
  // ID union holds the endpoint ID instead of a valid callback pointer, which
  // would cause a crash (SEGV) if we attempt to notify it.
  if (currentFlags != flag && currentFlags != ProducerFlags::kPendingInit &&
      (forceNotify || node.policy.notification != NotificationPolicy::kNever)) {
    notifyConsumer(node);
  }
}

void ProducerBase::notifyConsumer(ConsumerNode &node, bool waking) {
  ::chre::AtomicUint32Ref(node.writesSinceLastNotify).store(0);
  notify(*reinterpret_cast<IdOrNotifyFn *>(&node.desc->id), mRemoteNotifyFn,
         waking);
}

pw::Result<uint32_t> ProducerBase::addConsumer(const RemoteEndpointId &id,
                                               const PoolRegion &region,
                                               ConsumerPolicy policy) {
  PW_TRY(checkActive());
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  // Attempt to allocate a ConsumerDesc in the given region.
  auto *desc = region.pool->New<internal::ConsumerDesc>();
  if (!desc) {
    PW_LOG_ERROR("ProducerBase::addConsumer: Failed to allocate ConsumerDesc");
    return pw::Status::ResourceExhausted();
  }
  // Attempt to allocate a ConsumerNode using mLocalAllocator.
  auto *node = mLocalAllocator->New<internal::ConsumerNode>(id, region, this,
                                                            desc, policy);
  if (!node) {
    region.pool->Deallocate(desc);
    PW_LOG_ERROR("ProducerBase::addConsumer: Failed to allocate ConsumerNode");
    return pw::Status::ResourceExhausted();
  }
  PW_TRY(checkPolicy(policy));
  // Set the policy on the node.
  node->policy = policy;
  // Initialize the descriptor.
  std::memset(desc, 0, sizeof(internal::ConsumerDesc));
  std::memcpy(&desc->id, &id, sizeof(id));
  // Let the consumer know if they are overwritable.
  desc->isOverwritable = policy.overwrite == OverwritePolicy::kAllowed;
  ::chre::AtomicUint32Ref(desc->sinkFlags)
      .store(static_cast<uint32_t>(internal::ConsumerFlags::kFlagsCleared));
  ::chre::AtomicUint32Ref(desc->sourceFlags)
      .store(static_cast<uint32_t>(internal::ProducerFlags::kPendingInit) |
             internal::kFlagCountInc);
  // Sync the consumer to the producer.
  desc->indexCorrection = mIndexCorrection;
  ::chre::AtomicUint32Ref(desc->readIndex).store(mWriteIndex);
  desc->initialHeadBlockOffsetBytes =
      toOffset(mRegion.base, mTailBlock->blockHeader);
  desc->initialBlockListEpoch =
      ::chre::AtomicUint32Ref(mQueue->blockListEpoch).load();
  // Link the node to the list of consumers.
  mConsumerList.push_back(*node);
  // Return the offset of the descriptor in the region it was allocated from.
  return toOffset(region.base, desc);
}

pw::Status ProducerBase::updateConsumerPolicy(const RemoteEndpointId &id,
                                              ConsumerPolicy newPolicy) {
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  PW_TRY(checkPolicy(newPolicy));
  for (auto it = mConsumerList.begin(); it != mConsumerList.end();) {
    auto &node = static_cast<ConsumerNode &>(*it);
    if (!std::memcmp(&node.id, &id, sizeof(id))) {
      // Only modify periodic notification configuration if the consumer is
      // initialized.
      auto sourceFlags = ::chre::AtomicUint32Ref(node.desc->sourceFlags).load();
      auto sinkFlags = ::chre::AtomicUint32Ref(node.desc->sinkFlags).load();
      bool wasOrIsPeriodic =
          node.policy.notification == NotificationPolicy::kPeriodic ||
          newPolicy.notification == NotificationPolicy::kPeriodic;
      node.policy = newPolicy;
      if (internal::getAndCheckProducerFlags(sourceFlags, sinkFlags) !=
              ProducerFlags::kPendingInit &&
          mDataNotifier->supportsPeriodic() && wasOrIsPeriodic) {
        mDataNotifier->updatePeriod(node);
      }
      node.desc->isOverwritable =
          newPolicy.overwrite == OverwritePolicy::kAllowed;
      return pw::OkStatus();
    }
    ++it;
  }
  PW_LOG_ERROR("ProducerBase::updateConsumerPolicy: Consumer not found");
  return pw::Status::NotFound();
}

pw::Result<size_t> ProducerBase::pruneConsumers(
    const pw::Function<bool(const RemoteEndpointId &id)> &match) {
  if (mState == State::kMovedFrom) {
    PW_LOG_ERROR("ProducerBase::pruneConsumers: Moved-from instance");
    return pw::Status::FailedPrecondition();
  }

  size_t prunedCount = 0;
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  for (auto it = mConsumerList.begin(); it != mConsumerList.end();) {
    auto &node = static_cast<ConsumerNode &>(*it);
    if (match(node.id)) {
      // If the consumer is matched, mark it disconnected and remove it.
      setConsumerFlag(node,
                      ::chre::AtomicUint32Ref(node.desc->sourceFlags).load(),
                      ProducerFlags::kDisconnected);
      eraseConsumerNode(it);
      prunedCount++;
    } else {
      ++it;
    }
  }
  return prunedCount;
}

size_t ProducerBase::getNumConsumers() {
  if (mState == State::kMovedFrom) {
    PW_LOG_ERROR("ProducerBase::getNumConsumers: Moved-from instance");
    return 0;
  }

  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  size_t count = 0;
  // Rather than just returning mQueue->consumerList.size(), iterate over all
  // consumers so that consumers that have set ConsumerFlags::kFinished are
  // pruned and not counted.
  forAllConsumers(
      /*excludeMask=*/0, [&count](ConsumerNode &, uint32_t) { ++count; });
  return count;
}

bool ProducerBase::isFlagInMask(ConsumerNode &node, uint32_t producerFlags,
                                uint32_t consumerFlags, uint16_t producerMask) {
  // Check whether the consumer has acked the latest flag value.
  if (getAndCheckProducerFlags(producerFlags, consumerFlags) ==
      ProducerFlags::kNone) {
    // If the flag hasn't been cleared, clear it now.
    auto currentFlags = getProducerFlags(producerFlags);
    if (currentFlags != ProducerFlags::kNone) {
      if (currentFlags == ProducerFlags::kPendingInit &&
          node.policy.notification == NotificationPolicy::kPeriodic) {
        // The consumer is ready for periodic notifications. Send one off now
        // if needed, then enable them.
        if (::chre::AtomicUint32Ref(node.writesSinceLastNotify).exchange(0)) {
          notifyConsumer(node);
        }
        if (mDataNotifier->supportsPeriodic()) {
          mDataNotifier->updatePeriod(node);
        }
      }
      ::chre::AtomicUint32Ref(node.desc->sourceFlags)
          .store(getFlagsCounter(producerFlags) |
                 static_cast<uint32_t>(ProducerFlags::kNone));
    }
    return false;
  }
  // Return true if the current flag value is in the mask.
  return !!(static_cast<uint16_t>(producerFlags) & producerMask);
}

void ProducerBase::eraseConsumerNode(ConsumerList::iterator &it) {
  // Remove the node from all containers.
  auto &node = static_cast<ConsumerNode &>(*it);
  if (node.policy.notification == NotificationPolicy::kPeriodic &&
      mDataNotifier->supportsPeriodic()) {
    // Remove this consumer from any tracking in the DataNotifier
    // implementation.
    node.policy.notification = NotificationPolicy::kNever;
    mDataNotifier->updatePeriod(node);
  }
  it = mConsumerList.erase(it);
  // TODO(b/449573761): Remove the consumer from any other containers it
  // may be present in.
  // Delete the descriptor and node.
  node.region.pool->Delete(node.desc);
  mLocalAllocator->Delete(&node);
}

pw::Status ProducerBase::checkPolicy(ConsumerPolicy policy) {
  if (policy.notification == NotificationPolicy::kHighWaterMark ||
      policy.notification == NotificationPolicy::kOpportunistic) {
    uint64_t threshold = policy.data;
    if (mQueue->elementConfig.getTag() == ElementConfig::Tag::fixedSize) {
      threshold *= mQueue->elementConfig.get<ElementConfig::Tag::fixedSize>()
                       .elementSizeBytes;
    }
    if (threshold > capacity()) {
      PW_LOG_ERROR("ProducerBase::checkPolicy: watermark of %" PRIu64
                   " bytes exceeds capacity of %zu bytes",
                   threshold, capacity());
      return pw::Status::InvalidArgument();
    }
  }
  return pw::OkStatus();
}

pw::Status ProducerBase::checkActive() const {
  if (mState != State::kActive) {
    PW_LOG_ERROR("ProducerBase: API call on inactive producer");
    return pw::Status::FailedPrecondition();
  }
  return pw::OkStatus();
}

void ProducerBase::clear() {
  if (mState == State::kMovedFrom) {
    return;
  }
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  if (mState == State::kActive) {
    stop();
  }
  // Deallocates all consumer descriptors. Consumers will have been notified
  // in stop() that the producer is torn down. The user may wait for the
  // consumers to signal that they have torn down before destroying the
  // producer. Otherwise, this does any remaining cleanup. Note that the
  // memory remains on the consumer side.
  for (auto node = mConsumerList.begin(); node != mConsumerList.end();) {
    eraseConsumerNode(node);
  }
  // Release element storage along with the shadow blocks to their respective
  // allocators.
  deallocateBlockChain(mRegion, *mLocalAllocator, mCurrBlock);
  mRegion.allocator->Delete(mQueue);
}

uint32_t ProducerBase::getTailBlockIndex() const {
  return (mWriteIndex + mIndexCorrection) % kBlockCapacity;
}

void ProducerBase::incrementEpoch(bool start) {
  auto epochCounter = static_cast<uint16_t>(mQueue->blockListEpoch);
  bool isEvenEpoch = (epochCounter % 2) == 0;
  PW_ASSERT(start ? isEvenEpoch : !isEvenEpoch);
  auto epoch = getBlockListEpoch(mBlockCount, epochCounter + 1);
  ::chre::AtomicUint32Ref(mQueue->blockListEpoch).store(epoch);
}

pw::Result<ShadowBlockNode *> ProducerBase::getNextBlock(ShadowBlockNode &block,
                                                         const char *method) {
  PW_ASSERT(block.next != nullptr);
  if (toOffset(mRegion.base, block.next->blockHeader) !=
      static_cast<uint32_t>(block.blockHeader->nextBlockOffsetBytes)) {
    PW_LOG_ERROR("ProducerBase::%s: Next block offset mismatch", method);
    stop();
    return pw::Status::Internal();
  }
  return block.next;
}

pw::Status ProducerBase::verifyField(uint32_t expected, uint32_t actual,
                                     const char *method, const char *field) {
  if (expected != actual) {
    PW_LOG_ERROR("ProducerBase::%s: Offset corrupted for %s: expected %" PRIu32
                 ", actual %" PRIu32,
                 method, field, expected, actual);
    stop();
    return pw::Status::Internal();
  }
  return pw::OkStatus();
}

pw::Status ProducerBase::updateBaseIndex(ShadowBlockNode *node,
                                         uint32_t newBaseIndex) {
  PW_ASSERT(node != nullptr);
  PW_ASSERT(node->blockHeader != nullptr);

  uint32_t sharedBaseIndex =
      ::chre::AtomicUint32Ref(node->blockHeader->baseIndex).load();
  if (sharedBaseIndex != node->baseIndex) {
    PW_LOG_ERROR("Base index corruption: expected %" PRIu32 ", actual %" PRIu32,
                 node->baseIndex, sharedBaseIndex);
    stop();
    return pw::Status::Internal();
  }
  node->baseIndex = newBaseIndex;
  ::chre::AtomicUint32Ref(node->blockHeader->baseIndex).store(newBaseIndex);
  return pw::OkStatus();
}

pw::Status ProducerBase::updateSkipIndex(ShadowBlockNode *node,
                                         uint32_t newSkipIndex) {
  PW_ASSERT(node != nullptr);
  PW_ASSERT(node->blockHeader != nullptr);

  uint32_t sharedSkipIndex =
      ::chre::AtomicUint32Ref(node->blockHeader->skipIndex).load();
  if (sharedSkipIndex != node->skipIndex) {
    PW_LOG_ERROR("Skip index corruption: expected %" PRIu32 ", actual %" PRIu32,
                 node->skipIndex, sharedSkipIndex);
    stop();
    return pw::Status::Internal();
  }
  node->skipIndex = newSkipIndex;
  ::chre::AtomicUint32Ref(node->blockHeader->skipIndex).store(newSkipIndex);
  return pw::OkStatus();
}

ConsumerBase::ScopedEpochUpdate::ScopedEpochUpdate(ConsumerBase &_self)
    : self(&_self) {
  PW_ASSERT((self->mBlockListEpoch & 0x1) == 0);
  self->mUpdatedEpoch = self->mBlockListEpoch;
}

ConsumerBase::ScopedEpochUpdate::~ScopedEpochUpdate() {
  PW_ASSERT((self->mUpdatedEpoch & 0x1) == 0);
  self->mBlockListEpoch = self->mUpdatedEpoch;
}

pw::Result<std::pair<Queue *, ConsumerDesc *>> ConsumerBase::checkArgs(
    const Region &region, const Region *descRegion, uint32_t queueOffset,
    uint32_t descOffset) {
  PW_TRY_ASSIGN(
      auto *queue,
      fromOffset<Queue>(region, queueOffset, "ConsumerBase::checkArgs", "queue")
          .or_else([](pw::Status) { return pw::Status::InvalidArgument(); }));
  const auto *actualDescRegion = descRegion ? descRegion : &region;
  PW_TRY_ASSIGN(
      ConsumerDesc * desc,
      fromOffset<ConsumerDesc>(*actualDescRegion, descOffset,
                               "ConsumerBase::checkArgs", "desc")
          .or_else([](pw::Status) { return pw::Status::InvalidArgument(); }));
  return std::make_pair(queue, desc);
}

ConsumerBase::ConsumerBase(const Region &region, Queue &queue,
                           ConsumerDesc &desc,
                           pw::allocator::Layout baseBlockLayout,
                           uint32_t dataOffset, size_t minIncrement,
                           RemoteNotifyFn remoteNotifyFn,
                           MemoryAccess *memAccess)
    : mRegion(region),
      mRemoteNotifyFn(std::move(remoteNotifyFn)),
      mQueue(&queue),
      mDesc(&desc),
      mMemAccess(memAccess),
      kBlockCapacity(queue.blockCapacityBytes),
      kDataOffset(dataOffset),
      kMinIncrement(minIncrement) {
  kBlockLayout = pw::allocator::Layout(baseBlockLayout.size() + kBlockCapacity,
                                       baseBlockLayout.alignment());
}

pw::Result<BlockHeader *> ConsumerBase::blockFromOffset(const char *methodName,
                                                        const char *fieldName,
                                                        uint32_t offset,
                                                        bool allowNull) {
  return fromOffset<BlockHeader>(mRegion, offset, methodName, fieldName,
                                 kBlockLayout, allowNull)
      .or_else([this](pw::Status) { disableAndNotify(); });
}

pw::Status ConsumerBase::initialize(
    IdOrNotifyFn idOrNotifyFn, std::optional<size_t> overwriteResetOffset) {
  if (!mRemoteNotifyFn != mQueue->localNotify) {
    PW_LOG_ERROR(
        "ConsumerBase::initialize: Got local notify function for remote "
        "queue "
        "or vice versa");
    return pw::Status::FailedPrecondition();
  }
  if (kBlockCapacity == 0 || kMinIncrement == 0 ||
      kMinIncrement > kBlockCapacity || kBlockCapacity % kMinIncrement != 0 ||
      kBlockLayout.size() > mRegion.size) {
    PW_LOG_ERROR("ConsumerBase::initialize: Invalid block capacity %" PRIu32
                 " or minimum increment %zu for region size %" PRIu32,
                 kBlockCapacity, kMinIncrement, mRegion.size);
    return pw::Status::InvalidArgument();
  }
  auto consumerFlags = ::chre::AtomicUint32Ref(mDesc->sinkFlags).load();
  mCurrentFlags = ::chre::AtomicUint32Ref(mDesc->sourceFlags).load();
  auto flagValue = getAndCheckProducerFlags(mCurrentFlags, consumerFlags);
  if (!(flagValue == ProducerFlags::kPendingInit ||
        flagValue == ProducerFlags::kOverwrite ||
        flagValue == ProducerFlags::kBlocking)) {
    PW_LOG_ERROR(
        "ConsumerBase::initialize: descriptor state not one of "
        "{kPendingInit, kOverwrite, kBlocking}");
    return flagValue == ProducerFlags::kFinished ||
                   flagValue == ProducerFlags::kDisconnected
               ? pw::Status::Aborted()
               : pw::Status::FailedPrecondition();
  }
  mDesc->version = kVersion;
  std::memcpy(&mDesc->id, &idOrNotifyFn, sizeof(IdOrNotifyFn));
  // mBlockListEpoch and mUpdatedEpoch must be set before capacity() is called
  // when setting a default mOverwriteResetOffset. This is subsequently used if
  // the consumer has already been overwritten.
  mBlockListEpoch = mDesc->initialBlockListEpoch;
  if (mBlockListEpoch % 2 != 0) {
    PW_LOG_ERROR("ConsumerBase::initialize: starting epoch not even");
    return pw::Status::FailedPrecondition();
  }
  ScopedEpochUpdate(*this);
  mOverwriteResetOffset = overwriteResetOffset.value_or(capacity() / 2);
  if (mUpdatedEpoch != mBlockListEpoch) {
    // If the epoch has changed, sync to the producer since we can't recover the
    // block list state.
    PW_TRY(syncToProducer());
  } else {
    PW_TRY_ASSIGN(auto *headBlock,
                  blockFromOffset("ConsumerBase::initialize", "headBlock",
                                  mDesc->initialHeadBlockOffsetBytes));
    PW_TRY_ASSIGN(mHeadBlock, loadBlockHeader(*headBlock));
    if (mQueue->version >= kVersionPendingWrite) {
      mPendingWrite = 0;
    }
    uint32_t blockIndex =
        (mDesc->readIndex + mDesc->indexCorrection) % kBlockCapacity;
    if (blockIndex != mHeadBlock.baseIndex) {
      mHeadBlock.readInBlock =
          ringDiff(blockIndex, mHeadBlock.baseIndex, kBlockCapacity);
    }
    if (flagValue == ProducerFlags::kOverwrite) {
      if (auto status = handleOverwrite(); !status.IsDataLoss()) {
        // status might be ok if overwrite flagging was for an aborted write
        // operation.
        PW_TRY(status);
      }
    }
  }
  clearFlags();
  return checkStateInternal();
}

ConsumerBase::~ConsumerBase() {
  if (!mActive) {
    return;
  }
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  disableAndNotify();
}

void ConsumerBase::disable() {
  mActive = false;
}

pw::Status ConsumerBase::checkStateInternal() {
  if (!mActive) {
    PW_LOG_ERROR("ConsumerBase::checkState: instance is disabled");
    return pw::Status::FailedPrecondition();
  }
  mCurrentFlags = ::chre::AtomicUint32Ref(mDesc->sourceFlags).load();
  auto consumerFlags = ::chre::AtomicUint32Ref(mDesc->sinkFlags).load();
  auto flagValue = getAndCheckProducerFlags(mCurrentFlags, consumerFlags);
  switch (flagValue) {
    case ProducerFlags::kFinished:
      // Notify the producer that this consumer can be cleaned up.
      disableAndNotify();
      return pw::Status::Aborted();
    case ProducerFlags::kPendingInit:
      // This should not happen and may indicate that this instance has
      // outlived the producer that it was registered with. Handle it
      // accordingly.
      [[fallthrough]];
    case ProducerFlags::kDisconnected:
      mActive = false;
      PW_LOG_ERROR("ConsumerBase::checkState: producer gone or disconnected");
      return pw::Status::Aborted();
    case ProducerFlags::kOverwrite: {
      PW_LOG_DEBUG("ConsumerBase::checkState: read position overwritten");
      auto status = handleOverwrite();
      clearFlags();
      return status;
    }
    case ProducerFlags::kBlocking:
      notifyProducer();
      clearFlags();
      // This state is used to trigger a notification to the producer on a
      // read. Since we can't force the user to read, it isn't worth surfacing
      // to the user.
      [[fallthrough]];
    case ProducerFlags::kNone:
      // As long as we're in a good state, keep the epoch in sync.
      do {
        mUpdatedEpoch = ::chre::AtomicUint32Ref(mQueue->blockListEpoch).load();
      } while (mUpdatedEpoch % 2 != 0);
      if (mDesc->isOverwritable) {
        // If a consumer is overwritable, was overwritten, then recovered to a
        // valid position, the producer may not necessarily flag them as
        // expected on the next overwrite, since it operates on a cached
        // available space value. So an overwritable consumer should double
        // check this.
        PW_TRY(updateAvailable(true));
        if (mAvailable + mPendingWrite.value_or(0) > capacity()) {
          return handleOverwrite();
        }
      }
      return pw::OkStatus();
    default:  // Unexpected flag value. Clear it.
      PW_LOG_WARN("ConsumerBase::checkState: unexpected flag value %" PRIu16,
                  static_cast<uint16_t>(flagValue));
      clearFlags();
      return pw::OkStatus();
  }
}

pw::Result<pw::ConstByteSpan> ConsumerBase::peekInternal(size_t count) {
  PW_TRY(checkStateInternal());
  PW_TRY(checkAvailable(count));
  if (!mPeeked) {
    mPeeked = 0;
    mCurrBlock = mHeadBlock;
    mCurrBlockIndex = (::chre::AtomicUint32Ref(mDesc->readIndex).load() +
                       mDesc->indexCorrection) %
                      kBlockCapacity;
  }
  PW_TRY(updateBlockHeaderData(mCurrBlock, mCurrBlockIndex, *mPeeked));
  const auto *data =
      blockData(mCurrBlock.header, kDataOffset) + mCurrBlockIndex;
  uint32_t advance = count;
  if (advanceContiguous(mCurrBlock.baseIndex, mCurrBlock.skipIndex,
                        kBlockCapacity, mCurrBlockIndex, advance)) {
    PW_TRY_ASSIGN(auto *nextBlock,
                  blockFromOffset("ConsumerBase::peekInternal", "nextBlock",
                                  mCurrBlock.nextBlockOffset));
    PW_TRY_ASSIGN(mCurrBlock, loadBlockHeader(*nextBlock));
    mCurrBlockIndex = mCurrBlock.baseIndex;
  } else {
    mCurrBlock.readInBlock += advance;
  }
  // Account for the actual advance. A subsequent peek() over the remaining data
  // should still succeed.
  *mPeeked += advance;
  mAvailable += count - advance;
  PW_TRY(checkStateInternal());
  return pw::ConstByteSpan(data, advance);
}

pw::Status ConsumerBase::releaseInternal(size_t count) {
  PW_TRY(checkStateInternal());
  PW_TRY(releaseNoNotify(count));
  return checkStateInternal();
}

pw::Status ConsumerBase::releaseNoNotify(size_t count) {
  auto peeked = mPeeked ? *mPeeked : 0;
  if (count >= peeked) {
    // It is valid to peek more than the available count. If so, clear mPeeked
    // and update mAvailable.
    if (count > mAvailable + peeked) {
      PW_TRY(updateAvailable());
      // If count would exceed the queue size, just sync to the producer.
      if (count > mAvailable + peeked) {
        return syncToProducer();
      }
    }
    mAvailable -= count - peeked;
    mPeeked.reset();
  } else {
    *mPeeked -= count;
    if (*mPeeked == 0) {
      mPeeked.reset();
    }
  }
  return advanceReadIndex(count, /*buf=*/std::nullopt).status();
}

pw::Status ConsumerBase::popInternal(pw::ByteSpan data) {
  PW_TRY(checkStateInternal());
  return popNoNotify(data);
}

pw::Status ConsumerBase::popNoNotify(pw::ByteSpan data) {
  if (mPeeked) {  // pop() is not allowed when there is un-release()d data.
    PW_LOG_ERROR("ConsumerBase::pop: Can't pop with unreleased data");
    return pw::Status::FailedPrecondition();
  }
  PW_TRY(checkAvailable(data.size()));
  // Simulate the advance, copying out data. Only update the read index and
  // mHeadBlock after checking that we weren't overwritten during the copy.
  PW_TRY_ASSIGN(auto state, SimulatedState::create(*this));
  PW_TRY(simulatedAdvance(state, data.size(), data));
  PW_TRY(checkStateInternal());
  mHeadBlock = state.headBlock;
  ::chre::AtomicUint32Ref(mDesc->readIndex).store(state.readIndex);
  mDesc->indexCorrection = static_cast<int32_t>(state.correction);
  return pw::OkStatus();
}

pw::Status ConsumerBase::resync(size_t offset) {
  ScopedEpochUpdate epochUpdate(*this);
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  PW_TRY(checkStateInternal());
  PW_TRY(updateAvailable());
  mPeeked.reset();  // Reset the current block/index to the new head.
  if (offset > mAvailable) {
    PW_LOG_WARN(
        "ConsumerBase::resync: offset %zu exceeds available data %zu. "
        "Leaving "
        "read index unmodified",
        offset, mAvailable);
  } else if (offset < mAvailable) {
    PW_TRY(advanceReadIndex(mAvailable - offset, /*buf=*/std::nullopt));
    PW_TRY(checkStateInternal());
    mAvailable -= offset;
  }
  return pw::OkStatus();
}

pw::Result<size_t> ConsumerBase::size() {
  ScopedEpochUpdate epochUpdate(*this);
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  PW_TRY(checkStateInternal());
  PW_TRY(updateAvailable());
  return mAvailable;
}

pw::Result<bool> ConsumerBase::isOverwritable() {
  ScopedEpochUpdate epochUpdate(*this);
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  PW_TRY(checkStateInternal());
  return mDesc->isOverwritable;
}

pw::Status ConsumerBase::checkAvailable(size_t count) {
  if (count > capacity()) {
    PW_LOG_ERROR("ConsumerBase::checkAvailable: count %zu exceeds capacity %zu",
                 count, capacity());
    return pw::Status::OutOfRange();
  }
  if (count > mAvailable) {
    // Check if the producer has pushed new data.
    PW_TRY(updateAvailable());
    if (mDesc->isOverwritable &&
        mAvailable + mPendingWrite.value_or(0) > capacity()) {
      PW_TRY(handleOverwrite());
    }
    if (count > mAvailable) {
      return pw::Status::Unavailable();
    }
  }
  mAvailable -= count;
  return pw::OkStatus();
}

pw::Result<size_t> ConsumerBase::simulatedAdvance(
    SimulatedState &state, size_t count, std::optional<pw::ByteSpan> buf,
    bool stopOnNextBlock) {
  size_t totalAdvance = 0;
  while (totalAdvance < count) {
    uint32_t advance = count - totalAdvance;
    const auto *dataPtr =
        blockData(state.headBlock.header, kDataOffset) + state.blockIndex;
    bool toNextBlock =
        advanceContiguous(state.headBlock.baseIndex, state.headBlock.skipIndex,
                          kBlockCapacity, state.blockIndex, advance);
    if (buf) {
      std::memcpy(buf->data(), dataPtr, advance);
      *buf = buf->subspan(advance);
    }
    totalAdvance += advance;
    state.readIndex += advance;
    state.advanceOverReadIndex += advance;
    if (toNextBlock) {
      PW_TRY_ASSIGN(
          auto *nextBlock,
          blockFromOffset("ConsumerBase::simulatedAdvance", "nextBlock",
                          state.headBlock.nextBlockOffset));
      PW_TRY_ASSIGN(state.headBlock, loadBlockHeader(*nextBlock));
      state.correction = getIndexCorrection(
          state.readIndex, state.headBlock.baseIndex, kBlockCapacity);
      state.blockIndex = state.headBlock.baseIndex;
      if (stopOnNextBlock) {
        break;
      }
    } else {
      state.headBlock.readInBlock += advance;
    }
  }
  return totalAdvance;
}

pw::Result<size_t> ConsumerBase::advanceReadIndex(
    size_t count, std::optional<pw::ByteSpan> buf, bool stopOnNextBlock) {
  PW_TRY_ASSIGN(auto state, SimulatedState::create(*this));
  PW_TRY_ASSIGN(auto advanced,
                simulatedAdvance(state, count, buf, stopOnNextBlock));
  mHeadBlock = state.headBlock;
  ::chre::AtomicUint32Ref(mDesc->readIndex).store(state.readIndex);
  mDesc->indexCorrection = static_cast<int32_t>(state.correction);
  return advanced;
}

pw::Status ConsumerBase::handleOverwrite() {
  ScopedFlag scopedOverwrite(mInHandleOverwrite);
  if (mQueue->version < kVersionDoublyLinkedRecovery) {
    return syncAndReportDataLoss();
  }
  // Get a snapshot of the producer state we can start recovering from.
  PW_TRY_ASSIGN(auto syncState, getProducerSnapshot());
  // Cap the offset from the write index to half the current queue capacity.
  // This avoids fast-forwarding by such a small amount that the consumer gets
  // overwritten again quickly.
  auto offset = std::min(mOverwriteResetOffset, capacity() / 2);
  if (*mPendingWrite >= offset) {
    PW_LOG_DEBUG(
        "ConsumerBase::handleOverwrite: pending write larger than desired "
        "offset from producer, syncing (%zu >= %zu, capacity: %zu)",
        *mPendingWrite, offset, capacity());
    return syncAndReportDataLoss();
  } else if (mAvailable + *mPendingWrite <= offset) {
    PW_LOG_DEBUG(
        "ConsumerBase::handleOverwrite: consumer already fast-forwarded to a "
        "valid position, or a pending write was cancelled");
    return pw::OkStatus();
  }
  PW_TRY_ASSIGN(auto state, overwriteRewindFromSync(syncState, offset)
                                .or_else([this](pw::Status status) {
                                  return status.IsDataLoss()
                                             ? syncAndReportDataLoss()
                                             : status;
                                }));
  commitSimulatedState(state);
  return pw::Status::DataLoss();
}

pw::Status ConsumerBase::updateAvailable(bool log) {
  PW_TRY_ASSIGN(auto *producerDesc, getProducerDesc());
  if (mQueue->version >= kVersionPendingWrite) {
    mPendingWrite = getPendingWrite(*producerDesc);
  }
  auto writeIndex = ::chre::AtomicUint32Ref(producerDesc->writeIndex).load();
  auto readIndex = ::chre::AtomicUint32Ref(mDesc->readIndex).load();
  mAvailable = writeReadDiff(writeIndex, readIndex);
  if (log) {
    PW_LOG_DEBUG(
        "ConsumerBase::updateAvailable: writeIndex %u, readIndex %u, "
        "pendingWrite: %d",
        writeIndex, readIndex,
        mPendingWrite ? static_cast<int>(*mPendingWrite) : -1);
  }
  return pw::OkStatus();
}

pw::Result<ConsumerBase::SimulatedState> ConsumerBase::overwriteRewindFromSync(
    const SimulatedState &syncState, size_t offset) {
  auto state = syncState;
  auto recoverySnapshot = state;
  // Use advanceOverReadIndex to track the diff between the simulated and actual
  // read index.
  state.advanceOverReadIndex = mAvailable;
  // Determine how much data we can afford to preserve, targeting offset and
  // limited by mAvailable and the amount of data pending write.
  offset = std::min({mAvailable, capacity() - *mPendingWrite, offset});
  size_t rewound = 0;
  while (rewound < offset) {
    // Rewind as much as possible within the current block.
    auto rewindInBlock = std::min(static_cast<uint32_t>(offset - rewound),
                                  state.headBlock.readInBlock);
    if (mAvailable + *mPendingWrite - state.advanceOverReadIndex >=
        capacity() - rewindInBlock) {
      // The producer is catching up, abandon the rewind and sync to the
      // original producer position.
      return syncState;
    }
    state.readIndex = writeReadDiff(state.readIndex, rewindInBlock);
    state.blockIndex = (state.readIndex + state.correction) % kBlockCapacity;
    state.headBlock.readInBlock -= rewindInBlock;
    state.advanceOverReadIndex -= rewindInBlock;
    PW_TRY(updateRecoverySnapshot(recoverySnapshot, state));
    rewound += rewindInBlock;
    if (rewound == offset) {
      break;
    }
    // Attempt to move into the previous block.
    PW_TRY_ASSIGN(
        auto *prevBlockPtr,
        blockFromOffset("ConsumerBase::overwriteRewindFromSync", "prevBlock",
                        state.headBlock.prevBlockOffset));
    auto epoch = ::chre::AtomicUint32Ref(mQueue->blockListEpoch).load();
    PW_TRY_ASSIGN(auto prevBlock, loadBlockHeader(*prevBlockPtr));
    PW_TRY(updateAvailable());
    if (epoch != mUpdatedEpoch &&
        mAvailable + *mPendingWrite - state.advanceOverReadIndex >
            capacity() - kBlockCapacity) {
      // The epoch has changed and the producer could possibly have modified the
      // header for the previous block. We cannot make any decisions based on
      // it.
      return syncState;
    }
    // Update the state to the previous block, determining the position of the
    // read index within the block.
    prevBlock.readInBlock =
        prevBlock.skipIndex >= kBlockCapacity
            ? kBlockCapacity
            : ringDiffOrZero(prevBlock.skipIndex, prevBlock.baseIndex,
                             kBlockCapacity);
    state.correction = getIndexCorrection(
        writeReadDiff(state.readIndex, prevBlock.readInBlock),
        prevBlock.baseIndex, kBlockCapacity);
    state.headBlock = prevBlock;
  }
  return recoverySnapshot;
}

pw::Status ConsumerBase::updateRecoverySnapshot(SimulatedState &snapshot,
                                                const SimulatedState &current) {
  snapshot = current;
  return pw::OkStatus();
}

pw::Result<ConsumerBase::SimulatedState> ConsumerBase::getProducerSnapshot() {
  SimulatedState state;
  PW_TRY_ASSIGN(auto *producerDesc, getProducerDesc());
  uint32_t epoch = getProducerDescEpoch(*producerDesc);
  while (true) {
    PW_TRY_ASSIGN(
        auto *tailBlock,
        blockFromOffset("ConsumerBase::getProducerSnapshot", "tailBlock",
                        producerDesc->tailBlockOffsetBytes));
    PW_TRY_ASSIGN(
        state.headBlock,
        loadBlockHeader(*tailBlock).or_else([this](pw::Status status) {
          if (status.IsDataLoss()) {
            disableAndNotify();
            return pw::Status::Internal();
          }
          return status;
        }));
    // Update mAvailable and mPendingWrite (if appropriate) while we already
    // have the producer descriptor loaded.
    if (mQueue->version >= kVersionPendingWrite) {
      mPendingWrite = getPendingWrite(*producerDesc);
    }
    state.readIndex = ::chre::AtomicUint32Ref(producerDesc->writeIndex).load();
    state.correction =
        ::chre::AtomicUint32Ref(producerDesc->indexCorrection).load();
    mAvailable = writeReadDiff(state.readIndex, mDesc->readIndex);
    PW_TRY_ASSIGN(auto *tmpProducerDesc, getProducerDesc());
    auto tmpEpoch = getProducerDescEpoch(*tmpProducerDesc);
    if (tmpProducerDesc == producerDesc &&
        (mQueue->version < kVersionPendingWrite ||
         (tmpEpoch == epoch && epoch % 2 == 0))) {
      break;
    }
    producerDesc = tmpProducerDesc;
    epoch = tmpEpoch;
  }
  state.blockIndex = (state.readIndex + state.correction) % kBlockCapacity;
  if (state.blockIndex != state.headBlock.baseIndex) {
    // If the block index is not the same as the base index, then we need to
    // calculate how far into the block we have synced to.
    state.headBlock.readInBlock =
        ringDiff(state.blockIndex, state.headBlock.baseIndex, kBlockCapacity);
  }
  return state;
}

void ConsumerBase::commitSimulatedState(const SimulatedState &state) {
  mHeadBlock = state.headBlock;
  ::chre::AtomicUint32Ref(mDesc->readIndex).store(state.readIndex);
  mDesc->indexCorrection = static_cast<int32_t>(state.correction);
  mPeeked.reset();
  mAvailable = 0;  // Force updateAvailable() on the next peek()/pop().
  if (mQueue->version >= kVersionPendingWrite) {
    mPendingWrite = 0;
  }
}

pw::Status ConsumerBase::syncToProducer() {
  PW_TRY_ASSIGN(auto state, getProducerSnapshot());
  commitSimulatedState(state);
  PW_LOG_DEBUG("ConsumerBase::syncToProducer: Synced to %u", mDesc->readIndex);
  return pw::OkStatus();
}

pw::Status ConsumerBase::updateBlockHeaderData(BlockHeaderData &data,
                                               uint32_t blockIndex,
                                               uint32_t advanceOverReadIndex) {
  PW_TRY_ASSIGN(auto newData, loadBlockHeader(*data.header));
  // A previous pass through this method indicated that we should ignore any
  // future updates to the block header.
  if (data.rejectUpdate) {
    return pw::OkStatus();
  }
  newData.readInBlock = data.readInBlock;
  auto effectiveReadIndex =
      ::chre::AtomicUint32Ref(mDesc->readIndex).load() + advanceOverReadIndex;
  auto effectiveSkipIndex =
      data.skipIndex > kBlockCapacity ? kBlockCapacity : data.skipIndex;
  auto newEffectiveSkipIndex =
      newData.skipIndex > kBlockCapacity ? kBlockCapacity : newData.skipIndex;
  if (effectiveSkipIndex == newEffectiveSkipIndex &&
      data.baseIndex == newData.baseIndex) {
    // The following condition catches this specific case: this consumer was
    // up-to-date with the producer at the base of a block, after which the
    // producer skipped. The consumer did not load the header again until
    // after the producer had made it all the way around the queue, returning
    // to the same block and clearing the skip index. Now the skip and base
    // indices match, but the next block is new. So we infer that the consumer
    // should skip immediately to the new next block.
    if (data.nextBlockOffset != newData.nextBlockOffset &&
        blockIndex == data.baseIndex && data.skipIndex == kBlockCapacity &&
        newData.skipIndex == kBlockCapacity &&
        // Check that an expansion has occurred, guarding against a case where
        // shrinking the queue at the block boundary changed the
        // nextBlockOffset.
        newData.blockCount > data.blockCount) {
      data.skipIndex = newData.baseIndex;
      data.nextBlockOffset = newData.nextBlockOffset;
      data.rejectUpdate = true;
    } else {
      // The relevant data for navigating from this block have not changed.
      // Store the new data and return.
      data = newData;
    }
  } else if (data.baseIndex != newData.baseIndex) {
    if (data.skipIndex >= kBlockCapacity) {
      // The base index has changed, but our original state didn't capture the
      // skip index. Infer the skip index from the new base index and continue
      // to the new next block.
      data.skipIndex = newData.baseIndex;
      data.nextBlockOffset = newData.nextBlockOffset;
      data.rejectUpdate = true;
    } else {
      // The base index has changed while we are in the block, which may only
      // happen when the producer enters a block. Only consumers following after
      // the producer should follow the updated base index, so ignore the new
      // data.
    }
  } else if (data.skipIndex < kBlockCapacity) {
    // This catches the case that we captured the original skip index in our
    // block, but the producer has wrapped back around to the block, reset the
    // base index (which must have been our skip index), and skipped again.
    // Follow the original skip path.
  } else if (blockIndex != newData.skipIndex) {
    auto newSkipIndexDiff =
        ringDiff(newData.skipIndex, blockIndex, kBlockCapacity);
    if (data.readInBlock + newSkipIndexDiff >= kBlockCapacity) {
      // The skip index is behind our current block index, so we're intended to
      // move forward using the previous state.
    } else {
      // The skip index is ahead of our current block index, so we're intended
      // to move forward using the new state.
      data = newData;
    }
  } else {
    // The skip index is equal to our current block index. This is an ambiguous
    // case as consumer state is insufficient to distinguish between a consumer
    // following right behind the producer and a consumer a full queue's length
    // behind. However, if the current read index (including the advance from
    // peek) is equal to the stored write index in the block header, it
    // indicates we should follow the producer over the skip index.
    if (newData.writeIndexOnSkip == effectiveReadIndex) {
      data = newData;
    } else {
      data.rejectUpdate = true;
    }
  }
  return pw::OkStatus();
}

pw::Result<ConsumerBase::BlockHeaderData> ConsumerBase::loadBlockHeader(
    BlockHeader &header) {
  BlockHeaderData data;
  uint32_t epoch = mUpdatedEpoch;
  do {
    data = makeBlockHeaderData(header, epoch);
    mUpdatedEpoch = epoch;
    epoch = ::chre::AtomicUint32Ref(mQueue->blockListEpoch).load();
  } while ((epoch != mUpdatedEpoch) || (epoch % 2 != 0));
  bool baseIndexValid = (data.baseIndex <= kBlockCapacity - kMinIncrement) &&
                        (data.baseIndex % kMinIncrement == 0);
  bool skipIndexValid = (data.skipIndex <= kBlockCapacity &&
                         data.skipIndex % kMinIncrement == 0) ||
                        (data.skipIndex == kBlockCapacity + 1);
  if (!baseIndexValid || !skipIndexValid) {
    PW_LOG_ERROR(
        "ConsumerBase::loadBlockHeader: Invalid indices: baseIndex=%" PRIu32
        ", skipIndex=%" PRIu32 ", kBlockCapacity=%" PRIu32
        ", kMinIncrement=%zu",
        data.baseIndex, data.skipIndex, kBlockCapacity, kMinIncrement);
    if (mInHandleOverwrite) {
      return pw::Status::DataLoss();
    }
    PW_TRY(checkStateInternal());
    disableAndNotify();
    return pw::Status::Internal();
  }
  return data;
}

ConsumerBase::BlockHeaderData ConsumerBase::makeBlockHeaderData(
    BlockHeader &header, uint32_t epoch) {
  return {.header = &header,
          .nextBlockOffset =
              ::chre::AtomicUint32Ref(header.nextBlockOffsetBytes).load(),
          .prevBlockOffset = getPrevBlockOffsetBytes(header),
          .writeIndexOnSkip = getWriteIndexOnSkip(header),
          .baseIndex = ::chre::AtomicUint32Ref(header.baseIndex).load(),
          .skipIndex = ::chre::AtomicUint32Ref(header.skipIndex).load(),
          .blockCount = static_cast<uint16_t>(blockCountForEpoch(epoch))};
}

pw::Result<ProducerDesc *> ConsumerBase::getProducerDesc() {
  auto producerDescOffset =
      ::chre::AtomicUint32Ref(mQueue->sourceMetadataOffsetBytes).load();
  PW_TRY_ASSIGN(
      ProducerDesc * producerDesc,
      fromOffset<ProducerDesc>(mRegion, producerDescOffset,
                               "ConsumerBase::getProducerDesc", "producerDesc",
                               kBlockLayout, /*allowNull=*/true)
          .or_else([this](pw::Status) { disableAndNotify(); }));
  if (!producerDesc) {
    // The producer unset the descriptor offset, the queue is closed.
    PW_LOG_ERROR("ConsumerBase::getProducerDesc: Producer gone");
    return pw::Status::Aborted();
  }
  return producerDesc;
}

size_t ConsumerBase::capacity(std::optional<uint32_t> epoch) {
  return kBlockCapacity * blockCountForEpoch(epoch.value_or(mUpdatedEpoch));
}

void ConsumerBase::disableAndNotify() {
  mActive = false;
  ::chre::AtomicUint32Ref(mDesc->sinkFlags)
      .store(static_cast<uint32_t>(ConsumerFlags::kFinished));
  notifyProducer();
}

void ConsumerBase::notifyProducer(bool waking) {
  notify(*reinterpret_cast<IdOrNotifyFn *>(&mQueue->sourceId), mRemoteNotifyFn,
         waking);
}

void ConsumerBase::clearFlags() {
  auto counter = getFlagsCounter(mCurrentFlags);
  ::chre::AtomicUint32Ref(mDesc->sinkFlags)
      .store(static_cast<uint32_t>(ConsumerFlags::kFlagsCleared) | counter);
  mCurrentFlags = static_cast<uint32_t>(ProducerFlags::kNone) | counter;
}

pw::Status ConsumerBase::reloadFlagsInFastForward() {
  auto latestFlags = ::chre::AtomicUint32Ref(mDesc->sourceFlags).load();
  if (getProducerFlags(latestFlags) != internal::ProducerFlags::kOverwrite) {
    // We've encountered a different exceptional state. Return now so the next
    // API call can handle the new flags.
    clearFlags();
    return pw::Status::DataLoss();
  }
  mCurrentFlags = latestFlags;
  return pw::OkStatus();
}

void logOffsetError(const char *methodName, const char *variableName) {
  PW_LOG_ERROR("%s: %s is nullptr", methodName, variableName);
}

}  // namespace internal

namespace {

/**
 * @return pre-data padding bytes required after header to align data to
 *     elementAlignment.
 */
constexpr size_t getVariableElementPreDataPadding(size_t blockOffset,
                                                 size_t elementAlignment) {
  size_t headerEnd = blockOffset + sizeof(internal::VariableElementHeader);
  return internal::alignTo(headerEnd, elementAlignment) - headerEnd;
}

/** @return total slot size (header + pre-padding + payload + post-padding). */
constexpr size_t getVariableElementTotalSize(size_t blockOffset,
                                             size_t payloadSize,
                                             size_t elementAlignment) {
  size_t headerEnd = blockOffset + sizeof(internal::VariableElementHeader);
  size_t dataStart = internal::alignTo(headerEnd, elementAlignment);
  size_t dataEnd = dataStart + payloadSize;
  return internal::alignTo(dataEnd, alignof(internal::VariableElementHeader)) -
         blockOffset;
}

}  // namespace

void DataNotifier::onWrite(internal::ProducerBase &producer) {
  // Only notify consumers that are in a good state to read (i.e. either no
  // flags or ProducerFlags::kBlocking).
  uint16_t excludeMask =
      ~(static_cast<uint16_t>(internal::ProducerFlags::kBlocking));
  uint32_t tail = ::chre::AtomicUint32Ref(producer.mDesc->writeIndex).load();
  producer.forAllConsumers(
      excludeMask,
      [&](internal::ConsumerNode &node, uint32_t /*producerFlags*/,
          uint32_t tail) {
        ::chre::AtomicUint32Ref(node.writesSinceLastNotify).fetch_increment();
        switch (node.policy.notification) {
          case NotificationPolicy::kNever:
            break;
          case NotificationPolicy::kOpportunistic:
            notifyIfAtWatermark(tail, node, /*waking=*/false);
            break;
          case NotificationPolicy::kHighWaterMark:
            notifyIfAtWatermark(tail, node, /*waking=*/true);
            break;
          case NotificationPolicy::kStreaming:
            producer.notifyConsumer(node);
            break;
          case NotificationPolicy::kPeriodic: {
            if (!supportsPeriodic()) {
              producer.notifyConsumer(node);
            }
            break;
          }
          default:
            // Invalid policy. Ignore.
            break;
        }
      },
      tail);
}

void DataNotifier::notifyIfAtWatermark(uint32_t writeIndex,
                                       internal::ConsumerNode &consumer,
                                       bool waking) {
  // Calculate the threshold in bytes from the policy data and queue
  // configuration.
  auto &producer = *consumer.producer;
  uint32_t threshold = consumer.policy.data;
  if (producer.mQueue->elementConfig.getTag() ==
      internal::ElementConfig::Tag::fixedSize) {
    threshold *= producer.mQueue->elementConfig
                     .get<internal::ElementConfig::Tag::fixedSize>()
                     .elementSizeBytes;
  }
  if (internal::writeReadDiff(
          writeIndex,
          ::chre::AtomicUint32Ref(consumer.desc->readIndex).load()) >=
      threshold) {
    producer.notifyConsumer(consumer, waking);
  }
}

pw::Result<VariableDataProducer> VariableDataProducer::createLocal(
    AllocatorRegion region, size_t blockCapacity, size_t maxBlockCount,
    size_t minBlockCount, DataNotifier &dataNotifier,
    LocalNotifyArgs notifyArgs, MemoryAccess *memAccess,
    pw::Allocator *localAllocator, size_t elementAlignment) {
  ScopedMemoryAccess memAccessScope(memAccess);
  if (!notifyArgs.fn) {
    PW_LOG_ERROR(
        "VariableDataProducer::createLocal: Invalid notifyArgs or queue");
    return pw::Status::InvalidArgument();
  }
  PW_TRY_ASSIGN(internal::Queue * queuePtr,
                Base::initQueue(region, blockCapacity, /*elementSize=*/0,
                                elementAlignment,
                                {.localNotify = notifyArgs}, /*local=*/true));
  VariableDataProducer producer(region, *queuePtr, blockCapacity, maxBlockCount,
                                minBlockCount, dataNotifier,
                                /*remoteNotifyFn=*/{}, memAccess,
                                localAllocator, elementAlignment);
  PW_TRY(producer.initialize(internal::initVariableDataBlock));
  return producer;
}

pw::Result<VariableDataProducer> VariableDataProducer::createRemote(
    AllocatorRegion region, size_t blockCapacity, size_t maxBlockCount,
    size_t minBlockCount, DataNotifier &dataNotifier,
    RemoteNotifyArgs notifyArgs, MemoryAccess *memAccess,
    pw::Allocator *localAllocator, size_t elementAlignment) {
  ScopedMemoryAccess memAccessScope(memAccess);
  if (!notifyArgs.fn) {
    PW_LOG_ERROR(
        "VariableDataProducer::createRemote: Invalid notifyArgs or queue");
    return pw::Status::InvalidArgument();
  }
  PW_TRY_ASSIGN(internal::Queue * queuePtr,
                Base::initQueue(region, blockCapacity, /*elementSize=*/0,
                                elementAlignment,
                                {.remoteId = notifyArgs.id}, /*local=*/false));
  VariableDataProducer producer(
      region, *queuePtr, blockCapacity, maxBlockCount, minBlockCount,
      dataNotifier, std::move(notifyArgs.fn), memAccess, localAllocator,
      elementAlignment);
  PW_TRY(producer.initialize(internal::initVariableDataBlock));
  return producer;
}

VariableDataProducer::VariableDataProducer(
    const AllocatorRegion &region, internal::Queue &queue, size_t blockCapacity,
    size_t maxBlockCount, size_t minBlockCount, DataNotifier &dataNotifier,
    RemoteNotifyFn remoteNotifyFn, MemoryAccess *memAccess,
    pw::Allocator *localAllocator, size_t elementAlignment)
    : ProducerBase(
          region, queue,
          internal::variableDataBlockLayout(blockCapacity, elementAlignment),
          internal::variableDataBlockCapacity(blockCapacity, elementAlignment),
          internal::getVariableDataOffset(elementAlignment),
          std::max<size_t>(sizeof(internal::VariableElementHeader),
                           elementAlignment),
          maxBlockCount, minBlockCount,
          dataNotifier, std::move(remoteNotifyFn), memAccess, localAllocator),
      kElementAlignment(elementAlignment) {}

pw::Result<pw::ByteSpan> VariableDataProducer::reserve(size_t count) {
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  if (mCurrentHdrPtr) {
    // We are extending an existing reservation.
    auto blockIndex = (mWriteIndex + mIndexCorrection) % kBlockCapacity;
    auto prePadding =
        getVariableElementPreDataPadding(blockIndex, kElementAlignment);
    auto currentPayload =
        mReserved - sizeof(internal::VariableElementHeader) - prePadding;
    auto newPayload = currentPayload + count;
    auto totalSize =
        getVariableElementTotalSize(blockIndex, newPayload,
                                    kElementAlignment) -
        mReserved;
    ScopedPendingWrite pendingWrite(*this, totalSize);
    PW_TRY_ASSIGN(auto size, checkAvailable(totalSize, /*allOrNothing=*/true));
    PW_ASSERT(size == totalSize);
    PW_TRY_ASSIGN(auto reservation, reserveNoCheck(count));
    finalizeReservation(totalSize, reservation.size());
    mCurrentHdrPtr->sizeBytes += reservation.size();
    return reservation;
  }
  // Reserve space for the element size and data. Include alignment padding in
  // the available space check to ensure that commit() will be able to advance
  // the write index over that space.
  auto blockIndex = (mWriteIndex + mIndexCorrection) % kBlockCapacity;
  auto prePadding =
      getVariableElementPreDataPadding(blockIndex, kElementAlignment);
  auto baseSize =
      count + sizeof(internal::VariableElementHeader) + prePadding;
  auto totalSize =
      getVariableElementTotalSize(blockIndex, count, kElementAlignment);
  ScopedPendingWrite pendingWrite(*this, totalSize);
  PW_TRY_ASSIGN(auto size, checkAvailable(totalSize, /*allOrNothing=*/true));
  PW_ASSERT(size == totalSize);
  PW_TRY_ASSIGN(auto reservation, reserveNoCheck(baseSize));
  PW_ASSERT(reservation.size() >=
            sizeof(internal::VariableElementHeader) + prePadding);
  mCurrentHdrPtr =
      reinterpret_cast<internal::VariableElementHeader *>(reservation.data());
  reservation = reservation.subspan(
      sizeof(internal::VariableElementHeader) + prePadding);
  if (reservation.empty()) {
    // If the reservation was at the end of a contiguous chunk, retrieve the
    // next contiguous chunk.
    PW_TRY_ASSIGN(reservation, reserveNoCheck(count));
  }
  finalizeReservation(
      totalSize, reservation.size() +
                     sizeof(internal::VariableElementHeader) + prePadding);
  mCurrentHdrPtr->sizeBytes = reservation.size();
  return reservation;
}

pw::Status VariableDataProducer::truncate(size_t size) {
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  if (!mCurrentHdrPtr) {
    PW_LOG_ERROR("VariableDataProducer::truncate: No active reservation");
    return pw::Status::FailedPrecondition();
  }
  if (size > 0) {
    auto blockIndex = (mWriteIndex + mIndexCorrection) % kBlockCapacity;
    auto prePadding =
        getVariableElementPreDataPadding(blockIndex, kElementAlignment);
    PW_TRY(Base::truncate(size + sizeof(internal::VariableElementHeader) +
                          prePadding));
    // Store the new size. The memory address of the element size has not
    // changed.
    mCurrentHdrPtr->sizeBytes = size;
  } else {
    // The user is discarding the reservation. Clear mCurrentHdrPtr as well.
    PW_TRY(Base::truncate(0));
    mCurrentHdrPtr = nullptr;
  }
  return pw::OkStatus();
}

pw::Status VariableDataProducer::commit() {
  if (!mCurrentHdrPtr) {
    PW_LOG_ERROR("VariableDataProducer::commit: No active reservation");
    return pw::Status::FailedPrecondition();
  }
  mCurrentHdrPtr = nullptr;

  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  PW_TRY(updateFirstElementIndex());  // Enable consumers to seek to an element.
  // Commit the entire reservation. Notifies consumers as required. Round up the
  // reservation size to the header alignment. This should always be possible as
  // the reservation is header aligned and the block capacity is a multiple of
  // the header size.
  auto totalSize =
      internal::alignTo(mReserved, alignof(internal::VariableElementHeader));
  if (totalSize > mReserved) {
    PW_TRY(Base::reserve(totalSize - mReserved).status());
    // This must succeed as reserve() would have ensured that this space was
    // available.
    PW_ASSERT(mReserved == totalSize);
  }
  PW_TRY(Base::commit(mReserved));
  PW_ASSERT(mReserved == 0);
  return pw::OkStatus();
}

pw::Status VariableDataProducer::push(pw::ConstByteSpan element) {
  if (mReserved) {
    PW_LOG_ERROR(
        "VariableDataProducer::push: Can't push with active reservation");
    return pw::Status::FailedPrecondition();
  }

  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  auto blockIndex = (mWriteIndex + mIndexCorrection) % kBlockCapacity;
  // Calculate the total size of the element and header, rounding up to align
  // the next header.
  const auto kTotalSize = getVariableElementTotalSize(
      blockIndex, element.size(), kElementAlignment);
  const auto kPrePadding =
      getVariableElementPreDataPadding(blockIndex, kElementAlignment);
  ScopedPendingWrite pendingWrite(*this, kTotalSize);
  PW_TRY(checkAvailable(kTotalSize, /*allOrNothing=*/true));
  PW_TRY(updateFirstElementIndex());  // Enable consumers to seek to an element.
  internal::VariableElementHeader hdr{.sizeBytes =
                                          static_cast<int32_t>(element.size())};
  // Copy the header and element into the queue, then advance the write index
  // over both along with any alignment padding at the end.
  uint32_t writeIndex = mWriteIndex;
  uint32_t correction = mIndexCorrection;
  PW_TRY(advanceBlockIndexWithData(mCurrBlock, mCurrBlockIndex, &correction,
                                   sizeof(hdr), pw::as_bytes(pw::span(&hdr, 1)),
                                   /*doOneTimeTransitionOps=*/true,
                                   &writeIndex));
  if (kPrePadding > 0) {
    PW_TRY(advanceBlockIndexWithData(mCurrBlock, mCurrBlockIndex, &correction,
                                     kPrePadding, /*data=*/std::nullopt,
                                     /*doOneTimeTransitionOps=*/true,
                                     &writeIndex));
  }
  PW_TRY(advanceBlockIndexWithData(
      mCurrBlock, mCurrBlockIndex, &correction, element.size(), element,
      /*doOneTimeTransitionOps=*/true, &writeIndex));
  const auto kPostPadding =
      kTotalSize - element.size() - sizeof(hdr) - kPrePadding;
  if (kPostPadding > 0) {
    PW_TRY(advanceBlockIndexWithData(mCurrBlock, mCurrBlockIndex, &correction,
                                     kPostPadding, /*data=*/std::nullopt,
                                     /*doOneTimeTransitionOps=*/true,
                                     &writeIndex));
  }
  PW_TRY(updateWriteIndex(mCurrBlock, writeIndex, correction));
  // Notify consumers as required.
  mDataNotifier->onWrite(*this);
  PW_ASSERT(mReserved == 0);
  return pw::OkStatus();
}

pw::Status VariableDataProducer::updateFirstElementIndex() {
  auto *tailBlock = reinterpret_cast<internal::VariableDataBlockHeader *>(
      mTailBlock->blockHeader);
  if (::chre::AtomicUint32Ref(tailBlock->firstElementIndex).load() ==
      kBlockCapacity) {
    // Only set the first element index if this is the first variable size
    // element to be written into this block (on this pass through the block).
    ::chre::AtomicUint32Ref(tailBlock->firstElementIndex)
        .store(getTailBlockIndex());
  }
  return pw::OkStatus();
}

pw::Status VariableDataProducer::enterNextBlock(
    internal::ShadowBlockNode *&block, uint32_t *correction, uint32_t &index,
    bool doOneTimeTransitionOps, const uint32_t *writeIndex) {
  PW_TRY(Base::enterNextBlock(block, correction, index, doOneTimeTransitionOps,
                              writeIndex));
  auto *varDataBlock =
      reinterpret_cast<internal::VariableDataBlockHeader *>(block->blockHeader);
  if (doOneTimeTransitionOps) {
    ::chre::AtomicUint32Ref(varDataBlock->firstElementIndex)
        .store(kBlockCapacity);
  }
  return pw::OkStatus();
}

pw::Result<VariableDataConsumer::VariableDataConsumerArgs>
VariableDataConsumer::checkArgs(const Region &region, const Region *descRegion,
                                uint32_t queueOffset, uint32_t descOffset) {
  PW_TRY_ASSIGN(
      auto queueAndDesc,
      ConsumerBase::checkArgs(region, descRegion, queueOffset, descOffset));
  if (queueAndDesc.first->elementConfig.getTag() !=
      internal::ElementConfig::Tag::variableSize) {
    PW_LOG_ERROR(
        "VariableDataConsumer::checkArgs: Unexpected queue config. Must be "
        "variable size.");
    return pw::Status::FailedPrecondition();
  }
  const auto &config = queueAndDesc.first->elementConfig
                           .get<internal::ElementConfig::Tag::variableSize>();
  return VariableDataConsumerArgs{
      .queue = queueAndDesc.first,
      .desc = queueAndDesc.second,
      .elementAlignment = config.elementAlignmentBytes,
  };
}

pw::Result<VariableDataConsumer> VariableDataConsumer::createLocal(
    Region region, uint32_t queueOffset, uint32_t descOffset,
    LocalNotifyArgs notifyArgs, MemoryAccess *memAccess,
    std::optional<size_t> overwriteResetOffset) {
  if (!notifyArgs.fn) {
    PW_LOG_ERROR(
        "VariableDataConsumer::createLocal: Received null notify function");
    return pw::Status::InvalidArgument();
  }
  ScopedMemoryAccess memAccessScope(memAccess);
  PW_TRY_ASSIGN(auto args, checkArgs(region, /*descRegion=*/nullptr,
                                     queueOffset, descOffset));
  VariableDataConsumer consumer(region, *args.queue, *args.desc,
                                args.elementAlignment, /*remoteNotifyFn=*/{},
                                memAccess);
  PW_TRY(
      consumer.initialize({.localNotify = notifyArgs}, overwriteResetOffset));
  return consumer;
}

pw::Result<VariableDataConsumer> VariableDataConsumer::createRemote(
    Region region, std::optional<Region> descRegion, uint32_t queueOffset,
    uint32_t descOffset, RemoteNotifyArgs notifyArgs, MemoryAccess *memAccess,
    std::optional<size_t> overwriteResetOffset) {
  if (!notifyArgs.fn) {
    PW_LOG_ERROR(
        "VariableDataConsumer::createRemote: Received null notify function");
    return pw::Status::InvalidArgument();
  }
  ScopedMemoryAccess memAccessScope(memAccess);
  auto *descRegionPtr = descRegion ? &*descRegion : nullptr;
  PW_TRY_ASSIGN(auto args,
                checkArgs(region, descRegionPtr, queueOffset, descOffset));
  VariableDataConsumer consumer(region, *args.queue, *args.desc,
                                args.elementAlignment, std::move(notifyArgs.fn),
                                memAccess);
  PW_TRY(
      consumer.initialize({.remoteId = notifyArgs.id}, overwriteResetOffset));
  return consumer;
}

VariableDataConsumer::VariableDataConsumer(const Region &region,
                                           internal::Queue &queue,
                                           internal::ConsumerDesc &desc,
                                           size_t elementAlignment,
                                           RemoteNotifyFn remoteNotifyFn,
                                           MemoryAccess *memAccess)
    : ConsumerBase(
          region, queue, desc,
          internal::variableDataBlockLayout(0, elementAlignment),
          internal::getVariableDataOffset(elementAlignment),
          std::max<size_t>(sizeof(internal::VariableElementHeader),
                           elementAlignment),
          std::move(remoteNotifyFn), memAccess),
      kElementAlignment(elementAlignment) {}

pw::Result<size_t> VariableDataConsumer::getHeadSizeInternal() {
  if (mCurrentHdr) {
    return mCurrentHdr->sizeBytes;
  }
  PW_TRY(checkStateInternal());
  internal::VariableElementHeader hdr;
  auto blockIndex =
      (mDesc->readIndex + mDesc->indexCorrection) % kBlockCapacity;
  PW_TRY(Base::popNoNotify(pw::as_writable_bytes(pw::span(&hdr, 1))));
  auto prePadding =
      getVariableElementPreDataPadding(blockIndex, kElementAlignment);
  if (prePadding > 0) {
    PW_TRY(Base::releaseNoNotify(prePadding));
  }
  mCurrentHdr = hdr;
  return mCurrentHdr->sizeBytes;
}

pw::Result<pw::ConstByteSpan> VariableDataConsumer::peek() {
  ScopedEpochUpdate epochUpdate(*this);
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  PW_TRY(checkStateInternal());
  PW_TRY(maybeLoadCurrHeader());
  auto peeked = mPeeked ? *mPeeked : 0;
  // Peek from the remaining bytes of the current head element.
  return Base::peek(mCurrentHdr->sizeBytes - peeked);
}

pw::Result<size_t> VariableDataConsumer::getReadableCount(
    std::optional<size_t> ceiling) {
  size_t limit =
      ceiling.value_or(capacity() / sizeof(internal::VariableElementHeader));
  if (limit == 0) {
    return 0;
  }
  ScopedEpochUpdate epochUpdate(*this);
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  PW_TRY(checkStateInternal());
  PW_TRY(updateAvailable());
  // Initialize simulated state.
  PW_TRY_ASSIGN(auto state, SimulatedState::create(*this));
  size_t count = 0;

  // Handle the head element if its size has been read or it is being peeked.
  if (mCurrentHdr) {
    if (++count == limit) {
      return count;
    }
    PW_TRY(skipElementData(*mCurrentHdr, state));
  }

  // Iterate through each element until we run out of available data or hit the
  // ceiling.
  while (state.advanceOverReadIndex < mAvailable) {
    PW_ASSERT(state.advanceOverReadIndex +
                  sizeof(internal::VariableElementHeader) <=
              mAvailable);
    if (++count == limit) {
      return count;
    }
    PW_TRY_ASSIGN(auto hdr, getElementHeader(state));
    PW_TRY(skipElementData(hdr, state));
  }
  return count;
}

pw::Status VariableDataConsumer::releaseNoNotify() {
  PW_TRY(maybeLoadCurrHeader());
  // Get the total payload size including alignment adjustment. The element
  // starts aligned at least to the VariableElementHeader alignment, so just
  // round up the size.
  auto totalSize = internal::alignTo(mCurrentHdr->sizeBytes,
                                     alignof(internal::VariableElementHeader));
  PW_TRY(Base::releaseNoNotify(totalSize));
  mCurrentHdr.reset();
  return pw::OkStatus();
}

pw::Status VariableDataConsumer::pop(pw::ByteSpan &buffer) {
  ScopedEpochUpdate epochUpdate(*this);
  ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
  PW_TRY(checkStateInternal());
  PW_TRY_ASSIGN(auto size, getHeadSizeInternal());
  if (buffer.size() < size) {
    PW_LOG_ERROR(
        "VariableDataConsumer::pop: Buffer size %zu is smaller than "
        "element size %zu",
        buffer.size(), size);
    return pw::Status::InvalidArgument();
  }
  buffer = buffer.subspan(0, size);
  PW_TRY(Base::popNoNotify(buffer));
  // Move the read index to the start of the next element, notifying the
  // producer if required.
  constexpr size_t kAlignment = alignof(internal::VariableElementHeader);
  auto offset = size & (kAlignment - 1);
  auto adjustment = offset ? kAlignment - offset : 0;
  PW_TRY(Base::releaseNoNotify(adjustment));
  mCurrentHdr.reset();
  return pw::OkStatus();
}

pw::Status VariableDataConsumer::resyncInternal(size_t offset) {
  mCurrentHdr.reset();
  PW_TRY(checkStateInternal());
  PW_TRY(updateAvailable());
  if (offset > mAvailable) {
    PW_LOG_WARN(
        "VariableDataConsumer::resync: offset %zu exceeds available data %zu. "
        "Leaving read index unmodified",
        offset, mAvailable);
  }
  // Fast-forward through elements until the offset is reached.
  while (mAvailable > offset) {
    PW_TRY(releaseNoNotify());
  }
  return checkStateInternal();
}

pw::Status VariableDataConsumer::maybeLoadCurrHeader() {
  return mCurrentHdr ? pw::OkStatus() : getHeadSizeInternal().status();
}

pw::Result<internal::VariableElementHeader>
VariableDataConsumer::getElementHeader(SimulatedState &state) {
  internal::VariableElementHeader hdr;
  auto dataAlignPadding =
      getVariableElementPreDataPadding(state.blockIndex, kElementAlignment);
  PW_TRY_ASSIGN(auto advance,
                simulatedAdvance(state, sizeof(hdr),
                                 pw::as_writable_bytes(pw::span(&hdr, 1))));
  if (advance != sizeof(hdr)) {
    PW_TRY(checkStateInternal());
    PW_ASSERT(advance == sizeof(hdr));
  }
  if (dataAlignPadding > 0) {
    PW_TRY_ASSIGN(advance, simulatedAdvance(state, dataAlignPadding));
    if (advance != dataAlignPadding) {
      PW_TRY(checkStateInternal());
      PW_ASSERT(advance == dataAlignPadding);
    }
  }
  return hdr;
}

pw::Status VariableDataConsumer::skipElementData(
    const internal::VariableElementHeader &hdr, SimulatedState &state) {
  auto totalSize = internal::alignTo(hdr.sizeBytes,
                                     alignof(internal::VariableElementHeader));
  PW_TRY_ASSIGN(auto advance, simulatedAdvance(state, totalSize));
  if (advance != totalSize) {
    PW_TRY(checkStateInternal());
    PW_ASSERT(advance == totalSize);
  }
  return pw::OkStatus();
}

pw::Status VariableDataConsumer::updateRecoverySnapshot(
    SimulatedState &snapshot, const SimulatedState &current) {
  auto currentBaseDiff = internal::ringDiffOrZero(
      current.blockIndex, current.headBlock.baseIndex, kBlockCapacity);
  auto firstElementBaseDiff =
      internal::ringDiffOrZero(current.headBlock.firstElementIndex,
                               current.headBlock.baseIndex, kBlockCapacity);
  if (current.headBlock.firstElementIndex != kBlockCapacity &&
      firstElementBaseDiff >= currentBaseDiff &&
      // Ensure that the producer hasn't entered this block, in which case it
      // might have modified the firstElementIndex.
      // NOTE: firstElementIndex *must* have been read before we refreshed
      // mAvailable and mPendingWrite otherwise this check is not valid.
      mAvailable + *mPendingWrite - current.advanceOverReadIndex <
          capacity() - currentBaseDiff) {
    auto advance = firstElementBaseDiff - currentBaseDiff;
    snapshot = current;
    snapshot.advanceOverReadIndex += advance;
    snapshot.readIndex += advance;
    snapshot.blockIndex = current.headBlock.firstElementIndex;
    snapshot.headBlock.readInBlock += advance;
  }
  return pw::OkStatus();
}

internal::ConsumerBase::BlockHeaderData
VariableDataConsumer::makeBlockHeaderData(internal::BlockHeader &header,
                                          uint32_t epoch) {
  auto data = ConsumerBase::makeBlockHeaderData(header, epoch);
  data.firstElementIndex =
      ::chre::AtomicUint32Ref(
          reinterpret_cast<internal::VariableDataBlockHeader &>(header)
              .firstElementIndex)
          .load();
  return data;
}

pw::Result<UntypedProducer> UntypedProducer::createLocal(
    AllocatorRegion region, size_t blockCapacity, size_t elementSize,
    size_t elementAlignment, size_t maxBlockCount, size_t minBlockCount,
    DataNotifier &dataNotifier, LocalNotifyArgs notifyArgs,
    MemoryAccess *memAccess, pw::Allocator *localAllocator) {
  if (notifyArgs.fn == nullptr) {
    PW_LOG_ERROR(
        "UntypedProducer::createLocal: Received null notify function or "
        "metadata");
    return pw::Status::InvalidArgument();
  }
  ScopedMemoryAccess memAccessScope(memAccess);
  PW_TRY_ASSIGN(
      internal::Queue * queuePtr,
      ProducerBase::initQueue(region, blockCapacity * elementSize, elementSize,
                              elementAlignment, {.localNotify = notifyArgs},
                              /*local=*/true));
  UntypedProducer producer(region, *queuePtr, blockCapacity, elementSize,
                           elementAlignment, maxBlockCount, minBlockCount,
                           dataNotifier, /*remoteNotifyFn=*/{}, memAccess,
                           localAllocator);
  PW_TRY(producer.initialize(internal::initFixedSizeDataBlock));
  return producer;
}

pw::Result<UntypedProducer> UntypedProducer::createRemote(
    AllocatorRegion region, size_t blockCapacity, size_t elementSize,
    size_t elementAlignment, size_t maxBlockCount, size_t minBlockCount,
    DataNotifier &dataNotifier, RemoteNotifyArgs notifyArgs,
    MemoryAccess *memAccess, pw::Allocator *localAllocator) {
  if (notifyArgs.fn == nullptr) {
    PW_LOG_ERROR(
        "UntypedProducer::createRemote: Received null notify function or "
        "metadata");
    return pw::Status::InvalidArgument();
  }
  ScopedMemoryAccess memAccessScope(memAccess);
  PW_TRY_ASSIGN(
      internal::Queue * queuePtr,
      ProducerBase::initQueue(region, blockCapacity * elementSize, elementSize,
                              elementAlignment, {.remoteId = notifyArgs.id},
                              /*local=*/false));
  UntypedProducer producer(region, *queuePtr, blockCapacity, elementSize,
                           elementAlignment, maxBlockCount, minBlockCount,
                           dataNotifier, std::move(notifyArgs.fn), memAccess,
                           localAllocator);
  PW_TRY(producer.initialize(internal::initFixedSizeDataBlock));
  return producer;
}

UntypedProducer::UntypedProducer(const AllocatorRegion &region,
                                 internal::Queue &queue, size_t blockCapacity,
                                 size_t elementSize, size_t elementAlignment,
                                 size_t maxBlockCount, size_t minBlockCount,
                                 DataNotifier &dataNotifier,
                                 RemoteNotifyFn remoteNotifyFn,
                                 MemoryAccess *memAccess,
                                 pw::Allocator *localAllocator)
    : ProducerBase(region, queue,
                   internal::getBlockLayout(blockCapacity, elementSize,
                                            elementAlignment),
                   blockCapacity * elementSize,
                   internal::getDataOffset(elementAlignment), elementSize,
                   maxBlockCount, minBlockCount, dataNotifier,
                   std::move(remoteNotifyFn), memAccess, localAllocator),
      mElementAlignment(elementAlignment) {}

pw::Result<UntypedConsumer::UntypedConsumerArgs> UntypedConsumer::checkArgs(
    const Region &region, const Region *descRegion, uint32_t queueOffset,
    uint32_t descOffset) {
  PW_TRY_ASSIGN(
      auto queueAndDesc,
      ConsumerBase::checkArgs(region, descRegion, queueOffset, descOffset));
  if (queueAndDesc.first->elementConfig.getTag() !=
      internal::ElementConfig::Tag::fixedSize) {
    PW_LOG_ERROR(
        "UntypedConsumer::checkArgs: Unexpected queue config. Must be fixed "
        "size.");
    return pw::Status::FailedPrecondition();
  }
  const auto &config = queueAndDesc.first->elementConfig
                           .get<internal::ElementConfig::Tag::fixedSize>();
  return UntypedConsumerArgs{
      .queue = queueAndDesc.first,
      .desc = queueAndDesc.second,
      .elementSize = static_cast<size_t>(config.elementSizeBytes),
      .elementAlignment = config.elementAlignmentBytes,
  };
}

pw::Result<UntypedConsumer> UntypedConsumer::createLocal(
    Region region, uint32_t queueOffset, uint32_t descOffset,
    LocalNotifyArgs notifyArgs, MemoryAccess *memAccess,
    std::optional<size_t> overwriteResetOffset) {
  if (!notifyArgs.fn) {
    PW_LOG_ERROR("UntypedConsumer::createLocal: Received null notify function");
    return pw::Status::InvalidArgument();
  }
  ScopedMemoryAccess memAccessScope(memAccess);
  PW_TRY_ASSIGN(auto args, checkArgs(region, /*descRegion=*/nullptr,
                                     queueOffset, descOffset));
  UntypedConsumer consumer(region, *args.queue, *args.desc, args.elementSize,
                           args.elementAlignment, /*remoteNotifyFn=*/{},
                           memAccess);
  PW_TRY(
      consumer.initialize({.localNotify = notifyArgs}, overwriteResetOffset));
  return consumer;
}

pw::Result<UntypedConsumer> UntypedConsumer::createRemote(
    Region region, std::optional<Region> descRegion, uint32_t queueOffset,
    uint32_t descOffset, RemoteNotifyArgs notifyArgs, MemoryAccess *memAccess,
    std::optional<size_t> overwriteResetOffset) {
  if (!notifyArgs.fn) {
    PW_LOG_ERROR(
        "UntypedConsumer::createRemote: Received null notify function");
    return pw::Status::InvalidArgument();
  }
  ScopedMemoryAccess memAccessScope(memAccess);
  auto *descRegionPtr = descRegion ? &*descRegion : nullptr;
  PW_TRY_ASSIGN(auto args,
                checkArgs(region, descRegionPtr, queueOffset, descOffset));
  UntypedConsumer consumer(region, *args.queue, *args.desc, args.elementSize,
                           args.elementAlignment, std::move(notifyArgs.fn),
                           memAccess);
  PW_TRY(
      consumer.initialize({.remoteId = notifyArgs.id}, overwriteResetOffset));
  return consumer;
}

UntypedConsumer::UntypedConsumer(const Region &region, internal::Queue &queue,
                                 internal::ConsumerDesc &desc,
                                 size_t elementSize, size_t elementAlignment,
                                 RemoteNotifyFn remoteNotifyFn,
                                 MemoryAccess *memAccess)
    : ConsumerBase(region, queue, desc, internal::getBlockBaseLayout(queue),
                   internal::getDataOffset(queue), elementSize,
                   std::move(remoteNotifyFn), memAccess),
      kElementAlignment(elementAlignment) {}

pw::Result<QueueInfo> getQueueInfo(const Region &region, uint32_t queueOffset,
                                   MemoryAccess *memAccess) {
  ScopedMemoryAccess scope(memAccess);
  PW_TRY_ASSIGN(auto *queue, internal::fromOffset<internal::Queue>(
                                 region, queueOffset, "getQueueInfo", "queue")
                                 .or_else([](pw::Status) {
                                   return pw::Status::InvalidArgument();
                                 }));

  QueueInfo info;
  auto tag = queue->elementConfig.getTag();
  if (tag == internal::ElementConfig::Tag::fixedSize) {
    auto &fixed =
        queue->elementConfig.get<internal::ElementConfig::Tag::fixedSize>();
    info.elementSize = static_cast<uint32_t>(fixed.elementSizeBytes);
    info.alignment = static_cast<uint32_t>(fixed.elementAlignmentBytes);
  } else {
    auto &variable =
        queue->elementConfig.get<internal::ElementConfig::Tag::variableSize>();
    info.elementSize = 0;
    info.alignment = static_cast<uint32_t>(variable.elementAlignmentBytes);
  }
  return info;
}

}  // namespace android::contexthub::data_flow
