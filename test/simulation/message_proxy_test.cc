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

#include "gtest/gtest.h"
#include "gmock/gmock.h"
#include "test_base.h"
#include "chre/platform/memory.h"
#include "chre/util/message_proxy.h"
#include "chre/util/message_proxy_transport.h"
#include "chre/util/system/message_router.h"
#include "pw_allocator/libc_allocator.h"
#include "pw_containers/vector.h"
#include "pw_intrusive_ptr/intrusive_ptr.h"

#include <cstring>
#include <unordered_map>
#include <vector>
#include <string>
#include <future>

namespace chre {
namespace {

using ::chre::message::EndpointId;
using ::chre::message::EndpointInfo;
using ::chre::message::MessageHubId;
using ::chre::message::MessageHubInfo;
using ::chre::message::MessageRouter;
using ::chre::message::MessageRouterWithStorage;
using ::chre::message::ServiceInfo;
using ::chre::message::Session;
using ::chre::message::SessionId;
using ::testing::_;
using ::testing::Invoke;
using ::testing::NiceMock;
using ::testing::Return;

// Global constants for test configuration
constexpr MessageHubId kRemoteHubId = 2;
constexpr uint64_t kRemoteEndpointId = 201;
const char *kRemoteServiceDescriptor = "remote_service";

constexpr uint16_t kEventOpenSession = CHRE_EVENT_FIRST_USER_VALUE + 1;
constexpr uint16_t kEventSendMessage = CHRE_EVENT_FIRST_USER_VALUE + 2;

// A simple mock callback for MessageRouter to detect events.
class MockHubCallback : public MessageRouter::MessageHubCallbackV2 {
 public:
  MOCK_METHOD(bool, onMessageReceived,
              (pw::UniquePtr<std::byte[]> && data, uint32_t messageType,
               uint32_t messagePermissions, const Session &session,
               bool sentBySessionInitiator),
              (override));
  MOCK_METHOD(void, onSessionOpenRequest, (const Session &session), (override));
  MOCK_METHOD(void, onSessionOpened, (const Session &session), (override));
  MOCK_METHOD(void, onSessionClosed, (const Session &session, message::Reason reason),
              (override));
  MOCK_METHOD(void, forEachEndpoint,
              (const pw::Function<bool(const EndpointInfo &)> &function),
              (override));
  MOCK_METHOD(std::optional<EndpointInfo>, getEndpointInfo, (EndpointId endpointId),
              (override));
  MOCK_METHOD(std::optional<EndpointId>, getEndpointForService,
              (const char *serviceDescriptor), (override));
  MOCK_METHOD(bool, doesEndpointHaveService,
              (EndpointId endpointId, const char *serviceDescriptor),
              (override));
  MOCK_METHOD(void, forEachService,
              (const pw::Function<bool(const EndpointInfo &, const ServiceInfo &)>
                   &function),
              (override));
  MOCK_METHOD(void, onHubRegistered, (const MessageHubInfo &info), (override));
  MOCK_METHOD(void, onHubUnregistered, (MessageHubId hubId), (override));
  MOCK_METHOD(void, onEndpointRegistered, (MessageHubId messageHubId, EndpointId endpointId),
              (override));
  MOCK_METHOD(void, onEndpointUnregistered, (MessageHubId messageHubId, EndpointId endpointId),
              (override));
  MOCK_METHOD(void, onRegisterDataFlowSink,
              (message::DataFlowSinkRegistration && registration), (override));
  MOCK_METHOD(void, onDataFlowSinkUnregistered,
              (const message::DataFlowSinkUnregistration & unregistration),
              (override));
  MOCK_METHOD(void, onDataFlowStopped,
              (const message::DataFlowStopped & stopped), (override));
  MOCK_METHOD(void, onDataFlowAlert, (const message::DataFlowAlert & alert),
              (override));

  void pw_recycle() override {
    delete this;
  }
};

class LoopbackTransport : public MessageProxyTransport {
 public:
  LoopbackTransport() = default;

  void setPeer(MessageProxy *peer) {
    mPeer = peer;
  }

  void expectMessage(bool shouldReply = false) {
    std::lock_guard<std::mutex> lock(mMutex);
    mReceivedMessage.reset();
    mShouldReply = shouldReply;
  }

  std::optional<std::string> waitForMessage(
      std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
    std::unique_lock<std::mutex> lock(mMutex);
    if (mCv.wait_for(lock, timeout, [this]() { return mReceivedMessage.has_value(); })) {
      return mReceivedMessage;
    }
    return std::nullopt;
  }

  bool sendMessage(MessageHubId /*destHubId*/, uint16_t sessionId, const void *data,
                   size_t size, uint32_t /*messageType*/,
                   uint32_t /*permissions*/) override {
    if (mPeer == nullptr) return false;

    {
      std::lock_guard<std::mutex> lock(mMutex);
      mReceivedMessage = std::string(static_cast<const char *>(data), size);
      mCv.notify_all();
    }

    if (mShouldReply) {
      std::string replyMsg = "Hello from remote";
      size_t outSize = 0;
      auto buffer = serializeDataMessage(mAllocator, kRemoteHubId, CHRE_PLATFORM_ID,
                                         sessionId, replyMsg.data(), replyMsg.size(), outSize);
      if (buffer != nullptr) {
        deserializeAndInject(mPeer, buffer.get(), outSize);
      }
    }
    return true;
  }

  void onHubRegistered(const MessageHubInfo &/*info*/) override {}
  void onHubUnregistered(MessageHubId /*hubId*/) override {}
  void onEndpointRegistered(MessageHubId /*hubId*/,
                            const EndpointInfo &/*info*/) override {}
  void onEndpointUnregistered(MessageHubId /*hubId*/,
                              EndpointId /*endpointId*/) override {}
  void onEndpointService(MessageHubId /*hubId*/,
                         EndpointId /*endpointId*/,
                         const ServiceInfo &/*service*/) override {}
  void onEndpointReady(MessageHubId /*hubId*/,
                       EndpointId /*endpointId*/) override {}

  void onSessionOpenRequest(MessageHubId /*destHubId*/,
                            const Session &session) override {
    if (mPeer == nullptr) return;
    size_t outSize = 0;
    auto buffer = serializeSessionOpened(mAllocator, kRemoteHubId, CHRE_PLATFORM_ID,
                                         session.sessionId, outSize);
    if (buffer != nullptr) {
      deserializeAndInject(mPeer, buffer.get(), outSize);
    }
  }

  void onSessionOpened(MessageHubId /*destHubId*/, SessionId /*sessionId*/) override {}

  void onSessionClosed(MessageHubId /*destHubId*/, SessionId /*sessionId*/,
                       message::Reason reason) override {
    std::lock_guard<std::mutex> lock(mMutex);
    mClosedReason = reason;
    mCv.notify_all();
  }

  void expectSessionClosed() {
    std::lock_guard<std::mutex> lock(mMutex);
    mClosedReason.reset();
  }

  std::optional<message::Reason> waitForSessionClosed(
      std::chrono::milliseconds timeout = std::chrono::seconds(5)) {
    std::unique_lock<std::mutex> lock(mMutex);
    if (mCv.wait_for(lock, timeout, [this]() { return mClosedReason.has_value(); })) {
      return mClosedReason;
    }
    return std::nullopt;
  }

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
  void onRegisterDataFlowSink(
      MessageHubId /* hubId */,
      message::DataFlowSinkRegistration && /* registration */) override {}
  void onDataFlowSinkUnregistered(
      MessageHubId /* hubId */,
      const message::DataFlowSinkUnregistration & /* unregistration */) override {}
  void onDataFlowStopped(MessageHubId /* hubId */,
                         const message::DataFlowStopped & /* stopped */) override {}
  void onDataFlowAlert(MessageHubId /* hubId */,
                       const message::DataFlowAlert & /* alert */) override {}
#endif

  PeerRole getPeerRole() const override {
    return PeerRole::Secondary;
  }

 private:
  MessageProxy *mPeer = nullptr;
  pw::allocator::LibCAllocator mAllocator;
  std::mutex mMutex;
  std::condition_variable mCv;
  std::optional<std::string> mReceivedMessage;
  std::optional<message::Reason> mClosedReason;
  bool mShouldReply = false;
};

// Nanoapp ID for the test
constexpr uint64_t kLocalNanoappId = 0x1122334455667788;

class LocalTestNanoapp : public TestNanoapp {
 public:
  LocalTestNanoapp()
      : TestNanoapp(TestNanoappInfo{.name = "LocalApp", .id = kLocalNanoappId}) {}

  bool start() override {
    // Publish a service
    const chreMsgServiceInfo service = {
        .majorVersion = 1,
        .minorVersion = 0,
        .serviceDescriptor = "local_service",
        .serviceFormat = CHRE_MSG_ENDPOINT_SERVICE_FORMAT_CUSTOM,
    };
    return chreMsgPublishServices(&service, 1);
  }

  void handleEvent(uint32_t /*senderInstanceId*/, uint16_t eventType,
                   const void *eventData) override {
    switch (eventType) {
      case CHRE_EVENT_TEST_EVENT: {
        auto *event = static_cast<const TestEvent *>(eventData);
        switch (event->type) {
          case kEventOpenSession: {
            bool success = chreMsgSessionOpenAsync(kRemoteHubId, kRemoteEndpointId,
                                                   kRemoteServiceDescriptor);
            if (!success) {
              LOGE("chreMsgSessionOpenAsync failed");
            }
            break;
          }
          case kEventSendMessage: {
            std::string msg = "Hello from local";
            auto *buf = static_cast<char *>(chreHeapAlloc(msg.size()));
            std::memcpy(buf, msg.data(), msg.size());
            bool success = chreMsgSend(buf, msg.size(), 0, mSessionId, 0,
                                       [](void *ptr, size_t) { chreHeapFree(ptr); });
            if (!success) {
              LOGE("chreMsgSend failed");
            }
            triggerWait(kEventSendMessage);
            break;
          }
        }
        break;
      }
      case CHRE_EVENT_MSG_SESSION_OPENED: {
        auto *info = static_cast<const chreMsgSessionInfo *>(eventData);
        mSessionId = info->sessionId;
        triggerWait(CHRE_EVENT_MSG_SESSION_OPENED);
        break;
      }
      case CHRE_EVENT_MSG_FROM_ENDPOINT: {
        auto *msg = static_cast<const chreMsgMessageFromEndpointData *>(eventData);
        mReceivedMessage.assign(static_cast<const char *>(msg->message), msg->messageSize);
        triggerWait(CHRE_EVENT_MSG_FROM_ENDPOINT);
        break;
      }
      case CHRE_EVENT_MSG_SESSION_CLOSED: {
        mSessionId = CHRE_MSG_SESSION_ID_INVALID;
        triggerWait(CHRE_EVENT_MSG_SESSION_CLOSED);
        break;
      }
    }
  }

  uint16_t mSessionId = CHRE_MSG_SESSION_ID_INVALID;
  std::string mReceivedMessage;
};

class MessageProxyIntegrationTest : public SingleThreadTestBase {
 protected:
  void SetUp() override {
    SingleThreadTestBase::SetUp();

    mProxy.emplace(mTransport, *message::MessageRouterSingleton::get());
    mProxy->setTransport(&mTransport);
    mTransport.setPeer(&(*mProxy));

    // Register Remote Hub on local proxy
    MessageHubInfo remoteHubInfo = {.id = kRemoteHubId, .name = "RemoteHub"};
    mProxy->registerHub(remoteHubInfo.id, remoteHubInfo.name);

    // Register Remote Endpoint on local proxy
    EndpointInfo remoteEndpointInfo(kRemoteEndpointId, "RemoteEP", 1,
                                    message::EndpointType::GENERIC, 0);

    DynamicVector<ServiceInfo> services;
    services.emplace_back(kRemoteServiceDescriptor, 1, 0,
                          message::RpcFormat::CUSTOM);

    mProxy->registerEndpoint(kRemoteHubId, remoteEndpointInfo, std::move(services));

    mProxy->syncLocalHubs();
  }

  void TearDown() override {
    mProxy.reset();
    SingleThreadTestBase::TearDown();
  }

  LoopbackTransport mTransport;
  std::optional<MessageProxy> mProxy;
};

TEST_F(MessageProxyIntegrationTest, EndToEndSessionAndMessage) {
  // 1. Load Local Nanoapp
  auto app = MakeUnique<LocalTestNanoapp>();
  LocalTestNanoapp *appPtr = app.get();
  loadNanoapp(std::move(app));

  // 2. Open session from local nanoapp to remote endpoint.
  appPtr->doActionAndWait([]() {
    sendEventToNanoapp(kLocalNanoappId, kEventOpenSession);
    return true;
  }, CHRE_EVENT_MSG_SESSION_OPENED);

  ASSERT_NE(appPtr->mSessionId, CHRE_MSG_SESSION_ID_INVALID);
  uint16_t sessionId = appPtr->mSessionId;

  // 3. Send message from local nanoapp to remote endpoint.
  mTransport.expectMessage(false /* shouldReply */);

  appPtr->doActionAndWait([&]() {
    sendEventToNanoapp(kLocalNanoappId, kEventSendMessage);
    return true;
  }, kEventSendMessage);

  auto msg = mTransport.waitForMessage();
  ASSERT_TRUE(msg.has_value());
  EXPECT_EQ(*msg, "Hello from local");

  // 4. Send message from remote endpoint to local nanoapp.
  std::string replyMsg = "Hello from remote";
  pw::allocator::LibCAllocator libcAllocator;
  size_t outSize = 0;
  auto replyBuf = MessageProxyTransport::serializeDataMessage(
      libcAllocator, kRemoteHubId, CHRE_PLATFORM_ID, sessionId,
      replyMsg.data(), replyMsg.size(), outSize);
  ASSERT_NE(replyBuf, nullptr);

  appPtr->doActionAndWait([&]() {
    MessageProxyTransport::deserializeAndInject(&(*mProxy), replyBuf.get(), outSize);
    return true;
  }, CHRE_EVENT_MSG_FROM_ENDPOINT);

  EXPECT_EQ(appPtr->mReceivedMessage, replyMsg);

  // 5. Close session from remote side.
  outSize = 0;
  auto closeBuf = MessageProxyTransport::serializeSessionClosed(
      libcAllocator, kRemoteHubId, CHRE_PLATFORM_ID, sessionId,
      message::Reason::CLOSE_ENDPOINT_SESSION_REQUESTED, outSize);
  ASSERT_NE(closeBuf, nullptr);

  appPtr->doActionAndWait([&]() {
    MessageProxyTransport::deserializeAndInject(&(*mProxy), closeBuf.get(), outSize);
    return true;
  }, CHRE_EVENT_MSG_SESSION_CLOSED);

  EXPECT_EQ(appPtr->mSessionId, CHRE_MSG_SESSION_ID_INVALID);
}

}  // namespace
}  // namespace chre
