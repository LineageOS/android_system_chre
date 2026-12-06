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

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED

#include "chre/core/ble_socket_manager.h"
#include "chre/core/data_flow_notifier.h"
#include "chre/core/event_loop_manager.h"
#include "chre/platform/linux/system_time.h"
#include "chre/platform/shared/init.h"
#include "chre/platform/shared/init_ble_socket.h"
#include "chre/util/pigweed/default_pw_allocator.h"
#include "chre/util/time.h"
#include "data_flow/data_flow_allocator.h"
#include "data_flow/queue.h"
#include "gtest/gtest.h"
#include "pw_bluetooth_proxy/h4_packet.h"
#include "pw_bluetooth_proxy/proxy_host.h"
#include "pw_bluetooth_proxy/rfcomm/rfcomm_manager.h"

namespace chre {

class DataFlowNotifierPeer {
 public:
  explicit DataFlowNotifierPeer(DataFlowNotifier &notifier)
      : mNotifier(notifier) {}

  void handleTimerExpired() {
    mNotifier.handleTimerExpired();
  }

  bool isTimerActive() {
    return mNotifier.mTimerHandle != CHRE_TIMER_INVALID;
  }

  size_t getPeriodicQueueSize() {
    return mNotifier.mPeriodicQueue.size();
  }

 private:
  DataFlowNotifier &mNotifier;
};

namespace {

using ::android::contexthub::data_flow::AllocatorRegion;
using ::android::contexthub::data_flow::Consumer;
using ::android::contexthub::data_flow::ConsumerPolicyBuilder;
using ::android::contexthub::data_flow::DataFlowAllocator;
using ::android::contexthub::data_flow::LocalNotifyArgs;
using ::android::contexthub::data_flow::Producer;
using ::android::contexthub::data_flow::RemoteEndpointId;
using ::chre::platform_linux::SystemTimeOverride;

constexpr size_t kBlockCapacity = 1024;
constexpr size_t kMaxBlockCount = 4;
constexpr size_t kMinBlockCount = 2;
constexpr size_t kStorageSize = 64 * 1024;

constexpr RemoteEndpointId makeEndpointId(uint64_t endpointId) {
  return {.aidlId = {.endpointId = static_cast<int64_t>(endpointId)}};
}

constexpr LocalNotifyArgs kEmptyLocalNotifyArgs = {
    .fn = [](void * /*context*/) {},
    .ctx = nullptr,
};

LocalNotifyArgs makeNotifyArgs(uint32_t &notifyCount) {
  return {
      .fn = [](void *ctx) { (*static_cast<uint32_t *>(ctx))++; },
      .ctx = &notifyCount,
  };
}

class DataFlowNotifierTest : public ::testing::Test {
 public:
  void SetUp() override {
    // Initialize Bluetooth proxy host and BleSocketManager because
    // CHRE_BLE_SOCKET_SUPPORT_ENABLED is enabled in this target configuration,
    // causing initCommon() -> EventLoopManagerSingleton::init() to assert if
    // BleSocketManager is not initialized first.
    mProxyHost.emplace(
        [](pw::bluetooth::proxy::H4PacketWithHci &&) {},
        [](pw::bluetooth::proxy::H4PacketWithH4 &&) {},
        /*le_acl_credits_to_reserve=*/2,
        /*br_edr_acl_credits_to_reserve=*/2, &mPwAllocator);
    mRfcommProxyHost.emplace(mProxyHost.value(), mPwAllocator);
    initBleSocketManager(mProxyHost.value(), mRfcommProxyHost.value());
    initCommon();
    EventLoopManagerSingleton::get()->lateInit();
  }

  void TearDown() override {
    deinitCommon();
    mRfcommProxyHost.reset();
    mProxyHost.reset();
  }

  DefaultPwAllocator mPwAllocator;
  std::optional<pw::bluetooth::proxy::ProxyHost> mProxyHost;
  std::optional<pw::bluetooth::proxy::rfcomm::RfcommManager> mRfcommProxyHost;

  uintptr_t base() {
    return reinterpret_cast<uintptr_t>(mStorage.data());
  }

  uint32_t size() {
    return static_cast<uint32_t>(mStorage.size());
  }

  Producer<int> createProducer() {
    AllocatorRegion region = {{base(), size()}, &mAllocator};
    auto producerResult = Producer<int>::createLocal(
        region, kBlockCapacity, kMaxBlockCount, kMinBlockCount, mNotifier,
        kEmptyLocalNotifyArgs);
    EXPECT_TRUE(producerResult.ok());
    return std::move(*producerResult);
  }

  Consumer<int> addAndConnectPeriodicConsumer(
      Producer<int> &producer, uint64_t endpointId, size_t periodMs,
      const LocalNotifyArgs &notifyArgs) {
    auto consumerManager = producer.getConsumerManager();
    ConsumerPolicyBuilder builder;
    builder.setPeriodic(periodMs);
    auto addResult =
        consumerManager.addConsumer(makeEndpointId(endpointId), builder);
    EXPECT_TRUE(addResult.ok());
    uint32_t descOffset = addResult.ok() ? *addResult : 0;
    auto consumerResult = Consumer<int>::createLocal(
        {.base = base(), .size = size()}, producer.getQueueOffset(), descOffset,
        notifyArgs);
    EXPECT_TRUE(consumerResult.ok());
    return std::move(*consumerResult);
  }

  DataFlowNotifier mNotifier;
  std::array<std::byte, kStorageSize> mStorage;
  DataFlowAllocator mAllocator{mStorage};
};

TEST_F(DataFlowNotifierTest, SupportsPeriodic) {
  class TestNotifier : public DataFlowNotifier {
   public:
    using DataFlowNotifier::supportsPeriodic;
  };
  TestNotifier notifier;
  EXPECT_TRUE(notifier.supportsPeriodic());
}

TEST_F(DataFlowNotifierTest, PeriodicRegistrationAndDisarming) {
  SystemTimeOverride timeOverride(Milliseconds(1000));
  DataFlowNotifierPeer peer(mNotifier);
  EXPECT_EQ(peer.getPeriodicQueueSize(), 0);
  EXPECT_FALSE(peer.isTimerActive());

  uint32_t notifyCount = 0;
  LocalNotifyArgs notifyArgs = makeNotifyArgs(notifyCount);

  auto producer = createProducer();
  auto consumer = addAndConnectPeriodicConsumer(producer, /*endpointId=*/1,
                                                /*periodMs=*/100, notifyArgs);

  // Pushing data updates consumer flags and registers periodic schedule
  EXPECT_TRUE(producer.push(10).ok());

  // Verify timer is armed
  EXPECT_EQ(peer.getPeriodicQueueSize(), 1);
  EXPECT_TRUE(peer.isTimerActive());

  // Update consumer to non-periodic policy
  ConsumerPolicyBuilder neverBuilder;
  neverBuilder.setNeverNotify();
  auto updateResult = producer.getConsumerManager().updateConsumerPolicy(
      makeEndpointId(1), neverBuilder);
  EXPECT_TRUE(updateResult.ok());

  // When no consumers have a kPeriodic policy, timer must be canceled and never
  // fire
  EXPECT_EQ(peer.getPeriodicQueueSize(), 0);
  EXPECT_FALSE(peer.isTimerActive());
}

TEST_F(DataFlowNotifierTest, SuppressesAlertOnZeroWrites) {
  Nanoseconds currentTime = Milliseconds(1000);
  SystemTimeOverride timeOverride(currentTime);
  DataFlowNotifierPeer peer(mNotifier);
  uint32_t notifyCount = 0;
  LocalNotifyArgs notifyArgs = makeNotifyArgs(notifyCount);

  auto producer = createProducer();
  auto consumer = addAndConnectPeriodicConsumer(producer, /*endpointId=*/1,
                                                /*periodMs=*/50, notifyArgs);

  // Connect consumer; initial writesSinceLastNotify is 0
  EXPECT_TRUE(producer.size() == 0);
  EXPECT_EQ(peer.getPeriodicQueueSize(), 1);
  EXPECT_TRUE(peer.isTimerActive());

  // Advance time to 50ms deadline without any writes: should NOT notify
  currentTime = currentTime + Milliseconds(50);
  timeOverride.update(currentTime);
  peer.handleTimerExpired();
  EXPECT_EQ(notifyCount, 0);

  // Now push data into the producer: advances writesSinceLastNotify
  EXPECT_TRUE(producer.push(42).ok());

  // Advance time to next 50ms deadline after writes: SHOULD notify
  currentTime = currentTime + Milliseconds(50);
  timeOverride.update(currentTime);
  peer.handleTimerExpired();
  EXPECT_EQ(notifyCount, 1);

  // Subsequent timer expiration without new writes: should NOT notify again
  currentTime = currentTime + Milliseconds(50);
  timeOverride.update(currentTime);
  peer.handleTimerExpired();
  EXPECT_EQ(notifyCount, 1);

  // Push more data and advance time: SHOULD notify again
  EXPECT_TRUE(producer.push(100).ok());
  currentTime = currentTime + Milliseconds(50);
  timeOverride.update(currentTime);
  peer.handleTimerExpired();
  EXPECT_EQ(notifyCount, 2);
}

TEST_F(DataFlowNotifierTest, MultiConsumerPriorityOrderingAndRescheduling) {
  Nanoseconds currentTime = Milliseconds(1000);
  SystemTimeOverride timeOverride(currentTime);
  DataFlowNotifierPeer peer(mNotifier);

  uint32_t notifyCount1 = 0;
  LocalNotifyArgs notifyArgs1 = makeNotifyArgs(notifyCount1);

  uint32_t notifyCount2 = 0;
  LocalNotifyArgs notifyArgs2 = makeNotifyArgs(notifyCount2);

  auto producer = createProducer();
  auto consumer1 = addAndConnectPeriodicConsumer(producer, /*endpointId=*/1,
                                                 /*periodMs=*/100, notifyArgs1);
  auto consumer2 = addAndConnectPeriodicConsumer(producer, /*endpointId=*/2,
                                                 /*periodMs=*/20, notifyArgs2);

  // Write initial data to activate consumers and initialize periodic timers
  EXPECT_TRUE(producer.push(1).ok());

  EXPECT_EQ(peer.getPeriodicQueueSize(), 2);
  EXPECT_TRUE(peer.isTimerActive());

  // Advance to 20ms: Consumer 2 expires and notifies; Consumer 1 has not
  // reached 100ms
  currentTime = currentTime + Milliseconds(20);
  timeOverride.update(currentTime);
  peer.handleTimerExpired();
  EXPECT_EQ(notifyCount1, 0);
  EXPECT_EQ(notifyCount2, 1);

  // Write data again
  EXPECT_TRUE(producer.push(2).ok());

  // Advance another 20ms (total +40ms): Consumer 2 notifies again
  currentTime = currentTime + Milliseconds(20);
  timeOverride.update(currentTime);
  peer.handleTimerExpired();
  EXPECT_EQ(notifyCount1, 0);
  EXPECT_EQ(notifyCount2, 2);

  // Advance to 100ms (total +60ms more): Consumer 1 (100ms) and Consumer 2
  // (20ms) both notify
  EXPECT_TRUE(producer.push(3).ok());
  currentTime = currentTime + Milliseconds(60);
  timeOverride.update(currentTime);
  peer.handleTimerExpired();
  EXPECT_EQ(notifyCount1, 1);
  EXPECT_EQ(notifyCount2, 3);
}

TEST_F(DataFlowNotifierTest, AlignsDeadlinesForSamePeriodConsumers) {
  Nanoseconds currentTime = Milliseconds(1000);
  SystemTimeOverride timeOverride(currentTime);
  DataFlowNotifierPeer peer(mNotifier);

  uint32_t notifyCount1 = 0;
  LocalNotifyArgs notifyArgs1 = makeNotifyArgs(notifyCount1);

  uint32_t notifyCount2 = 0;
  LocalNotifyArgs notifyArgs2 = makeNotifyArgs(notifyCount2);

  auto producer = createProducer();

  // Consumer 1 registered at t=1000ms with period 100ms (deadline t=1100ms)
  auto consumer1 = addAndConnectPeriodicConsumer(producer, /*endpointId=*/1,
                                                 /*periodMs=*/100, notifyArgs1);
  // Push data to activate Consumer 1
  EXPECT_TRUE(producer.push(1).ok());
  EXPECT_EQ(peer.getPeriodicQueueSize(), 1);

  // Advance time to t=1030ms before registering Consumer 2
  currentTime = currentTime + Milliseconds(30);
  timeOverride.update(currentTime);

  // Consumer 2 registered at t=1030ms with SAME period 100ms.
  auto consumer2 = addAndConnectPeriodicConsumer(producer, /*endpointId=*/2,
                                                 /*periodMs=*/100, notifyArgs2);
  // Push data to activate Consumer 2.
  // Because period is the same, Consumer 2's deadline is aligned with Consumer
  // 1's deadline (t=1100ms) instead of setting a new deadline at t=1130ms.
  EXPECT_TRUE(producer.push(2).ok());
  EXPECT_EQ(peer.getPeriodicQueueSize(), 2);

  // Advance time by another 40ms to t=1070ms and check timer expiration.
  // Neither consumer should be notified yet since deadline is t=1100ms.
  currentTime = currentTime + Milliseconds(40);
  timeOverride.update(currentTime);
  peer.handleTimerExpired();
  EXPECT_EQ(notifyCount1, 0);
  EXPECT_EQ(notifyCount2, 0);

  // Advance time to t=1100ms (the aligned deadline for both consumers).
  // BOTH consumers should be notified simultaneously at t=1100ms.
  currentTime = currentTime + Milliseconds(30);
  timeOverride.update(currentTime);
  peer.handleTimerExpired();
  EXPECT_EQ(notifyCount1, 1);
  EXPECT_EQ(notifyCount2, 1);
}

}  // namespace
}  // namespace chre

#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED

