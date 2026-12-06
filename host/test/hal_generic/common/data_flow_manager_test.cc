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

#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>

#include <aidl/android/hardware/contexthub/DataFlowAlertFds.h>
#include <aidl/android/hardware/contexthub/DataFlowInfo.h>
#include <aidl/android/hardware/contexthub/DataFlowSinkContext.h>
#include <aidl/android/hardware/contexthub/DataFlowSinkRegistrationParams.h>
#include <aidl/android/hardware/contexthub/EndpointId.h>
#include <aidl/android/hardware/contexthub/SharedDataRegionRequirements.h>
#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include "android/binder_auto_utils.h"
#include "data_flow_epoll_waiter.h"
#include "pw_result/result.h"
#include "pw_status/status.h"
#include "region_allocator.h"
#include "wakelock_manager.h"

namespace android::hardware::contexthub::common::implementation {
namespace {

using ::aidl::android::hardware::contexthub::DataFlowAlertFds;
using ::aidl::android::hardware::contexthub::DataFlowInfo;
using ::aidl::android::hardware::contexthub::DataFlowSinkContext;
using ::aidl::android::hardware::contexthub::DataFlowSinkRegistrationParams;
using ::aidl::android::hardware::contexthub::EndpointId;
using ::aidl::android::hardware::contexthub::SharedDataRegionRequirements;
using ::testing::_;
using ::testing::Invoke;
using ::testing::Return;

constexpr int64_t kHubId = 123;
constexpr int32_t kRegionId = 1;
constexpr int64_t kSinkHubId = 456;
constexpr int32_t kPrimaryRegionId = 10;
constexpr int32_t kSinkMetadataRegionId = 11;

#define ASSERT_RESULT_OK_AND_ASSIGN_IMPL(lhs, rhs, val) \
  auto val = (rhs);                                     \
  ASSERT_TRUE(val.ok());                                \
  lhs = std::move(val.value());

#define ASSERT_RESULT_OK_AND_ASSIGN_CONCAT_INNER(lhs, rhs, line) \
  ASSERT_RESULT_OK_AND_ASSIGN_IMPL(lhs, rhs, _val_##line)

#define ASSERT_RESULT_OK_AND_ASSIGN_CONCAT(lhs, rhs, line) \
  ASSERT_RESULT_OK_AND_ASSIGN_CONCAT_INNER(lhs, rhs, line)

#define ASSERT_RESULT_OK_AND_ASSIGN(lhs, rhs) \
  ASSERT_RESULT_OK_AND_ASSIGN_CONCAT(lhs, rhs, __LINE__)

class MockRegionAllocator : public RegionAllocator {
 public:
  MOCK_METHOD(pw::Result<SharedDataRegion>, allocateRegion,
              (const SharedDataRegionRequirements &requirements), (override));
  MOCK_METHOD(pw::Status, releaseRegion, (int32_t id), (override));
  MOCK_METHOD(pw::Result<SharedDataRegion>, getRegionInfo, (int32_t id),
              (override));
  MOCK_METHOD(bool, consumerRequiresSeparateRegion, (int64_t hubId),
              (override));
};

class MockWakelockManager : public WakelockManager {
 public:
  MOCK_METHOD(pw::Status, increaseWakeCount, (Usage usage, size_t count),
              (override));
  MOCK_METHOD(pw::Status, decreaseWakeCount, (Usage usage, size_t count),
              (override));
};

class MockDataFlowEpollWaiter : public DataFlowEpollWaiter {
 public:
  MOCK_METHOD(pw::Status, addTriggers,
              (DataFlowId dataFlowId, EndpointId endpointId,
               const DataFlowAlertFds &alertFds),
              (override));
  MOCK_METHOD(pw::Status, removeTriggers,
              (std::optional<DataFlowId> dataFlowId,
               std::optional<EndpointId> endpointId),
              (override));
};

class TestableDataFlowManager : public DataFlowManager {
 public:
  TestableDataFlowManager(
      const std::shared_ptr<RegionAllocator> &regionAllocator,
      const std::shared_ptr<WakelockManager> &wakelockManager,
      SendAlertFn sendAlertFn)
      : DataFlowManager(regionAllocator, wakelockManager, sendAlertFn) {}
  virtual ~TestableDataFlowManager() = default;

  void setEpollWaiter(std::unique_ptr<DataFlowEpollWaiter> epollWaiter)
      NO_THREAD_SAFETY_ANALYSIS {
    mEpollWaiter = std::move(epollWaiter);
  }

  using DataFlowManager::onAlert;
  using DataFlowManager::onWakingAck;
};

class DataFlowManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    mRegionAllocator = std::make_shared<MockRegionAllocator>();
    mWakelockManager = std::make_shared<MockWakelockManager>();
    mDataFlowManager = std::make_unique<TestableDataFlowManager>(
        mRegionAllocator, mWakelockManager,
        [this](DataFlowId dataFlowId, EndpointId receiver, bool waking) {
          return sendAlert(dataFlowId, receiver, waking);
        });
    auto epollWaiter = std::make_unique<MockDataFlowEpollWaiter>();
    mEpollWaiter = epollWaiter.get();
    mDataFlowManager->setEpollWaiter(std::move(epollWaiter));
  }

  void allocateRegion(int32_t regionId) {
    SharedDataRegionRequirements requirements;
    EXPECT_CALL(*mRegionAllocator, allocateRegion(_))
        .WillOnce(Invoke([regionId] {
          SharedDataRegion region;
          region.id = regionId;
          return region;
        }));
    auto result = mDataFlowManager->allocateRegion(kHubId, requirements);
    ASSERT_TRUE(result.ok());
    EXPECT_EQ(result.value().id, regionId);
  }

  DataFlowAlertFds createAlertFds(bool isHost) {
    DataFlowAlertFds fds;
    fds.waking = ndk::ScopedFileDescriptor(eventfd(0, EFD_NONBLOCK));
    fds.nonWaking = ndk::ScopedFileDescriptor(eventfd(0, EFD_NONBLOCK));
    fds.halAck =
        ndk::ScopedFileDescriptor(isHost ? eventfd(0, EFD_NONBLOCK) : -1);
    return fds;
  }

  pw::Result<DataFlowId> createHostSourceDataFlow(EndpointId source,
                                                  int32_t regionId) {
    allocateRegion(regionId);
    DataFlowInfo info{.region = {.id = regionId},
                      .alertFds = createAlertFds(true)};

    EXPECT_CALL(*mEpollWaiter, addTriggers(_, _, _))
        .WillOnce(Return(pw::OkStatus()));

    return mDataFlowManager->addHostSourceDataFlow(source, info);
  }

  void addOffloadSink(DataFlowId flowId, EndpointId source, EndpointId sink) {
    DataFlowSinkRegistrationParams params{
        .context = {.id = flowId, .alertFds = createAlertFds(false)},
        .sourceId = source,
        .sinkId = sink,
    };

    EXPECT_CALL(*mRegionAllocator, consumerRequiresSeparateRegion(sink.hubId))
        .WillRepeatedly(Return(false));
    EXPECT_CALL(*mEpollWaiter, addTriggers(flowId, sink, _))
        .WillOnce(Return(pw::OkStatus()));

    auto result = mDataFlowManager->addOffloadSink(params);
    ASSERT_TRUE(result.ok());
    EXPECT_FALSE(result.value().second.has_value());
  }

  pw::Result<DataFlowSinkContext> createOffloadSourceDataFlowAndHostSink(
      DataFlowId flowId, EndpointId source, EndpointId sink,
      int32_t primaryRegionId, int32_t sinkMetadataRegionId) {
    EXPECT_CALL(*mRegionAllocator, getRegionInfo(primaryRegionId))
        .WillRepeatedly(Invoke([](int32_t id) {
          return pw::Result<SharedDataRegion>(SharedDataRegion{.id = id});
        }));
    EXPECT_CALL(*mRegionAllocator, getRegionInfo(sinkMetadataRegionId))
        .WillRepeatedly(Invoke([](int32_t id) {
          return pw::Result<SharedDataRegion>(SharedDataRegion{.id = id});
        }));
    EXPECT_CALL(*mEpollWaiter, addTriggers(flowId, source, _))
        .WillOnce(Return(pw::OkStatus()));
    EXPECT_CALL(*mEpollWaiter, addTriggers(flowId, sink, _))
        .WillOnce(Return(pw::OkStatus()));

    return mDataFlowManager->addHostSink(flowId, source, sink, primaryRegionId,
                                         sinkMetadataRegionId, 0, 0);
  }

  MOCK_METHOD(pw::Status, sendAlert, (DataFlowId, EndpointId, bool));

  std::shared_ptr<MockRegionAllocator> mRegionAllocator;
  std::shared_ptr<MockWakelockManager> mWakelockManager;
  std::unique_ptr<TestableDataFlowManager> mDataFlowManager;
  MockDataFlowEpollWaiter *mEpollWaiter;
};

TEST_F(DataFlowManagerTest, AllocateRegionSuccess) {
  allocateRegion(kRegionId);
}

TEST_F(DataFlowManagerTest, AllocateRegionFailure) {
  SharedDataRegionRequirements requirements;

  EXPECT_CALL(*mRegionAllocator, allocateRegion(_))
      .WillOnce(Return(pw::Status::ResourceExhausted()));

  auto result = mDataFlowManager->allocateRegion(kHubId, requirements);
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.status(), pw::Status::ResourceExhausted());
}

TEST_F(DataFlowManagerTest, ReleaseRegionSuccess) {
  allocateRegion(kRegionId);
  EXPECT_CALL(*mRegionAllocator, releaseRegion(kRegionId))
      .WillOnce(Return(pw::OkStatus()));

  auto status = mDataFlowManager->releaseRegion(kHubId, kRegionId);
  ASSERT_EQ(status, pw::OkStatus());
}

TEST_F(DataFlowManagerTest, ReleaseRegionHubNotFound) {
  // Attempt to release a region for a hub that hasn't allocated any regions
  auto status = mDataFlowManager->releaseRegion(kHubId, kRegionId);
  ASSERT_EQ(status, pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, ReleaseRegionRegionNotFound) {
  allocateRegion(kRegionId);
  constexpr int32_t kWrongRegionId = kRegionId + 1;
  auto status = mDataFlowManager->releaseRegion(kHubId, kWrongRegionId);
  ASSERT_EQ(status, pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, ReleaseRegionInUse) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EXPECT_EQ(mDataFlowManager->releaseRegion(kHubId, kRegionId),
            pw::Status::FailedPrecondition());

  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>()))
      .WillOnce(Return(pw::OkStatus()));

  auto result = mDataFlowManager->removeDataFlow(flowId);
  ASSERT_TRUE(result.ok());

  // Should be able to release region now
  EXPECT_CALL(*mRegionAllocator, releaseRegion(kRegionId))
      .WillOnce(Return(pw::OkStatus()));
  EXPECT_EQ(mDataFlowManager->releaseRegion(kHubId, kRegionId), pw::OkStatus());
}

TEST_F(DataFlowManagerTest, AddHostSourceDataFlowSuccess) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));
  EXPECT_EQ(flowId.hubId, kHubId);
}

TEST_F(DataFlowManagerTest, AddHostSourceDataFlowRegionNotAllocated) {
  EndpointId source{.id = 1, .hubId = kHubId};
  DataFlowInfo info{.region = {.id = kRegionId},
                    .alertFds = createAlertFds(true)};

  auto result = mDataFlowManager->addHostSourceDataFlow(source, info);
  EXPECT_EQ(result.status(), pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, AddHostSourceDataFlowWrongRegionId) {
  allocateRegion(kRegionId);
  EndpointId source{.id = 1, .hubId = kHubId};
  DataFlowInfo info{.region = {.id = kRegionId + 1},
                    .alertFds = createAlertFds(true)};

  auto result = mDataFlowManager->addHostSourceDataFlow(source, info);
  EXPECT_EQ(result.status(), pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, AddHostSourceDataFlowTriggerFailure) {
  allocateRegion(kRegionId);
  EndpointId source{.id = 1, .hubId = kHubId};
  DataFlowInfo info{.region = {.id = kRegionId},
                    .alertFds = createAlertFds(true)};

  EXPECT_CALL(*mEpollWaiter, addTriggers(_, _, _))
      .WillOnce(Return(pw::Status::Internal()));

  auto result = mDataFlowManager->addHostSourceDataFlow(source, info);
  EXPECT_EQ(result.status(), pw::Status::Internal());
}

TEST_F(DataFlowManagerTest, AddOffloadSinkSuccess) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  addOffloadSink(flowId, source, sink);
}

TEST_F(DataFlowManagerTest, AddOffloadSinkSeparateRegion) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  DataFlowSinkRegistrationParams params{
      .context = {.id = flowId, .alertFds = createAlertFds(false)},
      .sourceId = source,
      .sinkId = sink,
  };

  constexpr int32_t kMetadataRegionId = 99;
  EXPECT_CALL(*mRegionAllocator, consumerRequiresSeparateRegion(kSinkHubId))
      .WillRepeatedly(Return(true));
  EXPECT_CALL(*mRegionAllocator, allocateRegion(_)).WillOnce(Invoke([] {
    return SharedDataRegion{.id = kMetadataRegionId};
  }));
  EXPECT_CALL(*mEpollWaiter, addTriggers(flowId, sink, _))
      .WillOnce(Return(pw::OkStatus()));

  auto result = mDataFlowManager->addOffloadSink(params);
  ASSERT_TRUE(result.ok());
  ASSERT_TRUE(result.value().second.has_value());
  EXPECT_EQ(result.value().second->id, kMetadataRegionId);
}

TEST_F(DataFlowManagerTest, AddOffloadSinkFailures) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  DataFlowSinkRegistrationParams params{
      .context = {.id = flowId, .alertFds = createAlertFds(false)},
      .sourceId = source,
      .sinkId = sink,
  };

  // Data flow not found
  params.context.id.id++;
  EXPECT_EQ(mDataFlowManager->addOffloadSink(params).status(),
            pw::Status::NotFound());
  params.context.id = flowId;

  // Source mismatch
  params.sourceId.id++;
  EXPECT_EQ(mDataFlowManager->addOffloadSink(params).status(),
            pw::Status::InvalidArgument());
  params.sourceId = source;

  // Already exists
  EXPECT_CALL(*mRegionAllocator, consumerRequiresSeparateRegion(kSinkHubId))
      .WillRepeatedly(Return(false));
  EXPECT_CALL(*mEpollWaiter, addTriggers(flowId, sink, _))
      .WillOnce(Return(pw::OkStatus()));
  ASSERT_TRUE(mDataFlowManager->addOffloadSink(params).ok());
  EXPECT_EQ(mDataFlowManager->addOffloadSink(params).status(),
            pw::Status::AlreadyExists());
}

TEST_F(DataFlowManagerTest, UpdateOffloadSinkMetadataOffset) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  addOffloadSink(flowId, source, sink);

  // Success
  EXPECT_EQ(
      mDataFlowManager->updateOffloadSinkMetadataOffset(flowId, sink, 0x200),
      pw::OkStatus());

  // Data flow not found
  DataFlowId unknownFlowId{.hubId = kHubId, .id = 999};
  EXPECT_EQ(
      mDataFlowManager->updateOffloadSinkMetadataOffset(unknownFlowId, sink, 0x200),
      pw::Status::NotFound());

  // Sink not registered on data flow
  EndpointId unknownSink{.id = 999, .hubId = kSinkHubId};
  EXPECT_EQ(
      mDataFlowManager->updateOffloadSinkMetadataOffset(flowId, unknownSink, 0x200),
      pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, RemoveDataFlowHostSource) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>()))
      .WillOnce(Return(pw::OkStatus()));

  auto result = mDataFlowManager->removeDataFlow(flowId);
  ASSERT_TRUE(result.ok());
  EXPECT_EQ(result.value().first, source);
  EXPECT_TRUE(result.value().second.empty());
}

TEST_F(DataFlowManagerTest, RemoveDataFlowWithSinks) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  addOffloadSink(flowId, source, sink);

  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>()))
      .WillOnce(Return(pw::OkStatus()));

  auto result = mDataFlowManager->removeDataFlow(flowId);
  ASSERT_TRUE(result.ok());
  EXPECT_EQ(result.value().first, source);
  EXPECT_THAT(result.value().second, ::testing::ElementsAre(sink));
}

TEST_F(DataFlowManagerTest, AddHostSinkSuccess) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink, kPrimaryRegionId, kSinkMetadataRegionId));
  EXPECT_EQ(context.id, flowId);

  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>()))
      .WillOnce(Return(pw::OkStatus()));

  auto removeResult = mDataFlowManager->removeDataFlow(flowId);
  ASSERT_TRUE(removeResult.ok());
  EXPECT_EQ(removeResult.value().first, source);
  EXPECT_THAT(removeResult.value().second, ::testing::ElementsAre(sink));
}

TEST_F(DataFlowManagerTest, AddHostSinkExistingDataFlow) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink1{.id = 2, .hubId = kSinkHubId};
  EndpointId sink2{.id = 3, .hubId = kSinkHubId};

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink1, kPrimaryRegionId, kSinkMetadataRegionId));

  // Add second sink
  EXPECT_CALL(*mEpollWaiter, addTriggers(flowId, sink2, _))
      .WillOnce(Return(pw::OkStatus()));

  ASSERT_TRUE(mDataFlowManager
                  ->addHostSink(flowId, source, sink2, kPrimaryRegionId,
                                kSinkMetadataRegionId, 0, 0)
                  .ok());

  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>()))
      .WillOnce(Return(pw::OkStatus()));

  auto removeResult = mDataFlowManager->removeDataFlow(flowId);
  ASSERT_TRUE(removeResult.ok());
  EXPECT_EQ(removeResult.value().first, source);
  EXPECT_THAT(removeResult.value().second,
              ::testing::UnorderedElementsAre(sink1, sink2));
}

TEST_F(DataFlowManagerTest, AddHostSinkFailures) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};

  // Region not found
  EXPECT_CALL(*mRegionAllocator, getRegionInfo(kPrimaryRegionId))
      .WillOnce(Return(pw::Status::NotFound()));
  EXPECT_EQ(mDataFlowManager
                ->addHostSink(flowId, source, sink, kPrimaryRegionId,
                              kSinkMetadataRegionId, 0, 0)
                .status(),
            pw::Status::NotFound());

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink, kPrimaryRegionId, kSinkMetadataRegionId));

  // Source mismatch
  EndpointId wrongSource{.id = 99, .hubId = kHubId};
  EndpointId sink2{.id = 3, .hubId = kSinkHubId};
  EXPECT_EQ(mDataFlowManager
                ->addHostSink(flowId, wrongSource, sink2, kPrimaryRegionId,
                              kSinkMetadataRegionId, 0, 0)
                .status(),
            pw::Status::AlreadyExists());

  // Sink already exists
  EXPECT_EQ(mDataFlowManager
                ->addHostSink(flowId, source, sink, kPrimaryRegionId,
                              kSinkMetadataRegionId, 0, 0)
                .status(),
            pw::Status::AlreadyExists());

  // Metadata offset mismatch
  EXPECT_EQ(mDataFlowManager
                ->addHostSink(flowId, source, sink2, kPrimaryRegionId,
                              kSinkMetadataRegionId, 100, 0)
                .status(),
            pw::Status::AlreadyExists());

  // Data flow and source hub id mismatch
  DataFlowId wrongFlowId{.hubId = kHubId + 1, .id = 1};
  EXPECT_EQ(mDataFlowManager
                ->addHostSink(wrongFlowId, source, sink2, kPrimaryRegionId,
                              kSinkMetadataRegionId, 0, 0)
                .status(),
            pw::Status::InvalidArgument());
}

TEST_F(DataFlowManagerTest, AddHostSinkTriggerFailure) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};

  EXPECT_CALL(*mRegionAllocator, getRegionInfo(kPrimaryRegionId))
      .WillRepeatedly(Invoke([](int32_t) {
        return pw::Result<SharedDataRegion>(
            SharedDataRegion{.id = kPrimaryRegionId});
      }));
  EXPECT_CALL(*mRegionAllocator, getRegionInfo(kSinkMetadataRegionId))
      .WillRepeatedly(Invoke([](int32_t) {
        return pw::Result<SharedDataRegion>(
            SharedDataRegion{.id = kSinkMetadataRegionId});
      }));

  // Test trigger failure for source (new flow)
  EXPECT_CALL(*mEpollWaiter, addTriggers(flowId, source, _))
      .WillOnce(Return(pw::Status::Internal()));

  EXPECT_EQ(mDataFlowManager
                ->addHostSink(flowId, source, sink, kPrimaryRegionId,
                              kSinkMetadataRegionId, 0, 0)
                .status(),
            pw::Status::Internal());

  // Test trigger failure for sink (new flow, source succeed, sink fail)
  EXPECT_CALL(*mEpollWaiter, addTriggers(flowId, source, _))
      .WillOnce(Return(pw::OkStatus()));
  EXPECT_CALL(*mEpollWaiter, addTriggers(flowId, sink, _))
      .WillOnce(Return(pw::Status::Internal()));

  // Should trigger cleanup
  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>()))
      .WillOnce(Return(pw::OkStatus()));

  EXPECT_EQ(mDataFlowManager
                ->addHostSink(flowId, source, sink, kPrimaryRegionId,
                              kSinkMetadataRegionId, 0, 0)
                .status(),
            pw::Status::Internal());
}

TEST_F(DataFlowManagerTest, RemoveSinkSuccess) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  addOffloadSink(flowId, source, sink);

  // Expect removal of triggers for the sink
  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>(sink)))
      .WillOnce(Return(pw::OkStatus()));

  auto result = mDataFlowManager->removeSink(flowId, sink);
  ASSERT_TRUE(result.ok());
  EXPECT_EQ(result.value(), source);
}

TEST_F(DataFlowManagerTest, RemoveSinkDataFlowNotFound) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};

  EXPECT_EQ(mDataFlowManager->removeSink(flowId, sink).status(),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, RemoveSinkSinkNotFound) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EndpointId sink{.id = 2, .hubId = kSinkHubId};

  EXPECT_EQ(mDataFlowManager->removeSink(flowId, sink).status(),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, PruneEndpointSource) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  // Expect removal of triggers for the flow (source)
  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>()))
      .WillOnce(Return(pw::OkStatus()));

  auto result = mDataFlowManager->pruneEndpoint(source);
  ASSERT_TRUE(result.ok());
  ASSERT_EQ(result.value().size(), 1);
  EXPECT_EQ(result.value()[0].dataFlowId, flowId);
  EXPECT_TRUE(result.value()[0].isSource);
  EXPECT_TRUE(result.value()[0].endpoints.empty());

  // Data flow should be gone
  EXPECT_EQ(mDataFlowManager->removeDataFlow(flowId).status(),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, PruneEndpointSourceWithSink) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  addOffloadSink(flowId, source, sink);

  // Expect removal of triggers for the flow
  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>()))
      .WillOnce(Return(pw::OkStatus()));

  auto result = mDataFlowManager->pruneEndpoint(source);
  ASSERT_TRUE(result.ok());
  ASSERT_EQ(result.value().size(), 1);
  EXPECT_EQ(result.value()[0].dataFlowId, flowId);
  EXPECT_TRUE(result.value()[0].isSource);
  EXPECT_THAT(result.value()[0].endpoints, ::testing::ElementsAre(sink));

  // Data flow should be gone
  EXPECT_EQ(mDataFlowManager->removeDataFlow(flowId).status(),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, PruneEndpointSink) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  addOffloadSink(flowId, source, sink);

  // Expect removal of triggers for the sink
  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>(sink)))
      .WillOnce(Return(pw::OkStatus()));

  auto result = mDataFlowManager->pruneEndpoint(sink);
  ASSERT_TRUE(result.ok());
  ASSERT_EQ(result.value().size(), 1);
  EXPECT_EQ(result.value()[0].dataFlowId, flowId);
  EXPECT_FALSE(result.value()[0].isSource);
  EXPECT_THAT(result.value()[0].endpoints, ::testing::ElementsAre(source));

  // Sink should be gone from data flow
  EXPECT_EQ(mDataFlowManager->removeSink(flowId, sink).status(),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, PruneEndpointNotFound) {
  EndpointId endpoint{.id = 1, .hubId = kHubId};
  EXPECT_EQ(mDataFlowManager->pruneEndpoint(endpoint).status(),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, RemoveSinkHostSinkSuccess) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink, kPrimaryRegionId, kSinkMetadataRegionId));

  // Expect removal of triggers for the flow, because this is the last host sink
  // on an offload data flow.
  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>()))
      .WillOnce(Return(pw::OkStatus()));

  auto result = mDataFlowManager->removeSink(flowId, sink);
  ASSERT_TRUE(result.ok());
  EXPECT_EQ(result.value(), source);

  // Data flow should be gone
  EXPECT_EQ(mDataFlowManager->removeDataFlow(flowId).status(),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, RemoveSinkHostSinkNotLast) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink1{.id = 2, .hubId = kSinkHubId};
  EndpointId sink2{.id = 3, .hubId = kSinkHubId};

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink1, kPrimaryRegionId, kSinkMetadataRegionId));

  // Add second sink
  EXPECT_CALL(*mEpollWaiter, addTriggers(flowId, sink2, _))
      .WillOnce(Return(pw::OkStatus()));

  ASSERT_TRUE(mDataFlowManager
                  ->addHostSink(flowId, source, sink2, kPrimaryRegionId,
                                kSinkMetadataRegionId, 0, 0)
                  .ok());

  // Remove first sink. Should remove triggers for that sink, but NOT the flow.
  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>(sink1)))
      .WillOnce(Return(pw::OkStatus()));

  auto result = mDataFlowManager->removeSink(flowId, sink1);
  ASSERT_TRUE(result.ok());
  EXPECT_EQ(result.value(), source);

  // Data flow should still exist.
  // We can verify this by checking that removing the second sink succeeds.
  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>()))
      .WillOnce(Return(pw::OkStatus()));

  result = mDataFlowManager->removeSink(flowId, sink2);
  ASSERT_TRUE(result.ok());
  EXPECT_EQ(result.value(), source);

  // Now data flow should be gone.
  EXPECT_EQ(mDataFlowManager->removeDataFlow(flowId).status(),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, PruneEndpointHostSink) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink, kPrimaryRegionId, kSinkMetadataRegionId));

  // Pruning the endpoint should trigger removal of the flow since it's the last
  // host sink on an offload data flow.
  EXPECT_CALL(*mEpollWaiter, removeTriggers(std::optional<DataFlowId>(flowId),
                                            std::optional<EndpointId>()))
      .WillOnce(Return(pw::OkStatus()));

  auto result = mDataFlowManager->pruneEndpoint(sink);
  ASSERT_TRUE(result.ok());
  ASSERT_EQ(result.value().size(), 1);
  EXPECT_EQ(result.value()[0].dataFlowId, flowId);
  EXPECT_FALSE(result.value()[0].isSource);
  EXPECT_THAT(result.value()[0].endpoints, ::testing::ElementsAre(source));

  // Data flow should be gone
  EXPECT_EQ(mDataFlowManager->removeDataFlow(flowId).status(),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, VerifyHostSourceDataFlowSource) {
  EndpointId hostSource{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(hostSource, kRegionId));

  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(flowId, hostSource,
                                                       /*isHost=*/true),
            pw::OkStatus());
  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(flowId, hostSource,
                                                       /*isHost=*/false),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, VerifyHostSourceDataFlowSink) {
  EndpointId hostSource{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(hostSource, kRegionId));
  EndpointId offloadSink{.id = 2, .hubId = kSinkHubId};
  addOffloadSink(flowId, hostSource, offloadSink);

  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(flowId, offloadSink,
                                                       /*isHost=*/false),
            pw::OkStatus());
  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(flowId, offloadSink,
                                                       /*isHost=*/true),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, VerifyOffloadSourceDataFlowSource) {
  DataFlowId offloadFlowId{.hubId = kSinkHubId, .id = 100};
  EndpointId offloadSource{.id = 3, .hubId = kSinkHubId};
  EndpointId hostSink{.id = 4, .hubId = kHubId};

  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowSinkContext context,
                              createOffloadSourceDataFlowAndHostSink(
                                  offloadFlowId, offloadSource, hostSink,
                                  kPrimaryRegionId, kSinkMetadataRegionId));

  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(
                offloadFlowId, offloadSource, /*isHost=*/false),
            pw::OkStatus());
  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(
                offloadFlowId, offloadSource, /*isHost=*/true),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, VerifyOffloadSourceDataFlowSink) {
  DataFlowId offloadFlowId{.hubId = kSinkHubId, .id = 100};
  EndpointId offloadSource{.id = 3, .hubId = kSinkHubId};
  EndpointId hostSink{.id = 4, .hubId = kHubId};

  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowSinkContext context,
                              createOffloadSourceDataFlowAndHostSink(
                                  offloadFlowId, offloadSource, hostSink,
                                  kPrimaryRegionId, kSinkMetadataRegionId));

  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(offloadFlowId, hostSink,
                                                       /*isHost=*/true),
            pw::OkStatus());
  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(offloadFlowId, hostSink,
                                                       /*isHost=*/false),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, VerifyEndpointOnDataFlowFailure) {
  EndpointId hostSource{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(hostSource, kRegionId));
  EndpointId randomEndpoint{.id = 99, .hubId = kHubId};

  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(flowId, randomEndpoint,
                                                       /*isHost=*/true),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, AlertHostEndpointsWaking) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext sinkContext,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink, kPrimaryRegionId, kSinkMetadataRegionId));

  EXPECT_CALL(*mWakelockManager,
              increaseWakeCount(WakelockManager::Usage::kDataFlow, 1))
      .WillOnce(Return(pw::OkStatus()));

  EXPECT_EQ(mDataFlowManager->alertHostEndpoints(flowId, {sink},
                                                 /*isWaking=*/true),
            pw::OkStatus());

  uint64_t counter;
  ASSERT_EQ(read(sinkContext.alertFds.waking.get(), &counter, sizeof(counter)),
            sizeof(counter));
  EXPECT_EQ(counter, 1);
}

TEST_F(DataFlowManagerTest, AlertHostEndpointsNonWaking) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext sinkContext,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink, kPrimaryRegionId, kSinkMetadataRegionId));

  EXPECT_EQ(mDataFlowManager->alertHostEndpoints(flowId, {sink},
                                                 /*isWaking=*/false),
            pw::OkStatus());

  uint64_t counter;
  ASSERT_EQ(
      read(sinkContext.alertFds.nonWaking.get(), &counter, sizeof(counter)),
      sizeof(counter));
  EXPECT_EQ(counter, 1);
}

TEST_F(DataFlowManagerTest, AlertHostEndpointsHostSourceWaking) {
  EndpointId hostSource{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId hostFlowId,
                              createHostSourceDataFlow(hostSource, kRegionId));

  EXPECT_CALL(*mWakelockManager,
              increaseWakeCount(WakelockManager::Usage::kDataFlow, 1))
      .WillOnce(Return(pw::OkStatus()));

  EXPECT_EQ(mDataFlowManager->alertHostEndpoints(hostFlowId, {hostSource},
                                                 /*isWaking=*/true),
            pw::OkStatus());
}

TEST_F(DataFlowManagerTest,
       AlertHostEndpointsWakingSendAlertFailsDecrementsWakeCount) {
  EndpointId hostSource{.id = 1, .hubId = kHubId};
  allocateRegion(kRegionId);
  int pipeFds[2];
  ASSERT_EQ(pipe(pipeFds), 0);
  close(pipeFds[1]);  // Close unused write end to prevent fd leak
  DataFlowAlertFds fds;
  fds.waking = ndk::ScopedFileDescriptor(pipeFds[0]);
  fds.nonWaking = ndk::ScopedFileDescriptor(eventfd(0, EFD_NONBLOCK));
  fds.halAck = ndk::ScopedFileDescriptor(eventfd(0, EFD_NONBLOCK));

  DataFlowInfo info{.region = {.id = kRegionId}, .alertFds = std::move(fds)};

  EXPECT_CALL(*mEpollWaiter, addTriggers(_, _, _))
      .WillOnce(Return(pw::OkStatus()));

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowId hostFlowId,
      mDataFlowManager->addHostSourceDataFlow(hostSource, info));

  EXPECT_CALL(*mWakelockManager,
              increaseWakeCount(WakelockManager::Usage::kDataFlow, 1))
      .WillOnce(Return(pw::OkStatus()));
  EXPECT_CALL(*mWakelockManager,
              decreaseWakeCount(WakelockManager::Usage::kDataFlow, 1))
      .WillOnce(Return(pw::OkStatus()));

  EXPECT_EQ(mDataFlowManager->alertHostEndpoints(hostFlowId, {hostSource},
                                                 /*isWaking=*/true),
            pw::OkStatus());
}

TEST_F(DataFlowManagerTest,
       AlertHostEndpointsNonWakingSendAlertFailsDoesNotTouchWakeCount) {
  EndpointId hostSource{.id = 1, .hubId = kHubId};
  allocateRegion(kRegionId);
  int pipeFds[2];
  ASSERT_EQ(pipe(pipeFds), 0);
  close(pipeFds[1]);  // Close unused write end to prevent fd leak
  DataFlowAlertFds fds;
  fds.waking = ndk::ScopedFileDescriptor(eventfd(0, EFD_NONBLOCK));
  fds.nonWaking = ndk::ScopedFileDescriptor(pipeFds[0]);
  fds.halAck = ndk::ScopedFileDescriptor(eventfd(0, EFD_NONBLOCK));

  DataFlowInfo info{.region = {.id = kRegionId}, .alertFds = std::move(fds)};

  EXPECT_CALL(*mEpollWaiter, addTriggers(_, _, _))
      .WillOnce(Return(pw::OkStatus()));

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowId hostFlowId,
      mDataFlowManager->addHostSourceDataFlow(hostSource, info));

  EXPECT_CALL(*mWakelockManager, increaseWakeCount(_, _)).Times(0);
  EXPECT_CALL(*mWakelockManager, decreaseWakeCount(_, _)).Times(0);

  EXPECT_EQ(mDataFlowManager->alertHostEndpoints(hostFlowId, {hostSource},
                                                 /*isWaking=*/false),
            pw::OkStatus());
}

TEST_F(DataFlowManagerTest, AlertHostEndpointsInvalidArgument) {
  EndpointId hostSource{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId hostFlowId,
                              createHostSourceDataFlow(hostSource, kRegionId));
  EndpointId offloadSink{.id = 2, .hubId = kSinkHubId};
  addOffloadSink(hostFlowId, hostSource, offloadSink);

  EXPECT_EQ(mDataFlowManager->alertHostEndpoints(hostFlowId, {offloadSink},
                                                 /*isWaking=*/true),
            pw::Status::InvalidArgument());
}

TEST_F(DataFlowManagerTest, AlertHostEndpointsDataFlowNotFound) {
  DataFlowId unknownFlowId{.hubId = 999, .id = 999};
  EndpointId hostSource{.id = 1, .hubId = kHubId};

  EXPECT_EQ(mDataFlowManager->alertHostEndpoints(unknownFlowId, {hostSource},
                                                 /*isWaking=*/true),
            pw::Status::NotFound());
}

TEST_F(DataFlowManagerTest, AlertHostEndpointsEndpointNotFound) {
  DataFlowId offloadFlowId{.hubId = kSinkHubId, .id = 100};
  EndpointId offloadSource{.id = 3, .hubId = kSinkHubId};
  EndpointId hostSink{.id = 4, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowSinkContext context,
                              createOffloadSourceDataFlowAndHostSink(
                                  offloadFlowId, offloadSource, hostSink,
                                  kPrimaryRegionId, kSinkMetadataRegionId));

  EndpointId unknownEndpoint{.id = 99, .hubId = kHubId};
  EXPECT_EQ(
      mDataFlowManager->alertHostEndpoints(offloadFlowId, {unknownEndpoint},
                                           /*isWaking=*/true),
      pw::OkStatus());
}

TEST_F(DataFlowManagerTest, OnAlertSuccess) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EXPECT_CALL(*this, sendAlert(flowId, source, true))
      .WillOnce(Return(pw::OkStatus()));

  mDataFlowManager->onAlert(flowId, source, true);
}

TEST_F(DataFlowManagerTest, OnAlertFailure) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));

  EXPECT_CALL(*this, sendAlert(flowId, source, false))
      .WillOnce(Return(pw::Status::Internal()));

  mDataFlowManager->onAlert(flowId, source, false);
}

TEST_F(DataFlowManagerTest, OnAlertUnknownEndpoint) {
  EndpointId source{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId,
                              createHostSourceDataFlow(source, kRegionId));
  EndpointId unknown{.id = 99, .hubId = kHubId};

  mDataFlowManager->onAlert(flowId, unknown, true);
}

TEST_F(DataFlowManagerTest, OnWakingAckSuccess) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink, kPrimaryRegionId, kSinkMetadataRegionId));

  // Simulate waking alert to increment wake count
  EXPECT_CALL(*mWakelockManager,
              increaseWakeCount(WakelockManager::Usage::kDataFlow, 1))
      .WillOnce(Return(pw::OkStatus()));
  EXPECT_EQ(mDataFlowManager->alertHostEndpoints(flowId, {sink},
                                                 /*isWaking=*/true),
            pw::OkStatus());

  EXPECT_CALL(*mWakelockManager,
              decreaseWakeCount(WakelockManager::Usage::kDataFlow, 1))
      .WillOnce(Return(pw::OkStatus()));

  mDataFlowManager->onWakingAck(flowId, sink, 1);
}

TEST_F(DataFlowManagerTest, OnWakingAckPartial) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink, kPrimaryRegionId, kSinkMetadataRegionId));

  // Simulate waking alert
  EXPECT_CALL(*mWakelockManager,
              increaseWakeCount(WakelockManager::Usage::kDataFlow, 1))
      .WillOnce(Return(pw::OkStatus()));
  EXPECT_EQ(mDataFlowManager->alertHostEndpoints(flowId, {sink},
                                                 /*isWaking=*/true),
            pw::OkStatus());

  // Decrement only what was acked (1 out of 1 in this test, but logic should
  // hold)
  EXPECT_CALL(*mWakelockManager,
              decreaseWakeCount(WakelockManager::Usage::kDataFlow, 1))
      .WillOnce(Return(pw::OkStatus()));
  mDataFlowManager->onWakingAck(flowId, sink, 1);
}

TEST_F(DataFlowManagerTest, OnWakingAckZero) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink, kPrimaryRegionId, kSinkMetadataRegionId));

  mDataFlowManager->onWakingAck(flowId, sink, 0);
}

TEST_F(DataFlowManagerTest, OnWakingAckUnknownEndpoint) {
  DataFlowId flowId{.hubId = kHubId, .id = 1};
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context,
      createOffloadSourceDataFlowAndHostSink(
          flowId, source, sink, kPrimaryRegionId, kSinkMetadataRegionId));

  EndpointId unknown{.id = 99, .hubId = kHubId};
  mDataFlowManager->onWakingAck(flowId, unknown, 1);
}

TEST_F(DataFlowManagerTest, AddOffloadSinkMultipleDataFlows) {
  EndpointId source1{.id = 1, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId1,
                              createHostSourceDataFlow(source1, kRegionId));

  EndpointId source2{.id = 2, .hubId = kHubId};
  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowId flowId2,
                              createHostSourceDataFlow(source2, kRegionId + 1));

  EndpointId sink{.id = 3, .hubId = kSinkHubId};
  addOffloadSink(flowId1, source1, sink);
  addOffloadSink(flowId2, source2, sink);

  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(flowId1, sink,
                                                       /*isHost=*/false),
            pw::OkStatus());
  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(flowId2, sink,
                                                       /*isHost=*/false),
            pw::OkStatus());
}

TEST_F(DataFlowManagerTest, AddHostSinkMultipleDataFlows) {
  DataFlowId flowId1{.hubId = kHubId, .id = 1};
  EndpointId source1{.id = 1, .hubId = kHubId};

  DataFlowId flowId2{.hubId = kHubId, .id = 2};
  EndpointId source2{.id = 2, .hubId = kHubId};

  EndpointId sink{.id = 3, .hubId = kSinkHubId};

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context1,
      createOffloadSourceDataFlowAndHostSink(
          flowId1, source1, sink, kPrimaryRegionId, kSinkMetadataRegionId));

  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowSinkContext context2,
                              createOffloadSourceDataFlowAndHostSink(
                                  flowId2, source2, sink, kPrimaryRegionId + 1,
                                  kSinkMetadataRegionId + 1));

  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(flowId1, sink,
                                                       /*isHost=*/true),
            pw::OkStatus());
  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(flowId2, sink,
                                                       /*isHost=*/true),
            pw::OkStatus());
}

TEST_F(DataFlowManagerTest, AddOffloadSourceMultipleDataFlows) {
  DataFlowId flowId1{.hubId = kSinkHubId, .id = 100};
  DataFlowId flowId2{.hubId = kSinkHubId, .id = 101};

  EndpointId source{.id = 1, .hubId = kSinkHubId};

  EndpointId sink1{.id = 2, .hubId = kHubId};
  EndpointId sink2{.id = 3, .hubId = kHubId};

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowSinkContext context1,
      createOffloadSourceDataFlowAndHostSink(
          flowId1, source, sink1, kPrimaryRegionId, kSinkMetadataRegionId));

  ASSERT_RESULT_OK_AND_ASSIGN(DataFlowSinkContext context2,
                              createOffloadSourceDataFlowAndHostSink(
                                  flowId2, source, sink2, kPrimaryRegionId + 1,
                                  kSinkMetadataRegionId + 1));

  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(flowId1, source,
                                                       /*isHost=*/false),
            pw::OkStatus());
  EXPECT_EQ(mDataFlowManager->verifyEndpointOnDataFlow(flowId2, source,
                                                       /*isHost=*/false),
            pw::OkStatus());
}

static std::string captureDumpOutput(DataFlowManager &manager) {
  int pipeFds[2];
  if (pipe(pipeFds) != 0) {
    return "";
  }
  manager.dump(pipeFds[1]);
  close(pipeFds[1]);

  std::string output;
  char buf[256];
  ssize_t bytesRead;
  while ((bytesRead = read(pipeFds[0], buf, sizeof(buf))) > 0) {
    output.append(buf, bytesRead);
  }
  close(pipeFds[0]);
  return output;
}

static ndk::ScopedFileDescriptor createTestShmemFd(size_t size,
                                                   void **outAddr) {
  std::string tempPath =
      ::testing::TempDir() + "/test_dataflow_shmem_XXXXXX";
  int fd = mkstemp(tempPath.data());
  if (fd < 0) {
    return ndk::ScopedFileDescriptor(-1);
  }
  unlink(tempPath.c_str());
  if (ftruncate(fd, size) != 0) {
    close(fd);
    return ndk::ScopedFileDescriptor(-1);
  }
  void *addr = mmap(nullptr, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (addr == MAP_FAILED) {
    close(fd);
    return ndk::ScopedFileDescriptor(-1);
  }
  std::memset(addr, 0, size);
  if (outAddr != nullptr) {
    *outAddr = addr;
  }
  return ndk::ScopedFileDescriptor(fd);
}

TEST_F(DataFlowManagerTest, DumpEmptyDataFlows) {
  std::string dump = captureDumpOutput(*mDataFlowManager);
  EXPECT_THAT(dump, ::testing::HasSubstr(
                        "=================== CONTEXT HUB DATA FLOWS (HAL) "
                        "==================="));
  EXPECT_THAT(dump, ::testing::HasSubstr("No active Data Flows."));
}

TEST_F(DataFlowManagerTest, DumpActiveDataFlowWithSharedMemory) {
  EndpointId source{.id = 1, .hubId = kHubId};
  EndpointId sink{.id = 2, .hubId = kSinkHubId};

  size_t shmemSize = 4096;
  void *shmemAddr = nullptr;
  auto shmemFd = createTestShmemFd(shmemSize, &shmemAddr);
  ASSERT_NE(shmemFd.get(), -1);
  ASSERT_NE(shmemAddr, nullptr);

  // Set up shared memory data structures
  uint8_t *basePtr = static_cast<uint8_t *>(shmemAddr);

  // 1. DataFlowMetadata at offset 0
  auto *meta =
      reinterpret_cast<SharedDataRegion::DataFlowMetadata *>(basePtr);
  meta->version.major = 1;
  meta->version.minor = 1;
  meta->version.patch = 0;
  meta->sourceMetadataOffsetBytes = 64;
  meta->blockCapacityBytes = 4096;
  meta->blockListEpoch = (2 << 16) | 1;  // 2 blocks, epoch 1
  meta->elementConfig = SharedDataRegion::DataFlowElementConfig::make<
      SharedDataRegion::DataFlowElementConfig::Tag::fixedSize>(
      SharedDataRegion::DataFlowElementConfig::FixedSize{
          .elementSizeBytes = 128,
          .elementAlignmentBytes = 8,
      });

  // 2. DataFlowSourceMetadata at offset 64
  auto *srcMeta = reinterpret_cast<SharedDataRegion::DataFlowSourceMetadata *>(
      basePtr + 64);
  srcMeta->writeIndex = 42;
  srcMeta->indexCorrection = 0;
  srcMeta->tailBlockOffsetBytes = 128;
  // Store epoch = 4 in reserved field (+4)
  *reinterpret_cast<uint32_t *>(srcMeta->reserved.data() + 4) = 4;

  // 3. BlockHeader 0 at offset 128
  auto *blk0 = reinterpret_cast<SharedDataRegion::DataFlowBlockHeader *>(
      basePtr + 128);
  blk0->baseIndex = 0;
  blk0->skipIndex = 4096;
  blk0->nextBlockOffsetBytes = 256;
  *reinterpret_cast<uint32_t *>(blk0->reserved.data()) = 0;

  // 4. BlockHeader 1 at offset 256
  auto *blk1 = reinterpret_cast<SharedDataRegion::DataFlowBlockHeader *>(
      basePtr + 256);
  blk1->baseIndex = 32;
  blk1->skipIndex = 4096;
  blk1->nextBlockOffsetBytes = 128;
  *reinterpret_cast<uint32_t *>(blk1->reserved.data()) = 0;

  // 5. DataFlowSinkMetadata at offset 512
  auto *sinkMeta = reinterpret_cast<SharedDataRegion::DataFlowSinkMetadata *>(
      basePtr + 512);
  sinkMeta->version.major = 1;
  sinkMeta->version.minor = 1;
  sinkMeta->version.patch = 0;
  sinkMeta->readIndex = 10;
  sinkMeta->indexCorrection = 0;
  sinkMeta->sourceFlags = static_cast<int32_t>(
      SharedDataRegion::DataFlowSinkMetadata::SourceFlags::BLOCKING);
  sinkMeta->sinkFlags = static_cast<int32_t>(
      SharedDataRegion::DataFlowSinkMetadata::SinkFlags::CLEARED);
  sinkMeta->initialHeadBlockOffsetBytes = 128;
  sinkMeta->initialBlockListEpoch = 1;
  sinkMeta->isOverwritable = false;

  // Configure mock allocator to return region with shmemFd
  allocateRegion(kRegionId);
  EXPECT_CALL(*mRegionAllocator, getRegionInfo(kRegionId))
      .WillRepeatedly(Invoke([&shmemFd, shmemSize](int32_t id) {
        return pw::Result<SharedDataRegion>(SharedDataRegion{
            .id = id,
            .sharedMemory = ndk::ScopedFileDescriptor(dup(shmemFd.get())),
            .sizeBytes = static_cast<int64_t>(shmemSize),
        });
      }));

  DataFlowInfo info{.region = {.id = kRegionId},
                    .metadataOffsetBytes = 0,
                    .alertFds = createAlertFds(true)};

  EXPECT_CALL(*mEpollWaiter, addTriggers(_, _, _))
      .WillOnce(Return(pw::OkStatus()));

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowId flowId,
      mDataFlowManager->addHostSourceDataFlow(source, info));

  DataFlowSinkRegistrationParams sinkParams{
      .context = {.id = flowId,
                  .metadataOffsetBytes = 512,
                  .alertFds = createAlertFds(false)},
      .sourceId = source,
      .sinkId = sink,
  };

  EXPECT_CALL(*mRegionAllocator, consumerRequiresSeparateRegion(sink.hubId))
      .WillRepeatedly(Return(false));
  EXPECT_CALL(*mEpollWaiter, addTriggers(flowId, sink, _))
      .WillOnce(Return(pw::OkStatus()));

  ASSERT_TRUE(mDataFlowManager->addOffloadSink(sinkParams).ok());

  std::string dump = captureDumpOutput(*mDataFlowManager);

  EXPECT_THAT(dump, ::testing::HasSubstr("DataFlow ID: 1"));
  EXPECT_THAT(dump, ::testing::HasSubstr("Host Sourced"));
  EXPECT_THAT(dump, ::testing::HasSubstr("DataFlow Config: Version=1.1.0"));
  EXPECT_THAT(dump, ::testing::HasSubstr("ElementSize=128"));
  EXPECT_THAT(dump, ::testing::HasSubstr("WriteIndex=42"));
  EXPECT_THAT(dump, ::testing::HasSubstr("Epoch=4 [CONSISTENT]"));
  EXPECT_THAT(dump, ::testing::HasSubstr("Block List (Expected Blocks: 2, Traversed: 2)"));
  EXPECT_THAT(dump, ::testing::HasSubstr("[Block 0] Offset: 0x80"));
  EXPECT_THAT(dump, ::testing::HasSubstr("[Block 1] Offset: 0x100"));
  EXPECT_THAT(dump, ::testing::HasSubstr("Registered Sinks (1)"));
  EXPECT_THAT(dump, ::testing::HasSubstr("Offload Sink"));
  EXPECT_THAT(dump, ::testing::HasSubstr(
                        "Metadata Location: Region ID 1 | Offset 0x200"));
  EXPECT_THAT(dump, ::testing::HasSubstr("ReadIndex=10"));
  EXPECT_THAT(dump, ::testing::HasSubstr("InitialHeadBlockOffset=0x80"));
  EXPECT_THAT(dump, ::testing::HasSubstr("InitialBlockListEpoch=0x1"));
  EXPECT_THAT(dump, ::testing::HasSubstr("Overwritable=false"));
  EXPECT_THAT(dump, ::testing::HasSubstr("SourceFlags=0x2 (BLOCKING)"));
  EXPECT_THAT(dump, ::testing::HasSubstr("SinkFlags=0x0 (CLEARED)"));

  munmap(shmemAddr, shmemSize);
}

TEST_F(DataFlowManagerTest, DumpCorruptedOffsetHandledSafely) {
  EndpointId source{.id = 1, .hubId = kHubId};

  size_t shmemSize = 4096;
  void *shmemAddr = nullptr;
  auto shmemFd = createTestShmemFd(shmemSize, &shmemAddr);
  ASSERT_NE(shmemFd.get(), -1);
  ASSERT_NE(shmemAddr, nullptr);

  allocateRegion(kRegionId);
  EXPECT_CALL(*mRegionAllocator, getRegionInfo(kRegionId))
      .WillRepeatedly(Invoke([&shmemFd, shmemSize](int32_t id) {
        return pw::Result<SharedDataRegion>(SharedDataRegion{
            .id = id,
            .sharedMemory = ndk::ScopedFileDescriptor(dup(shmemFd.get())),
            .sizeBytes = static_cast<int64_t>(shmemSize),
        });
      }));

  // Out of bounds metadata offset (0x8000 > 4096)
  DataFlowInfo info{.region = {.id = kRegionId},
                    .metadataOffsetBytes = 0x8000,
                    .alertFds = createAlertFds(true)};

  EXPECT_CALL(*mEpollWaiter, addTriggers(_, _, _))
      .WillOnce(Return(pw::OkStatus()));

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowId flowId,
      mDataFlowManager->addHostSourceDataFlow(source, info));

  std::string dump = captureDumpOutput(*mDataFlowManager);

  EXPECT_THAT(dump, ::testing::HasSubstr("DataFlow ID: 1"));
  EXPECT_THAT(dump, ::testing::HasSubstr(
                        "DataFlow Config: [CORRUPTED OFFSET: 0x8000]"));

  munmap(shmemAddr, shmemSize);
}

TEST_F(DataFlowManagerTest, DumpVariableSizeElementDataFlow) {
  EndpointId source{.id = 1, .hubId = kHubId};

  size_t shmemSize = 4096;
  void *shmemAddr = nullptr;
  auto shmemFd = createTestShmemFd(shmemSize, &shmemAddr);
  ASSERT_NE(shmemFd.get(), -1);
  ASSERT_NE(shmemAddr, nullptr);

  uint8_t *basePtr = static_cast<uint8_t *>(shmemAddr);

  // 1. DataFlowMetadata with variable size elements
  auto *meta =
      reinterpret_cast<SharedDataRegion::DataFlowMetadata *>(basePtr);
  meta->version.major = 1;
  meta->version.minor = 1;
  meta->version.patch = 0;
  meta->sourceMetadataOffsetBytes = 64;
  meta->blockCapacityBytes = 4096;
  meta->blockListEpoch = (2 << 16) | 0;  // 2 blocks, epoch 0
  meta->elementConfig = SharedDataRegion::DataFlowElementConfig::make<
      SharedDataRegion::DataFlowElementConfig::Tag::variableSize>(
      SharedDataRegion::DataFlowElementConfig::VariableSize{
          .elementAlignmentBytes = 4,
      });

  // 2. DataFlowSourceMetadata at offset 64
  auto *srcMeta = reinterpret_cast<SharedDataRegion::DataFlowSourceMetadata *>(
      basePtr + 64);
  srcMeta->writeIndex = 100;
  srcMeta->indexCorrection = 0;
  srcMeta->tailBlockOffsetBytes = 128;
  *reinterpret_cast<uint32_t *>(srcMeta->reserved.data() + 4) = 2;

  // 3. BlockHeader at offset 128 with corrupted next block offset (0x9000 > 4096)
  auto *blk0 = reinterpret_cast<SharedDataRegion::DataFlowBlockHeader *>(
      basePtr + 128);
  blk0->baseIndex = 0;
  blk0->skipIndex = 4096;
  blk0->nextBlockOffsetBytes = 0x9000;
  *reinterpret_cast<uint32_t *>(blk0->reserved.data()) = 0;

  allocateRegion(kRegionId);
  EXPECT_CALL(*mRegionAllocator, getRegionInfo(kRegionId))
      .WillRepeatedly(Invoke([&shmemFd, shmemSize](int32_t id) {
        return pw::Result<SharedDataRegion>(SharedDataRegion{
            .id = id,
            .sharedMemory = ndk::ScopedFileDescriptor(dup(shmemFd.get())),
            .sizeBytes = static_cast<int64_t>(shmemSize),
        });
      }));

  DataFlowInfo info{.region = {.id = kRegionId},
                    .metadataOffsetBytes = 0,
                    .alertFds = createAlertFds(true)};

  EXPECT_CALL(*mEpollWaiter, addTriggers(_, _, _))
      .WillOnce(Return(pw::OkStatus()));

  ASSERT_RESULT_OK_AND_ASSIGN(
      DataFlowId flowId,
      mDataFlowManager->addHostSourceDataFlow(source, info));

  std::string dump = captureDumpOutput(*mDataFlowManager);

  EXPECT_THAT(dump, ::testing::HasSubstr("ElementSize=Variable"));
  EXPECT_THAT(dump, ::testing::HasSubstr("Alignment=4"));
  EXPECT_THAT(dump, ::testing::HasSubstr("WriteIndex=100"));
  EXPECT_THAT(dump, ::testing::HasSubstr("[CORRUPTED BLOCK HEADER]"));

  munmap(shmemAddr, shmemSize);
}

TEST_F(DataFlowManagerTest, DumpPrematureCycleHandledWithWarning) {
  EndpointId source{.id = 1, .hubId = kHubId};

  size_t shmemSize = 4096;
  void *shmemAddr = nullptr;
  auto shmemFd = createTestShmemFd(shmemSize, &shmemAddr);
  ASSERT_NE(shmemFd.get(), -1);
  ASSERT_NE(shmemAddr, nullptr);

  uint8_t *basePtr = static_cast<uint8_t *>(shmemAddr);

  auto *meta =
      reinterpret_cast<SharedDataRegion::DataFlowMetadata *>(basePtr);
  meta->version.major = 1;
  meta->version.minor = 1;
  meta->version.patch = 0;
  meta->sourceMetadataOffsetBytes = 64;
  meta->blockCapacityBytes = 4096;
  // Specify expectedBlockCount = 3, but the ring only has 1 block looping to
  // itself (0x100 -> 0x100)
  meta->blockListEpoch = (3 << 16) | 0;
  meta->elementConfig = SharedDataRegion::DataFlowElementConfig::make<
      SharedDataRegion::DataFlowElementConfig::Tag::fixedSize>(
      SharedDataRegion::DataFlowElementConfig::FixedSize{
          .elementSizeBytes = 64,
          .elementAlignmentBytes = 4,
      });

  auto *srcMeta =
      reinterpret_cast<SharedDataRegion::DataFlowSourceMetadata *>(basePtr + 64);
  srcMeta->writeIndex = 10;
  srcMeta->indexCorrection = 0;
  srcMeta->tailBlockOffsetBytes = 0x100;
  *reinterpret_cast<uint32_t *>(srcMeta->reserved.data() + 4) = 0;

  auto *blk =
      reinterpret_cast<SharedDataRegion::DataFlowBlockHeader *>(basePtr + 0x100);
  blk->baseIndex = 0;
  blk->skipIndex = -1;
  blk->nextBlockOffsetBytes = 0x100;  // Cycles back to 0x100

  allocateRegion(kRegionId);
  EXPECT_CALL(*mRegionAllocator, getRegionInfo(kRegionId))
      .WillRepeatedly(Invoke([&shmemFd, shmemSize](int32_t id) {
        return pw::Result<SharedDataRegion>(SharedDataRegion{
            .id = id,
            .sharedMemory = ndk::ScopedFileDescriptor(dup(shmemFd.get())),
            .sizeBytes = static_cast<int64_t>(shmemSize),
        });
      }));

  EXPECT_CALL(*mEpollWaiter, addTriggers(_, _, _))
      .WillOnce(Return(pw::OkStatus()));

  ASSERT_TRUE(
      mDataFlowManager
          ->addHostSourceDataFlow(
              source,
              DataFlowInfo{
                  .region = {.id = kRegionId},
                  .metadataOffsetBytes = 0,
                  .alertFds = createAlertFds(true),
              })
          .ok());

  std::string dump = captureDumpOutput(*mDataFlowManager);

  EXPECT_THAT(dump, ::testing::HasSubstr("Expected Blocks: 3, Traversed: 1"));

  munmap(shmemAddr, shmemSize);
}

}  // namespace
}  // namespace android::hardware::contexthub::common::implementation
