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

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <numeric>
#include <optional>
#include <random>
#include <thread>
#include <utility>
#include <vector>

#include "data_flow/host/remote_consumer.h"
#include "data_flow/internal/queue_internal.h"
#include "data_flow/queue.h"
#include "data_flow/queue_defs.h"
#include "data_flow/untyped_queue.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "pw_allocator/allocator_as_pool.h"
#include "pw_allocator/first_fit.h"
#include "pw_bytes/span.h"
#include "pw_log/log.h"

namespace android::contexthub::data_flow {

template <typename ProducerType>
class ProducerPeerBase {
 public:
  explicit ProducerPeerBase(ProducerType &producer) : mProducer(producer) {}

  internal::ProducerBase *producerBase() const {
    return static_cast<internal::ProducerBase *>(&mProducer);
  }

  internal::ShadowBlockNode *currBlock() const {
    return mProducer.mCurrBlock;
  }
  internal::ShadowBlockNode *tailBlock() const {
    return mProducer.mTailBlock;
  }
  internal::ShadowBlockNode *noSkipBlock() const {
    return mProducer.mNoSkipBlock;
  }
  uint32_t localWriteIndex() const {
    return mProducer.mWriteIndex;
  }
  uint32_t localIndexCorrection() const {
    return mProducer.mIndexCorrection;
  }
  size_t blockCount() const {
    return mProducer.mBlockCount;
  }
  size_t rawBlockCapacity() const {
    return mProducer.kBlockCapacity;
  }

  bool verifyShadowIntegrity() const {
    auto *head = mProducer.mCurrBlock;
    if (!head) {
      return false;
    }
    size_t traversedCount = 0;
    auto *curr = head;
    do {
      traversedCount++;
      auto expectedOffset =
          internal::toOffset(mProducer.mRegion.base, curr->next->blockHeader);
      auto actualOffset =
          ::chre::AtomicUint32Ref(curr->blockHeader->nextBlockOffsetBytes)
              .load();
      if (expectedOffset != actualOffset) {
        PW_LOG_ERROR(
            "verifyShadowIntegrity: Link discrepancy! Traversed: %zu, Expected "
            "SM offset: %u, Actual SM offset: %u",
            traversedCount, expectedOffset, actualOffset);
        return false;
      }
      curr = curr->next;
    } while (curr != head && traversedCount <= mProducer.mBlockCount);

    if (traversedCount != mProducer.mBlockCount) {
      PW_LOG_ERROR(
          "verifyShadowIntegrity: Count discrepancy! Traversed: %zu, Expected "
          "count: %zu",
          traversedCount, mProducer.mBlockCount);
      return false;
    }
    return true;
  }

  pw::Result<uint32_t> writeIndex() const {
    PW_TRY_ASSIGN(
        auto *desc,
        internal::fromOffset<internal::ProducerDesc>(
            mProducer.mRegion,
            ::chre::AtomicUint32Ref(mProducer.mQueue->sourceMetadataOffsetBytes)
                .load(),
            "VarDataProducerPeer::writeIndex", "producerDesc",
            mProducer.kBlockLayout, /*allowNull=*/false));
    return ::chre::AtomicUint32Ref(desc->writeIndex).load();
  }

  pw::Result<uint32_t> getPendingWrite() const {
    PW_TRY_ASSIGN(
        auto *desc,
        internal::fromOffset<internal::ProducerDesc>(
            mProducer.mRegion,
            ::chre::AtomicUint32Ref(mProducer.mQueue->sourceMetadataOffsetBytes)
                .load(),
            "ProducerPeerBase::getPendingWrite", "producerDesc",
            mProducer.kBlockLayout, /*allowNull=*/false));
    return internal::getPendingWrite(*desc);
  }

  pw::Status updateBaseIndex(internal::ShadowBlockNode *node,
                             uint32_t newBaseIndex) {
    return mProducer.updateBaseIndex(node, newBaseIndex);
  }

  pw::Status updateSkipIndex(internal::ShadowBlockNode *node,
                             uint32_t newSkipIndex) {
    return mProducer.updateSkipIndex(node, newSkipIndex);
  }

  template <typename Fn, typename... Args>
  void forAllConsumers(uint16_t excludeMask, const Fn &fn, Args... args) {
    this->mProducer.forAllConsumers(excludeMask, fn, args...);
  }

 protected:
  ProducerType &mProducer;
};

template <typename ElementType>
class ProducerPeer : public ProducerPeerBase<Producer<ElementType>> {
 public:
  explicit ProducerPeer(Producer<ElementType> &producer)
      : ProducerPeerBase<Producer<ElementType>>(producer) {}
};

class VarDataProducerPeer : public ProducerPeerBase<VariableDataProducer> {
 public:
  explicit VarDataProducerPeer(VariableDataProducer &producer)
      : ProducerPeerBase<VariableDataProducer>(producer) {}
};

template <typename ConsumerType>
class ConsumerPeerBase {
 public:
  explicit ConsumerPeerBase(ConsumerType &consumer) : mConsumer(consumer) {}

  uint32_t readIndex() const {
    return ::chre::AtomicUint32Ref(mConsumer.mDesc->readIndex).load();
  }

 protected:
  ConsumerType &mConsumer;
};

template <typename ElementType>
class ConsumerPeer : public ConsumerPeerBase<Consumer<ElementType>> {
 public:
  explicit ConsumerPeer(Consumer<ElementType> &consumer)
      : ConsumerPeerBase<Consumer<ElementType>>(consumer) {}
};

class VarDataConsumerPeer : public ConsumerPeerBase<VariableDataConsumer> {
 public:
  explicit VarDataConsumerPeer(VariableDataConsumer &consumer)
      : ConsumerPeerBase<VariableDataConsumer>(consumer) {}
};

namespace {

// Checks that a Result<T> is OK and its value equals an expected one.
#define EXPECT_RESULT_EQ(res, expected)         \
  do {                                          \
    auto result = (res);                        \
    ASSERT_EQ(result.status(), pw::OkStatus()); \
    EXPECT_EQ(*result, (expected));             \
  } while (0)

constexpr LocalNotifyArgs kEmptyLocalNotifyArgs = {
    .fn = [](void * /*context*/) { return; },
    .ctx = nullptr};

RemoteNotifyFn getEmptyRemoteNotifyFn() {
  return [](const RemoteEndpointId & /*id*/, bool /*waking*/) { return; };
}

RemoteEndpointId getId(long endpointId) {
  return {.aidlId = {.hubId = 0, .endpointId = endpointId}};
}

class TestDataNotifier : public DataNotifier {
 public:
  TestDataNotifier() = default;
  virtual ~TestDataNotifier() {
    stopAll();
  }

  virtual void stopAll() {}
};

class QueueTest : public ::testing::Test {
 protected:
  static constexpr size_t kBlockCapacity = 32;
  static constexpr size_t kVarDataBlockCapacity = 128;
  static constexpr size_t kBaseMinBlockCount = 3;
  static constexpr size_t kBaseMaxBlockCount = 3;

  void SetUp() override {
    mStorage.resize(8192);
    std::fill(mStorage.begin(), mStorage.end(), std::byte(0));
    mAllocator.Init(pw::ByteSpan(mStorage.data(), mStorage.size()));
    mDataNotifier = std::make_unique<TestDataNotifier>();
  }

  void TearDown() override {
    if (mDataNotifier) {
      mDataNotifier->stopAll();
    }
    mConsumers.clear();
    mVarDataConsumers.clear();
    mUntypedConsumers.clear();
    mProducer.reset();
    mVarDataProducer.reset();
    mUntypedProducer.reset();
    mDataNotifier.reset();
  }

  void setNotifier(std::unique_ptr<TestDataNotifier> notifier) {
    mDataNotifier = std::move(notifier);
  }

  TestDataNotifier &getNotifier() {
    return *mDataNotifier;
  }

  uintptr_t base() {
    return reinterpret_cast<uintptr_t>(mStorage.data());
  }

  uint32_t size() {
    return mStorage.size();
  }

  pw::Result<Producer<int>> createLocalProducer(LocalNotifyArgs notifyArgs) {
    return Producer<int>::createLocal(
        {{.base = base(), .size = size()}, .allocator = &mAllocator},
        kBlockCapacity, kBaseMaxBlockCount, kBaseMinBlockCount, *mDataNotifier,
        notifyArgs);
  }

  pw::Result<VariableDataProducer> createLocalVarDataProducer(
      LocalNotifyArgs notifyArgs, size_t elementAlignment = 1) {
    return VariableDataProducer::createLocal(
        {{.base = base(), .size = size()}, .allocator = &mAllocator},
        kVarDataBlockCapacity, kBaseMaxBlockCount, kBaseMinBlockCount,
        *mDataNotifier, notifyArgs, /*memAccess=*/nullptr,
        /*localAllocator=*/nullptr, elementAlignment);
  }

  pw::Result<VariableDataProducer> createRemoteVarDataProducer(
      RemoteNotifyArgs notifyArgs, size_t elementAlignment = 1) {
    return VariableDataProducer::createRemote(
        {{.base = base(), .size = size()}, .allocator = &mAllocator},
        kVarDataBlockCapacity, kBaseMaxBlockCount, kBaseMinBlockCount,
        *mDataNotifier, std::move(notifyArgs), /*memAccess=*/nullptr,
        /*localAllocator=*/nullptr, elementAlignment);
  }

  pw::Result<Producer<int>> createRemoteProducer(RemoteNotifyArgs notifyArgs) {
    return Producer<int>::createRemote(
        {{.base = base(), .size = size()}, .allocator = &mAllocator},
        kBlockCapacity, kBaseMaxBlockCount, kBaseMinBlockCount, *mDataNotifier,
        std::move(notifyArgs));
  }

  pw::Result<Consumer<int>> createLocalConsumer(
      const RemoteEndpointId &id, LocalNotifyArgs notifyArgs,
      ConsumerPolicyBuilder &policyBuilder) {
    PW_TRY_ASSIGN(
        uint32_t descOffset,
        mProducer->getConsumerManager().addConsumer(id, policyBuilder));
    return Consumer<int>::createLocal({.base = base(), .size = size()},
                                      mProducer->getQueueOffset(), descOffset,
                                      notifyArgs);
  }

  pw::Result<VariableDataConsumer> createLocalVarDataConsumer(
      const RemoteEndpointId &id, LocalNotifyArgs notifyArgs,
      ConsumerPolicyBuilder &policyBuilder) {
    PW_TRY_ASSIGN(
        uint32_t descOffset,
        mVarDataProducer->getConsumerManager().addConsumer(id, policyBuilder));
    return VariableDataConsumer::createLocal({.base = base(), .size = size()},
                                             mVarDataProducer->getQueueOffset(),
                                             descOffset, notifyArgs);
  }

  pw::Result<Consumer<int>> createRemoteConsumer(
      RemoteNotifyArgs notifyArgs, ConsumerPolicyBuilder &policyBuilder) {
    PW_TRY_ASSIGN(uint32_t descOffset,
                  mProducer->getConsumerManager().addConsumer(notifyArgs.id,
                                                              policyBuilder));
    return Consumer<int>::createRemote({.base = base(), .size = size()},
                                       /*descRegion=*/{},
                                       mProducer->getQueueOffset(), descOffset,
                                       std::move(notifyArgs));
  }

  pw::Result<VariableDataConsumer> createRemoteVarDataConsumer(
      RemoteNotifyArgs notifyArgs, ConsumerPolicyBuilder &policyBuilder) {
    PW_TRY_ASSIGN(uint32_t descOffset,
                  mVarDataProducer->getConsumerManager().addConsumer(
                      notifyArgs.id, policyBuilder));
    return VariableDataConsumer::createRemote(
        {.base = base(), .size = size()}, /*descRegion=*/{},
        mVarDataProducer->getQueueOffset(), descOffset, std::move(notifyArgs));
  }

  pw::Result<VariableDataConsumer> createHostVarDataConsumer(
      RemoteNotifyArgs notifyArgs, ConsumerPolicyBuilder &policyBuilder) {
    PW_TRY_ASSIGN(uint32_t descOffset,
                  mVarDataProducer->getConsumerManager().addConsumer(
                      notifyArgs.id, policyBuilder));
    PW_TRY_ASSIGN(auto consumer,
                  ::android::contexthub::data_flow::createRemoteConsumer(
                      {.base = base(), .size = size()}, /*descRegion=*/{},
                      mVarDataProducer->getQueueOffset(), descOffset,
                      std::move(notifyArgs)));
    bool isVarDataConsumer =
        std::holds_alternative<VariableDataConsumer>(consumer);
    EXPECT_TRUE(isVarDataConsumer);
    if (!isVarDataConsumer) {
      return pw::Status::Internal();
    }
    return std::get<VariableDataConsumer>(std::move(consumer));
  }

  pw::Result<UntypedConsumer> createHostUntypedConsumer(
      RemoteNotifyArgs notifyArgs, ConsumerPolicyBuilder &policyBuilder) {
    PW_TRY_ASSIGN(uint32_t descOffset,
                  mProducer->getConsumerManager().addConsumer(notifyArgs.id,
                                                              policyBuilder));
    PW_TRY_ASSIGN(
        auto consumer,
        ::android::contexthub::data_flow::createRemoteConsumer(
            {.base = base(), .size = size()}, /*descRegion=*/{},
            mProducer->getQueueOffset(), descOffset, std::move(notifyArgs)));
    bool isUntypedConsumer = std::holds_alternative<UntypedConsumer>(consumer);
    EXPECT_TRUE(isUntypedConsumer);
    if (!isUntypedConsumer) {
      return pw::Status::Internal();
    }
    return std::get<UntypedConsumer>(std::move(consumer));
  }

  void initLocalProducer(LocalNotifyArgs notifyArgs) {
    auto maybeProducer = createLocalProducer(notifyArgs);
    ASSERT_EQ(maybeProducer.status(), pw::OkStatus());
    mProducer.emplace(std::move(*maybeProducer));
  }

  void initRemoteProducer(RemoteNotifyArgs notifyArgs) {
    auto maybeProducer = createRemoteProducer(std::move(notifyArgs));
    ASSERT_EQ(maybeProducer.status(), pw::OkStatus());
    mProducer.emplace(std::move(*maybeProducer));
  }

  void initLocalVarDataProducer(LocalNotifyArgs notifyArgs,
                                size_t elementAlignment = 1) {
    auto maybeProducer =
        createLocalVarDataProducer(notifyArgs, elementAlignment);
    ASSERT_EQ(maybeProducer.status(), pw::OkStatus());
    mVarDataProducer.emplace(std::move(*maybeProducer));
  }

  void initRemoteVarDataProducer(RemoteNotifyArgs notifyArgs,
                                 size_t elementAlignment = 1) {
    auto maybeProducer =
        createRemoteVarDataProducer(std::move(notifyArgs), elementAlignment);
    ASSERT_EQ(maybeProducer.status(), pw::OkStatus());
    mVarDataProducer.emplace(std::move(*maybeProducer));
  }

  void initRemoteConsumer(RemoteNotifyArgs notifyArgs,
                          ConsumerPolicyBuilder &policyBuilder) {
    auto maybeConsumer =
        createRemoteConsumer(std::move(notifyArgs), policyBuilder);
    ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
    mConsumers.emplace_back(std::move(*maybeConsumer));
  }

  // Initializes the producer with endpoint id 0 and consumers with endpoint
  // ids 1, 2, ...
  void initLocalEndpoints(
      LocalNotifyArgs producerNotifyArgs,
      std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>>
          &consumerArgs) {
    initLocalProducer(producerNotifyArgs);
    for (auto i = 0; i < consumerArgs.size(); ++i) {
      auto maybeConsumer = createLocalConsumer(
          getId(i + 1), consumerArgs[i].first, consumerArgs[i].second);
      ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
      mConsumers.emplace_back(std::move(*maybeConsumer));
    }
  }

  // Initializes the producer with endpoint id 0 and consumers with endpoint
  // ids 1, 2, ...
  void initLocalVarDataEndpoints(
      LocalNotifyArgs producerNotifyArgs,
      std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>>
          &consumerArgs,
      size_t elementAlignment = 1) {
    initLocalVarDataProducer(producerNotifyArgs, elementAlignment);
    for (auto i = 0; i < consumerArgs.size(); ++i) {
      auto maybeConsumer = createLocalVarDataConsumer(
          getId(i + 1), consumerArgs[i].first, consumerArgs[i].second);
      ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
      mVarDataConsumers.emplace_back(std::move(*maybeConsumer));
    }
  }

  // Initializes the producer with endpoint id 0 and consumers with endpoint
  // ids 1, 2, ...
  void initRemoteEndpoints(
      RemoteNotifyFn producerNotifyFn,
      std::vector<std::pair<RemoteNotifyFn, ConsumerPolicyBuilder>>
          &consumerArgs) {
    initRemoteProducer({.fn = std::move(producerNotifyFn), .id = getId(0)});
    for (auto i = 0; i < consumerArgs.size(); ++i) {
      initRemoteConsumer(
          {.fn = std::move(consumerArgs[i].first), .id = getId(i + 1)},
          consumerArgs[i].second);
    }
  }

  std::vector<std::byte> mStorage;
  pw::allocator::FirstFitAllocator<> mAllocator;
  std::unique_ptr<TestDataNotifier> mDataNotifier;
  std::optional<Producer<int>> mProducer;
  std::optional<VariableDataProducer> mVarDataProducer;
  std::optional<UntypedProducer> mUntypedProducer;
  std::vector<Consumer<int>> mConsumers;
  std::vector<VariableDataConsumer> mVarDataConsumers;
  std::vector<UntypedConsumer> mUntypedConsumers;
};

TEST_F(QueueTest, ProducerCreateLocalAndDestroy) {
  EXPECT_EQ(createLocalProducer(kEmptyLocalNotifyArgs).status(),
            pw::OkStatus());
}

TEST_F(QueueTest, ProducerCreateRemoteAndDestroy) {
  RemoteNotifyArgs args = {.fn = getEmptyRemoteNotifyFn(), .id = getId(0)};
  EXPECT_EQ(createRemoteProducer(std::move(args)).status(), pw::OkStatus());
}

TEST_F(QueueTest, ProducerCreateFailureToAllocateBlockRing) {
  // Allocate all remaining memory.
  std::vector<void *> tmps;
  auto layout = internal::blockLayout<int>(kBlockCapacity);
  auto *tmp = mAllocator.Allocate(layout);
  while (tmp) {
    tmps.push_back(tmp);
    tmp = mAllocator.Allocate(layout);
  }
  EXPECT_EQ(createLocalProducer(kEmptyLocalNotifyArgs).status(),
            pw::Status::ResourceExhausted());
  // Deallocate the allocated memory to avoid allocator crashing on destruction.
  for (auto *tmp : tmps) {
    mAllocator.Deallocate(tmp);
  }
}

TEST_F(QueueTest, ProducerCreateLocalFailureInvalidNotifyFn) {
  EXPECT_EQ(createLocalProducer({.fn = nullptr, .ctx = nullptr}).status(),
            pw::Status::InvalidArgument());
}

TEST_F(QueueTest, ProducerCreateRemoteFailureInvalidNotifyFn) {
  EXPECT_EQ(createRemoteProducer({}).status(), pw::Status::InvalidArgument());
}

TEST_F(QueueTest, ConsumerManagerAddConsumerSuccess) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  auto consumerManager = mProducer->getConsumerManager();

  ConsumerPolicyBuilder policyBuilder;
  pw::Result<uint32_t> result =
      consumerManager.addConsumer(getId(0), policyBuilder);
  EXPECT_EQ(result.status(), pw::OkStatus());
  EXPECT_NE(*result, internal::kOffsetInvalid);

  int consumerCount = 0;
  ProducerPeer(*mProducer)
      .forAllConsumers(
          /*excludeMask=*/0,
          [&](internal::ConsumerNode &, uint32_t) { consumerCount++; });
  EXPECT_EQ(consumerCount, 1);
}

TEST_F(QueueTest, ConsumerManagerAddConsumerFailureNoMemory) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  auto consumerManager = mProducer->getConsumerManager();

  // Allocate all remaining memory.
  std::vector<void *> tmps;
  auto layout = pw::allocator::Layout::Of<internal::ConsumerDesc>();
  auto *tmp = mAllocator.Allocate(layout);
  while (tmp) {
    tmps.push_back(tmp);
    tmp = mAllocator.Allocate(layout);
  }
  ConsumerPolicyBuilder policyBuilder;
  pw::Result<uint32_t> result =
      consumerManager.addConsumer(getId(0), policyBuilder);
  EXPECT_EQ(result.status(), pw::Status::ResourceExhausted());
  for (auto *tmp : tmps) {
    mAllocator.Deallocate(tmp);
  }
}

TEST_F(QueueTest, ConsumerManagerAddConsumerSeparateRegionSuccess) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  auto consumerManager = mProducer->getConsumerManager();

  // Ensure that no consumer descriptor can be allocated from the main region.
  std::vector<void *> tmps;
  void *tmp = nullptr;
  do {
    tmp = mAllocator.Allocate(
        pw::allocator::Layout::Of<internal::ConsumerDesc>());
    if (tmp) {
      tmps.push_back(tmp);
    }
  } while (tmp);
  // Make sure a consumer node can still be allocated.
  while (!tmps.empty()) {
    tmp = mAllocator.Allocate(
        pw::allocator::Layout::Of<internal::ConsumerNode>());
    if (tmp) {
      mAllocator.Deallocate(tmp);
      break;
    }
    mAllocator.Deallocate(tmps.back());
    tmps.pop_back();
  };

  std::vector<std::byte> storage(1024);
  pw::allocator::FirstFitAllocator<> allocator(storage);
  pw::allocator::AllocatorAsPool adapter(
      allocator, pw::allocator::Layout::Of<internal::ConsumerDesc>());
  PoolRegion region = {{.base = reinterpret_cast<uintptr_t>(storage.data()),
                        .size = static_cast<uint32_t>(storage.size())},
                       .pool = &adapter};
  ConsumerPolicyBuilder policyBuilder;
  pw::Result<uint32_t> result =
      consumerManager.addConsumer(getId(0), policyBuilder, &region);
  EXPECT_EQ(result.status(), pw::OkStatus());
  EXPECT_NE(*result, internal::kOffsetInvalid);

  int consumerCount = 0;
  ProducerPeer(*mProducer)
      .forAllConsumers(
          /*excludeMask=*/0,
          [&](internal::ConsumerNode &, uint32_t) { consumerCount++; });
  EXPECT_EQ(consumerCount, 1);

  // Destroy the producer to ensure that the consumer is deallocated before the
  // allocator is destroyed.
  mProducer.reset();

  // Deallocate the allocated memory.
  for (auto *tmp : tmps) {
    mAllocator.Deallocate(tmp);
  }
}

TEST_F(QueueTest, ConsumerManagerAddConsumerNodeSeparateAllocatorSuccess) {
  // Create a separate allocator for ConsumerNodes.
  std::vector<std::byte> nodeStorage(1024);
  pw::allocator::FirstFitAllocator<> nodeAllocator(nodeStorage);

  // Create producer passing the separate allocator
  auto maybeProducer = Producer<int>::createLocal(
      {{.base = base(), .size = size()}, .allocator = &mAllocator},
      kBlockCapacity, kBaseMaxBlockCount, kBaseMinBlockCount, *mDataNotifier,
      kEmptyLocalNotifyArgs, /*memAccess=*/nullptr, &nodeAllocator);
  ASSERT_EQ(maybeProducer.status(), pw::OkStatus());

  auto consumerManager = maybeProducer->getConsumerManager();
  ConsumerPolicyBuilder policyBuilder;

  // Add consumer
  pw::Result<uint32_t> result =
      consumerManager.addConsumer(getId(1), policyBuilder);
  EXPECT_EQ(result.status(), pw::OkStatus());

  // Verify that it was allocated from the separate allocator by asserting
  // that the node's pointer address falls within the allocator's buffer bounds.
  uintptr_t nodeStorageStart = reinterpret_cast<uintptr_t>(nodeStorage.data());
  uintptr_t nodeStorageEnd = nodeStorageStart + nodeStorage.size();

  internal::ConsumerNode *nodePtr = nullptr;
  auto targetId = getId(1);
  ProducerPeer<int>(*maybeProducer)
      .forAllConsumers(0, [&](internal::ConsumerNode &node, uint32_t) {
        if (node.id.aidlId.endpointId == targetId.aidlId.endpointId) {
          nodePtr = &node;
        }
      });
  ASSERT_NE(nodePtr, nullptr);
  uintptr_t nodeAddr = reinterpret_cast<uintptr_t>(nodePtr);
  EXPECT_GE(nodeAddr, nodeStorageStart);
  EXPECT_LT(nodeAddr, nodeStorageEnd);
}

TEST_F(QueueTest, ConsumerManagerPruneConsumersSuccess) {
  initRemoteProducer({.fn = getEmptyRemoteNotifyFn(), .id = getId(0)});
  RemoteEndpointId consumerId = getId(1);
  initRemoteConsumer({.fn = getEmptyRemoteNotifyFn(), .id = consumerId},
                     ConsumerPolicyBuilder().setOverwritable());
  auto consumerManager = mProducer->getConsumerManager();

  EXPECT_EQ(consumerManager
                .pruneConsumers([&](const RemoteEndpointId &id) {
                  return id.aidlId.endpointId == consumerId.aidlId.endpointId;
                })
                .status(),
            pw::OkStatus());

  int consumerCount = 0;
  ProducerPeer(*mProducer)
      .forAllConsumers(
          /*excludeMask=*/0,
          [&](internal::ConsumerNode &, uint32_t) { consumerCount++; });
  EXPECT_EQ(consumerCount, 0);
}

TEST_F(QueueTest, ConsumerManagerPruneConsumersSuccessMultiple) {
  std::vector<std::pair<RemoteNotifyFn, ConsumerPolicyBuilder>> consumerArgs;
  for (int i = 0; i < 3; ++i) {
    consumerArgs.emplace_back(getEmptyRemoteNotifyFn(),
                              ConsumerPolicyBuilder().setOverwritable());
  }
  initRemoteEndpoints(getEmptyRemoteNotifyFn(), consumerArgs);
  auto consumerManager = mProducer->getConsumerManager();

  // Prune the consumers with id 1 and 3.
  RemoteEndpointId consumerId2{.aidlId = {.hubId = 0, .endpointId = 2}};
  EXPECT_EQ(consumerManager
                .pruneConsumers([&](const RemoteEndpointId &id) {
                  return id.aidlId.endpointId == 1 || id.aidlId.endpointId == 3;
                })
                .status(),
            pw::OkStatus());

  int consumerCount = 0;
  bool foundConsumer2 = false;
  ProducerPeer(*mProducer)
      .forAllConsumers(
          /*excludeMask=*/0, [&](internal::ConsumerNode &node, uint32_t) {
            consumerCount++;
            foundConsumer2 =
                node.id.aidlId.endpointId == consumerId2.aidlId.endpointId;
          });
  EXPECT_EQ(consumerCount, 1);
  EXPECT_TRUE(foundConsumer2);
}

TEST_F(QueueTest, ConsumerManagerPruneConsumersReturnsPrunedCount) {
  std::vector<std::pair<RemoteNotifyFn, ConsumerPolicyBuilder>> consumerArgs;
  for (int i = 0; i < 3; ++i) {
    consumerArgs.emplace_back(getEmptyRemoteNotifyFn(),
                              ConsumerPolicyBuilder().setOverwritable());
  }
  initRemoteEndpoints(getEmptyRemoteNotifyFn(), consumerArgs);
  auto consumerManager = mProducer->getConsumerManager();

  auto noMatchResult = consumerManager.pruneConsumers(
      [](const RemoteEndpointId &) { return false; });
  ASSERT_TRUE(noMatchResult.ok());
  EXPECT_EQ(*noMatchResult, 0u);

  auto matchResult =
      consumerManager.pruneConsumers([](const RemoteEndpointId &id) {
        return id.aidlId.endpointId == 1 || id.aidlId.endpointId == 3;
      });
  ASSERT_TRUE(matchResult.ok());
  EXPECT_EQ(*matchResult, 2u);
}

TEST_F(QueueTest, ConsumerManagerForAllConsumersExcludeMask) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  auto consumerManager = mProducer->getConsumerManager();

  ConsumerPolicyBuilder policyBuilder;
  pw::Result<uint32_t> result =
      consumerManager.addConsumer(getId(0), policyBuilder);
  ASSERT_EQ(result.status(), pw::OkStatus());

  int consumerCount = 0;
  uint32_t mask = static_cast<uint32_t>(internal::ProducerFlags::kPendingInit);
  ProducerPeer(*mProducer)
      .forAllConsumers(
          mask, [&](internal::ConsumerNode &, uint32_t) { consumerCount++; });
  EXPECT_EQ(consumerCount, 0);
}

TEST_F(QueueTest, ConsumerCreateLocalAndDestroy) {
  // First create a Producer so that on destruction it iterates through the
  // consumers and cleans up the consumer descriptor. This also tests that
  // ConsumerManager::forAllConsumers() cleans up gracefully removed Consumers
  // as expected.
  initLocalProducer(kEmptyLocalNotifyArgs);

  ConsumerPolicyBuilder policyBuilder;
  EXPECT_EQ(createLocalConsumer(getId(0), kEmptyLocalNotifyArgs, policyBuilder)
                .status(),
            pw::OkStatus());
}

TEST_F(QueueTest, ConsumerCreateRemoteAndDestroy) {
  // First create a Producer so that on destruction it iterates through the
  // consumers and cleans up the consumer descriptor. This also tests that
  // ConsumerManager::forAllConsumers() cleans up gracefully removed Consumers
  // as expected.
  RemoteNotifyArgs args = {.fn = getEmptyRemoteNotifyFn(), .id = getId(0)};
  initRemoteProducer(std::move(args));

  ConsumerPolicyBuilder policyBuilder;
  args = {.fn = getEmptyRemoteNotifyFn(), .id = getId(1)};
  EXPECT_EQ(createRemoteConsumer(std::move(args), policyBuilder).status(),
            pw::OkStatus());
}

TEST_F(QueueTest, PushPopNonoverwritableConsumer) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);
  EXPECT_RESULT_EQ(mConsumers[0].isOverwritable(), false);

  EXPECT_EQ(mProducer->size(), 0);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 0);
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  EXPECT_EQ(mProducer->push(1), pw::OkStatus());
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  EXPECT_EQ(mProducer->size(), 1);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 1);
  EXPECT_RESULT_EQ(mConsumers[0].pop(), 1);
  EXPECT_EQ(mProducer->size(), 0);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 0);
}

TEST_F(QueueTest, PushPopOverwritableConsumer) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);
  EXPECT_RESULT_EQ(mConsumers[0].isOverwritable(), true);

  EXPECT_EQ(mProducer->size(), 0);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 0);
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  EXPECT_EQ(mProducer->push(1), pw::OkStatus());
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  EXPECT_EQ(mProducer->size(), 1);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 1);
  EXPECT_RESULT_EQ(mConsumers[0].pop(), 1);
  EXPECT_EQ(mProducer->size(), 0);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 0);
}

TEST_F(QueueTest, PushBlockedNonOverwritableConsumer) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Fill the queue to the point of blocking the producer. Pushing a single
  // element after should fail.
  std::vector<int> data(mProducer->capacity());
  for (int i = 0; i < data.size(); ++i) {
    data[i] = i;
  }
  auto res = mProducer->push(data);
  EXPECT_EQ(res.status(), pw::OkStatus());
  EXPECT_EQ(res.value(), data.size());
  EXPECT_EQ(mProducer->size(), mProducer->capacity());
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  EXPECT_EQ(mProducer->push(1), pw::Status::Unavailable());
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  EXPECT_RESULT_EQ(mConsumers[0].size(), mProducer->capacity());
  std::vector<int> output(data.size());
  EXPECT_EQ(mConsumers[0].pop(output), pw::OkStatus());
  EXPECT_EQ(output, data);
  EXPECT_EQ(mProducer->size(), 0);
}

TEST_F(QueueTest, PushBlockedNonOverwritableConsumerExpandQueue) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  mProducer->setMaxBlockCountTarget(kBaseMaxBlockCount + 1);

  // Fill the queue to its initial capacity.
  size_t initialCapacity = mProducer->capacity();
  std::vector<int> data(initialCapacity);
  for (int i = 0; i < data.size(); ++i) {
    data[i] = i;
  }
  EXPECT_RESULT_EQ(mProducer->push(data), data.size());
  EXPECT_EQ(mProducer->size(), initialCapacity);

  // Pushing a single element after should succeed, expanding the queue.
  EXPECT_EQ(mProducer->push(1), pw::OkStatus());
  EXPECT_EQ(mProducer->size(), initialCapacity + 1);
  EXPECT_EQ(mProducer->capacity(), initialCapacity + kBlockCapacity);
  EXPECT_RESULT_EQ(mConsumers[0].size(), initialCapacity + 1);

  std::vector<int> expectedData = data;
  expectedData.push_back(1);
  std::vector<int> output(expectedData.size());
  EXPECT_EQ(mConsumers[0].pop(output), pw::OkStatus());
  EXPECT_EQ(output, expectedData);
  EXPECT_EQ(mProducer->size(), 0);
}

TEST_F(QueueTest,
       PushBlockedNonOverwritableConsumerExpandQueueSlowAndFastConsumer) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()},
       {kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  mProducer->setMaxBlockCountTarget(kBaseMaxBlockCount + 1);

  // Fill the queue to its initial capacity.
  size_t initialCapacity = mProducer->capacity();
  std::vector<int> data(initialCapacity);
  for (int i = 0; i < data.size(); ++i) {
    data[i] = i;
  }
  EXPECT_RESULT_EQ(mProducer->push(data), data.size());
  EXPECT_EQ(mProducer->size(), initialCapacity);

  // Have one of the consumers read all of the existing data. This will put it
  // back to the same position in the first block as the slow consumer.
  std::vector<int> expectedData = data;
  std::vector<int> output(expectedData.size());
  EXPECT_EQ(mConsumers[1].pop(output), pw::OkStatus());
  EXPECT_EQ(output, expectedData);
  EXPECT_EQ(mProducer->size(), initialCapacity);

  // Pushing a single element after should succeed, expanding the queue.
  EXPECT_EQ(mProducer->push(0xdeadbeef), pw::OkStatus());
  EXPECT_EQ(mProducer->size(), initialCapacity + 1);
  EXPECT_EQ(mProducer->capacity(), initialCapacity + kBlockCapacity);
  EXPECT_RESULT_EQ(mConsumers[0].size(), initialCapacity + 1);
  EXPECT_RESULT_EQ(mConsumers[1].size(), 1);

  // Check that the slow consumer can pop everything.
  expectedData = data;
  expectedData.push_back(0xdeadbeef);
  output.resize(expectedData.size());
  EXPECT_EQ(mConsumers[0].pop(output), pw::OkStatus());
  EXPECT_EQ(output, expectedData);

  // Check that the fast consumer can pop the last element.
  output.resize(1);
  EXPECT_EQ(mConsumers[1].pop(output), pw::OkStatus());
  expectedData.resize(1);
  expectedData[0] = 0xdeadbeef;
  EXPECT_EQ(output, expectedData);
  EXPECT_EQ(mProducer->size(), 0);
}

TEST_F(QueueTest, PushBlockedNonOverwritableConsumerExpandQueueFailsNoMemory) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  mProducer->setMaxBlockCountTarget(kBaseMaxBlockCount + 1);

  // Allocate all remaining memory to prevent queue expansion.
  std::vector<void *> tmps;
  auto layout = internal::blockLayout<int>(kBlockCapacity);
  auto *tmp = mAllocator.Allocate(layout);
  while (tmp) {
    tmps.push_back(tmp);
    tmp = mAllocator.Allocate(layout);
  }

  // Fill the queue to its initial capacity.
  size_t initialCapacity = mProducer->capacity();
  std::vector<int> data(initialCapacity);
  for (int i = 0; i < data.size(); ++i) {
    data[i] = i;
  }
  auto res = mProducer->push(data);
  EXPECT_EQ(res.status(), pw::OkStatus());
  EXPECT_EQ(res.value(), data.size());
  EXPECT_EQ(mProducer->size(), initialCapacity);

  // Pushing a single element after should fail due to no memory.
  EXPECT_EQ(mProducer->push(1), pw::Status::Unavailable());
  EXPECT_EQ(mProducer->capacity(), initialCapacity);

  for (auto *tmp : tmps) {
    mAllocator.Deallocate(tmp);
  }
}

TEST_F(QueueTest,
       PushBlockedNonOverwritableConsumerExpandQueueSkipIndexBoundary) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  mProducer->setMaxBlockCountTarget(kBaseMaxBlockCount + 1);

  size_t fillCount = 2 * kBlockCapacity;
  std::vector<int> data(fillCount);
  for (int i = 0; i < data.size(); ++i) {
    data[i] = i;
  }
  EXPECT_RESULT_EQ(mProducer->push(data), data.size());

  std::vector<int> overflowData(kBlockCapacity + 1);
  for (int i = 0; i < overflowData.size(); ++i) {
    overflowData[i] = 100 + i;
  }
  EXPECT_RESULT_EQ(mProducer->push(overflowData), overflowData.size());

  auto *noSkip = ProducerPeer(*mProducer).noSkipBlock();
  ASSERT_NE(noSkip, nullptr);
  const auto kRawCapacity = ProducerPeer(*mProducer).rawBlockCapacity();
  EXPECT_EQ(noSkip->skipIndex, kRawCapacity + 1);
  EXPECT_EQ(::chre::AtomicUint32Ref(noSkip->blockHeader->skipIndex).load(),
            kRawCapacity + 1);

  std::vector<int> output(data.size());
  EXPECT_EQ(mConsumers[0].pop(output), pw::OkStatus());
  EXPECT_EQ(output, data);

  std::vector<int> overflowOutput(overflowData.size());
  EXPECT_EQ(mConsumers[0].pop(overflowOutput), pw::OkStatus());
  EXPECT_EQ(overflowOutput, overflowData);

  std::vector<int> moreData(mProducer->capacity());
  for (int i = 0; i < moreData.size(); ++i) {
    moreData[i] = 200 + i;
  }
  EXPECT_RESULT_EQ(mProducer->push(moreData), moreData.size());

  EXPECT_EQ(noSkip->skipIndex, kRawCapacity);
  EXPECT_EQ(noSkip->baseIndex, 0u);
}

TEST_F(QueueTest, PushBlockedOverwritableConsumer) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Fill the queue to the point of overwriting the consumer. Pushing a single
  // element should succeed, overwriting the consumer. Since the consumer is
  // overwritten, it is ignored for calculation of the queue size.
  std::vector<int> data(mProducer->capacity());
  auto res = mProducer->push(data);
  EXPECT_EQ(res.status(), pw::OkStatus());
  EXPECT_EQ(res.value(), data.size());
  EXPECT_EQ(mProducer->size(), mProducer->capacity());
  EXPECT_RESULT_EQ(mConsumers[0].size(), mProducer->capacity());
  EXPECT_EQ(mProducer->push(1), pw::OkStatus());
  EXPECT_EQ(mProducer->size(), 0);
  EXPECT_EQ(mConsumers[0].size().status(), pw::Status::DataLoss());
  // Check that the consumer catches up to the queue capacity / 2.
  EXPECT_RESULT_EQ(mConsumers[0].size(), mProducer->capacity() / 2);
  EXPECT_EQ(mProducer->size(), mProducer->capacity() / 2);
}

TEST_F(QueueTest, PushBlockedNonOverwritableConsumerDelayedInit) {
  initLocalProducer(kEmptyLocalNotifyArgs);

  auto descOffsetResult = mProducer->getConsumerManager().addConsumer(
      getId(1), ConsumerPolicyBuilder().setNonOverwritable());
  ASSERT_EQ(descOffsetResult.status(), pw::OkStatus());

  // Fill the queue to the point of blocking the producer. Pushing a single
  // element after should fail.
  std::vector<int> data(mProducer->capacity());
  for (int i = 0; i < data.size(); ++i) {
    data[i] = i;
  }
  auto res = mProducer->push(data);
  EXPECT_EQ(res.status(), pw::OkStatus());
  EXPECT_EQ(res.value(), data.size());
  EXPECT_EQ(mProducer->size(), mProducer->capacity());
  EXPECT_EQ(mProducer->push(1), pw::Status::Unavailable());

  // Initialize the consumer which should then be able to read all of the data.
  auto consumer = Consumer<int>::createLocal(
      {.base = base(), .size = size()}, mProducer->getQueueOffset(),
      *descOffsetResult, kEmptyLocalNotifyArgs);
  ASSERT_EQ(consumer.status(), pw::OkStatus());
  EXPECT_RESULT_EQ(consumer->size(), mProducer->capacity());
  std::vector<int> output(data.size());
  EXPECT_EQ(consumer->pop(output), pw::OkStatus());
  EXPECT_EQ(output, data);
  EXPECT_EQ(mProducer->size(), 0);
}

TEST_F(QueueTest, PushBlockedOverwritableConsumerDelayedInit) {
  initLocalProducer(kEmptyLocalNotifyArgs);

  auto descOffsetResult = mProducer->getConsumerManager().addConsumer(
      getId(1), ConsumerPolicyBuilder().setOverwritable());
  ASSERT_EQ(descOffsetResult.status(), pw::OkStatus());

  // Fill the queue to the point of overwriting the consumer. Pushing a single
  // element should succeed, overwriting the consumer. Since the consumer is
  // overwritten, it is ignored for calculation of the queue size.
  std::vector<int> data(mProducer->capacity());
  auto res = mProducer->push(data);
  EXPECT_EQ(res.status(), pw::OkStatus());
  EXPECT_EQ(res.value(), data.size());
  EXPECT_EQ(mProducer->size(), mProducer->capacity());
  EXPECT_EQ(mProducer->push(1), pw::OkStatus());
  EXPECT_EQ(mProducer->size(), 0);

  auto consumer = Consumer<int>::createLocal(
      {.base = base(), .size = size()}, mProducer->getQueueOffset(),
      *descOffsetResult, kEmptyLocalNotifyArgs);
  // The DataLoss is handled on initialization, so createLocal() returns OK.
  ASSERT_EQ(consumer.status(), pw::OkStatus());

  // Check that the consumer catches up to the queue capacity / 2.
  EXPECT_RESULT_EQ(consumer->size(), mProducer->capacity() / 2);
  EXPECT_EQ(mProducer->size(), mProducer->capacity() / 2);
}

TEST_F(QueueTest, ConsumerChangeOverwritePolicy) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Fill the queue to the point of overwriting the consumer. Pushing a single
  // element should succeed, overwriting the consumer. Since the consumer is
  // overwritten, it is ignored for calculation of the queue size.
  std::vector<int> data(mProducer->capacity());
  EXPECT_RESULT_EQ(mProducer->push(data), data.size());
  EXPECT_EQ(mProducer->size(), mProducer->capacity());
  EXPECT_RESULT_EQ(mConsumers[0].size(), mProducer->capacity());
  EXPECT_EQ(mProducer->push(1), pw::Status::Unavailable());
  EXPECT_EQ(mProducer->getConsumerManager().updateConsumerPolicy(
                getId(1), ConsumerPolicyBuilder().setOverwritable()),
            pw::OkStatus());
  EXPECT_EQ(mProducer->push(1), pw::OkStatus());
  EXPECT_EQ(mConsumers[0].checkState(), pw::Status::DataLoss());
}

TEST_F(QueueTest, ConsumerChangeOverwritePolicyNotFound) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  auto consumerManager = mProducer->getConsumerManager();
  EXPECT_EQ(consumerManager.updateConsumerPolicy(
                getId(0), ConsumerPolicyBuilder().setOverwritable()),
            pw::Status::NotFound());
}

TEST_F(QueueTest, NewConsumerSyncsToProducer) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs;
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);
  EXPECT_EQ(mProducer->push(1), pw::OkStatus());
  auto consumer =
      createLocalConsumer(getId(0), kEmptyLocalNotifyArgs,
                          ConsumerPolicyBuilder().setNonOverwritable());
  ASSERT_EQ(consumer.status(), pw::OkStatus());
  EXPECT_EQ(mProducer->size(), 0);
}

TEST_F(QueueTest, ReserveAndCommit) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  auto maybeRes = mProducer->reserve(1);
  ASSERT_EQ(maybeRes.status(), pw::OkStatus());
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 1 * sizeof(int));
  EXPECT_EQ(mProducer->size(), 0);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 0);
  EXPECT_EQ(mProducer->size(/*includeReserved=*/true), 1);
  EXPECT_EQ(mProducer->commit(1), pw::OkStatus());
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  EXPECT_EQ(mProducer->size(), 1);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 1);
}

TEST_F(QueueTest, PushFailsWithReservation) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs;
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  auto maybeRes = mProducer->reserve(1);
  ASSERT_EQ(maybeRes.status(), pw::OkStatus());
  EXPECT_EQ(mProducer->push(1), pw::Status::FailedPrecondition());
}

TEST_F(QueueTest, MultipleReserveSingleCommit) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  auto maybeRes = mProducer->reserve(1);
  ASSERT_EQ(maybeRes.status(), pw::OkStatus());
  EXPECT_EQ(maybeRes.value().size(), 1);
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 1 * sizeof(int));
  EXPECT_EQ(mProducer->size(/*includeReserved=*/true), 1);
  maybeRes = mProducer->reserve(1);
  ASSERT_EQ(maybeRes.status(), pw::OkStatus());
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 2 * sizeof(int));
  EXPECT_EQ(mProducer->size(/*includeReserved=*/true), 2);
  EXPECT_EQ(mProducer->commit(2), pw::OkStatus());
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  EXPECT_EQ(mProducer->size(), 2);
}

TEST_F(QueueTest, SingleReserveMultipleCommit) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  auto maybeRes = mProducer->reserve(2);
  ASSERT_EQ(maybeRes.status(), pw::OkStatus());
  EXPECT_EQ(maybeRes.value().size(), 2);
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 2 * sizeof(int));
  EXPECT_EQ(mProducer->size(/*includeReserved=*/true), 2);
  EXPECT_EQ(mProducer->commit(1), pw::OkStatus());
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 1 * sizeof(int));
  EXPECT_EQ(mProducer->size(), 1);
  EXPECT_EQ(mProducer->commit(1), pw::OkStatus());
  EXPECT_RESULT_EQ(ProducerPeer(*mProducer).getPendingWrite(), 0u);
  EXPECT_EQ(mProducer->size(), 2);
}

TEST_F(QueueTest, CommitFailsMoreThanReserved) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  auto maybeRes = mProducer->reserve(1);
  ASSERT_EQ(maybeRes.status(), pw::OkStatus());
  EXPECT_EQ(mProducer->size(), 0);
  EXPECT_EQ(mProducer->size(/*includeReserved=*/true), 1);
  EXPECT_EQ(mProducer->commit(2), pw::Status::OutOfRange());
  EXPECT_EQ(mProducer->size(), 0);
  EXPECT_EQ(mProducer->size(/*includeReserved=*/true), 1);
}

TEST_F(QueueTest, ReserveBlockedNonOverwritableConsumer) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Fill the queue to the point of blocking the producer. Reserving a single
  // element after should fail.
  std::vector<int> data(mProducer->capacity());
  auto res = mProducer->push(data);
  EXPECT_EQ(res.status(), pw::OkStatus());
  EXPECT_EQ(res.value(), data.size());
  EXPECT_EQ(mProducer->size(), mProducer->capacity());
  EXPECT_EQ(mProducer->reserve(1).status(), pw::Status::Unavailable());
  EXPECT_RESULT_EQ(mConsumers[0].size(), mProducer->capacity());
}

TEST_F(QueueTest, ReserveBlockedOverwritableConsumer) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Fill the queue to the point of overwriting the consumer. Reserving a single
  // element should succeed, overwriting the consumer. Since the consumer is
  // overwritten, it is ignored for calculation of the queue size.
  std::vector<int> data(mProducer->capacity());
  auto res = mProducer->push(data);
  EXPECT_EQ(res.status(), pw::OkStatus());
  EXPECT_EQ(res.value(), data.size());
  EXPECT_EQ(mProducer->size(), mProducer->capacity());
  EXPECT_EQ(mProducer->reserve(1).status(), pw::OkStatus());
  EXPECT_EQ(mProducer->size(), 0);
  EXPECT_EQ(mConsumers[0].size().status(), pw::Status::DataLoss());
  // Check that the consumer catches up to the queue capacity / 2.
  EXPECT_RESULT_EQ(mConsumers[0].size(), mProducer->capacity() / 2);
  EXPECT_EQ(mProducer->size(), mProducer->capacity() / 2);
}

TEST_F(QueueTest, ReservationBrokenUpAcrossBlocks) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  auto total = mProducer->capacity();
  auto count = total;
  while (count > 0) {
    auto maybeRes = mProducer->reserve(count);
    ASSERT_EQ(maybeRes.status(), pw::OkStatus());
    EXPECT_EQ(maybeRes.value().size(), kBlockCapacity);
    count -= maybeRes.value().size();
  }
  EXPECT_RESULT_EQ(mConsumers[0].size(), 0);
  EXPECT_EQ(mProducer->commit(total), pw::OkStatus());
  EXPECT_EQ(mProducer->size(), mProducer->size(/*includeReserved=*/true));
  EXPECT_RESULT_EQ(mConsumers[0].size(), mProducer->size());
}

TEST_F(QueueTest, PopLessThanAvailable) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  ASSERT_EQ(mProducer->push(1), pw::OkStatus());
  ASSERT_EQ(mProducer->push(2), pw::OkStatus());
  EXPECT_RESULT_EQ(mConsumers[0].pop(), 1);
  EXPECT_EQ(mProducer->size(), 1);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 1);
}

TEST_F(QueueTest, PopFailsNoData) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  std::vector<int> data(1);
  EXPECT_EQ(mConsumers[0].pop(data), pw::Status::Unavailable());
}

TEST_F(QueueTest, PopFailsWithPeekedData) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  ASSERT_EQ(mProducer->push(1), pw::OkStatus());
  ASSERT_EQ(mProducer->push(2), pw::OkStatus());
  ASSERT_EQ(mConsumers[0].peek(1).status(), pw::OkStatus());
  std::vector<int> data(1);
  EXPECT_EQ(mConsumers[0].pop(data), pw::Status::FailedPrecondition());
}

TEST_F(QueueTest, ReserveCommitPeekRelease) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  auto maybeReserve = mProducer->reserve(1);
  ASSERT_EQ(maybeReserve.status(), pw::OkStatus());
  EXPECT_EQ(maybeReserve.value().size(), 1);
  maybeReserve.value().data()[0] = 1;
  EXPECT_EQ(mProducer->commit(1), pw::OkStatus());
  auto maybePeeked = mConsumers[0].peek(1);
  ASSERT_EQ(maybePeeked.status(), pw::OkStatus());
  EXPECT_EQ(maybeReserve.value().data(), maybePeeked.value().data());
  EXPECT_EQ(maybePeeked.value().size(), 1);
  EXPECT_EQ(maybePeeked.value()[0], 1);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 1);
  EXPECT_EQ(mConsumers[0].release(1), pw::OkStatus());
  EXPECT_RESULT_EQ(mConsumers[0].size(), 0);
}

TEST_F(QueueTest, PushPeekMultipleReleaseSingle) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  ASSERT_EQ(mProducer->push(1), pw::OkStatus());
  ASSERT_EQ(mProducer->push(2), pw::OkStatus());
  auto maybePeeked = mConsumers[0].peek(1);
  ASSERT_EQ(maybePeeked.status(), pw::OkStatus());
  EXPECT_EQ(maybePeeked.value().size(), 1);
  EXPECT_EQ(maybePeeked.value()[0], 1);
  maybePeeked = mConsumers[0].peek(1);
  ASSERT_EQ(maybePeeked.status(), pw::OkStatus());
  EXPECT_EQ(maybePeeked.value().size(), 1);
  EXPECT_EQ(maybePeeked.value()[0], 2);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 2);
  EXPECT_EQ(mConsumers[0].release(2), pw::OkStatus());
  EXPECT_RESULT_EQ(mConsumers[0].size(), 0);
}

TEST_F(QueueTest, PushPeekSingleReleaseMultiple) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  ASSERT_EQ(mProducer->push(1), pw::OkStatus());
  ASSERT_EQ(mProducer->push(2), pw::OkStatus());
  auto maybePeeked = mConsumers[0].peek(2);
  ASSERT_EQ(maybePeeked.status(), pw::OkStatus());
  EXPECT_EQ(maybePeeked.value().size(), 2);
  EXPECT_EQ(maybePeeked.value()[0], 1);
  EXPECT_EQ(maybePeeked.value()[1], 2);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 2);
  EXPECT_EQ(mConsumers[0].release(1), pw::OkStatus());
  EXPECT_RESULT_EQ(mConsumers[0].size(), 1);
  EXPECT_EQ(mConsumers[0].release(1), pw::OkStatus());
  EXPECT_RESULT_EQ(mConsumers[0].size(), 0);
}

TEST_F(QueueTest, PeekAcrossBlocks) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Fill the queue to the point of blocking the producer. Pushing a single
  // element after should fail.
  std::vector<int> data(mProducer->capacity());
  for (int i = 0; i < data.size(); ++i) {
    data[i] = i;
  }
  EXPECT_RESULT_EQ(mProducer->push(data), data.size());
  EXPECT_RESULT_EQ(mConsumers[0].size(), data.size());
  auto remainder = data.size();
  while (remainder) {
    auto maybePeeked = mConsumers[0].peek(remainder);
    ASSERT_EQ(maybePeeked.status(), pw::OkStatus());
    EXPECT_EQ(std::memcmp(maybePeeked.value().data(),
                          data.data() + data.size() - remainder,
                          maybePeeked.value().size()),
              0);
    remainder -= maybePeeked.value().size();
  }
}

TEST_F(QueueTest, PopAcrossBlocks) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Push data spanning across more than 2 blocks (kBlockCapacity = 32
  // elements).
  constexpr size_t kTotalElements = kBlockCapacity * 2 + 10;
  std::vector<int> data(kTotalElements);
  std::iota(data.begin(), data.end(), 1);
  EXPECT_RESULT_EQ(mProducer->push(data), kTotalElements);

  // Pop all elements in a single call across the block boundaries.
  std::vector<int> popped(kTotalElements);
  EXPECT_EQ(mConsumers[0].pop(pw::span(popped)), pw::OkStatus());
  EXPECT_EQ(popped, data);
  EXPECT_RESULT_EQ(mConsumers[0].empty(), true);
}

TEST_F(QueueTest, ConsumerResyncSuccess) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  std::vector<int> data(mProducer->capacity());
  for (int i = 0; i < data.size(); ++i) {
    data[i] = i;
  }
  EXPECT_RESULT_EQ(mProducer->push(data), data.size());
  EXPECT_EQ(mConsumers[0].resync(data.size() / 2), pw::OkStatus());
  EXPECT_RESULT_EQ(mConsumers[0].size(), data.size() / 2);
}

TEST_F(QueueTest, ConsumerResyncDoesNothingIfOffsetTooLarge) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  ASSERT_EQ(mProducer->push(1), pw::OkStatus());
  EXPECT_RESULT_EQ(mConsumers[0].size(), 1);
  EXPECT_EQ(mConsumers[0].resync(2), pw::OkStatus());
  EXPECT_RESULT_EQ(mConsumers[0].size(), 1);
}

TEST_F(QueueTest, ProducerStop) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);
  auto consumerManager = mProducer->getConsumerManager();

  EXPECT_EQ(consumerManager.getNumConsumers(), 1);
  mProducer->stop();
  EXPECT_EQ(consumerManager.getNumConsumers(), 1);
  EXPECT_EQ(mConsumers[0].checkState(), pw::Status::Aborted());
  EXPECT_EQ(consumerManager.getNumConsumers(), 0);
}

TEST_F(QueueTest, VariableDataBlockCapacityRestriction) {
  constexpr size_t kHdrSize = sizeof(internal::VariableElementHeader);

  // Capacity that is already a multiple should remain unchanged.
  EXPECT_EQ(internal::variableDataBlockCapacity(kHdrSize * 2), kHdrSize * 2);

  // Capacity that is not a multiple should be rounded down.
  EXPECT_EQ(internal::variableDataBlockCapacity(kHdrSize * 2 + 1),
            kHdrSize * 2);
  EXPECT_EQ(internal::variableDataBlockCapacity(kHdrSize * 2 + kHdrSize - 1),
            kHdrSize * 2);

  // Zero capacity.
  EXPECT_EQ(internal::variableDataBlockCapacity(0), 0);
}

TEST_F(QueueTest, VariableDataQueueCapacityRestriction) {
  constexpr size_t kHdrSize = sizeof(internal::VariableElementHeader);

  // Initialize with a capacity that is not a multiple of the header size.
  size_t requestedCapacity = kHdrSize * 4 + 3;
  size_t expectedCapacityPerBlock = kHdrSize * 4;

  auto maybeProducer = VariableDataProducer::createLocal(
      {{.base = base(), .size = size()}, .allocator = &mAllocator},
      requestedCapacity, kBaseMaxBlockCount, kBaseMinBlockCount, *mDataNotifier,
      kEmptyLocalNotifyArgs);

  ASSERT_EQ(maybeProducer.status(), pw::OkStatus());

  // Verify that the capacity is rounded down.
  EXPECT_EQ(maybeProducer->capacity(),
            expectedCapacityPerBlock * kBaseMinBlockCount);
}

TEST_F(QueueTest, VariableDataPushPop) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);
  EXPECT_EQ(mVarDataProducer->size(), 0);
  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   0u);

  // Push variable-length data.
  std::vector<std::byte> data1 = {std::byte(1), std::byte(2)};
  EXPECT_EQ(mVarDataProducer->push(data1), pw::OkStatus());
  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   0u);
  // size (4) + data (2) + padding (2) = 8
  EXPECT_EQ(mVarDataProducer->size(), 8);
  std::vector<std::byte> data2 = {std::byte(3), std::byte(4), std::byte(5)};
  EXPECT_EQ(mVarDataProducer->push(data2), pw::OkStatus());
  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   0u);
  // 8 + size (4) + data (3) + padding (1) = 8 + 8 = 16
  EXPECT_EQ(mVarDataProducer->size(), 16);

  // Pop variable-length data.
  EXPECT_RESULT_EQ(mVarDataConsumers[0].size(), 16);
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), 2);
  std::vector<std::byte> popped(8);
  pw::ByteSpan poppedSpan(popped.data(), popped.size());
  EXPECT_EQ(mVarDataConsumers[0].pop(poppedSpan), pw::OkStatus());
  EXPECT_EQ(poppedSpan.size(), 2);
  EXPECT_EQ(std::memcmp(popped.data(), data1.data(), poppedSpan.size()), 0);
  EXPECT_EQ(mVarDataProducer->size(), 8);
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), 3);
  poppedSpan = pw::ByteSpan(popped.data(), popped.size());
  EXPECT_EQ(mVarDataConsumers[0].pop(poppedSpan), pw::OkStatus());
  EXPECT_EQ(poppedSpan.size(), 3);
  EXPECT_EQ(std::memcmp(popped.data(), data2.data(), poppedSpan.size()), 0);
  EXPECT_RESULT_EQ(mVarDataConsumers[0].empty(), true);
}

TEST_F(QueueTest, VariableDataReserveCommitPop) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  auto reservation = mVarDataProducer->reserve(5);
  ASSERT_EQ(reservation.status(), pw::OkStatus());
  EXPECT_EQ(reservation->size(), 5);
  // Reserved: 4 bytes for size + 5 for data. The size() method without
  // arguments does not include reserved elements.
  EXPECT_EQ(mVarDataProducer->size(), 0);
  EXPECT_GE(mVarDataProducer->size(/*includeReserved=*/true), 9);
  EXPECT_EQ(mVarDataProducer->commit(), pw::OkStatus());
  // Committed: 4 for size + 5 for data + 3 for padding.
  EXPECT_EQ(mVarDataProducer->size(), 12);

  // Pop variable-length data.
  EXPECT_RESULT_EQ(mVarDataConsumers[0].size(), 12);
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), 5);
  std::vector<std::byte> popped(8);
  pw::ByteSpan poppedSpan(popped);
  EXPECT_EQ(mVarDataConsumers[0].pop(poppedSpan), pw::OkStatus());
  EXPECT_EQ(poppedSpan.size(), 5);
  EXPECT_EQ(std::memcmp(popped.data(), reservation->data(), poppedSpan.size()),
            0);
  EXPECT_RESULT_EQ(mVarDataConsumers[0].empty(), true);
}

TEST_F(QueueTest, VariableDataConsumerPopBufferTooSmall) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Push variable-length data.
  std::vector<std::byte> data = {std::byte(1), std::byte(2), std::byte(3)};
  EXPECT_EQ(mVarDataProducer->push(data), pw::OkStatus());

  // Try to pop with a buffer that is too small.
  std::vector<std::byte> popped(2);
  pw::ByteSpan poppedSpan(popped);
  EXPECT_EQ(mVarDataConsumers[0].pop(poppedSpan),
            pw::Status::InvalidArgument());
}

TEST_F(QueueTest, VariableDataPushPeekRelease) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);
  EXPECT_EQ(mVarDataProducer->size(), 0);

  // Push variable-length data.
  std::vector<std::byte> data1 = {std::byte(1), std::byte(2)};
  EXPECT_EQ(mVarDataProducer->push(data1), pw::OkStatus());
  // size (4) + data (2) + padding (2) = 8
  EXPECT_EQ(mVarDataProducer->size(), 8);
  std::vector<std::byte> data2 = {std::byte(3), std::byte(4), std::byte(5)};
  EXPECT_EQ(mVarDataProducer->push(data2), pw::OkStatus());
  // 8 + size (4) + data (3) + padding (1) = 8 + 8 = 16
  EXPECT_EQ(mVarDataProducer->size(), 16);

  // Peek and release variable-length data.
  EXPECT_RESULT_EQ(mVarDataConsumers[0].size(), 16);

  // First element (data1)
  size_t head_size = 0;
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), data1.size());
  head_size = mVarDataConsumers[0].getHeadSize().value();
  std::vector<std::byte> peeked1;
  peeked1.reserve(head_size);
  size_t remaining1 = head_size;
  while (remaining1 > 0) {
    auto maybePeeked = mVarDataConsumers[0].peek();
    ASSERT_EQ(maybePeeked.status(), pw::OkStatus());
    peeked1.insert(peeked1.end(), maybePeeked->begin(), maybePeeked->end());
    remaining1 -= maybePeeked->size();
  }
  EXPECT_EQ(peeked1.size(), data1.size());
  EXPECT_EQ(std::memcmp(peeked1.data(), data1.data(), data1.size()), 0);
  EXPECT_EQ(mVarDataConsumers[0].release(), pw::OkStatus());
  EXPECT_EQ(mVarDataProducer->size(), 8);

  // Second element (data2)
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), data2.size());
  head_size = mVarDataConsumers[0].getHeadSize().value();
  std::vector<std::byte> peeked2;
  peeked2.reserve(head_size);
  size_t remaining2 = head_size;
  while (remaining2 > 0) {
    auto maybePeeked = mVarDataConsumers[0].peek();
    ASSERT_EQ(maybePeeked.status(), pw::OkStatus());
    peeked2.insert(peeked2.end(), maybePeeked->begin(), maybePeeked->end());
    remaining2 -= maybePeeked->size();
  }
  EXPECT_EQ(peeked2.size(), data2.size());
  EXPECT_EQ(std::memcmp(peeked2.data(), data2.data(), data2.size()), 0);
  EXPECT_EQ(mVarDataConsumers[0].release(), pw::OkStatus());

  EXPECT_RESULT_EQ(mVarDataConsumers[0].empty(), true);
}

TEST_F(QueueTest, VariableDataConsumerReleaseWithoutPeek) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);
  EXPECT_EQ(mVarDataProducer->size(), 0);

  // Push variable-length data.
  std::vector<std::byte> data = {std::byte(1), std::byte(2), std::byte(3)};
  EXPECT_EQ(mVarDataProducer->push(data), pw::OkStatus());
  EXPECT_EQ(mVarDataProducer->size(), 8);

  // Release without peeking.
  EXPECT_EQ(mVarDataConsumers[0].release(), pw::OkStatus());
  EXPECT_RESULT_EQ(mVarDataConsumers[0].empty(), true);
}

TEST_F(QueueTest, VariableDataConsumerGetReadableCountEmpty) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(), 0);
}

TEST_F(QueueTest, VariableDataConsumerGetReadableCountZeroCeiling) {
  // Verifies that getReadableCount with a ceiling of 0 returns 0 immediately.
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  std::vector<std::byte> data = {std::byte(1), std::byte(2)};
  EXPECT_EQ(mVarDataProducer->push(data), pw::OkStatus());

  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(0), 0u);
}

TEST_F(QueueTest, VariableDataConsumerGetReadableCountAcrossBlocks) {
  // Verifies that getReadableCount accurately counts elements distributed
  // across multiple blocks, exercising simulatedAdvance and block transitions
  // in getElementHeader and skipElementData.
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Each element: 4 bytes header + 28 bytes payload = 32 bytes slot.
  // With block capacity = 128 bytes, 4 elements fill 1 block.
  // Pushing 7 elements will span across 2 blocks.
  constexpr size_t kNumElements = 7;
  for (size_t i = 0; i < kNumElements; ++i) {
    std::vector<std::byte> data(28, static_cast<std::byte>(i + 1));
    ASSERT_EQ(mVarDataProducer->push(data), pw::OkStatus());
  }

  // Count without ceiling (all readable elements across blocks).
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(), kNumElements);

  // Count with ceilings that fall before, at, and after the block boundary.
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(1), 1);
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(kNumElements - 1),
                   kNumElements - 1);
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(kNumElements + 1),
                   kNumElements);
}

TEST_F(QueueTest, VariableDataConsumerGetReadableCountMultiple) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  std::vector<std::byte> data1 = {std::byte(1), std::byte(2)};
  std::vector<std::byte> data2 = {std::byte(3), std::byte(4), std::byte(5)};
  std::vector<std::byte> data3 = {std::byte(6)};

  EXPECT_EQ(mVarDataProducer->push(data1), pw::OkStatus());
  EXPECT_EQ(mVarDataProducer->push(data2), pw::OkStatus());
  EXPECT_EQ(mVarDataProducer->push(data3), pw::OkStatus());

  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(), 3);
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(2), 2);
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(5), 3);
}

TEST_F(QueueTest, VariableDataConsumerGetReadableCountWithPeek) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  std::vector<std::byte> data1 = {std::byte(1), std::byte(2)};
  std::vector<std::byte> data2 = {std::byte(3), std::byte(4), std::byte(5)};

  EXPECT_EQ(mVarDataProducer->push(data1), pw::OkStatus());
  EXPECT_EQ(mVarDataProducer->push(data2), pw::OkStatus());

  // Peek the first element.
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), 2);
  auto peeked = mVarDataConsumers[0].peek();
  ASSERT_EQ(peeked.status(), pw::OkStatus());

  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(), 2);
}

TEST_F(QueueTest, VariableDataConsumerGetReadableCountWithHeaderLoaded) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  std::vector<std::byte> data1 = {std::byte(1), std::byte(2)};
  std::vector<std::byte> data2 = {std::byte(3), std::byte(4), std::byte(5)};

  EXPECT_EQ(mVarDataProducer->push(data1), pw::OkStatus());
  EXPECT_EQ(mVarDataProducer->push(data2), pw::OkStatus());

  // Load the header of the first element (calls getHeadSize() which loads
  // mCurrentHdr).
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), 2);

  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(), 2);
}

TEST_F(QueueTest, VariableDataConsumerGetReadableCountWithPop) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  std::vector<std::byte> data1 = {std::byte(1), std::byte(2)};
  std::vector<std::byte> data2 = {std::byte(3), std::byte(4), std::byte(5)};

  EXPECT_EQ(mVarDataProducer->push(data1), pw::OkStatus());
  EXPECT_EQ(mVarDataProducer->push(data2), pw::OkStatus());

  // Pop the first element.
  std::vector<std::byte> popped(8);
  pw::ByteSpan poppedSpan(popped);
  EXPECT_EQ(mVarDataConsumers[0].pop(poppedSpan), pw::OkStatus());

  EXPECT_RESULT_EQ(mVarDataConsumers[0].getReadableCount(), 1);
}

TEST_F(QueueTest, VariableDataPushPopIncreasingSize) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Fill the queue with elements of increasing size.
  std::vector<std::vector<std::byte>> pushedData;
  size_t totalSize = 0;
  for (size_t i = 1;; ++i) {
    std::vector<std::byte> data(i);
    std::fill(data.begin(), data.end(), std::byte(i));
    if (auto status = mVarDataProducer->push(data); !status.ok()) {
      EXPECT_EQ(status, pw::Status::Unavailable());
      break;
    }
    pushedData.push_back(data);
    totalSize += data.size();
    EXPECT_GE(mVarDataProducer->size(), totalSize);
  }

  // Verify the elements from the consumer side.
  for (const auto &expectedData : pushedData) {
    EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), expectedData.size());
    std::vector<std::byte> poppedData(expectedData.size());
    pw::ByteSpan poppedSpan(poppedData);
    ASSERT_EQ(mVarDataConsumers[0].pop(poppedSpan), pw::OkStatus());

    EXPECT_EQ(poppedSpan.size(), expectedData.size());
    EXPECT_EQ(std::memcmp(poppedSpan.data(), expectedData.data(),
                          expectedData.size()),
              0);
  }

  EXPECT_RESULT_EQ(mVarDataConsumers[0].empty(), true);
}

TEST_F(QueueTest, VariableDataConsumerResyncAcrossBlocks) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Push a large element that leaves just enough space in the first block to
  // prevent the next element header from fitting, forcing a block wrap.
  constexpr size_t kRemainingSpace =
      sizeof(internal::VariableElementHeader) - 1;
  size_t data1_size = kVarDataBlockCapacity -
                      sizeof(internal::VariableElementHeader) - kRemainingSpace;
  std::vector<std::byte> data1(data1_size, std::byte(0xAA));
  ASSERT_EQ(mVarDataProducer->push(data1), pw::OkStatus());

  // Push a second, smaller element that will start in the next block.
  std::vector<std::byte> data2(16, std::byte(0xBB));
  ASSERT_EQ(mVarDataProducer->push(data2), pw::OkStatus());

  // Resync to keep only the second element.
  ASSERT_EQ(mVarDataConsumers[0].resync(
                data2.size() + sizeof(internal::VariableElementHeader)),
            pw::OkStatus());

  // Verify that the consumer now only sees the second element.
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), data2.size());
}

TEST_F(QueueTest, VariableDataProducerReserveTruncateCommit) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   0u);
  auto reservation = mVarDataProducer->reserve(10);
  ASSERT_EQ(reservation.status(), pw::OkStatus());
  // Reserved: 4 for size + 10 for data.
  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   14u);
  EXPECT_EQ(mVarDataProducer->size(/*includeReserved=*/true), 14);
  EXPECT_EQ(mVarDataProducer->truncate(5), pw::OkStatus());
  // Reserved: 4 for size + 5 for data.
  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   9u);
  EXPECT_EQ(mVarDataProducer->size(/*includeReserved=*/true), 9);
  EXPECT_EQ(mVarDataProducer->commit(), pw::OkStatus());
  // Committed: 4 for size + 5 for data + 3 for padding.
  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   0u);
  EXPECT_EQ(mVarDataProducer->size(), 12);
  EXPECT_RESULT_EQ(mVarDataConsumers[0].size(), 12);
}

TEST_F(QueueTest, VariableDataProducerTruncateToReservedSizeDoesNothing) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   0u);
  auto reservation = mVarDataProducer->reserve(10);
  ASSERT_EQ(reservation.status(), pw::OkStatus());
  // Reserved: 4 for size + 10 for data.
  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   14u);
  EXPECT_EQ(mVarDataProducer->size(/*includeReserved=*/true), 14);
  EXPECT_EQ(mVarDataProducer->truncate(10), pw::OkStatus());
  // Reserved: 4 for size + 10 for data.
  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   14u);
  EXPECT_EQ(mVarDataProducer->size(/*includeReserved=*/true), 14);
}

TEST_F(QueueTest, VariableDataProducerTruncateToZeroDiscardsReservation) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   0u);
  auto reservation = mVarDataProducer->reserve(10);
  ASSERT_EQ(reservation.status(), pw::OkStatus());
  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   14u);
  EXPECT_EQ(mVarDataProducer->truncate(0), pw::OkStatus());
  EXPECT_RESULT_EQ(VarDataProducerPeer(*mVarDataProducer).getPendingWrite(),
                   0u);
  EXPECT_EQ(mVarDataProducer->size(/*includeReserved=*/true), 0);
}

TEST_F(QueueTest, VariableDataProducerTruncateWithNoElementFails) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_EQ(mVarDataProducer->truncate(0), pw::Status::FailedPrecondition());
}

TEST_F(QueueTest, VariableDataProducerPushFailsWithReservation) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  ASSERT_EQ(mVarDataProducer->reserve(1).status(), pw::OkStatus());
  std::vector<std::byte> data = {std::byte(1)};
  EXPECT_EQ(mVarDataProducer->push(data), pw::Status::FailedPrecondition());
}

TEST_F(QueueTest, VariableDataProducerCommitFailsWithoutReservation) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_EQ(mVarDataProducer->commit(), pw::Status::FailedPrecondition());
}

TEST_F(QueueTest, VariableDataProducerTruncateFailsWithoutReservation) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_EQ(mVarDataProducer->truncate(1), pw::Status::FailedPrecondition());
}

TEST_F(QueueTest, VariableDataProducerTruncateFailsSizeTooLarge) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  ASSERT_EQ(mVarDataProducer->reserve(5).status(), pw::OkStatus());
  EXPECT_EQ(mVarDataProducer->truncate(10), pw::Status::OutOfRange());
}

TEST_F(QueueTest, VariableDataReserveCommitAcrossBlocks) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Push an element that leaves exactly 8 bytes in the first block.
  // kVarDataBlockCapacity is 128. Header is 4 bytes.
  // Pushing 116 bytes data + 4 bytes header = 120 bytes total.
  std::vector<std::byte> data1(116, std::byte(0xAA));
  ASSERT_EQ(mVarDataProducer->push(data1), pw::OkStatus());
  EXPECT_EQ(mVarDataProducer->size(), 120);

  // Reserve 17 bytes of data. Total base size 21 bytes. Aligned size 24 bytes.
  // First block has 8 bytes left. Header takes 4, leaving 4 bytes of data.
  auto reservation1 = mVarDataProducer->reserve(17);
  ASSERT_EQ(reservation1.status(), pw::OkStatus());
  EXPECT_EQ(reservation1->size(), 4);

  // Reserve remaining 13 bytes, extending reservation into the next block.
  auto reservation2 = mVarDataProducer->reserve(13);
  ASSERT_EQ(reservation2.status(), pw::OkStatus());
  EXPECT_EQ(reservation2->size(), 13);

  std::memset(reservation1->data(), 0xBB, reservation1->size());
  std::memset(reservation2->data(), 0xBB, reservation2->size());

  // Commit. 4 header + 17 data = 21 bytes. Commit will reserve 3 bytes padding.
  EXPECT_EQ(mVarDataProducer->commit(), pw::OkStatus());
  EXPECT_EQ(mVarDataProducer->size(), 120 + 24);

  // Pop first element.
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), 116);
  std::vector<std::byte> popBuf1(116);
  pw::ByteSpan popSpan1(popBuf1);
  EXPECT_EQ(mVarDataConsumers[0].pop(popSpan1), pw::OkStatus());

  // Pop second element and verify content.
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), 17);
  std::vector<std::byte> popBuf2(17);
  pw::ByteSpan popSpan2(popBuf2);
  EXPECT_EQ(mVarDataConsumers[0].pop(popSpan2), pw::OkStatus());
  for (auto b : popBuf2) {
    EXPECT_EQ(b, std::byte(0xBB));
  }
}

TEST_F(QueueTest, VariableDataBlockCapacityRestrictionWithAlignment) {
  constexpr size_t kHdrSize = sizeof(internal::VariableElementHeader);

  // Alignment 1, 2, 4 (alignment <= 4, so effective alignment is 4).
  for (size_t align : {1, 2, 4}) {
    EXPECT_EQ(internal::variableDataBlockCapacity(kHdrSize * 2, align),
              kHdrSize * 2);
    EXPECT_EQ(internal::variableDataBlockCapacity(kHdrSize * 2 + 1, align),
              kHdrSize * 2);
    EXPECT_EQ(internal::variableDataBlockCapacity(0, align), 0);
  }

  // Alignment 8 (effective alignment is 8).
  EXPECT_EQ(internal::variableDataBlockCapacity(16, 8), 16);
  EXPECT_EQ(internal::variableDataBlockCapacity(17, 8), 16);
  EXPECT_EQ(internal::variableDataBlockCapacity(23, 8), 16);
  EXPECT_EQ(internal::variableDataBlockCapacity(24, 8), 24);

  // Alignment 16.
  EXPECT_EQ(internal::variableDataBlockCapacity(32, 16), 32);
  EXPECT_EQ(internal::variableDataBlockCapacity(40, 16), 32);
  EXPECT_EQ(internal::variableDataBlockCapacity(48, 16), 48);
}

TEST_F(QueueTest, VariableDataBlockLayoutWithAlignment) {
  // Test layout with elementAlignment <= 64 (data offset = 64).
  auto layout1 = internal::variableDataBlockLayout(128, 1);
  EXPECT_EQ(layout1.alignment(), 4);
  EXPECT_EQ(layout1.size(), 64 + 128);

  auto layout8 = internal::variableDataBlockLayout(128, 8);
  EXPECT_EQ(layout8.alignment(), 8);
  EXPECT_EQ(layout8.size(), 64 + 128);

  auto layout16 = internal::variableDataBlockLayout(128, 16);
  EXPECT_EQ(layout16.alignment(), 16);
  EXPECT_EQ(layout16.size(), 64 + 128);

  // Test layout with elementAlignment > 64 (e.g. 128, data offset = 128).
  auto layout128 = internal::variableDataBlockLayout(256, 128);
  EXPECT_EQ(layout128.alignment(), 128);
  EXPECT_EQ(layout128.size(), 128 + 256);
}

TEST_F(QueueTest, VariableDataProducerInvalidAlignment) {
  for (size_t invalidAlign : {0, 3, 5, 6, 7, 10, 15}) {
    auto maybeLocalProducer =
        createLocalVarDataProducer(kEmptyLocalNotifyArgs, invalidAlign);
    EXPECT_EQ(maybeLocalProducer.status(), pw::Status::InvalidArgument());

    RemoteNotifyArgs remoteArgs = {.fn = getEmptyRemoteNotifyFn(),
                                   .id = getId(0)};
    auto maybeRemoteProducer = createRemoteVarDataProducer(
        std::move(remoteArgs), invalidAlign);
    EXPECT_EQ(maybeRemoteProducer.status(), pw::Status::InvalidArgument());
  }
}

TEST_F(QueueTest, VariableDataProducerCreateWithAlignment) {
  for (size_t align : {1, 2, 4, 8, 16, 64}) {
    auto maybeProducer =
        createLocalVarDataProducer(kEmptyLocalNotifyArgs, align);
    ASSERT_EQ(maybeProducer.status(), pw::OkStatus());

    auto maybeInfo = getQueueInfo({.base = base(), .size = size()},
                                  maybeProducer->getQueueOffset());
    ASSERT_EQ(maybeInfo.status(), pw::OkStatus());
    EXPECT_EQ(maybeInfo->elementSize, 0);
    EXPECT_EQ(maybeInfo->alignment, align);
  }
}

TEST_F(QueueTest, VariableDataAlignedPushPop) {
  constexpr size_t kAlign = 8;
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs, kAlign);

  EXPECT_EQ(mVarDataProducer->size(), 0);

  // Push element 1: 2 bytes data.
  // Slot 1: starts at offset 0.
  // Header: 4 bytes (0..4).
  // Pre-padding to align to 8: alignTo(4, 8) - 4 = 4 bytes (4..8).
  // Payload: 2 bytes (8..10).
  // Post-padding to align to 4: alignTo(10, 4) - 10 = 2 bytes (10..12).
  // Total slot 1 size = 12 bytes.
  // Producer size() rounds up unread diff to kMinIncrement (8): 16 bytes.
  std::vector<std::byte> data1 = {std::byte(0x11), std::byte(0x22)};
  std::vector<std::byte> data2 = {
      std::byte(1), std::byte(2), std::byte(3), std::byte(4), std::byte(5),
      std::byte(6), std::byte(7), std::byte(8), std::byte(9), std::byte(10)};

  std::vector<std::pair<std::vector<std::byte>, size_t>> testData = {
      {data1, 16},
      {data2, 32},
  };
  for (const auto &[data, expectedProducerSize] : testData) {
    EXPECT_EQ(mVarDataProducer->push(data), pw::OkStatus());
    EXPECT_EQ(mVarDataProducer->size(), expectedProducerSize);
  }

  std::vector<std::byte> popBuf(16);
  for (const auto &[data, expectedProducerSize] : testData) {
    EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), data.size());
    pw::ByteSpan popSpan(popBuf);
    EXPECT_EQ(mVarDataConsumers[0].pop(popSpan), pw::OkStatus());
    EXPECT_EQ(popSpan.size(), data.size());
    EXPECT_EQ(std::memcmp(popSpan.data(), data.data(), data.size()), 0);
  }
  EXPECT_RESULT_EQ(mVarDataConsumers[0].empty(), true);
  EXPECT_EQ(mVarDataProducer->size(), 0);
}

TEST_F(QueueTest, VariableDataAlignedPeekRelease) {
  constexpr size_t kAlign = 8;
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs, kAlign);

  std::vector<std::vector<std::byte>> elements = {
      {std::byte(0xA1), std::byte(0xA2), std::byte(0xA3)},
      {std::byte(0xB1), std::byte(0xB2), std::byte(0xB3), std::byte(0xB4),
       std::byte(0xB5), std::byte(0xB6), std::byte(0xB7)},
      {std::byte(0xC1), std::byte(0xC2), std::byte(0xC3), std::byte(0xC4),
       std::byte(0xC5), std::byte(0xC6), std::byte(0xC7), std::byte(0xC8),
       std::byte(0xC9), std::byte(0xCA), std::byte(0xCB), std::byte(0xCC),
       std::byte(0xCD)},
  };

  for (const auto &elem : elements) {
    ASSERT_EQ(mVarDataProducer->push(elem), pw::OkStatus());
  }

  for (size_t i = 0; i < elements.size(); ++i) {
    auto peekResult = mVarDataConsumers[0].peek();
    ASSERT_EQ(peekResult.status(), pw::OkStatus());
    EXPECT_EQ(peekResult->size(), elements[i].size());
    // Verify that the peeked span data address is aligned to kAlign.
    EXPECT_EQ(reinterpret_cast<uintptr_t>(peekResult->data()) % kAlign, 0u);
    EXPECT_EQ(std::memcmp(peekResult->data(), elements[i].data(),
                          elements[i].size()),
              0);
    EXPECT_EQ(mVarDataConsumers[0].release(), pw::OkStatus());
  }
  EXPECT_RESULT_EQ(mVarDataConsumers[0].empty(), true);
}

TEST_F(QueueTest, VariableDataAlignedReserveTruncateCommit) {
  constexpr size_t kAlign = 8;
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs, kAlign);

  auto reservation = mVarDataProducer->reserve(10);
  ASSERT_EQ(reservation.status(), pw::OkStatus());
  EXPECT_EQ(reinterpret_cast<uintptr_t>(reservation->data()) % kAlign, 0u);
  EXPECT_EQ(reservation->size(), 10);
  std::memset(reservation->data(), 0x77, reservation->size());

  EXPECT_EQ(mVarDataProducer->truncate(6), pw::OkStatus());
  EXPECT_EQ(mVarDataProducer->commit(), pw::OkStatus());

  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), 6);
  auto peekResult = mVarDataConsumers[0].peek();
  ASSERT_EQ(peekResult.status(), pw::OkStatus());
  EXPECT_EQ(reinterpret_cast<uintptr_t>(peekResult->data()) % kAlign, 0u);
  EXPECT_EQ(peekResult->size(), 6);
  for (size_t i = 0; i < 6; ++i) {
    EXPECT_EQ(static_cast<uint8_t>((*peekResult)[i]), 0x77);
  }
  EXPECT_EQ(mVarDataConsumers[0].release(), pw::OkStatus());
  EXPECT_RESULT_EQ(mVarDataConsumers[0].empty(), true);
}

TEST_F(QueueTest, VariableDataAlignedSkipMidBlockAndReturn) {
  constexpr size_t kAlign = 8;
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalVarDataEndpoints(kEmptyLocalNotifyArgs, consumerArgs, kAlign);

  // Allow expanding the queue by up to 2 extra blocks.
  mVarDataProducer->setMaxBlockCountTarget(kBaseMaxBlockCount + 2);

  // Initial state: 3 blocks (Block 0, 1, 2), capacity 128 bytes each.
  // Push 4 elements of 24-byte payload into Block 0.
  // Each element slot: 4 (hdr) + 4 (pre-padding to align to 8) +
  // 24 (payload) + 0 = 32 bytes.
  // 4 * 32 = 128 bytes, filling Block 0 completely.
  std::vector<std::byte> elem1(24, std::byte(1));
  std::vector<std::byte> elem2(24, std::byte(2));
  std::vector<std::byte> elem3(24, std::byte(3));
  std::vector<std::byte> elem4(24, std::byte(4));
  for (const auto &elem : {elem1, elem2, elem3, elem4}) {
    EXPECT_EQ(mVarDataProducer->push(elem), pw::OkStatus());
  }

  // Consumer only reads the header (via getHeadSize()) of elem1 before the
  // producer skips. This pops the 4-byte header and 4-byte pre-padding, leaving
  // consumer readIndex at offset 8.
  EXPECT_RESULT_EQ(mVarDataConsumers[0].getHeadSize(), elem1.size());

  // Producer writes elem5 into Block 1 (128 bytes) and elem6 into Block 2
  // (128 bytes). Slot: 4 (hdr) + 4 (pre-padding) + 120 (payload) = 128 bytes.
  std::vector<std::byte> elem5(120, std::byte(5));
  std::vector<std::byte> elem6(120, std::byte(6));
  for (const auto &elem : {elem5, elem6}) {
    EXPECT_EQ(mVarDataProducer->push(elem), pw::OkStatus());
  }

  // Producer wraps to Block 0 (where consumer readIndex is at offset 8).
  // Available space before consumer is 8 bytes.
  // Attempt to push elem7 with 24 bytes payload (requires 32 bytes slot > 8).
  // This forces a mid-block skip on Block 0 (setting skipIndex = 8) and inserts
  // a new block (Block 3).
  std::vector<std::byte> elem7(24, std::byte(7));
  EXPECT_EQ(mVarDataProducer->push(elem7), pw::OkStatus());

  VarDataProducerPeer peer(*mVarDataProducer);
  EXPECT_EQ(peer.blockCount(), kBaseMinBlockCount + 1);

  // Consumer reads elem1 (whose header was already loaded before the skip),
  // followed by unread elements from Block 0 (elem2, elem3, elem4), Block 1
  // (elem5), Block 2 (elem6), reaches Block 0 (second pass) where it hits
  // skipIndex = 8, and follows the skip into Block 3 to read elem7.
  for (const auto &elem :
       {elem1, elem2, elem3, elem4, elem5, elem6, elem7}) {
    auto peekResult = mVarDataConsumers[0].peek();
    ASSERT_EQ(peekResult.status(), pw::OkStatus());
    EXPECT_EQ(reinterpret_cast<uintptr_t>(peekResult->data()) % kAlign, 0u);
    EXPECT_EQ(peekResult->size(), elem.size());
    EXPECT_EQ(std::memcmp(peekResult->data(), elem.data(), elem.size()), 0);
    EXPECT_EQ(mVarDataConsumers[0].release(), pw::OkStatus());
  }
  EXPECT_RESULT_EQ(mVarDataConsumers[0].empty(), true);

  // Continue writing to wrap all the way around the ring and return to Block 0.
  // The newly inserted Block 3 currently has 32 bytes used (96 bytes
  // remaining). Fill remainder of Block 3 with elem8 (88 bytes payload: 4 + 4 +
  // 88 = 96 bytes). Fill Block 1 with elem9 (120 bytes payload: 4 + 4 + 120 =
  // 128 bytes). Fill Block 2 with elem10 (120 bytes payload: 4 + 4 + 120 = 128
  // bytes).
  std::vector<std::byte> elem8(88, std::byte(8));
  std::vector<std::byte> elem9(120, std::byte(9));
  std::vector<std::byte> elem10(120, std::byte(10));
  for (const auto &elem : {elem8, elem9, elem10}) {
    EXPECT_EQ(mVarDataProducer->push(elem), pw::OkStatus());
  }

  // Consumer reads elem8, elem9, elem10 before producer returns to Block 0.
  for (const auto &elem : {elem8, elem9, elem10}) {
    auto peekResult = mVarDataConsumers[0].peek();
    ASSERT_EQ(peekResult.status(), pw::OkStatus());
    EXPECT_EQ(reinterpret_cast<uintptr_t>(peekResult->data()) % kAlign, 0u);
    EXPECT_EQ(peekResult->size(), elem.size());
    EXPECT_EQ(std::memcmp(peekResult->data(), elem.data(), elem.size()), 0);
    EXPECT_EQ(mVarDataConsumers[0].release(), pw::OkStatus());
  }
  EXPECT_RESULT_EQ(mVarDataConsumers[0].empty(), true);

  // Producer now returns to Block 0. On entry, Block 0's baseIndex is
  // updated to the previous skipIndex (8) and its skipIndex is reset to
  // capacity (128).
  // Write elem11 into Block 0 starting at offset 8 (112 bytes payload:
  // 4 + 4 + 112 = 120 bytes).
  std::vector<std::byte> elem11(112, std::byte(11));
  EXPECT_EQ(mVarDataProducer->push(elem11), pw::OkStatus());

  // Consumer reads elem11 from returned Block 0 and verifies alignment and
  // data.
  auto peek11 = mVarDataConsumers[0].peek();
  ASSERT_EQ(peek11.status(), pw::OkStatus());
  EXPECT_EQ(reinterpret_cast<uintptr_t>(peek11->data()) % kAlign, 0u);
  EXPECT_EQ(std::memcmp(peek11->data(), elem11.data(), elem11.size()), 0);
  EXPECT_EQ(mVarDataConsumers[0].release(), pw::OkStatus());

  EXPECT_RESULT_EQ(mVarDataConsumers[0].empty(), true);
  EXPECT_EQ(mVarDataProducer->size(), 0);
}

TEST_F(QueueTest, UntypedProducerAndTypedConsumer) {
  auto maybeProducer = UntypedProducer::createLocal(
      {{.base = base(), .size = size()}, .allocator = &mAllocator},
      kBlockCapacity, sizeof(int), alignof(int), kBaseMaxBlockCount,
      kBaseMinBlockCount, *mDataNotifier, kEmptyLocalNotifyArgs);
  ASSERT_EQ(maybeProducer.status(), pw::OkStatus());
  mUntypedProducer.emplace(std::move(*maybeProducer));
  ASSERT_EQ(mUntypedProducer->getElementSize(), sizeof(int));
  ASSERT_EQ(mUntypedProducer->getElementAlignment(), alignof(int));

  pw::Result<uint32_t> descOffsetResult =
      mUntypedProducer->getConsumerManager().addConsumer(
          getId(0), ConsumerPolicyBuilder().setNonOverwritable());
  ASSERT_EQ(descOffsetResult.status(), pw::OkStatus());

  auto maybeConsumer = Consumer<int>::createLocal(
      {.base = base(), .size = size()}, mUntypedProducer->getQueueOffset(),
      *descOffsetResult, kEmptyLocalNotifyArgs);
  ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
  mConsumers.emplace_back(std::move(*maybeConsumer));

  int pushedValue = 123;
  pw::ConstByteSpan data = pw::as_bytes(pw::span(&pushedValue, 1));
  EXPECT_RESULT_EQ(mUntypedProducer->push(data), 1);

  EXPECT_RESULT_EQ(mConsumers[0].size(), 1);
  EXPECT_RESULT_EQ(mConsumers[0].pop(), pushedValue);
  EXPECT_RESULT_EQ(mConsumers[0].size(), 0);
}

TEST_F(QueueTest, TypedProducerAndUntypedConsumer) {
  initLocalProducer(kEmptyLocalNotifyArgs);

  pw::Result<uint32_t> descOffsetResult =
      mProducer->getConsumerManager().addConsumer(
          getId(0), ConsumerPolicyBuilder().setNonOverwritable());
  ASSERT_EQ(descOffsetResult.status(), pw::OkStatus());

  auto maybeConsumer = UntypedConsumer::createLocal(
      {.base = base(), .size = size()}, mProducer->getQueueOffset(),
      *descOffsetResult, kEmptyLocalNotifyArgs);
  ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
  mUntypedConsumers.emplace_back(std::move(*maybeConsumer));
  ASSERT_EQ(mUntypedConsumers[0].getElementSize(), sizeof(int));
  ASSERT_EQ(mUntypedConsumers[0].getElementAlignment(), alignof(int));

  int pushedValue = 456;
  EXPECT_EQ(mProducer->push(pushedValue), pw::OkStatus());

  EXPECT_RESULT_EQ(mUntypedConsumers[0].size(), 1);
  int poppedValue;
  pw::ByteSpan data = pw::as_writable_bytes(pw::span(&poppedValue, 1));
  EXPECT_EQ(mUntypedConsumers[0].pop(data), pw::OkStatus());
  EXPECT_EQ(poppedValue, pushedValue);
  EXPECT_RESULT_EQ(mUntypedConsumers[0].size(), 0);
}

TEST_F(QueueTest, UntypedProducerAndUntypedConsumer) {
  auto maybeProducer = UntypedProducer::createLocal(
      {{.base = base(), .size = size()}, .allocator = &mAllocator},
      kBlockCapacity, sizeof(int), alignof(int), kBaseMaxBlockCount,
      kBaseMinBlockCount, *mDataNotifier, kEmptyLocalNotifyArgs);
  ASSERT_EQ(maybeProducer.status(), pw::OkStatus());
  mUntypedProducer.emplace(std::move(*maybeProducer));

  pw::Result<uint32_t> descOffsetResult =
      mUntypedProducer->getConsumerManager().addConsumer(
          getId(0), ConsumerPolicyBuilder().setNonOverwritable());
  ASSERT_EQ(descOffsetResult.status(), pw::OkStatus());

  auto maybeConsumer = UntypedConsumer::createLocal(
      {.base = base(), .size = size()}, mUntypedProducer->getQueueOffset(),
      *descOffsetResult, kEmptyLocalNotifyArgs);
  ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
  mUntypedConsumers.emplace_back(std::move(*maybeConsumer));

  ASSERT_EQ(mUntypedProducer->getElementSize(), sizeof(int));
  ASSERT_EQ(mUntypedProducer->getElementAlignment(), alignof(int));
  ASSERT_EQ(mUntypedConsumers[0].getElementSize(), sizeof(int));
  ASSERT_EQ(mUntypedConsumers[0].getElementAlignment(), alignof(int));

  int pushedValue = 789;
  pw::ConstByteSpan pushData = pw::as_bytes(pw::span(&pushedValue, 1));
  EXPECT_RESULT_EQ(mUntypedProducer->push(pushData), 1);

  EXPECT_RESULT_EQ(mUntypedConsumers[0].size(), 1);
  int poppedValue;
  pw::ByteSpan popData = pw::as_writable_bytes(pw::span(&poppedValue, 1));
  EXPECT_EQ(mUntypedConsumers[0].pop(popData), pw::OkStatus());
  EXPECT_EQ(poppedValue, pushedValue);
  EXPECT_RESULT_EQ(mUntypedConsumers[0].size(), 0);
}

TEST_F(QueueTest, RemoteNotificationNever) {
  int notificationCount = 0;
  RemoteNotifyFn notifyFn = [&notificationCount](const RemoteEndpointId &,
                                                 bool /*waking*/) {
    notificationCount++;
  };
  std::vector<std::pair<RemoteNotifyFn, ConsumerPolicyBuilder>> consumerArgs;
  consumerArgs.emplace_back(
      getEmptyRemoteNotifyFn(),
      ConsumerPolicyBuilder().setNonOverwritable().setNeverNotify());
  initRemoteEndpoints(std::move(notifyFn), consumerArgs);

  EXPECT_EQ(mProducer->push(1), pw::OkStatus());
  EXPECT_EQ(notificationCount, 0);
}

struct TestNotifyResult {
  int notificationCount = 0;
  bool lastWaking = false;
};

TEST_F(QueueTest, RemoteNotificationStreaming) {
  TestNotifyResult result;
  RemoteNotifyFn notifyFn = [&result](const RemoteEndpointId &, bool waking) {
    result.notificationCount++;
    result.lastWaking = waking;
  };
  std::vector<std::pair<RemoteNotifyFn, ConsumerPolicyBuilder>> consumerArgs;
  consumerArgs.emplace_back(
      getEmptyRemoteNotifyFn(),
      ConsumerPolicyBuilder().setNonOverwritable().setStreaming());
  initRemoteEndpoints(std::move(notifyFn), consumerArgs);

  EXPECT_EQ(mProducer->push(1), pw::OkStatus());
  EXPECT_EQ(result.notificationCount, 1);
  EXPECT_TRUE(result.lastWaking);
  EXPECT_EQ(mProducer->push(2), pw::OkStatus());
  EXPECT_EQ(result.notificationCount, 2);
  EXPECT_TRUE(result.lastWaking);
}

TEST_F(QueueTest, RemoteNotificationHighWaterMark) {
  TestNotifyResult result;
  RemoteNotifyFn notifyFn = [&result](const RemoteEndpointId &, bool waking) {
    result.notificationCount++;
    result.lastWaking = waking;
  };
  constexpr size_t kHighWatermark = 4;
  std::vector<std::pair<RemoteNotifyFn, ConsumerPolicyBuilder>> consumerArgs;
  consumerArgs.emplace_back(
      getEmptyRemoteNotifyFn(),
      ConsumerPolicyBuilder().setNonOverwritable().setHighWaterMark(
          kHighWatermark));
  initRemoteEndpoints(std::move(notifyFn), consumerArgs);

  for (size_t i = 0; i < kHighWatermark - 1; ++i) {
    EXPECT_EQ(mProducer->push(0), pw::OkStatus());
    EXPECT_EQ(result.notificationCount, 0);
  }

  // Crossing the watermark should trigger a notification with waking = true.
  EXPECT_EQ(mProducer->push(0), pw::OkStatus());
  EXPECT_EQ(result.notificationCount, 1);
  EXPECT_TRUE(result.lastWaking);

  // Every subsequent push should also trigger a notification with waking = true.
  EXPECT_EQ(mProducer->push(0), pw::OkStatus());
  EXPECT_EQ(result.notificationCount, 2);
  EXPECT_TRUE(result.lastWaking);

  // Pop three elements so that a subsequent push will not cross the watermark.
  for (int i = 0; i < 3; ++i) {
    EXPECT_EQ(mConsumers[0].pop().status(), pw::OkStatus());
  }
  EXPECT_EQ(mProducer->push(0), pw::OkStatus());
  EXPECT_EQ(result.notificationCount, 2);

  // Push another element, which should trigger a notification with waking = true.
  EXPECT_EQ(mProducer->push(0), pw::OkStatus());
  EXPECT_EQ(result.notificationCount, 3);
  EXPECT_TRUE(result.lastWaking);
}

TEST_F(QueueTest, RemoteNotificationOpportunisticActive) {
  TestNotifyResult result;
  result.lastWaking = true;
  RemoteNotifyFn notifyFn = [&result](const RemoteEndpointId &, bool waking) {
    result.notificationCount++;
    result.lastWaking = waking;
  };
  constexpr size_t kLowWatermark = 2;
  std::vector<std::pair<RemoteNotifyFn, ConsumerPolicyBuilder>> consumerArgs;
  consumerArgs.emplace_back(
      getEmptyRemoteNotifyFn(),
      ConsumerPolicyBuilder().setNonOverwritable().setOpportunistic(
          kLowWatermark));
  initRemoteEndpoints(std::move(notifyFn), consumerArgs);

  // Default TestDataNotifier::isActive returns true.
  EXPECT_EQ(mProducer->push(0), pw::OkStatus());
  EXPECT_EQ(result.notificationCount, 0);

  // Reaching low watermark triggers notification with waking = false.
  EXPECT_EQ(mProducer->push(0), pw::OkStatus());
  EXPECT_EQ(result.notificationCount, 1);
  EXPECT_FALSE(result.lastWaking);
}


TEST_F(QueueTest, CreateRemoteConsumerForFixedSizeQueue) {
  RemoteNotifyArgs producerArgs = {.fn = getEmptyRemoteNotifyFn(),
                                   .id = getId(0)};
  initRemoteProducer(std::move(producerArgs));

  ConsumerPolicyBuilder policyBuilder;
  RemoteNotifyArgs consumerArgs = {.fn = getEmptyRemoteNotifyFn(),
                                   .id = getId(1)};
  auto consumer =
      createHostUntypedConsumer(std::move(consumerArgs), policyBuilder);
  ASSERT_EQ(consumer.status(), pw::OkStatus());
  EXPECT_EQ(consumer->getElementSize(), sizeof(int));
  EXPECT_EQ(consumer->getElementAlignment(), alignof(int));
}

TEST_F(QueueTest, CreateRemoteConsumerForVariableSizeQueue) {
  RemoteNotifyArgs producerArgs = {.fn = getEmptyRemoteNotifyFn(),
                                   .id = getId(0)};
  initRemoteVarDataProducer(std::move(producerArgs));

  ConsumerPolicyBuilder policyBuilder;
  RemoteNotifyArgs consumerArgs = {.fn = getEmptyRemoteNotifyFn(),
                                   .id = getId(1)};
  EXPECT_EQ(createHostVarDataConsumer(std::move(consumerArgs), policyBuilder)
                .status(),
            pw::OkStatus());
}

TEST_F(QueueTest, OverwriteFastForwardCalculation) {
  // 1. Setup overwritable consumer
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  size_t capacity = mProducer->capacity();
  // Capacity should be 96
  ASSERT_EQ(capacity, kBlockCapacity * kBaseMinBlockCount);

  // 2. Overwrite the buffer by more than capacity.
  // Step 2a: Fill the queue to capacity (0 to 95).
  // We cannot push (capacity + 10) in one single call because push() rejects
  // chunks larger than the total capacity.
  // So we split it into two pushes.
  std::vector<int> fillData(capacity);
  for (size_t i = 0; i < capacity; ++i) {
    fillData[i] = i;
  }
  EXPECT_RESULT_EQ(mProducer->push(fillData), capacity);

  // Step 2b: Push the overflow data (96 to 105). Total 106 items written.
  // Current Consumer Lag becomes: 106
  std::vector<int> overflowData(10);
  for (size_t i = 0; i < 10; ++i) {
    overflowData[i] = capacity + i;
  }
  EXPECT_RESULT_EQ(mProducer->push(overflowData), 10);

  // 3. Trigger handleOverwrite() via the first access.
  // The consumer detects it is overwritten.
  // Logic:
  //   Reset Offset mAvailable = Capacity / 2 = 48.
  // This first call returns DataLoss.
  EXPECT_EQ(mConsumers[0].peek(1).status(), pw::Status::DataLoss());

  // 4. Verify Boundary Conditions and Data Integrity

  // 4a. Verify upper bound: Try to peek 49 items.
  // Total 48 items available: 49 > 48  -> Returns Unavailable.
  auto resultTooMany = mConsumers[0].peek(capacity / 2 + 1);
  EXPECT_EQ(resultTooMany.status(), pw::Status::Unavailable());

  // 4b. Verify valid access and Data Integrity via pop()
  // Since the data might wrap around ring buffer blocks, peek() might not
  // return all 48 elements in one contiguous span.
  // We use pop() to copy them into a linear vector for verification.

  // Verify size is correct first
  EXPECT_RESULT_EQ(mConsumers[0].size(), capacity / 2);

  std::vector<int> poppedData(capacity / 2);
  // pop() handles copying across block boundaries automatically
  pw::Status popStatus = mConsumers[0].pop(pw::span(poppedData));
  ASSERT_EQ(popStatus, pw::OkStatus());

  // 4c. Verify the data content fully.
  // Calculate the start value based on logic:
  // Total Written = capacity (96) + 10 = 106
  // Kept Amount   = capacity / 2 = 48
  // Start Value   = 106 - 48 = 58
  int startValue = (capacity + 10) - (capacity / 2);

  // Construct the expected vector
  std::vector<int> expectedData(capacity / 2);
  std::iota(expectedData.begin(), expectedData.end(), startValue);

  EXPECT_EQ(poppedData, expectedData);
}

TEST_F(QueueTest, SetMinTargetBlockCountImmediateAllocation) {
  initLocalProducer(kEmptyLocalNotifyArgs);

  EXPECT_EQ(mProducer->getMinBlockCountTarget(), kBaseMinBlockCount);
  EXPECT_EQ(mProducer->capacity(), kBlockCapacity * kBaseMinBlockCount);
  mProducer->setMinBlockCountTarget(kBaseMinBlockCount + 2);
  EXPECT_EQ(mProducer->getMinBlockCountTarget(), kBaseMinBlockCount + 2);
  EXPECT_EQ(mProducer->capacity(), kBlockCapacity * (kBaseMinBlockCount + 2));
}

TEST_F(QueueTest, SetMinTargetBlockCountDeferredAllocationAtBoundary) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  // Allocate all remaining memory to prevent immediate allocation
  std::vector<void *> tmps;
  auto layout = internal::blockLayout<int>(kBlockCapacity);
  auto *tmp = mAllocator.Allocate(layout);
  while (tmp) {
    tmps.push_back(tmp);
    tmp = mAllocator.Allocate(layout);
  }

  size_t initialCapacity = mProducer->capacity();
  EXPECT_EQ(initialCapacity, kBlockCapacity * kBaseMinBlockCount);

  // Set the min target block count higher
  constexpr size_t kTarget = kBaseMinBlockCount + 2;
  mProducer->setMinBlockCountTarget(kTarget);

  // Capacity should not change because we are out of memory
  EXPECT_EQ(mProducer->capacity(), initialCapacity);

  // Deallocate memory to allow allocation on boundary crossing
  for (auto *tmp : tmps) {
    mAllocator.Deallocate(tmp);
  }

  // Push data up to the target minimum capacity.
  std::vector<int> data(kBlockCapacity);
  for (int i = 0; i < data.size(); ++i) {
    data[i] = i;
  }
  for (auto i = 0; i < kTarget; ++i) {
    EXPECT_RESULT_EQ(mProducer->push(data), data.size());
  }
  // Capacity should now be updated
  EXPECT_EQ(mProducer->capacity(), kBlockCapacity * kTarget);

  // Check the data can be read
  std::vector<int> output(data.size());
  for (auto i = 0; i < kTarget; ++i) {
    EXPECT_EQ(mConsumers[0].pop(output), pw::OkStatus());
    EXPECT_EQ(output, data);
  }
}

TEST_F(QueueTest, GetQueueInfoReturnsCorrectInfoForFixedSizeQueue) {
  // Verifies correct behavior for a fixed-size queue.
  initLocalProducer(kEmptyLocalNotifyArgs);

  auto infoResult = getQueueInfo({.base = base(), .size = size()},
                                 mProducer->getQueueOffset(),
                                 /*memAccess=*/nullptr);
  ASSERT_EQ(infoResult.status(), pw::OkStatus());
  EXPECT_EQ(infoResult->elementSize, static_cast<uint32_t>(sizeof(int)));
  EXPECT_EQ(infoResult->alignment, static_cast<uint32_t>(alignof(int)));
}

TEST_F(QueueTest, GetQueueInfoReturnsCorrectInfoForVariableSizeQueue) {
  // Verifies correct behavior for a variable-size queue.
  initLocalVarDataProducer(kEmptyLocalNotifyArgs);

  auto infoResult = getQueueInfo({.base = base(), .size = size()},
                                 mVarDataProducer->getQueueOffset(),
                                 /*memAccess=*/nullptr);
  ASSERT_EQ(infoResult.status(), pw::OkStatus());
  EXPECT_EQ(infoResult->elementSize, 0u);
  EXPECT_EQ(infoResult->alignment, 1u);
}

TEST_F(QueueTest, GetQueueInfoReturnsInvalidArgumentOnInvalidOffset) {
  // Verifies that an invalid offset correctly returns an InvalidArgument status.
  auto infoResult = getQueueInfo({.base = base(), .size = size()},
                                 size(), /*memAccess=*/nullptr);
  EXPECT_EQ(infoResult.status(), pw::Status::InvalidArgument());
}

class MockMemoryAccess : public MemoryAccess {
 public:
  MOCK_METHOD(void, acquire, (), (override));
  MOCK_METHOD(void, release, (), (override));
};

class MemoryAccessTest : public QueueTest {
 protected:
  ::testing::StrictMock<MockMemoryAccess> mMockMemoryAccess;

  void verifyAcquireRelease(const std::function<void()> &operation, int line) {
    ::testing::Sequence s;
    EXPECT_CALL(mMockMemoryAccess, acquire()).Times(1).InSequence(s);
    EXPECT_CALL(mMockMemoryAccess, release()).Times(1).InSequence(s);
    operation();
    if (!::testing::Mock::VerifyAndClearExpectations(&mMockMemoryAccess)) {
      PW_LOG_ERROR("Memory access verification failed at line %d", line);
    }
  }
};

TEST_F(MemoryAccessTest, ProducerOperations) {
  // 1. Producer<int>
  {
    std::optional<Producer<int>> producer;
    verifyAcquireRelease(
        [&] {
          AllocatorRegion region = {{base(), size()}, &mAllocator};
          auto res = Producer<int>::createLocal(
              region, kBlockCapacity, kBaseMaxBlockCount, kBaseMinBlockCount,
              *mDataNotifier, kEmptyLocalNotifyArgs, &mMockMemoryAccess);
          ASSERT_EQ(res.status(), pw::OkStatus());
          producer.emplace(std::move(*res));
        },
        __LINE__);

    verifyAcquireRelease([&] { EXPECT_EQ(producer->push(1), pw::OkStatus()); },
                         __LINE__);

    verifyAcquireRelease([&] { producer->size(); }, __LINE__);

    pw::Result<pw::span<int>> reservation;
    verifyAcquireRelease([&] { reservation = producer->reserve(1); }, __LINE__);
    ASSERT_EQ(reservation.status(), pw::OkStatus());

    verifyAcquireRelease(
        [&] { EXPECT_EQ(producer->commit(1), pw::OkStatus()); }, __LINE__);

    ConsumerManager consumerManager = producer->getConsumerManager();
    ConsumerPolicyBuilder policyBuilder;
    verifyAcquireRelease(
        [&] {
          auto addResult = consumerManager.addConsumer(getId(0), policyBuilder);
          ASSERT_EQ(addResult.status(), pw::OkStatus());
        },
        __LINE__);

    verifyAcquireRelease(
        [&] {
          EXPECT_EQ(
              consumerManager.updateConsumerPolicy(getId(0), policyBuilder),
              pw::OkStatus());
        },
        __LINE__);

    verifyAcquireRelease(
        [&] { EXPECT_EQ(consumerManager.getNumConsumers(), 1); }, __LINE__);

    verifyAcquireRelease(
        [&] {
          EXPECT_EQ(consumerManager.pruneConsumers([](auto) { return false; })
                        .status(),
                    pw::OkStatus());
        },
        __LINE__);

    verifyAcquireRelease([&] { producer->stop(); }, __LINE__);

    verifyAcquireRelease([&] { producer.reset(); }, __LINE__);
  }

  // 2. UntypedProducer
  {
    std::optional<UntypedProducer> producer;
    verifyAcquireRelease(
        [&] {
          AllocatorRegion region = {{base(), size()}, &mAllocator};
          auto res = UntypedProducer::createLocal(
              region, kBlockCapacity, sizeof(int), alignof(int),
              kBaseMaxBlockCount, kBaseMinBlockCount, *mDataNotifier,
              kEmptyLocalNotifyArgs, &mMockMemoryAccess);
          ASSERT_EQ(res.status(), pw::OkStatus());
          producer.emplace(std::move(*res));
        },
        __LINE__);

    int val = 1;
    verifyAcquireRelease(
        [&] {
          EXPECT_RESULT_EQ(producer->push(pw::as_bytes(pw::span(&val, 1))), 1);
        },
        __LINE__);

    verifyAcquireRelease([&] { producer->size(); }, __LINE__);

    pw::Result<pw::ByteSpan> reservation;
    verifyAcquireRelease([&] { reservation = producer->reserve(1); }, __LINE__);
    ASSERT_EQ(reservation.status(), pw::OkStatus());

    verifyAcquireRelease(
        [&] { EXPECT_EQ(producer->commit(1), pw::OkStatus()); }, __LINE__);

    verifyAcquireRelease([&] { producer->stop(); }, __LINE__);

    verifyAcquireRelease([&] { producer.reset(); }, __LINE__);
  }

  // 3. VariableDataProducer
  {
    std::optional<VariableDataProducer> producer;
    verifyAcquireRelease(
        [&] {
          AllocatorRegion region = {{base(), size()}, &mAllocator};
          auto res = VariableDataProducer::createLocal(
              region, kVarDataBlockCapacity, kBaseMaxBlockCount,
              kBaseMinBlockCount, *mDataNotifier, kEmptyLocalNotifyArgs,
              &mMockMemoryAccess);
          ASSERT_EQ(res.status(), pw::OkStatus());
          producer.emplace(std::move(*res));
        },
        __LINE__);

    std::vector<std::byte> data(10);
    verifyAcquireRelease(
        [&] { EXPECT_EQ(producer->push(data), pw::OkStatus()); }, __LINE__);

    verifyAcquireRelease([&] { producer->size(); }, __LINE__);

    pw::Result<pw::ByteSpan> reservation;
    verifyAcquireRelease([&] { reservation = producer->reserve(10); },
                         __LINE__);
    ASSERT_EQ(reservation.status(), pw::OkStatus());

    verifyAcquireRelease(
        [&] { EXPECT_EQ(producer->truncate(5), pw::OkStatus()); }, __LINE__);

    verifyAcquireRelease([&] { EXPECT_EQ(producer->commit(), pw::OkStatus()); },
                         __LINE__);

    verifyAcquireRelease([&] { producer->stop(); }, __LINE__);

    verifyAcquireRelease([&] { producer.reset(); }, __LINE__);
  }
}

TEST_F(MemoryAccessTest, ConsumerOperations) {
  // 1. Consumer<int>
  {
    initLocalProducer(kEmptyLocalNotifyArgs);
    ConsumerPolicyBuilder policyBuilder;
    auto descOffset = mProducer->getConsumerManager().addConsumer(
        getId(0), policyBuilder.setOverwritable());
    ASSERT_EQ(descOffset.status(), pw::OkStatus());

    std::optional<Consumer<int>> consumer;
    verifyAcquireRelease(
        [&] {
          auto res = Consumer<int>::createLocal(
              {.base = base(), .size = size()}, mProducer->getQueueOffset(),
              *descOffset, kEmptyLocalNotifyArgs, &mMockMemoryAccess);
          ASSERT_EQ(res.status(), pw::OkStatus());
          consumer.emplace(std::move(*res));
        },
        __LINE__);

    // Push data so consumer is not empty
    EXPECT_EQ(mProducer->push(1), pw::OkStatus());

    verifyAcquireRelease([&] { EXPECT_RESULT_EQ(consumer->size(), 1); },
                         __LINE__);

    verifyAcquireRelease([&] { EXPECT_RESULT_EQ(consumer->empty(), false); },
                         __LINE__);

    verifyAcquireRelease(
        [&] { EXPECT_RESULT_EQ(consumer->isOverwritable(), true); }, __LINE__);

    verifyAcquireRelease(
        [&] { EXPECT_EQ(consumer->peek(1).status(), pw::OkStatus()); },
        __LINE__);

    verifyAcquireRelease(
        [&] { EXPECT_EQ(consumer->release(1), pw::OkStatus()); }, __LINE__);

    EXPECT_EQ(mProducer->push(2), pw::OkStatus());
    verifyAcquireRelease([&] { EXPECT_RESULT_EQ(consumer->pop(), 2); },
                         __LINE__);

    verifyAcquireRelease(
        [&] { EXPECT_EQ(consumer->resync(0), pw::OkStatus()); }, __LINE__);

    verifyAcquireRelease(
        [&] { EXPECT_EQ(consumer->checkState(), pw::OkStatus()); }, __LINE__);

    // disable() does NOT access memory, so no acquire/release expected.
    consumer->disable();

    // disable() prevents shared memory access, so no acquire/release expected.
    consumer.reset();
  }

  // 2. UntypedConsumer
  {
    mProducer.reset();
    mConsumers.clear();
    // Use UntypedProducer to create the queue
    auto producer = UntypedProducer::createLocal(
        {{.base = base(), .size = size()}, .allocator = &mAllocator},
        kBlockCapacity, sizeof(int), alignof(int), kBaseMaxBlockCount,
        kBaseMinBlockCount, *mDataNotifier, kEmptyLocalNotifyArgs);
    ASSERT_EQ(producer.status(), pw::OkStatus());
    mUntypedProducer.emplace(std::move(*producer));

    ConsumerPolicyBuilder policyBuilder;
    auto descOffset = mUntypedProducer->getConsumerManager().addConsumer(
        getId(0), policyBuilder);
    ASSERT_EQ(descOffset.status(), pw::OkStatus());

    std::optional<UntypedConsumer> consumer;
    verifyAcquireRelease(
        [&] {
          auto res = UntypedConsumer::createLocal(
              {.base = base(), .size = size()},
              mUntypedProducer->getQueueOffset(), *descOffset,
              kEmptyLocalNotifyArgs, &mMockMemoryAccess);
          ASSERT_EQ(res.status(), pw::OkStatus());
          consumer.emplace(std::move(*res));
        },
        __LINE__);

    int val = 1;
    EXPECT_RESULT_EQ(mUntypedProducer->push(pw::as_bytes(pw::span(&val, 1))),
                     1);

    verifyAcquireRelease([&] { EXPECT_RESULT_EQ(consumer->size(), 1); },
                         __LINE__);

    verifyAcquireRelease(
        [&] { EXPECT_EQ(consumer->peek(1).status(), pw::OkStatus()); },
        __LINE__);

    verifyAcquireRelease(
        [&] { EXPECT_EQ(consumer->release(1), pw::OkStatus()); }, __LINE__);

    verifyAcquireRelease([&] { consumer.reset(); }, __LINE__);
  }

  // 3. VariableDataConsumer
  {
    mUntypedProducer.reset();
    initLocalVarDataProducer(kEmptyLocalNotifyArgs);
    ConsumerPolicyBuilder policyBuilder;
    auto descOffset = mVarDataProducer->getConsumerManager().addConsumer(
        getId(0), policyBuilder);
    ASSERT_EQ(descOffset.status(), pw::OkStatus());

    std::optional<VariableDataConsumer> consumer;
    verifyAcquireRelease(
        [&] {
          auto res = VariableDataConsumer::createLocal(
              {.base = base(), .size = size()},
              mVarDataProducer->getQueueOffset(), *descOffset,
              kEmptyLocalNotifyArgs, &mMockMemoryAccess);
          ASSERT_EQ(res.status(), pw::OkStatus());
          consumer.emplace(std::move(*res));
        },
        __LINE__);

    std::vector<std::byte> data(10);
    EXPECT_EQ(mVarDataProducer->push(data), pw::OkStatus());

    verifyAcquireRelease(
        [&] { EXPECT_EQ(consumer->size().status(), pw::OkStatus()); },
        __LINE__);

    verifyAcquireRelease([&] { EXPECT_RESULT_EQ(consumer->getHeadSize(), 10); },
                         __LINE__);

    verifyAcquireRelease(
        [&] { EXPECT_EQ(consumer->peek().status(), pw::OkStatus()); },
        __LINE__);

    verifyAcquireRelease(
        [&] { EXPECT_EQ(consumer->release(), pw::OkStatus()); }, __LINE__);

    verifyAcquireRelease([&] { consumer.reset(); }, __LINE__);
  }
}

TEST_F(MemoryAccessTest, GetQueueInfoAcquiresAndReleasesMemoryAccess) {
  // Verifies that getQueueInfo correctly acquires and releases memory access.
  initLocalProducer(kEmptyLocalNotifyArgs);

  verifyAcquireRelease(
      [&] {
        auto infoResult = getQueueInfo({.base = base(), .size = size()},
                                       mProducer->getQueueOffset(),
                                       &mMockMemoryAccess);
        ASSERT_EQ(infoResult.status(), pw::OkStatus());
      },
      __LINE__);
}

TEST_F(QueueTest, ProducerSetMaxBlockCountTargetReduceImmediateFree) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);
  EXPECT_EQ(mProducer->getBlockCount(), kBaseMaxBlockCount);

  // Reduce max block count target from 3 to 2. Since the queue is empty and
  // there's available space, it should immediately free the extra block.
  mProducer->setMaxBlockCountTarget(2);
  EXPECT_EQ(mProducer->getBlockCount(), 2);
}

TEST_F(QueueTest, ProducerSetMaxBlockCountTargetReduceAsyncFree) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_EQ(mProducer->getBlockCount(), kBaseMaxBlockCount);

  // Fill data into 3 blocks in the queue. Avoid advancing around to the initial
  // block so that the producer has a block boundary immediately in front of it.
  size_t initialCapacity = mProducer->capacity();
  std::vector<int> data(initialCapacity - 1);
  for (int i = 0; i < data.size(); ++i) {
    data[i] = i;
  }
  EXPECT_RESULT_EQ(mProducer->push(data), data.size());
  EXPECT_EQ(mProducer->size(), initialCapacity - 1);

  // Reduce max block count target to 2. Since all blocks contain active data,
  // the block count cannot be reduced immediately.
  mProducer->setMaxBlockCountTarget(2);
  EXPECT_EQ(mProducer->getBlockCount(), kBaseMaxBlockCount);
  EXPECT_EQ(mProducer->size(), initialCapacity - 1);

  // Push should be prevented because capacity is exceeded per the new limit.
  EXPECT_EQ(mProducer->push(1), pw::Status::Unavailable());

  // Pop one block's worth of data to free up the first block.
  std::vector<int> poppedData(kBlockCapacity);
  EXPECT_EQ(mConsumers[0].pop(poppedData), pw::OkStatus());
  EXPECT_EQ(mProducer->size(), initialCapacity - kBlockCapacity - 1);

  // Pushing one element will move the producer to the block boundary, allowing
  // it to free the excess block that has been cleared up by the consumer.
  EXPECT_EQ(mProducer->push(0xdeadbeef), pw::OkStatus());

  // The block count should now be reduced to the new target.
  EXPECT_EQ(mProducer->getBlockCount(), 2);
}

TEST_F(QueueTest, ProducerSetMaxBlockCountTargetBelowMinimumCapping) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);
  EXPECT_EQ(mProducer->getMinBlockCountTarget(), kBaseMinBlockCount);

  // Reduce max target to 1, which is below the initial min target of 3.
  mProducer->setMaxBlockCountTarget(1);
  EXPECT_EQ(mProducer->getMaxBlockCountTarget(), 1);
  EXPECT_EQ(mProducer->getMinBlockCountTarget(), 1);
}

TEST_F(QueueTest, ProducerTailBlockNullptrTest) {
  initLocalProducer(kEmptyLocalNotifyArgs);

  uint32_t queueOffset = mProducer->getQueueOffset();
  auto *queuePtr = reinterpret_cast<internal::Queue *>(base() + queueOffset);

  uint32_t descOffset =
      ::chre::AtomicUint32Ref(queuePtr->sourceMetadataOffsetBytes).load();
  ASSERT_NE(descOffset, internal::kOffsetInvalid);

  auto *descPtr =
      reinterpret_cast<internal::ProducerDesc *>(base() + descOffset);

  uint32_t origTailBlockOffset = descPtr->tailBlockOffsetBytes;
  descPtr->tailBlockOffsetBytes = internal::kOffsetInvalid;

  int val = 123;
  EXPECT_EQ(mProducer->push(val), pw::Status::Internal());
  EXPECT_EQ(mProducer->push(val), pw::Status::FailedPrecondition());

  // Restore for cleanup.
  descPtr->tailBlockOffsetBytes = origTailBlockOffset;
}

TEST_F(QueueTest, ProducerNextBlockNullptrTest) {
  initLocalProducer(kEmptyLocalNotifyArgs);

  uint32_t queueOffset = mProducer->getQueueOffset();
  auto *queuePtr = reinterpret_cast<internal::Queue *>(base() + queueOffset);

  uint32_t descOffset =
      ::chre::AtomicUint32Ref(queuePtr->sourceMetadataOffsetBytes).load();
  ASSERT_NE(descOffset, internal::kOffsetInvalid);

  auto *descPtr =
      reinterpret_cast<internal::ProducerDesc *>(base() + descOffset);
  uint32_t tailBlockOffset = descPtr->tailBlockOffsetBytes;

  auto *tailBlockPtr =
      reinterpret_cast<internal::BlockHeader *>(base() + tailBlockOffset);

  uint32_t origNextBlockOffset = tailBlockPtr->nextBlockOffsetBytes;
  tailBlockPtr->nextBlockOffsetBytes = internal::kOffsetInvalid;

  std::vector<int> data(31, 1);
  EXPECT_RESULT_EQ(mProducer->push(data), data.size());

  int val = 123;
  EXPECT_EQ(mProducer->push(val), pw::Status::Internal());
  EXPECT_EQ(mProducer->push(val), pw::Status::FailedPrecondition());

  // Restore for cleanup.
  tailBlockPtr->nextBlockOffsetBytes = origNextBlockOffset;
}

TEST_F(QueueTest, ConsumerInitializeNullptrTest) {
  initLocalProducer(kEmptyLocalNotifyArgs);

  auto descOffsetResult = mProducer->getConsumerManager().addConsumer(
      getId(0), ConsumerPolicyBuilder().setNonOverwritable());
  ASSERT_EQ(descOffsetResult.status(), pw::OkStatus());
  uint32_t descOffset = *descOffsetResult;

  auto *descPtr =
      reinterpret_cast<internal::ConsumerDesc *>(base() + descOffset);

  uint32_t origHeadBlockOffset = descPtr->initialHeadBlockOffsetBytes;
  descPtr->initialHeadBlockOffsetBytes = internal::kOffsetInvalid;

  auto maybeConsumer = Consumer<int>::createLocal(
      {.base = base(), .size = size()}, mProducer->getQueueOffset(), descOffset,
      kEmptyLocalNotifyArgs);

  EXPECT_EQ(maybeConsumer.status(), pw::Status::Internal());

  // Restore for cleanup.
  descPtr->initialHeadBlockOffsetBytes = origHeadBlockOffset;
}

TEST_F(QueueTest, ConsumerPeekNullptrTest) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  std::vector<int> data(32, 1);
  EXPECT_RESULT_EQ(mProducer->push(data), data.size());
  EXPECT_EQ(mProducer->push(2), pw::OkStatus());

  uint32_t queueOffset = mProducer->getQueueOffset();
  internal::ConsumerDesc *descPtr = nullptr;
  auto targetId = getId(1);
  ProducerPeer<int>(*mProducer)
      .forAllConsumers(0, [&](internal::ConsumerNode &node, uint32_t) {
        if (node.id.aidlId.endpointId == targetId.aidlId.endpointId &&
            node.id.aidlId.hubId == targetId.aidlId.hubId) {
          descPtr = node.desc;
        }
      });
  ASSERT_NE(descPtr, nullptr);

  uint32_t headBlockOffset = descPtr->initialHeadBlockOffsetBytes;
  auto *headBlockPtr =
      reinterpret_cast<internal::BlockHeader *>(base() + headBlockOffset);

  uint32_t origNextBlockOffset = headBlockPtr->nextBlockOffsetBytes;
  headBlockPtr->nextBlockOffsetBytes = internal::kOffsetInvalid;

  auto peekResult = mConsumers[0].peek(33);

  EXPECT_EQ(peekResult.status(), pw::Status::Internal());
  EXPECT_EQ(mConsumers[0].peek(1).status(), pw::Status::FailedPrecondition());

  // Restore for cleanup.
  headBlockPtr->nextBlockOffsetBytes = origNextBlockOffset;
}

TEST_F(QueueTest, ShadowListIntegrityNormalOperation) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  EXPECT_NE(peer.currBlock(), nullptr);
  EXPECT_NE(peer.tailBlock(), nullptr);
  EXPECT_EQ(peer.blockCount(), 3);
  EXPECT_TRUE(peer.verifyShadowIntegrity());

  EXPECT_EQ(peer.localWriteIndex(), 0);
  EXPECT_EQ(peer.localIndexCorrection(), 0);

  std::vector<int> data(10, 42);
  EXPECT_RESULT_EQ(mProducer->push(data), 10);
  EXPECT_TRUE(peer.verifyShadowIntegrity());
  EXPECT_EQ(peer.localWriteIndex(), 10 * sizeof(int));

  mProducer->setMinBlockCountTarget(5);
  EXPECT_EQ(peer.blockCount(), 5);
  EXPECT_TRUE(peer.verifyShadowIntegrity());

  std::vector<int> largeData(kBlockCapacity * 2, 99);
  EXPECT_RESULT_EQ(mProducer->push(largeData), kBlockCapacity * 2);
  EXPECT_TRUE(peer.verifyShadowIntegrity());

  EXPECT_EQ(mProducer->setMaxBlockCountTarget(3), pw::OkStatus());
  std::vector<int> moreData(kBlockCapacity, 7);
  EXPECT_RESULT_EQ(mProducer->push(moreData), kBlockCapacity);
  EXPECT_TRUE(peer.verifyShadowIntegrity());
}

TEST_F(QueueTest, VerificationFailureNextBlockCorruption) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  uint8_t *rawBase = reinterpret_cast<uint8_t *>(base());
  auto *currentShadow = peer.currBlock();
  ASSERT_NE(currentShadow, nullptr);

  // static_assert(offsetof(DataFlowBlockHeader, nextBlockOffsetBytes) == 24);
  uint8_t *nextBlockOffsetPtr =
      reinterpret_cast<uint8_t *>(currentShadow->blockHeader) + 24;

  uint32_t corruptedOffset = 0xdeadbeef;
  std::memcpy(nextBlockOffsetPtr, &corruptedOffset, sizeof(corruptedOffset));

  std::vector<int> pushData(kBlockCapacity + 1, 123);
  auto result = mProducer->push(pushData);
  EXPECT_EQ(result.status(), pw::Status::Internal());
  EXPECT_EQ(mProducer->size(), 0);
}

TEST_F(QueueTest, VerificationFailureWriteIndexCorruption) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  auto *tailBlock = peer.tailBlock()->blockHeader;
  auto *desc = &tailBlock->sourceMetadata;

  std::vector<int> initialData(5, 7);
  EXPECT_RESULT_EQ(mProducer->push(initialData), 5);
  EXPECT_EQ(peer.localWriteIndex(), 5 * sizeof(int));

  // static_assert(offsetof(DataFlowSourceMetadata, writeIndex) == 0);
  uint8_t *smWriteIndexPtr = reinterpret_cast<uint8_t *>(desc);

  int32_t currentSmWriteIndex = 0;
  std::memcpy(&currentSmWriteIndex, smWriteIndexPtr,
              sizeof(currentSmWriteIndex));
  EXPECT_EQ(currentSmWriteIndex, 5 * sizeof(int));

  int32_t tamperedIndex = 9999;
  std::memcpy(smWriteIndexPtr, &tamperedIndex, sizeof(tamperedIndex));

  std::vector<int> nextPush(2, 8);
  auto result = mProducer->push(nextPush);
  EXPECT_EQ(result.status(), pw::Status::Internal());
}

TEST_F(QueueTest, VerificationFailureQueueMetadataPointerCorruption) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  uint8_t *queueAddr =
      reinterpret_cast<uint8_t *>(base() + mProducer->getQueueOffset());
  // static_assert(offsetof(DataFlowMetadata, sourceMetadataOffsetBytes) == 4);
  uint8_t *smMetadataOffsetPtr = queueAddr + 4;

  // Push kBlockCapacity - 1 elements to fill the block almost to its boundary,
  // leaving exactly 1 element remaining in the current block.
  std::vector<int> fillBlock(kBlockCapacity - 1, 11);
  EXPECT_RESULT_EQ(mProducer->push(fillBlock), kBlockCapacity - 1);

  uint32_t currentOffset = 0;
  std::memcpy(&currentOffset, smMetadataOffsetPtr, sizeof(currentOffset));
  auto expectedOffset = internal::toOffset(
      base(), &peer.tailBlock()->blockHeader->sourceMetadata);
  EXPECT_EQ(currentOffset, expectedOffset);

  uint32_t corruptedOffset = 0xabcdef01;
  std::memcpy(smMetadataOffsetPtr, &corruptedOffset, sizeof(corruptedOffset));

  // Push 2 elements. Since only 1 element remains in the current block,
  // this will trigger a transition to the next block and hit the verification
  // checkpoint.
  std::vector<int> transitionPush(2, 22);
  auto result = mProducer->push(transitionPush);
  EXPECT_EQ(result.status(), pw::Status::Internal());
}

TEST_F(QueueTest, ConcurrencyStressTest) {
  // Initialize this before the consumer state so that the producerState is
  // valid while the consumer instances are being destroyed, as they notify the
  // producer upon destruction.
  struct {
    std::mutex lock;
    std::condition_variable cv;
    std::atomic<int> data = 0;
    bool notified = false;
  } producerState;

  struct ConsumerState {
    std::mutex lock;
    std::condition_variable cv;
    bool notified = false;
    bool isNoNotify = false;
    bool isOverwritable = false;
    std::optional<Consumer<int>> consumer;
    size_t bytesRead = 0;
    int lastPopped = -1;
    int overwriteCount = 0;
    int lastRestored = -1;
    int lastOverwritten = -1;
  };
  ConsumerState consumerStates[6];

  RemoteNotifyFn producerNotifyFn =
      [&consumerStates](const RemoteEndpointId &id, bool /*waking*/) {
        int index = id.aidlId.endpointId - 1;
        if (index >= 0 && index < 6) {
          std::lock_guard lock(consumerStates[index].lock);
          consumerStates[index].notified = true;
          consumerStates[index].cv.notify_one();
        }
      };

  RemoteNotifyArgs prodArgs = {.fn = std::move(producerNotifyFn),
                               .id = getId(0)};
  initRemoteProducer(std::move(prodArgs));
  mProducer->setMaxBlockCountTarget(kBaseMaxBlockCount + 1);

  auto getConsumerNotifyFn = [&producerState]() -> RemoteNotifyFn {
    return [&producerState](const RemoteEndpointId & /*id*/, bool /*waking*/) {
      std::lock_guard<std::mutex> lock(producerState.lock);
      producerState.notified = true;
      producerState.cv.notify_one();
    };
  };

  for (int i = 0; i < 6; ++i) {
    ConsumerPolicyBuilder policy;
    if (i % 2 == 0) {
      policy.setOverwritable();
      consumerStates[i].isOverwritable = true;
    } else {
      policy.setNonOverwritable();
    }

    if (i / 2 == 0) {
      policy.setStreaming();
    } else if (i / 2 == 1) {
      policy.setHighWaterMark(kBlockCapacity);
    } else {
      policy.setNeverNotify();
      consumerStates[i].isNoNotify = true;
    }

    RemoteNotifyArgs consArgs = {.fn = getConsumerNotifyFn(),
                                 .id = getId(i + 1)};
    auto maybeConsumer = createRemoteConsumer(std::move(consArgs), policy);
    ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
    consumerStates[i].consumer.emplace(std::move(*maybeConsumer));
  }

  std::atomic<bool> stopTest = false;

  auto producerThreadFunc = [&]() {
    auto kMaxBlockCount = kBaseMaxBlockCount + 4;
    while (!stopTest.load(std::memory_order_relaxed)) {
      if (auto status = mProducer->push(producerState.data); !status.ok()) {
        ASSERT_EQ(status, pw::Status::Unavailable());
        std::unique_lock<std::mutex> lock(producerState.lock);
        producerState.cv.wait(lock, [&producerState, &stopTest]() {
          return producerState.notified ||
                 stopTest.load(std::memory_order_relaxed);
        });
        producerState.notified = false;
      } else {
        producerState.data++;
      }
      auto maxBlockCountTarget = mProducer->getMaxBlockCountTarget();
      if (producerState.data % (1 << 17) == 0 &&
          maxBlockCountTarget < kMaxBlockCount) {
        mProducer->setMaxBlockCountTarget(maxBlockCountTarget + 1);
        PW_LOG_INFO("Increased max block target count: %zu -> %zu",
                    maxBlockCountTarget, mProducer->getMaxBlockCountTarget());
      }
    }
    PW_LOG_INFO("Producer thread exiting, push count %d",
                producerState.data.load());
  };

  auto popLoop = [](ConsumerState &state) {
    while (true) {
      auto result = state.consumer->pop();
      if (!result.ok()) {
        if (state.isOverwritable && result.status() == pw::Status::DataLoss()) {
          state.overwriteCount++;
          if (state.lastPopped != -1) {
            state.lastOverwritten = state.lastPopped;
          }
          state.lastPopped = -1;
          continue;
        }
        EXPECT_EQ(result.status(), pw::Status::Unavailable());
        return result.status() == pw::Status::Unavailable();
      } else if (state.lastPopped == -1) {
        state.lastRestored = state.lastPopped = result.value();
      } else {
        EXPECT_EQ(result.value(), state.lastPopped + 1);
        if (result.value() != state.lastPopped + 1) {
          return false;
        }
        state.lastPopped++;
      }
      state.bytesRead += sizeof(int);
    }
  };

  auto consumerThreadFunc = [&](int index) {
    auto &state = consumerStates[index];
    while (!stopTest.load(std::memory_order_relaxed)) {
      if (state.isNoNotify) {
        if (!popLoop(state)) {
          auto readIndex = ConsumerPeer<int>(*state.consumer).readIndex();
          PW_LOG_ERROR(
              "Consumer thread %d exiting due to error, last popped %d, "
              "bytes read %zu, overwrite count %d, state: %d, read index: %u, "
              "producer near: %d, last overwritten: %d, last restored: %d",
              index, state.lastPopped, state.bytesRead, state.overwriteCount,
              state.consumer->checkState().code(), readIndex,
              producerState.data.load(), state.lastOverwritten,
              state.lastRestored);
          return;
        }
        // This consumer will not be notified for new data. Sleep a bit to wait
        // for the producer to write more data.
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      } else {
        {
          std::unique_lock<std::mutex> lock(state.lock);
          state.cv.wait(lock, [&]() {
            return state.notified || stopTest.load(std::memory_order_relaxed);
          });
          state.notified = false;
        }
        if (!popLoop(state)) {
          auto readIndex = ConsumerPeer<int>(*state.consumer).readIndex();
          PW_LOG_ERROR(
              "Consumer thread %d exiting due to error, last popped %d, "
              "bytes read %zu, overwrite count %d, state: %d, read index: %u, "
              "producer near: %d, last overwritten: %d, last restored: %d",
              index, state.lastPopped, state.bytesRead, state.overwriteCount,
              state.consumer->checkState().code(), readIndex,
              producerState.data.load(), state.lastOverwritten,
              state.lastRestored);
          return;
        }
      }
    }
    PW_LOG_INFO(
        "Consumer thread %d exiting, last popped %d, bytes read %zu, "
        "overwrite count %d",
        index, state.lastPopped, state.bytesRead, state.overwriteCount);
  };

  std::vector<std::thread> threads;
  threads.emplace_back(producerThreadFunc);
  for (int i = 0; i < 6; ++i) {
    threads.emplace_back(consumerThreadFunc, i);
  }

  // Run the test for 5 seconds before signaling all of the threads to exit.
  std::this_thread::sleep_for(std::chrono::seconds(5));
  stopTest.store(true, std::memory_order_relaxed);

  {
    std::lock_guard lock(producerState.lock);
    producerState.notified = true;
    producerState.cv.notify_all();
  }
  for (int i = 0; i < 6; ++i) {
    std::lock_guard lock(consumerStates[i].lock);
    consumerStates[i].notified = true;
    consumerStates[i].cv.notify_all();
  }

  for (auto &t : threads) {
    t.join();
  }
  mConsumers.clear();
  mProducer.reset();
}

TEST_F(QueueTest, VariableSizeConcurrencyStressTest) {
  struct {
    std::mutex lock;
    std::condition_variable cv;
    size_t bytesWritten = 0;
    std::atomic<int> data = 0;
    bool notified = false;
  } producerState;

  struct ConsumerState {
    std::mutex lock;
    std::condition_variable cv;
    bool notified = false;
    bool isNoNotify = false;
    bool isOverwritable = false;
    std::optional<VariableDataConsumer> consumer;
    size_t bytesRead = 0;
    int lastPopped = -1;
    int overwriteCount = 0;
    int lastRestored = -1;
    int lastOverwritten = -1;
  };
  ConsumerState consumerStates[6];

  RemoteNotifyFn producerNotifyFn =
      [&consumerStates](const RemoteEndpointId &id, bool /*waking*/) {
        int index = id.aidlId.endpointId - 1;
        if (index >= 0 && index < 6) {
          std::lock_guard lock(consumerStates[index].lock);
          consumerStates[index].notified = true;
          consumerStates[index].cv.notify_one();
        }
      };

  RemoteNotifyArgs prodArgs = {.fn = std::move(producerNotifyFn),
                               .id = getId(0)};
  initRemoteVarDataProducer(std::move(prodArgs));
  mVarDataProducer->setMaxBlockCountTarget(kBaseMaxBlockCount + 3);

  auto getConsumerNotifyFn = [&producerState]() -> RemoteNotifyFn {
    return [&producerState](const RemoteEndpointId & /*id*/, bool /*waking*/) {
      std::lock_guard<std::mutex> lock(producerState.lock);
      producerState.notified = true;
      producerState.cv.notify_one();
    };
  };

  for (int i = 0; i < 6; ++i) {
    ConsumerPolicyBuilder policy;
    if (i % 2 == 0) {
      policy.setOverwritable();
      consumerStates[i].isOverwritable = true;
    } else {
      policy.setNonOverwritable();
    }

    if (i / 2 == 0) {
      policy.setStreaming();
    } else if (i / 2 == 1) {
      policy.setHighWaterMark(kVarDataBlockCapacity);
    } else {
      policy.setNeverNotify();
      consumerStates[i].isNoNotify = true;
    }

    RemoteNotifyArgs consArgs = {.fn = getConsumerNotifyFn(),
                                 .id = getId(i + 1)};
    auto maybeConsumer =
        createRemoteVarDataConsumer(std::move(consArgs), policy);
    ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
    consumerStates[i].consumer.emplace(std::move(*maybeConsumer));
  }

  std::atomic<bool> stopTest = false;

  auto producerThreadFunc = [&]() {
    while (!stopTest.load(std::memory_order_relaxed)) {
      static thread_local std::mt19937 gen(42);
      std::uniform_int_distribution<size_t> dist(4, kVarDataBlockCapacity);
      size_t size = dist(gen);

      std::vector<uint8_t> buffer(size);
      uint32_t seq = producerState.data.load();
      std::memcpy(buffer.data(), &seq, sizeof(seq));
      for (size_t i = sizeof(seq); i < size; ++i) {
        buffer[i] = static_cast<uint8_t>(seq % 256);
      }

      if (auto status = mVarDataProducer->push(pw::as_bytes(pw::span(buffer)));
          !status.ok()) {
        ASSERT_EQ(status, pw::Status::Unavailable());
        std::unique_lock<std::mutex> lock(producerState.lock);
        producerState.cv.wait(lock, [&producerState, &stopTest]() {
          return producerState.notified ||
                 stopTest.load(std::memory_order_relaxed);
        });
        producerState.notified = false;
      } else {
        producerState.bytesWritten += size;
        producerState.data++;
      }
    }
    PW_LOG_INFO("Producer thread exiting, push count %d, bytes written %zu",
                producerState.data.load(), producerState.bytesWritten);
  };

  auto popLoop = [](ConsumerState &state) {
    while (true) {
      auto headSizeResult = state.consumer->getHeadSize();
      if (!headSizeResult.ok()) {
        if (state.isOverwritable &&
            headSizeResult.status() == pw::Status::DataLoss()) {
          state.overwriteCount++;
          if (state.lastPopped != -1) {
            state.lastOverwritten = state.lastPopped;
          }
          state.lastPopped = -1;
          continue;
        }
        EXPECT_EQ(headSizeResult.status(), pw::Status::Unavailable());
        return headSizeResult.status() == pw::Status::Unavailable();
      }
      size_t size = headSizeResult.value();
      if (size > kVarDataBlockCapacity) {
        EXPECT_LE(size, kBaseMaxBlockCount * kVarDataBlockCapacity);
        return false;
      }

      std::vector<uint8_t> buffer(size);
      pw::ByteSpan span = pw::as_writable_bytes(pw::span(buffer));
      auto popResult = state.consumer->pop(span);
      if (!popResult.ok()) {
        // Allow an element broken up by a split to be completely read.
        while (popResult.IsUnavailable()) {
          popResult = state.consumer->pop(span);
        }
        if (state.isOverwritable && popResult.IsDataLoss()) {
          state.overwriteCount++;
          if (state.lastPopped != -1) {
            state.lastOverwritten = state.lastPopped;
          }
          state.lastPopped = -1;
          continue;
        }
        EXPECT_EQ(popResult, pw::OkStatus());
        if (!popResult.ok()) {
          return false;
        }
      }
      state.bytesRead += size;

      uint32_t seq;
      std::memcpy(&seq, buffer.data(), sizeof(seq));
      if (state.lastPopped == -1) {
        state.lastRestored = state.lastPopped = seq;
      } else {
        EXPECT_EQ(seq, state.lastPopped + 1);
        if (seq != state.lastPopped + 1) {
          return false;
        }
        state.lastPopped++;
      }

      for (size_t i = sizeof(seq); i < size; ++i) {
        EXPECT_EQ(buffer[i], static_cast<uint8_t>(seq % 256));
        if (buffer[i] != static_cast<uint8_t>(seq % 256)) {
          PW_LOG_ERROR("Failed to match on byte %zu of %zu", i, size);
          return false;
        }
      }
    }
  };

  auto consumerThreadFunc = [&](int index) {
    auto &state = consumerStates[index];
    while (!stopTest.load(std::memory_order_relaxed)) {
      if (state.isNoNotify) {
        if (!popLoop(state)) {
          auto maybeWriteIndex =
              VarDataProducerPeer(*mVarDataProducer).writeIndex();
          ssize_t writeIndex = maybeWriteIndex.ok() ? *maybeWriteIndex : -1;
          auto readIndex = VarDataConsumerPeer(*state.consumer).readIndex();
          PW_LOG_ERROR(
              "Consumer thread %d exiting due to error, last popped %d, "
              "overwrite count %d, state: %d, producer near: %d, last "
              "overwritten: %d, last restored: %d, bytes read: %zu, "
              "writeIndex: %zd, readIndex: %u",
              index, state.lastPopped, state.overwriteCount,
              state.consumer->checkState().code(), producerState.data.load(),
              state.lastOverwritten, state.lastRestored, state.bytesRead,
              writeIndex, readIndex);
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      } else {
        {
          std::unique_lock<std::mutex> lock(state.lock);
          state.cv.wait(lock, [&]() {
            return state.notified || stopTest.load(std::memory_order_relaxed);
          });
          state.notified = false;
        }
        if (!popLoop(state)) {
          auto maybeWriteIndex =
              VarDataProducerPeer(*mVarDataProducer).writeIndex();
          ssize_t writeIndex = maybeWriteIndex.ok() ? *maybeWriteIndex : -1;
          auto readIndex = VarDataConsumerPeer(*state.consumer).readIndex();
          PW_LOG_ERROR(
              "Consumer thread %d exiting due to error, last popped %d, "
              "overwrite count %d, state: %d, producer near: %d, last "
              "overwritten: %d, last restored: %d, bytes read: %zu, "
              "writeIndex: %zd, readIndex: %u",
              index, state.lastPopped, state.overwriteCount,
              state.consumer->checkState().code(), producerState.data.load(),
              state.lastOverwritten, state.lastRestored, state.bytesRead,
              writeIndex, readIndex);
          return;
        }
      }
    }
    PW_LOG_INFO(
        "Consumer thread %d exiting, last popped %d, overwrite count %d, "
        "producer near: %d, last overwritten: %d, last restored: %d, bytes "
        "read: %zu",
        index, state.lastPopped, state.overwriteCount,
        producerState.data.load(), state.lastOverwritten, state.lastRestored,
        state.bytesRead);
  };

  std::vector<std::thread> threads;
  threads.emplace_back(producerThreadFunc);
  for (int i = 0; i < 6; ++i) {
    threads.emplace_back(consumerThreadFunc, i);
  }

  // Run the test for 5 seconds before signaling all of the threads to exit.
  std::this_thread::sleep_for(std::chrono::seconds(5));
  stopTest.store(true, std::memory_order_relaxed);

  {
    std::lock_guard lock(producerState.lock);
    producerState.notified = true;
    producerState.cv.notify_all();
  }
  for (int i = 0; i < 6; ++i) {
    std::lock_guard lock(consumerStates[i].lock);
    consumerStates[i].notified = true;
    consumerStates[i].cv.notify_all();
  }

  for (auto &t : threads) {
    t.join();
  }
  mVarDataConsumers.clear();
  mVarDataProducer.reset();
}

TEST_F(QueueTest, VariableSizeConcurrencyStressTestReserveCommit) {
  struct {
    std::mutex lock;
    std::condition_variable cv;
    size_t bytesWritten = 0;
    std::atomic<int> data = 0;
    bool notified = false;
  } producerState;

  struct ConsumerState {
    std::mutex lock;
    std::condition_variable cv;
    bool notified = false;
    bool isNoNotify = false;
    bool isOverwritable = false;
    std::optional<VariableDataConsumer> consumer;
    size_t bytesRead = 0;
    int lastPopped = -1;
    int overwriteCount = 0;
    int lastRestored = -1;
    int lastOverwritten = -1;
  };
  ConsumerState consumerStates[6];

  RemoteNotifyFn producerNotifyFn =
      [&consumerStates](const RemoteEndpointId &id, bool /*waking*/) {
        int index = id.aidlId.endpointId - 1;
        if (index >= 0 && index < 6) {
          std::lock_guard lock(consumerStates[index].lock);
          consumerStates[index].notified = true;
          consumerStates[index].cv.notify_one();
        }
      };

  RemoteNotifyArgs prodArgs = {.fn = std::move(producerNotifyFn),
                               .id = getId(0)};
  initRemoteVarDataProducer(std::move(prodArgs));
  mVarDataProducer->setMaxBlockCountTarget(kBaseMaxBlockCount + 3);

  auto getConsumerNotifyFn = [&producerState]() -> RemoteNotifyFn {
    return [&producerState](const RemoteEndpointId & /*id*/, bool /*waking*/) {
      std::lock_guard<std::mutex> lock(producerState.lock);
      producerState.notified = true;
      producerState.cv.notify_one();
    };
  };

  for (int i = 0; i < 6; ++i) {
    ConsumerPolicyBuilder policy;
    if (i % 2 == 0) {
      policy.setOverwritable();
      consumerStates[i].isOverwritable = true;
    } else {
      policy.setNonOverwritable();
    }

    if (i / 2 == 0) {
      policy.setStreaming();
    } else if (i / 2 == 1) {
      policy.setHighWaterMark(kVarDataBlockCapacity);
    } else {
      policy.setNeverNotify();
      consumerStates[i].isNoNotify = true;
    }

    RemoteNotifyArgs consArgs = {.fn = getConsumerNotifyFn(),
                                 .id = getId(i + 1)};
    auto maybeConsumer =
        createRemoteVarDataConsumer(std::move(consArgs), policy);
    ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
    consumerStates[i].consumer.emplace(std::move(*maybeConsumer));
  }

  std::atomic<bool> stopTest = false;

  auto producerThreadFunc = [&]() {
    while (!stopTest.load(std::memory_order_relaxed)) {
      static thread_local std::mt19937 gen(42);
      std::uniform_int_distribution<size_t> dist(4, kVarDataBlockCapacity);
      size_t size = dist(gen);

      std::vector<uint8_t> buffer(size);
      uint32_t seq = producerState.data.load();
      std::memcpy(buffer.data(), &seq, sizeof(seq));
      for (size_t i = sizeof(seq); i < size; ++i) {
        buffer[i] = static_cast<uint8_t>(seq % 256);
      }

      auto remainder = buffer.size();
      auto maybeSpan = mVarDataProducer->reserve(buffer.size());
      if (!maybeSpan.ok()) {
        ASSERT_EQ(maybeSpan.status(), pw::Status::Unavailable());
        std::unique_lock<std::mutex> lock(producerState.lock);
        producerState.cv.wait(lock, [&producerState, &stopTest]() {
          return producerState.notified ||
                 stopTest.load(std::memory_order_relaxed);
        });
        producerState.notified = false;
        continue;
      }
      do {
        ASSERT_FALSE(maybeSpan->empty());
        std::memcpy(maybeSpan->data(),
                    buffer.data() + (buffer.size() - remainder),
                    maybeSpan->size());
        remainder -= maybeSpan->size();
        if (remainder) {
          maybeSpan = mVarDataProducer->reserve(remainder);
          ASSERT_EQ(maybeSpan.status(), pw::OkStatus());
        }
      } while (remainder);
      ASSERT_EQ(mVarDataProducer->commit(), pw::OkStatus());
      producerState.bytesWritten += size;
      producerState.data++;
    }
    PW_LOG_INFO("Producer thread exiting, push count %d, bytes written %zu",
                producerState.data.load(), producerState.bytesWritten);
  };

  auto popLoop = [](ConsumerState &state) {
    while (true) {
      auto headSizeResult = state.consumer->getHeadSize();
      if (!headSizeResult.ok()) {
        if (state.isOverwritable &&
            headSizeResult.status() == pw::Status::DataLoss()) {
          state.overwriteCount++;
          if (state.lastPopped != -1) {
            state.lastOverwritten = state.lastPopped;
          }
          state.lastPopped = -1;
          continue;
        }
        EXPECT_EQ(headSizeResult.status(), pw::Status::Unavailable());
        return headSizeResult.status() == pw::Status::Unavailable();
      }
      size_t size = headSizeResult.value();
      if (size > kVarDataBlockCapacity) {
        EXPECT_LE(size, kBaseMaxBlockCount * kVarDataBlockCapacity);
        return false;
      }

      std::vector<uint8_t> buffer(size);
      pw::ByteSpan span = pw::as_writable_bytes(pw::span(buffer));
      auto popResult = state.consumer->pop(span);
      if (!popResult.ok()) {
        // Allow an element broken up by a split to be completely read.
        while (popResult.IsUnavailable()) {
          popResult = state.consumer->pop(span);
        }
        if (state.isOverwritable && popResult.IsDataLoss()) {
          state.overwriteCount++;
          if (state.lastPopped != -1) {
            state.lastOverwritten = state.lastPopped;
          }
          state.lastPopped = -1;
          continue;
        }
        EXPECT_EQ(popResult, pw::OkStatus());
        if (!popResult.ok()) {
          return false;
        }
      }
      state.bytesRead += size;

      uint32_t seq;
      std::memcpy(&seq, buffer.data(), sizeof(seq));
      if (state.lastPopped == -1) {
        state.lastRestored = state.lastPopped = seq;
      } else {
        EXPECT_EQ(seq, state.lastPopped + 1);
        if (seq != state.lastPopped + 1) {
          return false;
        }
        state.lastPopped++;
      }

      for (size_t i = sizeof(seq); i < size; ++i) {
        EXPECT_EQ(buffer[i], static_cast<uint8_t>(seq % 256));
        if (buffer[i] != static_cast<uint8_t>(seq % 256)) {
          PW_LOG_ERROR("Failed to match on byte %zu of %zu", i, size);
          return false;
        }
      }
    }
  };

  auto consumerThreadFunc = [&](int index) {
    auto &state = consumerStates[index];
    while (!stopTest.load(std::memory_order_relaxed)) {
      if (state.isNoNotify) {
        if (!popLoop(state)) {
          auto maybeWriteIndex =
              VarDataProducerPeer(*mVarDataProducer).writeIndex();
          ssize_t writeIndex = maybeWriteIndex.ok() ? *maybeWriteIndex : -1;
          auto readIndex = VarDataConsumerPeer(*state.consumer).readIndex();
          PW_LOG_ERROR(
              "Consumer thread %d exiting due to error, last popped %d, "
              "overwrite count %d, state: %d, producer near: %d, last "
              "overwritten: %d, last restored: %d, bytes read: %zu, "
              "writeIndex: %zd, readIndex: %u",
              index, state.lastPopped, state.overwriteCount,
              state.consumer->checkState().code(), producerState.data.load(),
              state.lastOverwritten, state.lastRestored, state.bytesRead,
              writeIndex, readIndex);
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      } else {
        {
          std::unique_lock<std::mutex> lock(state.lock);
          state.cv.wait(lock, [&]() {
            return state.notified || stopTest.load(std::memory_order_relaxed);
          });
          state.notified = false;
        }
        if (!popLoop(state)) {
          auto maybeWriteIndex =
              VarDataProducerPeer(*mVarDataProducer).writeIndex();
          ssize_t writeIndex = maybeWriteIndex.ok() ? *maybeWriteIndex : -1;
          auto readIndex = VarDataConsumerPeer(*state.consumer).readIndex();
          PW_LOG_ERROR(
              "Consumer thread %d exiting due to error, last popped %d, "
              "overwrite count %d, state: %d, producer near: %d, last "
              "overwritten: %d, last restored: %d, bytes read: %zu, "
              "writeIndex: %zd, readIndex: %u",
              index, state.lastPopped, state.overwriteCount,
              state.consumer->checkState().code(), producerState.data.load(),
              state.lastOverwritten, state.lastRestored, state.bytesRead,
              writeIndex, readIndex);
          return;
        }
      }
    }
    PW_LOG_INFO(
        "Consumer thread %d exiting, last popped %d, overwrite count %d, "
        "producer near: %d, last overwritten: %d, last restored: %d, bytes "
        "read: %zu",
        index, state.lastPopped, state.overwriteCount,
        producerState.data.load(), state.lastOverwritten, state.lastRestored,
        state.bytesRead);
  };

  std::vector<std::thread> threads;
  threads.emplace_back(producerThreadFunc);
  for (int i = 0; i < 6; ++i) {
    threads.emplace_back(consumerThreadFunc, i);
  }

  // Run the test for 5 seconds before signaling all of the threads to exit.
  std::this_thread::sleep_for(std::chrono::seconds(5));
  stopTest.store(true, std::memory_order_relaxed);

  {
    std::lock_guard lock(producerState.lock);
    producerState.notified = true;
    producerState.cv.notify_all();
  }
  for (int i = 0; i < 6; ++i) {
    std::lock_guard lock(consumerStates[i].lock);
    consumerStates[i].notified = true;
    consumerStates[i].cv.notify_all();
  }

  for (auto &t : threads) {
    t.join();
  }
  mVarDataConsumers.clear();
  mVarDataProducer.reset();
}

TEST_F(QueueTest, DebugAccessors) {
  initLocalProducer(kEmptyLocalNotifyArgs);

  const internal::Queue *queue = mProducer->getQueue();
  ASSERT_NE(queue, nullptr);
  auto tag = queue->elementConfig.getTag();
  ASSERT_EQ(tag, internal::ElementConfig::Tag::fixedSize);
  auto &fixed =
      queue->elementConfig.get<internal::ElementConfig::Tag::fixedSize>();
  EXPECT_EQ(fixed.elementSizeBytes, sizeof(int));
  EXPECT_EQ(fixed.elementAlignmentBytes, alignof(int));

  const internal::ProducerDesc *desc = mProducer->getProducerDesc();
  ASSERT_NE(desc, nullptr);
  EXPECT_EQ(desc->writeIndex, 0u);
  EXPECT_EQ(desc->indexCorrection, 0u);

  const auto &consumers = mProducer->getConsumerList();
  EXPECT_TRUE(consumers.empty());

  auto consumerManager = mProducer->getConsumerManager();
  ConsumerPolicyBuilder policyBuilder;
  policyBuilder.setHighWaterMark(5);
  policyBuilder.setNonOverwritable();

  pw::Result<uint32_t> result =
      consumerManager.addConsumer(getId(1), policyBuilder);
  ASSERT_EQ(result.status(), pw::OkStatus());

  EXPECT_FALSE(consumers.empty());

  auto it = consumers.begin();
  ASSERT_NE(it, consumers.end());
  const auto &node = static_cast<const internal::ConsumerNode &>(*it);
  EXPECT_EQ(node.id.aidlId.hubId, getId(1).aidlId.hubId);
  EXPECT_EQ(node.id.aidlId.endpointId, getId(1).aidlId.endpointId);
  EXPECT_EQ(node.policy.notification, NotificationPolicy::kHighWaterMark);
  EXPECT_EQ(node.policy.watermark, 5u);
  EXPECT_EQ(node.policy.overwrite, OverwritePolicy::kDisallowed);
  EXPECT_NE(node.desc, nullptr);
}

/** Derived DataNotifier implementation for testing NotificationPolicy::kPeriodic. */
class TestPeriodicDataNotifier : public TestDataNotifier {
 public:
  /** Returns true to indicate periodic notification support. */
  bool supportsPeriodic() const override {
    return true;
  }

  /** Configures or disables the periodic timer for a consumer node based on periodMs. */
  void updatePeriod(internal::ConsumerNode &consumer) override {
    std::lock_guard<std::mutex> lock(mMutex);
    auto it = mTimers.find(&consumer);
    if (consumer.policy.notification != NotificationPolicy::kPeriodic ||
        consumer.policy.periodMs == 0) {
      if (it != mTimers.end()) {
        it->second->stop();
        mTimers.erase(it);
      }
    } else {
      uint32_t periodMs = consumer.policy.periodMs;
      if (it != mTimers.end()) {
        it->second->setPeriod(periodMs);
      } else {
        auto timer = std::make_unique<ConsumerTimer>(*consumer.producer,
                                                     consumer, periodMs, *this);
        timer->start();
        mTimers[&consumer] = std::move(timer);
      }
    }
  }

  /** Stops all active consumer timers and clears the timer map. */
  void stopAll() override {
    std::lock_guard<std::mutex> lock(mMutex);
    for (auto &[consumer, timer] : mTimers) {
      timer->stop();
    }
    mTimers.clear();
  }

  /** Triggers a consumer notification out-of-band. */
  void triggerNotification(internal::ConsumerNode &consumer) {
    notifyConsumer(consumer);
  }

 private:
  /** Manages a background timer thread for periodic notification checks on a single consumer. */
  class ConsumerTimer {
   public:
    ConsumerTimer(internal::ProducerBase &p, internal::ConsumerNode &c,
                  uint32_t period, TestPeriodicDataNotifier &n)
        : mProducer(p), mConsumer(c), mPeriodMs(period), mNotifier(n) {}

    ~ConsumerTimer() { stop(); }

    /** Updates the timer period and wakes up the timer thread. */
    void setPeriod(uint32_t period) {
      mPeriodMs.store(period);
      mCv.notify_all();
    }

    /** Starts the background timer loop thread. */
    void start() {
      mRunning.store(true);
      mThread = std::thread([this]() {
        while (mRunning.load()) {
          uint32_t period = mPeriodMs.load();
          {
            std::unique_lock<std::mutex> lock(mCvMutex);
            if (mCv.wait_for(lock, std::chrono::milliseconds(period),
                            [this]() { return !mRunning.load(); })) {
              break;
            }
          }
          if (!mRunning.load()) {
            break;
          }
          if (std::atomic_ref(mConsumer.writesSinceLastNotify).exchange(0) >
              0) {
            mNotifier.triggerNotification(mConsumer);
          }
        }
      });
    }

    /** Stops the background timer loop thread and joins it. */
    void stop() {
      if (mRunning.exchange(false)) {
        mCv.notify_all();
        if (mThread.joinable()) {
          mThread.join();
        }
      }
    }

   private:
    internal::ProducerBase &mProducer;
    internal::ConsumerNode &mConsumer;
    std::atomic<uint32_t> mPeriodMs;
    TestPeriodicDataNotifier &mNotifier;
    std::atomic<bool> mRunning{false};
    std::thread mThread;
    std::mutex mCvMutex;
    std::condition_variable mCv;
  };

  std::mutex mMutex;
  std::unordered_map<internal::ConsumerNode *, std::unique_ptr<ConsumerTimer>> mTimers;
};

/** Thread-safe helper for waiting on asynchronous consumer notifications in unit tests. */
struct NotificationWaitHelper {
  std::mutex mutex;
  std::condition_variable cv;
  uint32_t count = 0;

  /** Increments the notification count and notifies waiting threads. */
  void notify() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      count++;
    }
    cv.notify_all();
  }

  /** Blocks until the notification count reaches targetCount or the timeout expires. */
  bool waitForCount(uint32_t targetCount,
                    std::chrono::milliseconds timeout = std::chrono::milliseconds(300)) {
    std::unique_lock<std::mutex> lock(mutex);
    return cv.wait_for(lock, timeout, [this, targetCount]() {
      return count >= targetCount;
    });
  }

  /** Returns the current notification count. */
  uint32_t getCount() {
    std::lock_guard<std::mutex> lock(mutex);
    return count;
  }
};

TEST_F(QueueTest, PeriodicNotificationBasicWrites) {
  setNotifier(std::make_unique<TestPeriodicDataNotifier>());
  initLocalProducer(kEmptyLocalNotifyArgs);

  NotificationWaitHelper helper;
  LocalNotifyArgs consumerNotifyArgs = {
      .fn = [](void *ctx) {
        static_cast<NotificationWaitHelper *>(ctx)->notify();
      },
      .ctx = &helper};

  ConsumerPolicyBuilder policyBuilder;
  policyBuilder.setPeriodic(20);
  auto maybeConsumer =
      createLocalConsumer(getId(1), consumerNotifyArgs, policyBuilder);
  ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
  mConsumers.emplace_back(std::move(*maybeConsumer));

  EXPECT_EQ(mProducer->push(42), pw::OkStatus());
  EXPECT_TRUE(helper.waitForCount(1, std::chrono::milliseconds(200)));
  EXPECT_EQ(helper.getCount(), 1u);
  EXPECT_RESULT_EQ(mConsumers[0].pop(), 42);

  // Wait another period without writing and verify count remains 1 (no spurious notifications).
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(helper.getCount(), 1u);
}

TEST_F(QueueTest, PeriodicNotificationBatchingMultipleWrites) {
  setNotifier(std::make_unique<TestPeriodicDataNotifier>());
  initLocalProducer(kEmptyLocalNotifyArgs);

  NotificationWaitHelper helper;
  LocalNotifyArgs consumerNotifyArgs = {
      .fn = [](void *ctx) {
        static_cast<NotificationWaitHelper *>(ctx)->notify();
      },
      .ctx = &helper};

  ConsumerPolicyBuilder policyBuilder;
  policyBuilder.setPeriodic(50);
  auto maybeConsumer =
      createLocalConsumer(getId(1), consumerNotifyArgs, policyBuilder);
  ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
  mConsumers.emplace_back(std::move(*maybeConsumer));

  for (int i = 1; i <= 5; ++i) {
    EXPECT_EQ(mProducer->push(i), pw::OkStatus());
  }

  // Wait for consumer to be notified and pop all items.
  EXPECT_TRUE(helper.waitForCount(1, std::chrono::milliseconds(300)));
  for (int i = 1; i <= 5; ++i) {
    EXPECT_RESULT_EQ(mConsumers[0].pop(), i);
  }

  // Total notifications delivered should be between 1 and 5 without flakiness.
  uint32_t totalNotifications = helper.getCount();
  EXPECT_GE(totalNotifications, 1u);
  EXPECT_LE(totalNotifications, 5u);
}

TEST_F(QueueTest, PeriodicNotificationPolicyUpdateDisablesTimer) {
  setNotifier(std::make_unique<TestPeriodicDataNotifier>());
  initLocalProducer(kEmptyLocalNotifyArgs);

  NotificationWaitHelper helper;
  LocalNotifyArgs consumerNotifyArgs = {
      .fn = [](void *ctx) {
        static_cast<NotificationWaitHelper *>(ctx)->notify();
      },
      .ctx = &helper};

  ConsumerPolicyBuilder policyBuilder;
  policyBuilder.setPeriodic(20);
  auto maybeConsumer =
      createLocalConsumer(getId(1), consumerNotifyArgs, policyBuilder);
  ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
  mConsumers.emplace_back(std::move(*maybeConsumer));

  EXPECT_EQ(mProducer->push(100), pw::OkStatus());
  EXPECT_TRUE(helper.waitForCount(1, std::chrono::milliseconds(200)));
  EXPECT_RESULT_EQ(mConsumers[0].pop(), 100);

  // Update policy to setNeverNotify, which should disable the periodic timer.
  ConsumerPolicyBuilder disablePolicy;
  disablePolicy.setNeverNotify();
  EXPECT_EQ(mProducer->getConsumerManager().updateConsumerPolicy(getId(1), disablePolicy),
            pw::OkStatus());

  // Push another item and verify no notification is delivered.
  EXPECT_EQ(mProducer->push(200), pw::OkStatus());
  std::this_thread::sleep_for(std::chrono::milliseconds(60));
  EXPECT_EQ(helper.getCount(), 1u);
}

TEST_F(QueueTest, PeriodicNotificationContinuousRearming) {
  setNotifier(std::make_unique<TestPeriodicDataNotifier>());
  initLocalProducer(kEmptyLocalNotifyArgs);

  NotificationWaitHelper helper;
  LocalNotifyArgs consumerNotifyArgs = {
      .fn = [](void *ctx) {
        static_cast<NotificationWaitHelper *>(ctx)->notify();
      },
      .ctx = &helper};

  ConsumerPolicyBuilder policyBuilder;
  policyBuilder.setPeriodic(20);
  auto maybeConsumer =
      createLocalConsumer(getId(1), consumerNotifyArgs, policyBuilder);
  ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
  mConsumers.emplace_back(std::move(*maybeConsumer));

  for (int i = 1; i <= 3; ++i) {
    EXPECT_EQ(mProducer->push(i * 10), pw::OkStatus());
    EXPECT_TRUE(helper.waitForCount(i, std::chrono::milliseconds(200)));
    EXPECT_RESULT_EQ(mConsumers[0].pop(), i * 10);
  }

  EXPECT_EQ(helper.getCount(), 3u);
}

TEST_F(QueueTest, PeriodicNotificationPendingInitNotNotified) {
  setNotifier(std::make_unique<TestPeriodicDataNotifier>());
  initLocalProducer(kEmptyLocalNotifyArgs);

  NotificationWaitHelper helper;
  LocalNotifyArgs consumerNotifyArgs = {
      .fn = [](void *ctx) {
        static_cast<NotificationWaitHelper *>(ctx)->notify();
      },
      .ctx = &helper};

  ConsumerPolicyBuilder policyBuilder;
  policyBuilder.setPeriodic(20);

  // Register consumer in Producer manager directly. Pass consumerNotifyArgs so
  // localNotify callback is present. The consumer descriptor is allocated with
  // ProducerFlags::kPendingInit state.
  RemoteEndpointId id = getId(1);
  pw::Result<uint32_t> descOffsetResult =
      mProducer->getConsumerManager().addConsumer(id, policyBuilder);
  ASSERT_EQ(descOffsetResult.status(), pw::OkStatus());

  // Push data while consumer is in kPendingInit state.
  EXPECT_EQ(mProducer->push(42), pw::OkStatus());

  // Verify consumer is NOT notified while in kPendingInit.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_EQ(helper.getCount(), 0u);

  // Create/initialize Consumer instance, which clears kPendingInit state.
  auto maybeConsumer = Consumer<int>::createLocal(
      {.base = base(), .size = size()}, mProducer->getQueueOffset(),
      *descOffsetResult, consumerNotifyArgs);
  ASSERT_EQ(maybeConsumer.status(), pw::OkStatus());
  mConsumers.emplace_back(std::move(*maybeConsumer));

  // Push data after initialization and verify notification is delivered normally.
  EXPECT_EQ(mProducer->push(43), pw::OkStatus());
  EXPECT_TRUE(helper.waitForCount(1, std::chrono::milliseconds(200)));
  EXPECT_EQ(helper.getCount(), 1u);
  EXPECT_RESULT_EQ(mConsumers[0].pop(), 42);
  EXPECT_RESULT_EQ(mConsumers[0].pop(), 43);
}

TEST_F(QueueTest, ProducerDescPendingWriteHelpers) {
  internal::ProducerDesc desc{};
  EXPECT_EQ(internal::getPendingWrite(desc), 0u);

  internal::setPendingWrite(desc, 0x12345678u);
  EXPECT_EQ(internal::getPendingWrite(desc), 0x12345678u);

  internal::setPendingWrite(desc, 0xFFFFFFFFu);
  EXPECT_EQ(internal::getPendingWrite(desc), 0xFFFFFFFFu);
}

TEST_F(QueueTest, LoadBlockHeaderValidationBaseIndex) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_EQ(mProducer->push(42), pw::OkStatus());

  ProducerPeer peer(*mProducer);
  auto *currBlockNode = peer.currBlock();
  ASSERT_NE(currBlockNode, nullptr);

  // Corrupt baseIndex to an unaligned value (1 % 4 != 0)
  ::chre::AtomicUint32Ref(currBlockNode->blockHeader->baseIndex).store(1);
  EXPECT_EQ(mConsumers[0].pop().status(), pw::Status::Internal());
  EXPECT_EQ(mConsumers[0].checkState(), pw::Status::FailedPrecondition());
}

TEST_F(QueueTest, LoadBlockHeaderValidationBaseIndexOutOfRange) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_EQ(mProducer->push(42), pw::OkStatus());

  ProducerPeer peer(*mProducer);
  auto *currBlockNode = peer.currBlock();
  ASSERT_NE(currBlockNode, nullptr);

  // Corrupt baseIndex to an out-of-range value (> kBlockCapacity - sizeof(int))
  uint32_t invalidBase = static_cast<uint32_t>(peer.rawBlockCapacity());
  ::chre::AtomicUint32Ref(currBlockNode->blockHeader->baseIndex).store(invalidBase);
  EXPECT_EQ(mConsumers[0].pop().status(), pw::Status::Internal());
  EXPECT_EQ(mConsumers[0].checkState(), pw::Status::FailedPrecondition());
}

TEST_F(QueueTest, LoadBlockHeaderValidationSkipIndexInvalid) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_EQ(mProducer->push(42), pw::OkStatus());

  ProducerPeer peer(*mProducer);
  auto *currBlockNode = peer.currBlock();
  ASSERT_NE(currBlockNode, nullptr);

  // Corrupt skipIndex to an invalid sentinel value (> kBlockCapacity + 1)
  uint32_t invalidSkip = static_cast<uint32_t>(kBlockCapacity + 2);
  ::chre::AtomicUint32Ref(currBlockNode->blockHeader->skipIndex).store(invalidSkip);
  EXPECT_EQ(mConsumers[0].pop().status(), pw::Status::Internal());
  EXPECT_EQ(mConsumers[0].checkState(), pw::Status::FailedPrecondition());
}

TEST_F(QueueTest, LoadBlockHeaderValidationSkipIndexUnaligned) {
  std::vector<std::pair<LocalNotifyArgs, ConsumerPolicyBuilder>> consumerArgs =
      {{kEmptyLocalNotifyArgs, ConsumerPolicyBuilder().setNonOverwritable()}};
  initLocalEndpoints(kEmptyLocalNotifyArgs, consumerArgs);

  EXPECT_EQ(mProducer->push(42), pw::OkStatus());

  ProducerPeer peer(*mProducer);
  auto *currBlockNode = peer.currBlock();
  ASSERT_NE(currBlockNode, nullptr);

  // Corrupt skipIndex to an unaligned value (1 <= kBlockCapacity but 1 % 4 != 0)
  ::chre::AtomicUint32Ref(currBlockNode->blockHeader->skipIndex).store(1);
  EXPECT_EQ(mConsumers[0].pop().status(), pw::Status::Internal());
  EXPECT_EQ(mConsumers[0].checkState(), pw::Status::FailedPrecondition());
}

TEST_F(QueueTest, UntypedConsumerCreateValidation) {
  // Test UntypedConsumer::createLocal with local producer
  {
    initLocalProducer(kEmptyLocalNotifyArgs);

    ConsumerPolicyBuilder policyBuilder;
    auto localDescOffset = mProducer->getConsumerManager().addConsumer(
        getId(0), policyBuilder);
    ASSERT_EQ(localDescOffset.status(), pw::OkStatus());

    auto localConsumer = UntypedConsumer::createLocal(
        {.base = base(), .size = size()}, mProducer->getQueueOffset(),
        *localDescOffset, kEmptyLocalNotifyArgs);
    ASSERT_EQ(localConsumer.status(), pw::OkStatus());
    EXPECT_EQ(localConsumer->getElementSize(), sizeof(int));
    EXPECT_EQ(localConsumer->getElementAlignment(), alignof(int));
  }

  // Test UntypedConsumer::createRemote with remote producer
  {
    mProducer.reset();
    RemoteNotifyArgs prodNotifyArgs = {.fn = getEmptyRemoteNotifyFn(),
                                       .id = getId(0)};
    initRemoteProducer(std::move(prodNotifyArgs));

    ConsumerPolicyBuilder policyBuilder;
    auto remoteDescOffset = mProducer->getConsumerManager().addConsumer(
        getId(1), policyBuilder);
    ASSERT_EQ(remoteDescOffset.status(), pw::OkStatus());

    RemoteNotifyArgs consNotifyArgs = {.fn = getEmptyRemoteNotifyFn(),
                                       .id = getId(1)};
    auto remoteConsumer = UntypedConsumer::createRemote(
      {.base = base(), .size = size()}, /*descRegion=*/std::nullopt,
      mProducer->getQueueOffset(), *remoteDescOffset,
      std::move(consNotifyArgs));
    ASSERT_EQ(remoteConsumer.status(), pw::OkStatus());
    EXPECT_EQ(remoteConsumer->getElementSize(), sizeof(int));
    EXPECT_EQ(remoteConsumer->getElementAlignment(), alignof(int));
  }
}

TEST(QueueInternalTest, NotifierListNodeEmbeddedMember) {
  RemoteEndpointId id{};
  PoolRegion region{};
  internal::ConsumerPolicy policy{};
  internal::ConsumerNode node(id, region, nullptr, nullptr, policy);

  static_assert(
      std::is_base_of_v<internal::ConsumerListNode, internal::ConsumerNode>);
  static_assert(
      std::is_base_of_v<internal::NotifierListNode, internal::ConsumerNode>);

  internal::NotifierListNode &notifierNode = node;
  pw::containers::future::IntrusiveList<internal::NotifierListNode> list;
  EXPECT_TRUE(list.empty());
  list.push_back(notifierNode);
  EXPECT_FALSE(list.empty());
  EXPECT_EQ(&list.front(), &notifierNode);
  list.remove(notifierNode);
  EXPECT_TRUE(list.empty());
}

TEST_F(QueueTest, UpdateBaseIndexNullNodeAsserts) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  EXPECT_DEATH_IF_SUPPORTED((void)peer.updateBaseIndex(nullptr, 0), "");
}

TEST_F(QueueTest, UpdateBaseIndexNullBlockHeaderAsserts) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  internal::ShadowBlockNode nodeWithNullHeader{};
  nodeWithNullHeader.blockHeader = nullptr;

  EXPECT_DEATH_IF_SUPPORTED((void)peer.updateBaseIndex(&nodeWithNullHeader, 0),
                            "");
}

TEST_F(QueueTest, UpdateSkipIndexNullNodeAsserts) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  EXPECT_DEATH_IF_SUPPORTED((void)peer.updateSkipIndex(nullptr, 0), "");
}

TEST_F(QueueTest, UpdateSkipIndexNullBlockHeaderAsserts) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  internal::ShadowBlockNode nodeWithNullHeader{};
  nodeWithNullHeader.blockHeader = nullptr;

  EXPECT_DEATH_IF_SUPPORTED((void)peer.updateSkipIndex(&nodeWithNullHeader, 0),
                            "");
}

TEST_F(QueueTest, UpdateBaseIndexSuccess) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  auto *curr = peer.currBlock();
  ASSERT_NE(curr, nullptr);
  ASSERT_NE(curr->blockHeader, nullptr);

  EXPECT_EQ(peer.updateBaseIndex(curr, 0), pw::OkStatus());
  EXPECT_EQ(curr->baseIndex, 0u);
  EXPECT_EQ(::chre::AtomicUint32Ref(curr->blockHeader->baseIndex).load(), 0u);
}

TEST_F(QueueTest, UpdateBaseIndexDetectsCorruption) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  auto *curr = peer.currBlock();
  ASSERT_NE(curr, nullptr);
  ASSERT_NE(curr->blockHeader, nullptr);

  ::chre::AtomicUint32Ref(curr->blockHeader->baseIndex).store(4);
  EXPECT_EQ(peer.updateBaseIndex(curr, 0), pw::Status::Internal());
}

TEST_F(QueueTest, UpdateSkipIndexSuccess) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  auto *curr = peer.currBlock();
  ASSERT_NE(curr, nullptr);
  ASSERT_NE(curr->blockHeader, nullptr);

  EXPECT_EQ(peer.updateSkipIndex(curr, kBlockCapacity), pw::OkStatus());
  EXPECT_EQ(curr->skipIndex, kBlockCapacity);
  EXPECT_EQ(::chre::AtomicUint32Ref(curr->blockHeader->skipIndex).load(),
            kBlockCapacity);
}

TEST_F(QueueTest, UpdateSkipIndexDetectsCorruption) {
  initLocalProducer(kEmptyLocalNotifyArgs);
  ProducerPeer<int> peer(*mProducer);

  auto *curr = peer.currBlock();
  ASSERT_NE(curr, nullptr);
  ASSERT_NE(curr->blockHeader, nullptr);

  ::chre::AtomicUint32Ref(curr->blockHeader->skipIndex).store(0);
  EXPECT_EQ(peer.updateSkipIndex(curr, kBlockCapacity),
            pw::Status::Internal());
}

}  // namespace
}  // namespace android::contexthub::data_flow
