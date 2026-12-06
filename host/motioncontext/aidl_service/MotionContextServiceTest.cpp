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

#include "MotionContextService.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <aidl/android/hardware/motioncontext/BnMotionContextCallback.h>

namespace aidl::android::hardware::motioncontext {

using ::ndk::ScopedAStatus;
using ::testing::_;
using ::testing::Return;
using ::testing::SaveArg;

class MockMotionContextChreClient : public MotionContextChreClient {
 public:
  MOCK_METHOD(bool, startUnimocEndpoint, (), (override));
  MOCK_METHOD(void, stopUnimocEndpoint, (), (override));
  MOCK_METHOD(void, sendSubscriptionRequest,
              (const std::vector<MotionSubscription> &in_subscriptions,
               int32_t client_id, int32_t in_cookie),
              (override));
  MOCK_METHOD(void, setCallbacks, (Callbacks callbacks), (override));
};

class MockMotionContextCallback : public BnMotionContextCallback {
 public:
  MOCK_METHOD(ScopedAStatus, onMotionContextError,
              (ErrorCode errorCode, int32_t cookie), (override));
  MOCK_METHOD(ScopedAStatus, onMotionEvent, (const MotionEvent &motionEvent),
              (override));
};

class MotionContextTest : public ::testing::Test {
 protected:
  void SetUp() override {
    mMockChreClient = std::make_shared<MockMotionContextChreClient>();

    // Expect setCallbacks to be called during MotionContextService construction
    EXPECT_CALL(*mMockChreClient, setCallbacks(_))
        .WillOnce(SaveArg<0>(&mCapturedCallbacks));

    mService = ndk::SharedRefBase::make<MotionContextService>(mMockChreClient);
  }

  std::shared_ptr<MockMotionContextChreClient> mMockChreClient;
  std::shared_ptr<MotionContextService> mService;
  MotionContextChreClient::Callbacks mCapturedCallbacks;
};

TEST_F(MotionContextTest, RegisterClientSuccess) {
  auto mockCallback = ndk::SharedRefBase::make<MockMotionContextCallback>();
  std::shared_ptr<IMotionContextClient> client;

  ScopedAStatus status = mService->registerClient(mockCallback, &client);

  EXPECT_TRUE(status.isOk());
  EXPECT_NE(client, nullptr);
}

TEST_F(MotionContextTest, RegisterClientNullCallback) {
  std::shared_ptr<IMotionContextClient> client;

  ScopedAStatus status = mService->registerClient(nullptr, &client);

  EXPECT_FALSE(status.isOk());
  EXPECT_EQ(status.getExceptionCode(), EX_ILLEGAL_ARGUMENT);
}

TEST_F(MotionContextTest, SendSubscriptionRequestForwardsToChreClient) {
  auto mockCallback = ndk::SharedRefBase::make<MockMotionContextCallback>();
  std::shared_ptr<IMotionContextClient> client;
  mService->registerClient(mockCallback, &client);

  std::vector<MotionSubscription> subscriptions;
  int32_t cookie = 123;

  // Downcast to ClientHandler to get the assigned ID
  auto motionContextClient = std::static_pointer_cast<ClientHandler>(client);
  int32_t expectedClientId = motionContextClient->getClientId();

  EXPECT_CALL(*mMockChreClient, startUnimocEndpoint()).Times(1);
  EXPECT_CALL(*mMockChreClient,
              sendSubscriptionRequest(_, expectedClientId, cookie))
      .Times(1);

  // Trigger subscription request via the client proxy (or directly on service
  // for testing internal callbacks) In our refactored design,
  // MotionContextService implements ClientHandlerCallbacks
  mService->sendSubscriptionRequest(subscriptions, expectedClientId, cookie);
}

TEST_F(MotionContextTest, OnMotionEventForwardsToCorrectCallback) {
  auto mockCallback1 = ndk::SharedRefBase::make<MockMotionContextCallback>();
  auto mockCallback2 = ndk::SharedRefBase::make<MockMotionContextCallback>();

  std::shared_ptr<IMotionContextClient> client1;
  std::shared_ptr<IMotionContextClient> client2;

  mService->registerClient(mockCallback1, &client1);
  mService->registerClient(mockCallback2, &client2);

  // Downcast to get IDs
  auto motionContextClient1 = std::static_pointer_cast<ClientHandler>(client1);
  auto motionContextClient2 = std::static_pointer_cast<ClientHandler>(client2);
  int32_t clientId1 = motionContextClient1->getClientId();
  int32_t clientId2 = motionContextClient2->getClientId();

  MotionEvent event;
  event.sequenceNumber = 42;

  // Expect event to be delivered to client 1
  EXPECT_CALL(*mockCallback1, onMotionEvent(_)).Times(1);
  EXPECT_CALL(*mockCallback2, onMotionEvent(_)).Times(0);

  // Simulate event from CHRE for client 1
  mCapturedCallbacks.onMotionEvent(clientId1, event);

  // Expect event to be delivered to client 2
  EXPECT_CALL(*mockCallback1, onMotionEvent(_)).Times(0);
  EXPECT_CALL(*mockCallback2, onMotionEvent(_)).Times(1);

  // Simulate event from CHRE for client 2
  mCapturedCallbacks.onMotionEvent(clientId2, event);
}

TEST_F(MotionContextTest, OnMotionContextErrorForwardsToCorrectCallback) {
  auto mockCallback = ndk::SharedRefBase::make<MockMotionContextCallback>();
  std::shared_ptr<IMotionContextClient> client;
  mService->registerClient(mockCallback, &client);

  // Downcast to get ID
  auto motionContextClient = std::static_pointer_cast<ClientHandler>(client);
  int32_t clientId = motionContextClient->getClientId();

  ErrorCode error = ErrorCode::MOTION_SUBSCRIPTION_FAILED;
  int32_t cookie = 99;

  EXPECT_CALL(*mockCallback, onMotionContextError(error, cookie)).Times(1);

  // Simulate error from CHRE for client
  mCapturedCallbacks.onMotionContextError(clientId, error, cookie);
}

TEST_F(MotionContextTest, RemoveClientStopsForwarding) {
  auto mockCallback = ndk::SharedRefBase::make<MockMotionContextCallback>();
  std::shared_ptr<IMotionContextClient> client;
  mService->registerClient(mockCallback, &client);

  // Downcast to get ID
  auto motionContextClient = std::static_pointer_cast<ClientHandler>(client);
  int32_t clientId = motionContextClient->getClientId();

  mService->removeClient(clientId);

  MotionEvent event;
  // Expect NO event to be delivered
  EXPECT_CALL(*mockCallback, onMotionEvent(_)).Times(0);

  // Simulate event from CHRE for client
  mCapturedCallbacks.onMotionEvent(clientId, event);
}

}  // namespace aidl::android::hardware::motioncontext
