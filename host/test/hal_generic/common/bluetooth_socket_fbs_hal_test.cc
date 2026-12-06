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

#include "bluetooth_socket_fbs_hal.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <chrono>
#include <future>
#include <thread>

#include "chre/platform/shared/host_protocol_common.h"
#include "chre_host/generated/host_messages_generated.h"
#include "flatbuffers/flatbuffers.h"

namespace aidl::android::hardware::bluetooth::socket::impl {

using ::testing::_;
using ::testing::NiceMock;
using ::testing::Return;

namespace {

constexpr uint32_t kLeNumberOfSupportedSockets = 5;
constexpr uint32_t kLeMtu = 512;
constexpr uint32_t kRfcommNumberOfSupportedSockets = 3;
constexpr uint32_t kRfcommMaxFrameSize = 1024;
constexpr std::chrono::milliseconds kWaitDuration =
    std::chrono::milliseconds(50);
constexpr std::chrono::seconds kTestTimeout = std::chrono::seconds(1);

}  // namespace

class MockBluetoothSocketOffloadLink : public BluetoothSocketOffloadLink {
 public:
  MOCK_METHOD(bool, initOffloadLink, (), (override));
  MOCK_METHOD(bool, sendMessageToOffloadStack, (void *data, size_t size),
              (override));
  MOCK_METHOD(void, setBluetoothSocketCallback,
              (BluetoothSocketOffloadLinkCallback * callback), (override));

  void setCallback(BluetoothSocketOffloadLinkCallback *callback) {
    mCallback = callback;
  }

  BluetoothSocketOffloadLinkCallback *getCallback() {
    return mCallback;
  }

 private:
  BluetoothSocketOffloadLinkCallback *mCallback = nullptr;
};

/**
 * A testable subclass of BluetoothSocketFbsHal.
 */
class TestableBluetoothSocketFbsHal : public BluetoothSocketFbsHal {
 public:
  using BluetoothSocketFbsHal::BluetoothSocketFbsHal;
};

class BluetoothSocketFbsHalTest : public ::testing::Test {
 protected:
  void SetUp() override {
    mMockLink = std::make_shared<NiceMock<MockBluetoothSocketOffloadLink>>();
    ON_CALL(*mMockLink, setBluetoothSocketCallback(_))
        .WillByDefault([this](BluetoothSocketOffloadLinkCallback *callback) {
          mMockLink->setCallback(callback);
        });

    mHal = ndk::SharedRefBase::make<TestableBluetoothSocketFbsHal>(
        mMockLink,
        /* timeQuotaToGetSocketCapabilities= */ std::chrono::milliseconds(500),
        /* retryAttemptTimeout= */ std::chrono::milliseconds(100));
  }

  void TearDown() override {
    for (auto &t : mBackgroundThreads) {
      if (t.joinable()) {
        t.join();
      }
    }
  }

  std::shared_ptr<MockBluetoothSocketOffloadLink> mMockLink;
  std::shared_ptr<BluetoothSocketFbsHal> mHal;
  std::vector<std::thread> mBackgroundThreads;

  void sendCapabilitiesResponse(
      BluetoothSocketOffloadLinkCallback *callback,
      uint32_t leNumberOfSupportedSockets = kLeNumberOfSupportedSockets,
      uint32_t leMtu = kLeMtu,
      uint32_t rfcommNumberOfSupportedSockets = kRfcommNumberOfSupportedSockets,
      uint32_t rfcommMaxFrameSize = kRfcommMaxFrameSize) {
    flatbuffers::FlatBufferBuilder builder(128);
    auto leCocCapabilities = ::chre::fbs::CreateBtSocketLeCocCapabilities(
        builder, leNumberOfSupportedSockets, leMtu);
    auto rfcommCapabilities = ::chre::fbs::CreateBtSocketRfcommCapabilities(
        builder, rfcommNumberOfSupportedSockets, rfcommMaxFrameSize);
    auto response = ::chre::fbs::CreateBtSocketCapabilitiesResponse(
        builder, leCocCapabilities, rfcommCapabilities);

    ::chre::HostProtocolCommon::finalize(
        builder, ::chre::fbs::ChreMessage::BtSocketCapabilitiesResponse,
        response.Union());

    callback->handleMessageFromOffloadStack(builder.GetBufferPointer(),
                                            builder.GetSize());
  }

  void verifyCapabilities(const SocketCapabilities &caps,
                          uint32_t leNum = kLeNumberOfSupportedSockets,
                          uint32_t leMtu = kLeMtu,
                          uint32_t rfcommNum = kRfcommNumberOfSupportedSockets,
                          uint32_t rfcommMaxFrame = kRfcommMaxFrameSize) {
    EXPECT_EQ(caps.leCocCapabilities.numberOfSupportedSockets, leNum);
    EXPECT_EQ(caps.leCocCapabilities.mtu, leMtu);
    EXPECT_EQ(caps.rfcommCapabilities.numberOfSupportedSockets, rfcommNum);
    EXPECT_EQ(caps.rfcommCapabilities.maxFrameSize, rfcommMaxFrame);
  }
};

/**
 * Verifies that the HAL always attempts to query the offload stack, even if
 * a cached value exists.
 */
TEST_F(BluetoothSocketFbsHalTest,
       GetSocketCapabilitiesAlwaysQueriesOffloadStack) {
  SocketCapabilities capabilities1, capabilities2;

  // Expect exactly 2 calls to sendMessageToOffloadStack.
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .Times(2)
      .WillRepeatedly([this](void * /*data*/, size_t /*size*/) {
        // Asynchronously send the response to avoid deadlocks.
        mBackgroundThreads.emplace_back(
            [this]() { sendCapabilitiesResponse(mMockLink->getCallback()); });
        return true;
      });

  // First call should trigger a message and wait for the response.
  ASSERT_TRUE(mHal->getSocketCapabilities(&capabilities1).isOk());
  verifyCapabilities(capabilities1);

  // Second call should also trigger a message.
  ASSERT_TRUE(mHal->getSocketCapabilities(&capabilities2).isOk());
  verifyCapabilities(capabilities2);
}

/**
 * Verifies that the HAL falls back to the cached value if the query to the
 * offload stack fails.
 */
TEST_F(BluetoothSocketFbsHalTest, GetSocketCapabilitiesFallbackToCache) {
  SocketCapabilities capabilities1, capabilities2;

  // 1. Successfully fetch once to populate the cache.
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillOnce([this](void * /*data*/, size_t /*size*/) {
        mBackgroundThreads.emplace_back([this]() {
          sendCapabilitiesResponse(mMockLink->getCallback(),
                                   /* leNumberOfSupportedSockets = */ 10);
        });
        return true;
      });

  ASSERT_TRUE(mHal->getSocketCapabilities(&capabilities1).isOk());
  verifyCapabilities(capabilities1, /* leNum = */ 10);

  // 2. Second call: Simulate a failure in sendMessageToOffloadStack.
  // It will retry several times until the absolute deadline (1s) is reached.
  // It should then fall back to the cached value (10).
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillRepeatedly(Return(false));

  ASSERT_TRUE(mHal->getSocketCapabilities(&capabilities2).isOk());
  verifyCapabilities(capabilities2, /* leNum = */ 10);
}

/**
 * Verifies that if the offload link is down, the HAL blocks and waits
 * for it to come back up before sending the request.
 */
TEST_F(BluetoothSocketFbsHalTest, GetSocketCapabilitiesWaitLinkReconnect) {
  // Simulate link disconnection.
  mHal->onOffloadLinkDisconnected();

  std::promise<void> threadStarted;
  auto futureStarted = threadStarted.get_future();

  // Call getSocketCapabilities in a background thread as it's expected to
  // block.
  auto futureResult = std::async(std::launch::async, [this, &threadStarted]() {
    SocketCapabilities caps;
    threadStarted.set_value();
    auto status = mHal->getSocketCapabilities(&caps);
    if (status.isOk()) {
      verifyCapabilities(caps);
    }
    return status;
  });

  // Wait for the background thread to start and hit the wait condition.
  ASSERT_EQ(futureStarted.wait_for(kTestTimeout), std::future_status::ready);
  std::this_thread::sleep_for(kWaitDuration);

  // Expect that when the link is reconnected, a message is sent.
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillOnce([this](void * /*data*/, size_t /*size*/) {
        mBackgroundThreads.emplace_back(
            [this]() { sendCapabilitiesResponse(mMockLink->getCallback()); });
        return true;
      });

  // Reconnect the link, which should unblock the waiting thread.
  mHal->onOffloadLinkReconnected();

  // Verify the background thread successfully completed.
  ASSERT_TRUE(futureResult.get().isOk());
}

/**
 * Verifies that if multiple clients call getSocketCapabilities simultaneously
 * while the cache is empty, only one message is sent to the offload stack.
 */
TEST_F(BluetoothSocketFbsHalTest, GetSocketCapabilitiesConcurrentRequests) {
  const int kNumThreads = 5;
  std::vector<std::future<ndk::ScopedAStatus>> futures;

  // Configure the mock to expect exactly 1 call and delay the response to
  // ensure a wide "flight window" for concurrent requests.
  // Using 50ms delay to ensure it completes before the 100ms retry timeout.
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillOnce([this](void * /*data*/, size_t /*size*/) {
        mBackgroundThreads.emplace_back([this]() {
          std::this_thread::sleep_for(std::chrono::milliseconds(50));
          sendCapabilitiesResponse(mMockLink->getCallback());
        });
        return true;
      });

  // Spawn multiple threads to call getSocketCapabilities simultaneously.
  for (int i = 0; i < kNumThreads; ++i) {
    futures.push_back(std::async(std::launch::async, [this]() {
      SocketCapabilities caps;
      auto status = mHal->getSocketCapabilities(&caps);
      if (status.isOk()) {
        verifyCapabilities(caps);
      }
      return status;
    }));
  }

  // Verify that all threads received the same successful result.
  for (auto &f : futures) {
    ASSERT_TRUE(f.get().isOk());
  }
}

/**
 * Verifies that the HAL returns an error if the offload link
 * never becomes available within the timeout period.
 */
TEST_F(BluetoothSocketFbsHalTest, GetSocketCapabilitiesLinkTimeout) {
  mHal->onOffloadLinkDisconnected();

  SocketCapabilities caps;
  // This will block for the hardcoded 1-second timeout (overridden in SetUp).
  auto status = mHal->getSocketCapabilities(&caps);
  EXPECT_FALSE(status.isOk());
}

/**
 * Verifies that the HAL returns an error if the offload stack
 * fails to respond within the timeout, and that it can recover later or fall
 * back to cache.
 */
TEST_F(BluetoothSocketFbsHalTest, GetSocketCapabilitiesResponseTimeout) {
  SocketCapabilities caps;

  // 1. First, populate the cache.
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillOnce([this](void * /*data*/, size_t /*size*/) {
        mBackgroundThreads.emplace_back([this]() {
          sendCapabilitiesResponse(mMockLink->getCallback(),
                                   /* leNumberOfSupportedSockets = */ 20);
        });
        return true;
      });
  ASSERT_TRUE(mHal->getSocketCapabilities(&caps).isOk());
  verifyCapabilities(caps, /* leNum = */ 20);

  // 2. Second call: Configure the mock to return true but never send a response
  // back. It should fall back to the cached value (20).
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillRepeatedly(Return(true));

  // This will block for the response timeout.
  auto status = mHal->getSocketCapabilities(&caps);
  ASSERT_TRUE(status.isOk());
  verifyCapabilities(caps, /* leNum = */ 20);
}

/**
 * Verifies that if Thread A sends a request but it times out, a concurrent
 * Thread B waiting in line will correctly wake up, see the failure, and attempt
 * its own query to the offload stack.
 */
TEST_F(BluetoothSocketFbsHalTest,
       GetSocketCapabilitiesConcurrentRequestFailureRetry) {
  // 1. Spawn Thread A.
  // It will send the request and wait 100ms for the response.
  // We simulate a timeout by not responding.
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillOnce(Return(true))  // First attempt (Thread A) times out
      .WillOnce([this](void * /*data*/, size_t /*size*/) {
        // Second attempt (either A retrying or B taking over) succeeds.
        mBackgroundThreads.emplace_back(
            [this]() { sendCapabilitiesResponse(mMockLink->getCallback()); });
        return true;
      });

  auto futureA = std::async(std::launch::async, [this]() {
    SocketCapabilities caps;
    auto status = mHal->getSocketCapabilities(&caps);
    if (status.isOk()) {
      verifyCapabilities(caps);
    }
    return status;
  });

  // Small delay to ensure Thread A is in-flight.
  std::this_thread::sleep_for(std::chrono::milliseconds(50));

  // 2. Spawn Thread B.
  // It will wait on the condition variable.
  auto futureB = std::async(std::launch::async, [this]() {
    SocketCapabilities caps;
    auto status = mHal->getSocketCapabilities(&caps);
    if (status.isOk()) {
      verifyCapabilities(caps);
    }
    return status;
  });

  // Verify both succeeded eventually.
  ASSERT_TRUE(futureA.get().isOk());
  ASSERT_TRUE(futureB.get().isOk());
}

/**
 * Verifies that the generation counter successfully prevents the HAL from
 * returning an old cache when a concurrent thread fails its query.
 */
TEST_F(BluetoothSocketFbsHalTest, GetSocketCapabilitiesStaleCacheIgnored) {
  SocketCapabilities caps;

  // 1. Successfully fetch once to populate the cache (e.g. 5 sockets).
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillOnce([this](void * /*data*/, size_t /*size*/) {
        mBackgroundThreads.emplace_back([this]() {
          sendCapabilitiesResponse(mMockLink->getCallback(),
                                   /* leNumberOfSupportedSockets = */ 5);
        });
        return true;
      });
  ASSERT_TRUE(mHal->getSocketCapabilities(&caps).isOk());
  verifyCapabilities(caps, /* leNum = */ 5);

  // 2. Configure mock to fail immediate send for some attempts, then
  // succeed with new data (10 sockets).
  // Use a shared atomic to trigger the success after a few failures.
  auto callCount = std::make_shared<std::atomic<int>>(0);
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillRepeatedly([this, callCount](void * /*data*/, size_t /*size*/) {
        if (++(*callCount) < 3) {
          return false;
        }
        mBackgroundThreads.emplace_back([this]() {
          sendCapabilitiesResponse(mMockLink->getCallback(),
                                   /* leNumberOfSupportedSockets = */ 10);
        });
        return true;
      });

  // 3. Spawn 3 concurrent threads.
  std::vector<std::future<ndk::ScopedAStatus>> futures;
  for (int i = 0; i < 3; ++i) {
    futures.push_back(std::async(std::launch::async, [this]() {
      SocketCapabilities results;
      auto status = mHal->getSocketCapabilities(&results);
      if (status.isOk()) {
        verifyCapabilities(results, /* leNum = */ 10);
      }
      return status;
    }));
  }

  // 4. All should eventually return the NEW data (10), proving the old cache
  // was ignored during the transient failures.
  for (auto &f : futures) {
    ASSERT_TRUE(f.get().isOk());
  }
}

/**
 * Verifies that if the retry loop burns through the entire absolute timeout,
 * it breaks the loop and executes the final fallback logic (returning cache).
 */
TEST_F(BluetoothSocketFbsHalTest,
       GetSocketCapabilitiesAbsoluteDeadlineExhausted) {
  SocketCapabilities caps;

  // 1. Populate the cache first.
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillOnce([this](void * /*data*/, size_t /*size*/) {
        mBackgroundThreads.emplace_back([this]() {
          sendCapabilitiesResponse(mMockLink->getCallback(),
                                   /* leNumberOfSupportedSockets = */ 5);
        });
        return true;
      });
  ASSERT_TRUE(mHal->getSocketCapabilities(&caps).isOk());
  verifyCapabilities(caps, /* leNum = */ 5);

  // 2. Configure mock to always fail sendMessageToOffloadStack.
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillRepeatedly(Return(false));

  // 3. Call getSocketCapabilities(). It should retry for ~500ms then return
  // cache.
  ASSERT_TRUE(mHal->getSocketCapabilities(&caps).isOk());
  verifyCapabilities(caps, /* leNum = */ 5);
}

/**
 * Verifies that the HAL returns an error if the absolute deadline is reached
 * and the cache is empty.
 */
TEST_F(BluetoothSocketFbsHalTest,
       GetSocketCapabilitiesReturnsErrorOnAbsoluteDeadlineWithoutCache) {
  // Configure mock to always fail.
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillRepeatedly(Return(false));

  SocketCapabilities caps;
  auto status = mHal->getSocketCapabilities(&caps);
  EXPECT_FALSE(status.isOk());
}

/**
 * Verifies that the HAL correctly falls back to the cached value if the offload
 * link is down and the absolute deadline is reached.
 */
TEST_F(BluetoothSocketFbsHalTest, GetSocketCapabilitiesLinkTimeoutWithCache) {
  SocketCapabilities caps;

  // 1. Populate the cache.
  EXPECT_CALL(*mMockLink, sendMessageToOffloadStack(_, _))
      .WillOnce([this](void * /*data*/, size_t /*size*/) {
        mBackgroundThreads.emplace_back([this]() {
          sendCapabilitiesResponse(mMockLink->getCallback(),
                                   /* leNumberOfSupportedSockets = */ 5);
        });
        return true;
      });
  ASSERT_TRUE(mHal->getSocketCapabilities(&caps).isOk());
  verifyCapabilities(caps, /* leNum = */ 5);

  // 2. Disconnect the link.
  mHal->onOffloadLinkDisconnected();

  // 3. Request capabilities. The link wait should time out after ~500ms and
  // correctly fall back to the cached value of 5 instead of returning an error.
  ASSERT_TRUE(mHal->getSocketCapabilities(&caps).isOk());
  verifyCapabilities(caps, /* leNum = */ 5);
}

}  // namespace aidl::android::hardware::bluetooth::socket::impl
