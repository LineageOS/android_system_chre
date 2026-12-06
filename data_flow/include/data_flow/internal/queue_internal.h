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

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>

#if __has_include(<aidl/android/hardware/contexthub/SharedDataRegion.h>)
#include <aidl/android/hardware/contexthub/SharedDataRegion.h>
#else  // __has_include(<aidl/android/hardware/contexthub/SharedDataRegion.h>)
#include "data_flow/internal/SharedDataRegion.h"
#endif  // __has_include(<aidl/android/hardware/contexthub/SharedDataRegion.h>)

#include "chre/platform/atomic_ref.h"
#include "data_flow/queue_defs.h"
#include "pw_allocator/allocator_as_pool.h"
#include "pw_allocator/layout.h"
#include "pw_assert/assert.h"
#include "pw_bytes/span.h"
#include "pw_containers/intrusive_list.h"
#include "pw_function/function.h"
#include "pw_result/result.h"
#include "pw_status/status.h"
#include "pw_status/try.h"

namespace android::contexthub::data_flow {

// This feature requires lock-free 32-bit atomic load/store operations to work
// across core clusters.
static_assert(::chre::AtomicUint32Ref::is_always_lock_free());

// Forward declarations.
class ConsumerManager;
class ConsumerPolicyBuilder;
class DataNotifier;
class MemoryAccess;

namespace internal {

// Forward declarations.
class ProducerBase;

// The following types are aliases of the shared memory ABI types defined in the
// ContextHub HAL AIDL. Note that in the interface, the names are mapped in the
// following way: queue -> data flow, producer -> source, consumer -> sink.
using ProducerDesc = ::aidl::android::hardware::contexthub::SharedDataRegion::
    DataFlowSourceMetadata;
using ConsumerDesc = ::aidl::android::hardware::contexthub::SharedDataRegion::
    DataFlowSinkMetadata;
using Queue =
    ::aidl::android::hardware::contexthub::SharedDataRegion::DataFlowMetadata;
using ElementConfig = ::aidl::android::hardware::contexthub::SharedDataRegion::
    DataFlowElementConfig;
using BlockHeader = ::aidl::android::hardware::contexthub::SharedDataRegion::
    DataFlowBlockHeader;
using VariableDataBlockHeader = ::aidl::android::hardware::contexthub::
    SharedDataRegion::DataFlowVariableSizeBlockHeader;
using VariableElementHeader = ::aidl::android::hardware::contexthub::
    SharedDataRegion::DataFlowVariableSizeElementHeader;
using SourceFlags = ::aidl::android::hardware::contexthub::SharedDataRegion::
    DataFlowSinkMetadata::SourceFlags;
using SinkFlags = ::aidl::android::hardware::contexthub::SharedDataRegion::
    DataFlowSinkMetadata::SinkFlags;

//! Analog to nullptr for offsets in shared memory.
constexpr uint32_t kOffsetInvalid = static_cast<uint32_t>(
    ::aidl::android::hardware::contexthub::SharedDataRegion::OFFSET_INVALID);

//! Maximum size of an endpoint id.
constexpr size_t kMaxIdSize = 16;

/**
 * Endpoint id for remote notifications or local callback.
 *
 * This overloads SharedDataRegion::EndpointIdFixedSize (remoteId.aidlId) for
 * the purposes of local queues or remote queues using a different id format.
 * Its size must be the same.
 */
union IdOrNotifyFn {
  LocalNotifyArgs localNotify;
  RemoteEndpointId remoteId;
};
static_assert(sizeof(IdOrNotifyFn) == sizeof(AidlEndpointId));
static_assert(alignof(IdOrNotifyFn) == 8);

/**
 * Flags used by the Producer to indicate exceptional state.
 *
 * Flags are mutually exclusive and the latest value takes precedence over
 * previous ones. The values are a bitmask to make it easy to compare against a
 * set of values.
 */
enum class ProducerFlags : uint16_t {
  kNone = 0x0,  // No flags set. Consumer does not need to ack this.
  kPendingInit = static_cast<uint16_t>(SourceFlags::PENDING_INIT),
  kBlocking = static_cast<uint16_t>(SourceFlags::BLOCKING),
  kOverwrite = static_cast<uint16_t>(SourceFlags::OVERWRITE),
  kFinished = static_cast<uint16_t>(SourceFlags::FINISHED),
  kDisconnected = static_cast<uint16_t>(SourceFlags::DISCONNECTED),
};

/** Flags used by the Consumer to acknowledge ProducerFlags or tear down. */
enum class ConsumerFlags : uint16_t {
  kFlagsCleared = static_cast<uint16_t>(SinkFlags::CLEARED),
  kFinished = static_cast<uint16_t>(SinkFlags::FINISHED),
};

/** Block of element storage. */
template <typename ElementType>
struct Block {
  BlockHeader header;
  ElementType data[];
};

/** @return Layout for allocating Blocks using pw::Allocator. */
template <typename ElementType>
constexpr pw::allocator::Layout blockLayout(size_t blockCapacity) {
  return pw::allocator::Layout(
      offsetof(Block<ElementType>, data) + blockCapacity * sizeof(ElementType),
      alignof(Block<ElementType>));
}

/** Block of variable-size element storage. */
struct VariableDataBlock {
  VariableDataBlockHeader header;
  // Element storage is aligned to the size of the header so that the header can
  // always be read contiguously.
  alignas(VariableElementHeader) std::byte data[];
};

/**
 * @return the value aligned to the given alignment.
 * @param value The value to align.
 * @param alignment The alignment to use.
 */
constexpr size_t alignTo(size_t value, size_t alignment) {
  const auto kUnalignedBits = alignment - 1;
  return value & kUnalignedBits ? value + alignment - (value & kUnalignedBits)
                                : value;
}

/** @return the offset of data within a VariableDataBlock. */
constexpr size_t getVariableDataOffset(size_t elementAlignment = 1) {
  return alignTo(sizeof(VariableDataBlockHeader),
                 std::max(alignof(VariableElementHeader), elementAlignment));
}

/** @return the effective capacity of a VariableDataBlock */
constexpr size_t variableDataBlockCapacity(size_t blockCapacity,
                                           size_t elementAlignment = 1) {
  size_t alignment = std::max(sizeof(VariableElementHeader), elementAlignment);
  return blockCapacity & ~(alignment - 1);
}

/** @return Layout for allocating VariableDataBlocks using pw::Allocator. */
constexpr pw::allocator::Layout variableDataBlockLayout(
    size_t blockCapacity, size_t elementAlignment = 1) {
  size_t blockAlignment = std::max({alignof(VariableDataBlockHeader),
                                    alignof(VariableElementHeader),
                                    elementAlignment});
  return pw::allocator::Layout(
      getVariableDataOffset(elementAlignment) +
          variableDataBlockCapacity(blockCapacity, elementAlignment),
      blockAlignment);
}

/** Type of function used to initialize a block. */
using InitBlockFn = void (*)(uintptr_t shmemBase, BlockHeader &block,
                             uint32_t blockCapacity);

/** Initializes a fixed-size data block. */
void initFixedSizeDataBlock(uintptr_t shmemBase, BlockHeader &block,
                            uint32_t blockCapacity);

/** Initializes a variable-size data block. */
void initVariableDataBlock(uintptr_t shmemBase, BlockHeader &block,
                           uint32_t blockCapacity);

/** Node in the shadow block list. */
struct ShadowBlockNode {
  BlockHeader *blockHeader;  // The actual block header in shared memory.
  ShadowBlockNode *next;     // The shadow for the next block.
  uint32_t baseIndex;        // Local copy of baseIndex, source of truth.
  uint32_t skipIndex;        // Local copy of skipIndex, source of truth.
};

/** Base class for consumer node tracked by DataNotifier. */
struct NotifierListNode
    : public pw::containers::future::IntrusiveList<NotifierListNode>::Item {};

/** Base class for item tracked in the consumer list for a queue. */
struct ConsumerListNode
    : public pw::containers::future::IntrusiveList<ConsumerListNode>::Item {};

/** Consumer notification and overwrite policy. */
struct ConsumerPolicy {
  NotificationPolicy notification;
  OverwritePolicy overwrite;
  union {
    uint32_t watermark;
    uint32_t periodMs;
    uint32_t data;
  };
};

/** Node for tracking a consumer descriptor in multiple containers. */
struct ConsumerNode : public ConsumerListNode, public NotifierListNode {
  PoolRegion region;       // The region the descriptor was allocated from.
  RemoteEndpointId id;     // The consumer's id.
  ProducerBase *producer;  // The producer that owns this consumer.
  ConsumerDesc *desc;      // The descriptor in shared memory.
  ConsumerPolicy policy;   // The consumer's policy.
  // The number of writes since the last notification. This field is
  // atomically incremented and cleared (NOTE: both operations are local to the
  // producer's core(s) so read-modify-write operations are safe).
  uint32_t writesSinceLastNotify = 0;
  //! Used by the DataNotifier implementation.
  uint64_t deadlineNs = 0;

  ConsumerNode(const RemoteEndpointId &_id, const PoolRegion &_region,
               ProducerBase *_producer, ConsumerDesc *_desc,
               ConsumerPolicy _policy)
      : region(_region),
        id(_id),
        producer(_producer),
        desc(_desc),
        policy(_policy) {}
};

/**
 * RAII wrapper for MemoryAccess.
 */
struct ScopedMemoryAccess {
  MemoryAccess *mMemAccess;
  uint8_t *mCount;

  /**
   * Enables access to memory for the lifetime of this instance.
   *
   * Supports nested accesses using the provided counter.
   *
   * @param memAccess The MemoryAccess to use for memory access.
   * @param count A reference to the memory access count to manage nested
   * accesses.
   */
  ScopedMemoryAccess(MemoryAccess *memAccess, uint8_t &count);

  /** Similar to above, but does not support nested accesses. */
  explicit ScopedMemoryAccess(MemoryAccess *memAccess);

  /** Releases access to memory if this is the outermost scoped access. */
  ~ScopedMemoryAccess();
};

/**
 * Sets the value of the pendingWrite field in ProducerDesc reserved storage.
 *
 * @param desc The producer descriptor.
 * @param value The value to set for the pendingWrite field.
 */
inline void setPendingWrite(ProducerDesc &desc, uint32_t value) {
  static_assert(offsetof(ProducerDesc, reserved) % 4 == 0);
  ::chre::AtomicUint32Ref(*reinterpret_cast<uint32_t *>(desc.reserved.data()))
      .store(value);
}

/**
 * @return The value of the pendingWrite field in ProducerDesc reserved storage.
 *
 * @param desc The producer descriptor.
 */
inline uint32_t getPendingWrite(const ProducerDesc &desc) {
  static_assert(offsetof(ProducerDesc, reserved) % 4 == 0);
  return ::chre::AtomicUint32Ref(
             *reinterpret_cast<const uint32_t *>(desc.reserved.data()))
      .load();
}

/**
 * Sets the value of the writeIndexOnSkip field in BlockHeader reserved storage.
 *
 * @param block The block header.
 * @param value The value to set for the writeIndexOnSkip field.
 */
inline void setWriteIndexOnSkip(BlockHeader &block, uint32_t value) {
  static_assert(offsetof(BlockHeader, reserved) % 4 == 0);
  ::chre::AtomicUint32Ref(*reinterpret_cast<uint32_t *>(block.reserved.data()))
      .store(value);
}

/**
 * @return The value of the writeIndexOnSkip field in BlockHeader reserved
 * storage.
 *
 * @param block The block header.
 */
inline uint32_t getWriteIndexOnSkip(const BlockHeader &block) {
  static_assert(offsetof(BlockHeader, reserved) % 4 == 0);
  return ::chre::AtomicUint32Ref(
             *reinterpret_cast<const uint32_t *>(block.reserved.data()))
      .load();
}

/**
 * Sets the value of the prevBlockOffsetBytes field in BlockHeader reserved
 * storage.
 *
 * @param block The block header.
 * @param value The value to set for the prevBlockOffsetBytes field.
 */
inline void setPrevBlockOffsetBytes(BlockHeader &block, uint32_t value) {
  static_assert(sizeof(BlockHeader::reserved) >= 8);
  static_assert(offsetof(BlockHeader, reserved) % 4 == 0);
  ::chre::AtomicUint32Ref(
      *reinterpret_cast<uint32_t *>(block.reserved.data() + 4))
      .store(value);
}

/**
 * @return The value of the prevBlockOffsetBytes field in BlockHeader reserved
 * storage.
 *
 * @param block The block header.
 */
inline uint32_t getPrevBlockOffsetBytes(const BlockHeader &block) {
  static_assert(sizeof(BlockHeader::reserved) >= 8);
  static_assert(offsetof(BlockHeader, reserved) % 4 == 0);
  return ::chre::AtomicUint32Ref(
             *reinterpret_cast<const uint32_t *>(block.reserved.data() + 4))
      .load();
}

/**
 * Sets the value of the epoch field in ProducerDesc reserved storage.
 *
 * This epoch field protects the combined writeIndex and indexCorrection fields
 * so a consumer syncing to the producer can obtain a consistent value. It is
 * not necessary for the vast majority of consumer writeIndex reads, which can
 * just depend on an atomic read of the writeIndex.
 *
 * @param desc The producer descriptor.
 * @param value The value to set for the epoch field.
 */
inline void setProducerDescEpoch(ProducerDesc &desc, uint32_t value) {
  static_assert(offsetof(ProducerDesc, reserved) % 4 == 0);
  static_assert(sizeof(ProducerDesc::reserved) >= 8);
  ::chre::AtomicUint32Ref(
      *reinterpret_cast<uint32_t *>(desc.reserved.data() + 4))
      .store(value);
}

/**
 * @return The value of the epoch field in ProducerDesc reserved storage.
 *
 * @param desc The producer descriptor.
 */
inline uint32_t getProducerDescEpoch(const ProducerDesc &desc) {
  static_assert(offsetof(ProducerDesc, reserved) % 4 == 0);
  static_assert(sizeof(ProducerDesc::reserved) >= 8);
  return ::chre::AtomicUint32Ref(
             *reinterpret_cast<const uint32_t *>(desc.reserved.data() + 4))
      .load();
}

/** Base class for Producers of any ElementType. */
class ProducerBase {
 public:
  using ConsumerList = pw::containers::future::IntrusiveList<ConsumerListNode>;

  const Queue *getQueue() const {
    return mQueue;
  }
  const ProducerDesc *getProducerDesc() const {
    return mDesc;
  }
  const ConsumerList &getConsumerList() const {
    return mConsumerList;
  }

  // Move-only.
  ProducerBase(const ProducerBase &) = delete;
  ProducerBase &operator=(const ProducerBase &) = delete;
  ProducerBase(ProducerBase &&other) {
    mState = State::kMovedFrom;
    *this = std::move(other);
  }
  ProducerBase &operator=(ProducerBase &&other) {
    if (&other != this) {
      clear();
      if (other.mState == State::kMovedFrom) {
        mState = State::kMovedFrom;
      } else {
        mRegion = other.mRegion;
        mRemoteNotifyFn = std::move(other.mRemoteNotifyFn);
        mQueue = other.mQueue;
        mConsumerList = std::move(other.mConsumerList);
        mLocalAllocator = other.mLocalAllocator;
        mDataNotifier = other.mDataNotifier;
        mMemAccess = other.mMemAccess;
        kBlockLayout = other.kBlockLayout;
        kDataOffset = other.kDataOffset;
        kBlockCapacity = other.kBlockCapacity;
        kOpportunisticBlockUnlinkingSlack =
            other.kOpportunisticBlockUnlinkingSlack;
        mDesc = other.mDesc;
        mCurrBlock = other.mCurrBlock;
        mNoSkipBlock = other.mNoSkipBlock;
        mTailBlock = other.mTailBlock;
        mWriteIndex = other.mWriteIndex;
        mIndexCorrection = other.mIndexCorrection;
        mMinBlockCountTarget = other.mMinBlockCountTarget;
        mMaxBlockCountTarget = other.mMaxBlockCountTarget;
        mBlockCount = other.mBlockCount;
        kMinIncrement = other.kMinIncrement;
        mReserved = other.mReserved;
        mAvailable = other.mAvailable;
        mRawAvailable = other.mRawAvailable;
        mExpansionCount = other.mExpansionCount;
        mExpansionFreeAvailability = other.mExpansionFreeAvailability;
        mUnavailableFromSkip = other.mUnavailableFromSkip;
        mCurrBlockIndex = other.mCurrBlockIndex;
        mState = other.mState;
        mMemAccessCnt = other.mMemAccessCnt;
        mExpansionCountCountdown = other.mExpansionCountCountdown;
        mSetNoSkipBlock = other.mSetNoSkipBlock;
        mShouldNotSkipFromCurrBlock = other.mShouldNotSkipFromCurrBlock;
        mRecheckAvailable = other.mRecheckAvailable;
        mDefaultConsumerDescPool.reset();
        if (mRegion.allocator != nullptr) {
          mDefaultConsumerDescPool.emplace(*mRegion.allocator,
                                           getSinkMetadataLayout());
        }
      }
      other.mState = State::kMovedFrom;
    }
    return *this;
  }

  /**
   * If required, cleans up any remaining allocations for this queue.
   *
   * Does nothing for moved-from instances. For other instances, invokes stop()
   * if it wasn't already called before cleaning up allocations.
   */
  virtual ~ProducerBase();

  /** @return the offset of the queue from the base of its allocator region. */
  uint32_t getQueueOffset() const;

  /**
   * Iterates over the shadow block list and applies the callback to each block.
   *
   * @param callback Function-like object with signature:
   *                 void(const ShadowBlockNode &block, uint32_t offset)
   */
  template <typename Function>
  void forEachBlock(Function callback) const;

  /**
   * Disables this instance and signals to consumers to clean up.
   *
   * Should be called before destroying an active instance if the user wants
   * to wait for all consumers to signal that they are no longer accessing
   * their consumer descriptors before destroying the producer.
   */
  void stop();

  /**
   * Sets the desired maximum block count for this queue.
   *
   * Releases unused blocks if necessary to bring the queue size within the new
   * limit. If more blocks are in use than the new limit, asynchronously
   * releases them. If the new maximum is less than the current minimum, sets
   * the minimum to the new maximum.
   *
   * @param count The requested maximum.
   * @param force Iff true, forcibly releases blocks which may be in use at the
   * time.
   * @return pw::Status::Internal() in the case of an unrecoverable memory
   * error, otherwise pw::OkStatus().
   */
  pw::Status setMaxBlockCountTarget(size_t count, bool force = false);

  /** @return The current target maximum block count. */
  size_t getMaxBlockCountTarget() const {
    return mMaxBlockCountTarget;
  }

  /**
   * Sets the desired minimum block count.
   *
   * If the current queue size is below the new minimum, attempts to immediately
   * allocate new blocks to satisfy the minimum. If unavailable, asynchronously
   * attempts to allocate the remainder. If the new minimum is greater than the
   * current maximum, sets the maximum to the new minimum.
   *
   * @param count The requested minimum.
   */
  void setMinBlockCountTarget(size_t count);

  /** @return The current target minimum block count. */
  size_t getMinBlockCountTarget() const {
    return mMinBlockCountTarget;
  }

  /** @return The current block count. */
  size_t getBlockCount() const {
    return mBlockCount;
  }

  /**
   * Reserve up-to-count contiguous bytes for writing if there is space.
   *
   * @param count The number of bytes to reserve.
   * @return If available, a span over the next up-to-count contiguous bytes,
   * otherwise:
   * - pw::Status::FailedPrecondition() if the instance is not active
   * - pw::Status::Internal() for unrecoverable memory errors
   */
  pw::Result<pw::ByteSpan> reserve(size_t count);

  /**
   * Reduces the current reservation to the given size.
   *
   * @param size The new reservation size. Must be <= mReserved.
   * @return pw::OkStatus() on success, otherwise:
   * - pw::Status::FailedPrecondition() if mReserved is 0 or the instance
   *   is not active
   * - pw::Status::OutOfRange() if size > mReserved.
   * - pw::Status::Internal() for unrecoverable memory errors
   */
  pw::Status truncate(size_t size);

  /**
   * Release the first count bytes reserved for writing.
   *
   * @param count The number of bytes to release.
   * @return pw::OkStatus() on success, otherwise:
   * - pw::Status::FailedPrecondition() if the instance is not active or there
   *   isn't an active reservation
   * - pw::Status::OutOfRange() if count exceeds the reservation
   * - pw::Status::Internal() for unrecoverable memory errors
   */
  pw::Status commit(size_t count);

  /**
   * Push the given data to the queue if space is available.
   *
   * @param elements The elements to push.
   * @param allOrNothing Iff true, this is an all-or-nothing operation.
   * @return On success, the number of bytes pushed. May be less than
   * data.size() if allOrNothing is unset but is always > 0 on success.
   * Otherwise:
   * - pw::Status::FailedPrecondition() if there is an active reservation or the
   *   instance is not active
   * - pw::Status::Unavailable() if allOrNothing is set and data.size() is not
   *   available
   * - pw::Status::Internal() for unrecoverable memory errors
   */
  pw::Result<size_t> push(pw::ConstByteSpan data, bool allOrNothing);

  /** Push the given data to the queue if space is available. */

  /** @return true iff the queue is full and at max capacity. */
  bool full() {
    return size() == capacity();
  }

  /**
   * Returns the number of bytes available to the furthest-behind Consumer.
   *
   * @param includeReserved Iff true, includes reserved space in the size.
   * @return the size of the queue in bytes.
   */
  size_t size(bool includeReserved = false);

  /**
   * @return the queue capacity in bytes
   * @param maximum If true, returns the maximum capacity, otherwise the current
   * capacity (NOTE: the maximum capacity is based on the target and may exceed
   * the current capacity)
   */
  size_t capacity(bool maximum = false) const {
    return kBlockCapacity * (maximum ? mMaxBlockCountTarget : mBlockCount);
  }

 protected:
  friend class ::android::contexthub::data_flow::ConsumerManager;
  friend class ::android::contexthub::data_flow::DataNotifier;

  /** ProducerBase states. */
  enum class State : uint8_t {
    kActive,
    kMovedFrom,
    kStopped,
  };

  /**
   * RAII wrapper for incrementing the epoch counter before a block list
   * modification, then after the modification, updating the block count and
   * incrementing the epoch counter again with the new block count.
   */
  struct ScopedEpochUpdate {
    ProducerBase *self;
    size_t blockCount;

    ScopedEpochUpdate(ProducerBase &_self,
                      std::optional<size_t> _blockCount = {})
        : self(&_self), blockCount(_blockCount.value_or(self->mBlockCount)) {
      self->incrementEpoch(/*start=*/true);
    }
    ~ScopedEpochUpdate() {
      self->mBlockCount = blockCount;
      self->incrementEpoch(/*start=*/false);
    }
  };

  /**
   * Object used to manage updates to mReserved and the pendingWrite field in
   * shared memory. It is instantiated before calls to checkAvailable() and
   * modifications to state are by default rolled back when destroyed, unless
   * explicitly validated in checkAvailable(). State can be modified later with
   * calls to update().
   */
  struct ScopedPendingWrite {
    ProducerBase *self;
    size_t pending;
    bool validated = false;

    ScopedPendingWrite(ProducerBase &_self, size_t _pending)
        : self(&_self), pending(_pending) {
      self->mPendingWrite = this;
      setPendingWrite(*self->mDesc, self->mReserved + pending);
    }
    ~ScopedPendingWrite() {
      if (!validated) {
        setPendingWrite(*self->mDesc, self->mReserved);
      }
      self->mPendingWrite = nullptr;
    }

    void validate(size_t newPending) {
      PW_ASSERT(!validated);
      validated = true;
      self->mReserved += pending;
      update(newPending);
    }

    void update(size_t newPending) {
      PW_ASSERT(validated);
      if (newPending != pending) {
        auto newReserved = self->mReserved - pending + newPending;
        pending = newPending;
        setPendingWrite(*self->mDesc, newReserved);
        self->mReserved = newReserved;
      }
    }
  };

  /** Checks creation arguments. */
  static pw::Status checkArgs(const AllocatorRegion &region,
                              size_t maxBlockCount, size_t minBlockCount);

  /**
   * Allocates and initializes all fields in the queue metadata.
   *
   * @param region AllocatorRegion for allocating the queue.
   * @param capacity The capacity of each block in bytes.
   * @param elementSize The size of each element in bytes. 0 indicates that this
   * is a variable data queue.
   * @param elementAlignment The alignment of an element.
   * @param idOrNotifyFn The new instance's id for remote notifications or the
   * LocalNotifyFn for notifying it.
   * @param local True iff the queue is local.
   * @return On success, a pointer to the new queue metadata.
   */
  static pw::Result<Queue *> initQueue(const AllocatorRegion &region,
                                       size_t capacity, size_t elementSize,
                                       size_t elementAlignment,
                                       IdOrNotifyFn idOrNotifyFn, bool local);

  /**
   * See {@link Producer::createLocal()} for a description of most parameters.
   *
   * @param queue The queue metadata in shared memory.
   * @param blockLayout Layout for allocating Blocks.
   * @param blockCapacity The capacity of each Block in bytes.
   * @param dataOffset Offset of the data field in a Block.
   * @param remoteNotifyFn Function for notifying Consumers out-of-band only for
   * remote queues.
   */
  ProducerBase(const AllocatorRegion &region, Queue &queue,
               pw::allocator::Layout blockLayout, uint32_t blockCapacity,
               uint32_t dataOffset, size_t minIncrement, size_t maxBlockCount,
               size_t minBlockCount, DataNotifier &dataNotifier,
               RemoteNotifyFn remoteNotifyFn, MemoryAccess *memAccess,
               pw::Allocator *localAllocator);

  /**
   * Converts from an offset to a block header.
   *
   * On failure, stops the queue, updating state in shared memory.
   *
   * @param methodName the name of the calling scope
   * @param fieldName the name of the field being looked up
   * @param offset the offset to convert
   * @param allowNull [optional] true if nullptr is a valid result
   * @return A pointer ot the block header, otherwise pw::Status::Internal()
   * indicating an unrecoverable memory error.
   */
  pw::Result<BlockHeader *> blockFromOffset(const char *methodName,
                                            const char *fieldName,
                                            uint32_t offset,
                                            bool allowNull = false);

  /**
   * Allocates the initial block ring and finalizes the queue metadata.
   *
   * @param initBlockFn Function used to initialize each block.
   * @return pw::OkStatus() on success.
   */
  pw::Status initialize(InitBlockFn initBlockFn);

  /**
   * Checks whether the queue can accommodate the given amount of data.
   *
   * On success, updates the available space by the returned size.
   *
   * @param count The number of bytes to be push()d or reserve()d.
   * @param allOrNothing Iff true, this is an all-or-nothing operation.
   * @return The number of bytes to push() or reserve() on success. May be less
   * than count if allOrNothing is unset.
   */
  pw::Result<size_t> checkAvailable(size_t count, bool allOrNothing);

  /**
   * Does the actual reserve, assuming that space is available.
   *
   * @param count The number of bytes to try to reserve
   * @return On success, the next contiguous region of up to count bytes
   */
  pw::Result<pw::ByteSpan> reserveNoCheck(size_t count);

  /**
   * Updates state following a successful reservation.
   *
   * This is called after one or more successful reserveNoCheck() calls to
   * finalize the total reservation size.
   *
   * @param desired The desired reservation size.
   * @param actual The actual size, <= desired.
   */
  void finalizeReservation(size_t desired, size_t actual);

  /**
   * Allocates new blocks and inserts them into the block ring.
   *
   * @param count The number of blocks to attempt to allocate and insert, must
   * not cause the block count to exceed the maximum target.
   * @return pw::OkStatus() on success (0 <= new allocation <= count),
   * otherwise:
   * - pw::Status::OutOfRange() if the block count would exceed the maximum
   * target.
   * - pw::Status::ResourceExhausted() if memory allocation fails.
   */
  pw::Status allocateAndInsertBlocks(size_t count);

  /**
   * Advances the write index, possibly copying data into the queue.
   *
   * This is invoked from either push() or commit(). Only push() provides data.
   * commit() effectively publishes data written to previously reserve()d space,
   * as advancing the write index makes that data accessible to consumers.
   *
   * @param count The number of bytes to advance.
   * @param data [optional] The data to copy. The size is greater than or equal
   * to count.
   */
  pw::Status advanceWriteIndex(uint32_t count,
                               std::optional<pw::ConstByteSpan> data);

  /**
   * Advances a block index, possibly copying data into the queue.
   *
   * @param [in,out] block The starting (and ending) block.
   * @param [in,out] index The index within block.
   * @param [in,out] correction [optional] An optional index correction which is
   * updated on each block transtition.
   * @param count The number of bytes to advance.
   * @param data [optional] The data to copy. The size is greater than or equal
   * to count.
   * @param doOneTimeTransitionOps Iff true, performs operations that should
   * only be done once per block transition (i.e. operations that should be done
   * on push() or reserve() but not on commit() as that would cause the
   * operation to be done twice). This includes converting the skip index to a
   * base index in the next block and block list updates at the block boundary.
   * @param writeIndex [optional] If not null, updates the pointee as the index
   * is advanced. When skipping to the next block, the updated write index is
   * written in the previous block header to enable a following consumer to
   * follow the skip index.
   */
  pw::Status advanceBlockIndexWithData(ShadowBlockNode *&block, uint32_t &index,
                                       uint32_t *correction, uint32_t count,
                                       std::optional<pw::ConstByteSpan> data,
                                       bool doOneTimeTransitionOps,
                                       uint32_t *writeIndex);

  /**
   * Enters the next block, updating all of the given parameters.
   *
   * @param [in,out] block The current block. Stores the next block pointer.
   * @param [in,out] correction [optional] An optional index correction that is
   * updated on each block transition.
   * @param [out] index Stores the starting index in the next block.
   * @param doOneTimeTransitionOps See advanceBlockIndexWithData() for details.
   * @param writeIndex [optional] If not null, updates the pointee as the index
   * is advanced. When skipping to the next block, the updated write index is
   * written in the previous block header to enable a following consumer to
   * follow the skip index.
   */
  virtual pw::Status enterNextBlock(ShadowBlockNode *&block,
                                    uint32_t *correction, uint32_t &index,
                                    bool doOneTimeTransitionOps,
                                    const uint32_t *writeIndex);

  /**
   * Updates the block list when moving from one block to another.
   *
   * If the target maximum block count has been exceeded, attempts to deallocate
   * the next block(s) that are empty to bring the block count within the
   * maximum.
   *
   * If the target minimum block count has not been reached, attempts to
   * allocate and insert fresh blocks.
   *
   * NOTE: This function is expected to be called within enterNextBlock().
   *
   * @param currBlock The current block node being transitioned from.
   */
  pw::Status updateBlockListAtBoundary(ShadowBlockNode *currBlock);

  /**
   * Unlinks and deallocates the given number of blocks from the block ring.
   *
   * Starts with the block after the current block.
   *
   * @param currBlock The current block node being transitioned from.
   * @param count The number of blocks to unlink and deallocate.
   */
  pw::Status unlinkAndDeallocateBlocks(ShadowBlockNode *currBlock,
                                       size_t count);

  /**
   * Updates the write index.
   *
   * If necessary, initializes a new block and updates the queue metadata to
   * point to the ProducerDesc in the new block.
   *
   * @param tailBlock Pointer to the new tail block. May be the same as the
   * current tail block.
   * @param writeIndex The new write index value.
   * @param correction The new index correction value.
   */
  pw::Status updateWriteIndex(ShadowBlockNode *tailBlock, uint32_t writeIndex,
                              uint32_t correction);

  /**
   * Iterates over consumers to recalculate available space.
   *
   * While iterating, checks whether a Consumer has been overwritten or would
   * block the producer, flagging them accordingly. The optional increment is
   * used to determine whether a push()/reserve() would result in these states.
   *
   * Consumers that have been overwritten or are in a bad state are excluded
   * from the available space calculations.
   *
   * @param increment The size of a prospective push/reserve operation,
   * otherwise 0.
   */
  void updateAvailable(uint32_t increment = 0);

  /**
   * Sets the given flag on a consumer.
   *
   * @param node The consumer node.
   * @param current The current desc.producerFlags value.
   * @param flag The flag to set.
   * @param forceNotify If true, notify the consumer regardless of their policy.
   */
  void setConsumerFlag(ConsumerNode &node, uint32_t current, ProducerFlags flag,
                       bool forceNotify = false);

  /**
   * Notifies a consumer.
   *
   * @param node The consumer node.
   * @param waking Whether the notification should wake the consumer.
   */
  void notifyConsumer(ConsumerNode &node, bool waking = true);

  /**
   * Allocates a new consumer and links it to the list in shared memory.
   *
   * @param id The id of the consumer.
   * @param region The region from which to allocate the consumer.
   * @param policy The policy to apply to the consumer.
   * @return The offset of the consumer descriptor in shared memory. Used to
   * initialize a Consumer instance.
   */
  pw::Result<uint32_t> addConsumer(const RemoteEndpointId &id,
                                   const PoolRegion &region,
                                   ConsumerPolicy policy);

  /**
   * Updates the policy associated with a consumer.
   *
   * @param id The id of the consumer previously registered with addConsumer().
   * @param newPolicy The new policy to apply to the consumer.
   */
  pw::Status updateConsumerPolicy(const RemoteEndpointId &id,
                                  ConsumerPolicy newPolicy);

  /**
   * Removes and deletes all consumers whose ids are matched by the predicate.
   *
   * @param match A predicate that returns true iff the consumer should be
   * removed.
   * @return On success, the number of pruned consumers.
   */
  pw::Result<size_t> pruneConsumers(
      const pw::Function<bool(const RemoteEndpointId &id)> &match);

  /**
   * Returns the current number of consumers on the queue.
   *
   * This can be used to refresh the consumer list when waiting for consumers to
   * release their descriptors after the producer has been stopped.
   *
   * @return On success, the number of consumers.
   */
  size_t getNumConsumers();

  /**
   * Applies a functor to all consumers of the queue.
   *
   * This is used by the Producer and DataNotifier instances to access Consumer
   * state.
   *
   * fn has the signature:
   * void(ConsumerNode &node, uint32_t producerFlags, Args... args).
   *
   * The producerFlags value is provided to avoid an extra atomic operation.
   */
  template <typename Fn, typename... Args>
  void forAllConsumers(uint16_t excludeMask, const Fn &fn, Args... args);

  /**
   * Checks if the Consumer is in a state in the mask.
   *
   * Also unsets flags if the consumer has acked them.
   *
   * @param node The node tracking the consumer.
   * @param producerFlags desc.producerFlags.load().
   * @param consumerFlags desc.consumerFlags.load().
   * @param producerMask The mask of ProducerFlag values to check for.
   * @return true iff the consumer is in the state.
   */
  bool isFlagInMask(ConsumerNode &node, uint32_t producerFlags,
                    uint32_t consumerFlags, uint16_t producerMask);

  /**
   * Erases the given consumer node from the queue.
   *
   * @param [in,out] it The consumer node to erase. Updated to the next node.
   */
  void eraseConsumerNode(ConsumerList::iterator &it);

  /**
   * Checks that the policy is valid.
   *
   * @param policy The policy to check.
   * @return pw::InvalidArgument() if the policy is invalid.
   */
  pw::Status checkPolicy(ConsumerPolicy policy);

  /** Returns pw::Status::FailedPrecondition() if the producer is not active. */
  pw::Status checkActive() const;

  /** Clears the state of the producer, as if the destructor was called. */
  void clear();

  /** Returns the InitBlockFn to use for this producer. */
  virtual InitBlockFn getInitBlockFn() {
    return internal::initFixedSizeDataBlock;
  }

  /** Returns the block index given the current write index. */
  uint32_t getTailBlockIndex() const;

  /** Advances the epoch counter by one. */
  void incrementEpoch(bool start);

  /** Returns the next block pointer, stopping the producer on error. */
  pw::Result<ShadowBlockNode *> getNextBlock(ShadowBlockNode &block,
                                             const char *method);

  /** Verifies a field in shared memory against local state. */
  pw::Status verifyField(uint32_t expected, uint32_t actual, const char *method,
                         const char *field);

  /** Updates the base index of a block with verification. */
  pw::Status updateBaseIndex(ShadowBlockNode *node, uint32_t newBaseIndex);

  /** Updates the skip index of a block with verification. */
  pw::Status updateSkipIndex(ShadowBlockNode *node, uint32_t newSkipIndex);

  // Members fixed on construction.
  AllocatorRegion mRegion;
  RemoteNotifyFn mRemoteNotifyFn;
  Queue *mQueue;
  ConsumerList mConsumerList;
  pw::Allocator *mLocalAllocator;
  DataNotifier *mDataNotifier;
  MemoryAccess *mMemAccess;
  pw::allocator::Layout kBlockLayout;
  uint32_t kDataOffset;
  uint32_t kBlockCapacity;
  // The additional available capacity that must be present when
  // opportunistically releasing blocks back to the allocator.
  uint32_t kOpportunisticBlockUnlinkingSlack;

  std::optional<pw::allocator::AllocatorAsPool> mDefaultConsumerDescPool;

  ProducerDesc *mDesc = nullptr;
  // The block containing the write index.
  ShadowBlockNode *mTailBlock = nullptr;
  // The block in which the producer is currently reserving. This may be the
  // same as mTailBlock.
  ShadowBlockNode *mCurrBlock = nullptr;
  // Set to a block after which other blocks were de-allocated and cleared after
  // returning to and then leaving the same block. Skipping from this block
  // could overwrite what was the new next block in such a way that a slow
  // consumer could not possibly follow the correct path.
  ShadowBlockNode *mNoSkipBlock = nullptr;
  // Temporary set on reserve() and push() to handle updates to the pendingWrite
  // field in shared memory as well as mReserved.
  ScopedPendingWrite *mPendingWrite = nullptr;
  // Shadows mDesc->writeIndex to protect against memory corruption
  uint32_t mWriteIndex = 0;
  // Shadows mDesc->indexCorrection to protect against memory corruption
  uint32_t mIndexCorrection = 0;
  size_t mMinBlockCountTarget;
  size_t mMaxBlockCountTarget;
  size_t mBlockCount;
  size_t kMinIncrement;
  // Represents the amount of space beyond the current write index reserved for
  // a future write. This can be either user visible (i.e. due to
  // reserve()) or a transient account during a push() after the operation is
  // validated but before the write index is advanced.
  size_t mReserved = 0;
  size_t mAvailable = 0;
  size_t mRawAvailable = 0;
  size_t mExpansionCount = 0;
  size_t mUnavailableFromSkip = 0;
  size_t mExpansionFreeAvailability = 0;
  uint32_t mCurrBlockIndex = 0;
  State mState = State::kActive;
  uint8_t mMemAccessCnt = 0;
  bool mExpansionCountCountdown = false;
  // Set to true when mNoSkipBlock is set and cleared when moving to the next
  // block.
  bool mSetNoSkipBlock = false;
  // Set when clearing mNoSkipBlock to defer block list modifications by one
  // block to allow consumers to move past the current next block pointer
  // safely.
  bool mShouldNotSkipFromCurrBlock = false;
  // Set to indicate that the next checkAvailable() call should always update
  // mAvailable (thus also re-checking consumers for overwrite) even if
  // mAvailable has sufficient space for the next operation.
  bool mRecheckAvailable = false;
};

/** Base class for Consumers of any ElementType. */
class ConsumerBase {
 public:
  // Move-only.
  ConsumerBase(const ConsumerBase &) = delete;
  ConsumerBase &operator=(const ConsumerBase &) = delete;
  ConsumerBase(ConsumerBase &&other) {
    *this = std::move(other);
  }
  ConsumerBase &operator=(ConsumerBase &&other) {
    if (&other != this) {
      if (other.mActive) {
        mRegion = other.mRegion;
        mQueue = other.mQueue;
        mDesc = other.mDesc;
        mRemoteNotifyFn = std::move(other.mRemoteNotifyFn);
        mMemAccess = other.mMemAccess;
        mOverwriteResetOffset = other.mOverwriteResetOffset;
        kBlockLayout = other.kBlockLayout;
        kBlockCapacity = other.kBlockCapacity;
        kDataOffset = other.kDataOffset;
        kMinIncrement = other.kMinIncrement;
        mAvailable = other.mAvailable;
        mPeeked = other.mPeeked;
        mPendingWrite = other.mPendingWrite;
        mHeadBlock = other.mHeadBlock;
        mCurrBlock = other.mCurrBlock;
        mCurrBlockIndex = other.mCurrBlockIndex;
        mBlockListEpoch = other.mBlockListEpoch;
        mUpdatedEpoch = other.mUpdatedEpoch;
        mCurrentFlags = other.mCurrentFlags;
        mActive = true;
        mMemAccessCnt = other.mMemAccessCnt;
        mInHandleOverwrite = other.mInHandleOverwrite;
      }
      other.mActive = false;
    }
    return *this;
  }

  virtual ~ConsumerBase();

  /**
   * Disables this instance. Should be called when the Producer has stopped for
   * any reason, including crashes, to prevent accessing potentially invalid
   * shared memory.
   */
  void disable();

  /**
   * Checks the current state of the Consumer.
   *
   * This API can be used to check whether an in-progress peek() operation is
   * still valid, i.e. the Producer hasn't overwritten this Consumer.
   *
   * @return pw::OkStatus() if state is ok. The following errors may be
   * returned:
   * - pw::Status::DataLoss(): The Consumer has been overwritten.
   * - pw::Status::Internal(): An unrecoverable memory error.
   * - pw::Status::Aborted(): The Producer is gone or this instance is empty.
   */
  pw::Status checkState() {
    ScopedEpochUpdate epochUpdate(*this);
    ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
    return checkStateInternal();
  }

  /**
   * If available, returns a span over the next available contiguous bytes;
   *
   * @param count The number of bytes to peek.
   * @return On success, a span over the next up-to-count contiguous bytes.
   */
  pw::Result<pw::ConstByteSpan> peek(size_t count) {
    ScopedEpochUpdate epochUpdate(*this);
    ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
    return peekInternal(count);
  }

  /**
   * Releases count bytes starting with bytes which have been peek()ed.
   *
   * @param count The number of bytes to release.
   * @return pw::OkStatus() on success. See checkState() for error conditions.
   */
  pw::Status release(size_t count) {
    ScopedEpochUpdate epochUpdate(*this);
    ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
    return releaseInternal(count);
  }

  /**
   * If available, pops data.size() bytes into the provided memory.
   *
   * @param data Span over the memory into which to pop data.
   * @return pw::OkStatus() on success. See checkState() for error conditions.
   */
  pw::Status pop(pw::ByteSpan data) {
    ScopedEpochUpdate epochUpdate(*this);
    ScopedMemoryAccess memAccessScope(mMemAccess, mMemAccessCnt);
    return popInternal(data);
  }

  /**
   * Syncs the read pointer to the write pointer minus an offset.
   *
   * Spans for existing peeked data are invalidated.
   *
   * @param offset The number of recent bytes to preserve. If greater than the
   * current size of the queue, resync() will fail.
   * @return pw::OkStatus() on success. See checkState() for error conditions.
   */
  pw::Status resync(size_t offset);

  /** @return the number of bytes available to read from the queue. */
  pw::Result<size_t> size();

  /** @return true iff the queue is empty. */
  pw::Result<bool> empty() {
    PW_TRY_ASSIGN(auto res, size());
    return res == 0;
  }

  /** @return true iff the producer can overwrite this consumer. */
  pw::Result<bool> isOverwritable();

 protected:
  /** Block header data used to calculate index and block advancements. */
  struct BlockHeaderData {
    BlockHeader *header;
    uint32_t nextBlockOffset;
    uint32_t prevBlockOffset;
    // NOTE: This write index is only relevant when determining whether or not
    // to skip based off of the skip index.
    uint32_t writeIndexOnSkip;
    uint32_t baseIndex;
    uint32_t skipIndex;
    uint32_t readInBlock = 0;
    uint32_t firstElementIndex;  // Only used for VariableDataConsumer.
    uint16_t blockCount;
    bool rejectUpdate = false;
  };

  /** RAII wrapper for updating the epoch. */
  struct ScopedEpochUpdate {
    ConsumerBase *self;
    explicit ScopedEpochUpdate(ConsumerBase &_self);
    ~ScopedEpochUpdate();
  };

  /** RAII wrapper for managing a boolean flag state. */
  struct ScopedFlag {
    bool &mFlag;
    explicit ScopedFlag(bool &flag) : mFlag(flag) {
      mFlag = true;
    }
    ~ScopedFlag() {
      mFlag = false;
    }
  };

  /**
   * A state snapshot that can be used to advance over the queue without
   * updating the consumer's shared memory state.
   */
  struct SimulatedState {
    BlockHeaderData headBlock;
    uint32_t readIndex;
    uint32_t correction;
    uint32_t blockIndex;
    uint32_t advanceOverReadIndex;

    static pw::Result<SimulatedState> create(ConsumerBase &consumer) {
      SimulatedState state{
          .headBlock = consumer.mHeadBlock,
          .readIndex = static_cast<uint32_t>(consumer.mDesc->readIndex),
          .correction = static_cast<uint32_t>(consumer.mDesc->indexCorrection),
          .blockIndex =
              (state.readIndex + state.correction) % consumer.kBlockCapacity,
          .advanceOverReadIndex = 0};
      PW_TRY(consumer.updateBlockHeaderData(state.headBlock, state.blockIndex,
                                            /*advanceOverReadIndex=*/0));
      return state;
    }
  };

  /**
   * Checks arguments before initializing.
   *
   * @param region The shared memory region containing the queue.
   * @param descRegion If not nullptr, the region containing the consumer
   * descriptor. Otherwise, the descriptor is in the primary region.
   * @param queueOffset The queue metadata in region.
   * @param descOffset The consumer descriptor in region.
   * @return On success, a pair of pointers to the Queue and ConsumerDesc.
   */
  static pw::Result<std::pair<Queue *, ConsumerDesc *>> checkArgs(
      const Region &region, const Region *descRegion, uint32_t queueOffset,
      uint32_t descOffset);

  /**
   * See {@link Consumer::createDynamic()} for most parameters.
   *
   * @param queue The Queue metadata in shared memory.
   * @param desc The ConsumerDesc in shared memory.
   * @param baseBlockLayout The layout of a block with 0 elements. This is
   * modified using the capacity obtained from queue and stored.
   * @param dataOffset The offset of the data from the start of BlockHeader.
   * @param remoteNotifyFn Function for notifying Consumers out-of-band only for
   * remote queues.
   */
  ConsumerBase(const Region &region, Queue &queue, ConsumerDesc &desc,
               pw::allocator::Layout baseBlockLayout, uint32_t dataOffset,
               size_t minIncrement, RemoteNotifyFn remoteNotifyFn,
               MemoryAccess *memAccess);

  /**
   * Converts from an offset to a block header.
   *
   * On failure, disables this instance and marks it finished in shared memory.
   *
   * @param methodName the name of the calling scope
   * @param fieldName the name of the field being looked up
   * @param offset the offset to convert
   * @param allowNull [optional] true if nullptr is a valid result
   * @return A pointer ot the block header, otherwise pw::Status::Internal()
   * indicating an unrecoverable memory error.
   */
  pw::Result<BlockHeader *> blockFromOffset(const char *methodName,
                                            const char *fieldName,
                                            uint32_t offset,
                                            bool allowNull = false);

  /**
   * One-time post-construction initialization.
   *
   * @param idOrNotifyFn The new instance's id for remote notifications or the
   * LocalNotifyFn for notifying it.
   * @param overwriteResetOffset [optional] When recovering from being
   * overwritten, the offset from the write index to attempt to sync to.
   * @return pw::OkStatus() on success.
   */
  pw::Status initialize(IdOrNotifyFn idOrNotifyFn,
                        std::optional<size_t> overwriteResetOffset);

  /** Implementation of checkState() without public API guards. */
  pw::Status checkStateInternal();

  /** Implementation of peek() without public API guards. */
  pw::Result<pw::ConstByteSpan> peekInternal(size_t count);

  /** Implementation of release() without public API guards. */
  pw::Status releaseInternal(size_t count);

  /** releaseInternal() without initial state check or notifications. */
  pw::Status releaseNoNotify(size_t count);

  /** Implementation of pop() without public API guards. */
  pw::Status popInternal(pw::ByteSpan data);

  /** popInternal() without initial state check or notifications. */
  pw::Status popNoNotify(pw::ByteSpan data);

  /**
   * Checks whether the queue has enough data to read.
   *
   * On success, reduces mAvailable by count.
   *
   * @param count The number of bytes to read.
   * @return pw::OkStatus() on success.
   */
  pw::Status checkAvailable(size_t count);

  /**
   * Advances the read index, possibly copying data out of the queue.
   *
   * @param count The number of bytes to advance.
   * @param buf [optional] The buffer to copy data into. The size is greater
   * than or equal to count.
   * @return The number of bytes actually advanced.
   */
  pw::Result<size_t> advanceReadIndex(size_t count,
                                      std::optional<pw::ByteSpan> buf,
                                      bool stopOnNextBlock = false);

  /**
   * Simulates advancing the read index by `count` bytes, optionally copying
   * data.
   *
   * This helper contains the core traversal and block transition logic. It does
   * not modify the shared read index `mDesc->readIndex`.
   *
   * @param state [in, out] The simulated consumer state to advance and update.
   * @param count The number of bytes to advance.
   * @param buf [optional] Buffer to copy data into.
   * @param stopOnNextBlock Iff true, stops advance at next block boundary.
   * @return The number of bytes actually advanced.
   */
  pw::Result<size_t> simulatedAdvance(
      SimulatedState &state, size_t count,
      std::optional<pw::ByteSpan> buf = std::nullopt,
      bool stopOnNextBlock = false);

  /**
   * Attempts to restore this instance to a valid state after being overwritten.
   *
   * If the block list epoch has not changed, attempts to fast forward the read
   * index. Otherwise, resyncs state to the producer, minus
   * mOverwriteResetOffset. Also handles cases where an overaggressive overwrite
   * flag can be ignored.
   *
   * @return Returns pw::OkStatus() if the overwrite flag can be ignored,
   * pw::Status::DataLoss() on successful fast-forward (or sync to producer),
   * and pw::Status::Aborted()/Internal() on other errors.
   */
  pw::Status handleOverwrite();

  /**
   * Updates mAvailable based on the current state in shared memory.
   *
   * @return pw::OkStatus() on success. See {@link #ConsumerBase::checkState()}
   * for error conditions.
   */
  pw::Status updateAvailable(bool log = false);

  /**
   * Rewinds from the producer's position to recover data.
   *
   * @param syncState The producer state to rewind from.
   * @param offset The number of recent bytes to attempt to recover.
   * @return The state to commit on success. See {@link
   * #ConsumerBase::handleOverwrite()} for error conditions.
   */
  pw::Result<SimulatedState> overwriteRewindFromSync(
      const SimulatedState &syncState, size_t offset);

  /**
   * Possibly updates the snapshot of state during overwrite recovery.
   *
   * The snapshot being updated is the state that will be recovered to on
   * success. This is virtual to allow VariableDataConsumer to handle it
   * differently.
   */
  virtual pw::Status updateRecoverySnapshot(SimulatedState &snapshot,
                                            const SimulatedState &current);

  /** Syncs to the producer. */
  pw::Status syncToProducer();

  /** Returns a snapshot of the producer state. */
  pw::Result<SimulatedState> getProducerSnapshot();

  /** Commits a SimulatedState to instance state and shared memory. */
  virtual void commitSimulatedState(const SimulatedState &state);

  /**
   * Attempts to sync to the producer, then returns pw::Status::DataLoss(). For
   * use in handleOverwrite().
   */
  pw::Status syncAndReportDataLoss() {
    PW_TRY(syncToProducer());
    return pw::Status::DataLoss();
  }

  /**
   * Possibly updates the block header data for moving through the queue.
   *
   * In the case that the producer has modified either the skip index
   * (exclusive) or the base index, the data may not be updated if this consumer
   * is intended to follow the old path through the queue, e.g. if the producer
   * skipped to a new block to avoid overwriting this consumer.
   *
   * @return pw::OkStatus() on success, otherwise propagates the error from
   * loadBlockHeader().
   */
  pw::Status updateBlockHeaderData(BlockHeaderData &data, uint32_t blockIndex,
                                   uint32_t advanceOverReadIndex);

  /**
   * Loads the data from a block header, validating it and updating the epoch.
   *
   * @param header The block header to load.
   * @return On success, the block header data. Otherwise, returns
   * pw::Status::DataLoss() if within overwrite handling or else either a
   * checkState() error or pw::Status::Internal(). In the final case, disables
   * this instance and notifies the producer.
   */
  pw::Result<BlockHeaderData> loadBlockHeader(BlockHeader &header);

  /** Populates a BlockHeaderData given a BlockHeader. */
  virtual BlockHeaderData makeBlockHeaderData(BlockHeader &header,
                                              uint32_t epoch);

  /**
   * @return On success, the current producer descriptor, otherwise:
   * - pw::Status::Aborted() if the producer marked the queue stopped in shared
   *   memory
   * - pw::Status::Internal() if the offset for the descriptor could not be
   *   converted to a valid pointer.
   */
  pw::Result<ProducerDesc *> getProducerDesc();

  /** @return The current queue capacity in bytes. */
  size_t capacity(std::optional<uint32_t> epoch = {});

  /** Disables this instance and notifies the producer. */
  void disableAndNotify();

  /** Notifies the Producer. */
  void notifyProducer(bool waking = true);

  /** Clears the producer flags. */
  void clearFlags();

  /** Reload producer flags during overwrite. */
  pw::Status reloadFlagsInFastForward();

  // Members fixed on construction.
  Region mRegion;
  RemoteNotifyFn mRemoteNotifyFn;
  pw::allocator::Layout kBlockLayout;
  Queue *mQueue;
  ConsumerDesc *mDesc;
  MemoryAccess *mMemAccess;
  size_t mOverwriteResetOffset;
  uint32_t kBlockCapacity;
  uint32_t kDataOffset;
  size_t kMinIncrement;

  BlockHeaderData mHeadBlock;
  BlockHeaderData mCurrBlock;
  size_t mAvailable = 0;
  std::optional<size_t> mPeeked;
  std::optional<size_t> mPendingWrite;
  uint32_t mCurrBlockIndex = 0;
  uint32_t mBlockListEpoch;
  // Temporary value updated through an API call and written to mBlockListEpoch
  // before returning.
  uint32_t mUpdatedEpoch;
  uint32_t mCurrentFlags = static_cast<uint32_t>(ProducerFlags::kNone);
  bool mActive = true;
  uint8_t mMemAccessCnt = 0;
  bool mInHandleOverwrite = false;
};

// Logs an error converting from an offset to a pointer.
void logOffsetError(const char *methodName, const char *fieldName);

// Returns the offset of the object from base.
inline uint32_t toOffset(uintptr_t base, void *ptr) {
  auto addr = reinterpret_cast<uintptr_t>(ptr);
  if (addr < base || addr - base > UINT32_MAX) {
    return kOffsetInvalid;
  }
  return static_cast<uint32_t>(addr - base);
}

template <typename Function>
inline void ProducerBase::forEachBlock(Function callback) const {
  if (mTailBlock == nullptr) return;
  const ShadowBlockNode *curr = mTailBlock;
  size_t count = 0;
  do {
    uint32_t offset = toOffset(mRegion.base, curr->blockHeader);
    callback(*curr, offset);
    curr = curr->next;
    count++;
  } while (curr != nullptr && curr != mTailBlock && count < mBlockCount);
}

/**
 * Safely casts an offset within a shared memory region to a pointer of type T.
 *
 * Checks that the base is non-null, that the offset is valid (not kOffsetInvalid),
 * that the entire object fits within the region boundaries, and that the address
 * satisfies the alignment requirement of T.
 *
 * @param base The base address of the shared memory region.
 * @param regionSize The size of the shared memory region in bytes.
 * @param offset The byte offset from base.
 * @return A pointer to T if valid, or nullptr if bounds or alignment checks fail.
 */
template <typename T>
inline T *fromOffsetSafe(uintptr_t base, size_t regionSize, uint32_t offset,
                         size_t objectSize = sizeof(T),
                         size_t objectAlignment = alignof(T)) {
  if (base == 0 || offset == kOffsetInvalid) {
    return nullptr;
  }
  if (objectSize <= regionSize && offset <= regionSize - objectSize) {
    uintptr_t addr = base + offset;
    if (objectAlignment == 0 || (addr % objectAlignment) == 0) {
      return reinterpret_cast<T *>(addr);
    }
  }
  return nullptr;
}

// Returns a pointer to the object at given offset from shmemBase or nullptr.
template <typename ObjType>
inline constexpr pw::Result<ObjType *> fromOffset(
    const Region &region, uint32_t offset, const char *methodName,
    const char *fieldName,
    pw::allocator::Layout layout = pw::allocator::Layout::Of<ObjType>(),
    bool allowNull = false) {
  if (offset == kOffsetInvalid && allowNull) {
    return nullptr;
  }
  // All objects that would be accessed this way are allocated with fixed alignment,
  // however we should still check against bad values at runtime.
  auto *ptr = fromOffsetSafe<ObjType>(region.base, region.size, offset,
                                      layout.size(), layout.alignment());
  if (ptr != nullptr) {
    return ptr;
  }
  internal::logOffsetError(methodName, fieldName);
  return pw::Status::Internal();
}

template <typename Fn, typename... Args>
void ProducerBase::forAllConsumers(uint16_t excludeMask, const Fn &fn,
                                   Args... args) {
  for (auto it = mConsumerList.begin(); it != mConsumerList.end();) {
    auto &node = static_cast<ConsumerNode &>(*it);
    auto consumerFlags = ::chre::AtomicUint32Ref(node.desc->sinkFlags).load();
    auto producerFlags = ::chre::AtomicUint32Ref(node.desc->sourceFlags).load();
    if (static_cast<uint16_t>(consumerFlags) ==
        static_cast<uint16_t>(internal::ConsumerFlags::kFinished)) {
      eraseConsumerNode(it);  // Moves node forward.
    } else {
      auto nextIt = std::next(it);
      // NOTE: producerFlag and consumerFlags are cached and passed in to
      // avoid an unnecessary load(). fn() may reload them if required.
      if (!isFlagInMask(node, producerFlags, consumerFlags, excludeMask)) {
        fn(node, producerFlags, args...);
      }
      it = nextIt;
    }
  }
}

}  // namespace internal
}  // namespace android::contexthub::data_flow
