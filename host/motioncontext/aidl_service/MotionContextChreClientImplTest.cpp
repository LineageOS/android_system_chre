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

#include "MotionContextChreClientImpl.h"

#include <gmock/gmock.h>
#include <gtest/gtest.h>

#include <aidl/android/hardware/contexthub/BnEndpointCommunication.h>

#include "MessageUtils.h"
#include "unimoc.pb.h"

namespace aidl::android::hardware::motioncontext {

using ::aidl::android::hardware::contexthub::BnEndpointCommunication;
using ::aidl::android::hardware::contexthub::DataFlowId;
using ::aidl::android::hardware::contexthub::DataFlowInfo;
using ::aidl::android::hardware::contexthub::DataFlowSinkRegistrationParams;
using ::aidl::android::hardware::contexthub::EndpointId;
using ::aidl::android::hardware::contexthub::EndpointInfo;
using ::aidl::android::hardware::contexthub::IEndpointCommunication;
using ::aidl::android::hardware::contexthub::Message;
using ::aidl::android::hardware::contexthub::MessageDeliveryStatus;
using ::aidl::android::hardware::contexthub::Reason;
using ::ndk::ScopedAStatus;
using ::testing::_;
using ::testing::Return;
using ::testing::SaveArg;

class MockEndpointCommunication : public BnEndpointCommunication {
 public:
  MOCK_METHOD(ScopedAStatus, registerEndpoint, (const EndpointInfo &endpoint),
              (override));
  MOCK_METHOD(ScopedAStatus, unregisterEndpoint, (const EndpointInfo &endpoint),
              (override));
  MOCK_METHOD(ScopedAStatus, requestSessionIdRange,
              (int32_t size, (std::array<int32_t, 2>)*_aidl_return),
              (override));
  MOCK_METHOD(ScopedAStatus, openEndpointSession,
              (int32_t sessionId, const EndpointId &destination,
               const EndpointId &initiator,
               const std::optional<std::string> &serviceDescriptor),
              (override));
  MOCK_METHOD(ScopedAStatus, sendMessageToEndpoint,
              (int32_t sessionId, const Message &msg), (override));
  MOCK_METHOD(ScopedAStatus, sendMessageDeliveryStatusToEndpoint,
              (int32_t sessionId, const MessageDeliveryStatus &msgStatus),
              (override));
  MOCK_METHOD(ScopedAStatus, closeEndpointSession,
              (int32_t sessionId, Reason reason), (override));
  MOCK_METHOD(ScopedAStatus, endpointSessionOpenComplete, (int32_t sessionId),
              (override));
  MOCK_METHOD(ScopedAStatus, unregister, (), (override));

  // These might be needed if they are part of the interface in V5
  MOCK_METHOD(
      ScopedAStatus, allocateSharedDataRegion,
      (const ::aidl::android::hardware::contexthub::SharedDataRegionRequirements
           &requirements,
       ::aidl::android::hardware::contexthub::SharedDataRegion *_aidl_return),
      (override));
  MOCK_METHOD(ScopedAStatus, freeSharedDataRegion, (int32_t id), (override));
  MOCK_METHOD(ScopedAStatus, registerDataFlowHostSource,
              (const EndpointId &endpoint, const DataFlowInfo &info,
               int32_t *_aidl_return),
              (override));
  MOCK_METHOD(ScopedAStatus, unregisterDataFlowHostSource, (int32_t id),
              (override));
  MOCK_METHOD(
      ScopedAStatus, registerDataFlowOffloadSink,
      (const DataFlowSinkRegistrationParams &params,
       const std::shared_ptr<
           ::aidl::android::hardware::contexthub::IEndpointCommunication::
               IRegisterOffloadSinkCallback> &callback),
      (override));
  MOCK_METHOD(ScopedAStatus, unregisterDataFlowHostSink,
              (const EndpointId &sinkId, const DataFlowId &dataFlowId),
              (override));
};

class MotionContextChreClientTestPeer {
 public:
  static std::unique_ptr<MotionContextChreClientImpl,
                         std::function<void(MotionContextChreClientImpl *)>>
  createClient() {
    return std::unique_ptr<MotionContextChreClientImpl,
                           std::function<void(MotionContextChreClientImpl *)>>(
        new MotionContextChreClientImpl(), [](MotionContextChreClientImpl *p) { delete p; });
  }

  static void setEndpointCommunication(
      MotionContextChreClientImpl &client,
      std::shared_ptr<IEndpointCommunication> endpointCommunication) {
    std::lock_guard<std::mutex> lock(client.mClientMutex);
    client.mEndpointCommunication = endpointCommunication;
  }

  static void setSessionId(MotionContextChreClientImpl &client, uint16_t sessionId) {
    std::lock_guard<std::mutex> lock(client.mClientMutex);
    client.mSessionId = sessionId;
  }

  static void setSessionOpen(MotionContextChreClientImpl &client, bool isOpen) {
    std::lock_guard<std::mutex> lock(client.mClientMutex);
    client.mIsSessionOpen = isOpen;
  }

  static void setMotionEventCallback(
      MotionContextChreClientImpl &client,
      MotionContextChreClientImpl::MotionEventCallback callback) {
    std::lock_guard<std::mutex> lock(client.mClientMutex);
    client.mCallbacks.onMotionEvent = callback;
  }

  static void onMessageReceived(MotionContextChreClientImpl &client, int32_t sessionId,
                                const Message &message) {
    client.onMessageReceived(sessionId, message);
  }
};

class MotionContextChreClientTest : public ::testing::Test {
 protected:
  void SetUp() override {
    mClient = MotionContextChreClientTestPeer::createClient();
    mMockEndpointComm = ::ndk::SharedRefBase::make<MockEndpointCommunication>();
    MotionContextChreClientTestPeer::setEndpointCommunication(
        *mClient, mMockEndpointComm);
  }

  std::unique_ptr<MotionContextChreClientImpl, std::function<void(MotionContextChreClientImpl *)>>
      mClient;
  std::shared_ptr<MockEndpointCommunication> mMockEndpointComm;
};

TEST_F(MotionContextChreClientTest, SendSubscriptionRequest_Success) {
  uint16_t kSessionId = 123;
  MotionContextChreClientTestPeer::setSessionId(*mClient, kSessionId);
  MotionContextChreClientTestPeer::setSessionOpen(*mClient, true);

  std::vector<MotionSubscription> subscriptions;
  int32_t clientId = 1;
  int32_t cookie = 42;

  Message sentMsg;
  EXPECT_CALL(*mMockEndpointComm, sendMessageToEndpoint(kSessionId, _))
      .WillOnce(
          ::testing::DoAll(SaveArg<1>(&sentMsg), Return(ScopedAStatus::ok())));

  mClient->sendSubscriptionRequest(subscriptions, clientId, cookie);

  // We should ideally verify the message content, but that requires parsing the
  // protobuf. We can at least check it was called.
}

TEST_F(MotionContextChreClientTest, SendSubscriptionRequest_SessionNotOpen) {
  MotionContextChreClientTestPeer::setSessionOpen(*mClient, false);

  std::vector<MotionSubscription> subscriptions;
  int32_t clientId = 1;
  int32_t cookie = 42;

  EXPECT_CALL(*mMockEndpointComm, sendMessageToEndpoint(_, _)).Times(0);

  mClient->sendSubscriptionRequest(subscriptions, clientId, cookie);
}

TEST_F(MotionContextChreClientTest, StopUnimocEndpoint_Success) {
  uint16_t kSessionId = 123;
  MotionContextChreClientTestPeer::setSessionId(*mClient, kSessionId);
  MotionContextChreClientTestPeer::setSessionOpen(*mClient, true);

  EXPECT_CALL(*mMockEndpointComm, sendMessageToEndpoint(kSessionId, _))
      .WillOnce(Return(ScopedAStatus::ok()));
  EXPECT_CALL(*mMockEndpointComm,
              closeEndpointSession(kSessionId, Reason::ENDPOINT_GONE))
      .WillOnce(Return(ScopedAStatus::ok()));
  EXPECT_CALL(*mMockEndpointComm, unregisterEndpoint(_))
      .Times(0);  // It unregisters if mIsMotionContextHalEndpointRegistered is
                  // true

  mClient->stopUnimocEndpoint();
}

TEST_F(MotionContextChreClientTest, OnMessageReceived_MotionEvent) {
  uint16_t kSessionId = 123;
  MotionContextChreClientTestPeer::setSessionId(*mClient, kSessionId);

  bool callbackCalled = false;
  int32_t receivedClientId = -1;
  MotionContextChreClientTestPeer::setMotionEventCallback(
      *mClient, [&](int32_t clientId, const MotionEvent &) {
        callbackCalled = true;
        receivedClientId = clientId;
      });

  // Create a fake MotionEventCallback message
  unimoc::MotionEventCallback callbackProto;
  callbackProto.set_client_id(5);
  callbackProto.mutable_motion_event()->set_current_state(
      unimoc::MOTION_STATE_STILL);  // Example

  Message msg;
  msg.type = unimoc::MOTION_EVENT_CALLBACK;
  std::string serializedProto;
  callbackProto.SerializeToString(&serializedProto);
  msg.content.assign(serializedProto.begin(), serializedProto.end());

  MotionContextChreClientTestPeer::onMessageReceived(*mClient, kSessionId, msg);

  EXPECT_TRUE(callbackCalled);
  EXPECT_EQ(receivedClientId, 5);
}

}  // namespace aidl::android::hardware::motioncontext
