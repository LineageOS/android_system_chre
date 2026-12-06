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

#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED

#include "chre/util/macros.h"
#include "chre/util/message_proxy.h"
#include "chre/util/message_proxy_transport.h"
#include "pw_allocator/libc_allocator.h"

namespace chre {
namespace {

using ::chre::message::MessageHubId;
using ::chre::message::EndpointId;
using ::chre::message::SessionId;
using ::chre::message::Reason;

// Mock Transport (do nothing, just implements interface)
class MockTransport : public MessageProxyTransport {
 public:
  bool sendMessage(message::MessageHubId /* destHubId */, uint16_t /* sessionId */,
                   const void * /* data */, size_t /* size */,
                   uint32_t /* messageType */, uint32_t /* permissions */) override {
    return true;
  }
  void onHubRegistered(const message::MessageHubInfo & /* info */) override {}
  void onHubUnregistered(message::MessageHubId /* hubId */) override {}
  void onEndpointRegistered(message::MessageHubId /* hubId */,
                            const message::EndpointInfo & /* info */) override {}
  void onEndpointUnregistered(message::MessageHubId /* hubId */,
                              message::EndpointId /* endpointId */) override {}
  void onEndpointService(message::MessageHubId /* hubId */,
                         message::EndpointId /* endpointId */,
                         const message::ServiceInfo & /* service */) override {}
  void onEndpointReady(message::MessageHubId /* hubId */,
                       message::EndpointId /* endpointId */) override {}
  void onSessionOpenRequest(message::MessageHubId /* destHubId */,
                            const message::Session & /* session */) override {}
  void onSessionOpened(message::MessageHubId /* destHubId */,
                       message::SessionId /* sessionId */) override {}
  void onSessionClosed(message::MessageHubId /* destHubId */,
                       message::SessionId /* sessionId */,
                       message::Reason /* reason */) override {}
#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
  void onRegisterDataFlowSink(message::MessageHubId /* hubId */,
      message::DataFlowSinkRegistration && /* registration */) override {}
  void onDataFlowSinkUnregistered(message::MessageHubId /* hubId */,
      const message::DataFlowSinkUnregistration & /* unregistration */) override {}
  void onDataFlowStopped(message::MessageHubId /* hubId */,
      const message::DataFlowStopped & /* stopped */) override {}
  void onDataFlowAlert(message::MessageHubId /* hubId */,
      const message::DataFlowAlert & /* alert */) override {}
#endif

  PeerRole getPeerRole() const override {
    return role;
  }
  PeerRole role = PeerRole::Secondary;
};

// Mock Proxy to intercept calls from deserializeAndInject
class MockMessageProxy : public MessageProxy {
 public:
  MockMessageProxy(MessageProxyTransport &transport,
                   message::MessageRouter &router)
      : MessageProxy(transport, router) {}

  struct SendMessageArgs {
    MessageHubId hubId;
    SessionId sessionId;
    std::vector<uint8_t> data;
    uint32_t type;
    uint32_t permissions;
  };
  std::optional<SendMessageArgs> lastSendMessage;

  pw::Status sendMessage(message::MessageHubId hubId,
                         message::SessionId sessionId,
                         pw::span<const std::byte> data, uint32_t type,
                         uint32_t permissions, bool /* isReliable */,
                         uint32_t /* sequenceNumber */) override {
    SendMessageArgs args;
    args.hubId = hubId;
    args.sessionId = sessionId;
    args.data.assign(reinterpret_cast<const uint8_t *>(data.data()),
                     reinterpret_cast<const uint8_t *>(data.data()) + data.size());
    args.type = type;
    args.permissions = permissions;
    lastSendMessage = std::move(args);
    return pw::OkStatus();
  }

  struct RegisterHubArgs {
    MessageHubId hubId;
    std::string name;
  };
  std::optional<RegisterHubArgs> lastRegisterHub;

  pw::Status registerHub(message::MessageHubId hubId, const char *name = nullptr) override {
    RegisterHubArgs args;
    args.hubId = hubId;
    if (name) args.name = name;
    lastRegisterHub = std::move(args);
    return pw::OkStatus();
  }

  struct OpenSessionArgs {
    MessageHubId hubId;
    EndpointId endpointId;
    MessageHubId destinationHubId;
    EndpointId destinationEndpointId;
    SessionId sessionId;
    std::string serviceDescriptor;
  };
  std::optional<OpenSessionArgs> lastOpenSession;

  pw::Status openSession(message::MessageHubId hubId, message::EndpointId endpointId,
                         message::MessageHubId destinationHubId,
                         message::EndpointId destinationEndpointId,
                         message::SessionId sessionId, const char *serviceDescriptor) override {
    OpenSessionArgs args;
    args.hubId = hubId;
    args.endpointId = endpointId;
    args.destinationHubId = destinationHubId;
    args.destinationEndpointId = destinationEndpointId;
    args.sessionId = sessionId;
    if (serviceDescriptor) args.serviceDescriptor = serviceDescriptor;
    lastOpenSession = std::move(args);
    return pw::OkStatus();
  }

  struct AckSessionArgs {
    MessageHubId hubId;
    SessionId sessionId;
  };
  std::optional<AckSessionArgs> lastAckSession;

  pw::Status ackSession(message::MessageHubId hubId, message::SessionId sessionId) override {
    AckSessionArgs args;
    args.hubId = hubId;
    args.sessionId = sessionId;
    lastAckSession = std::move(args);
    return pw::OkStatus();
  }

  struct CloseSessionArgs {
    MessageHubId hubId;
    SessionId sessionId;
    Reason reason;
  };
  std::optional<CloseSessionArgs> lastCloseSession;

  pw::Status closeSession(message::MessageHubId hubId, message::SessionId sessionId,
                          message::Reason reason) override {
    CloseSessionArgs args;
    args.hubId = hubId;
    args.sessionId = sessionId;
    args.reason = reason;
    lastCloseSession = std::move(args);
    return pw::OkStatus();
  }
};

class MessageProxyTransportTest : public ::testing::Test {
 protected:
  pw::allocator::LibCAllocator mAllocator;
  MockTransport mTransport;
  message::MessageRouterWithStorage<6, 10> mRouter;
};

TEST_F(MessageProxyTransportTest, SerializeDataMessage) {
  MessageHubId srcHub = 0x1122334455667788;
  MessageHubId dstHub = 0x8877665544332211;
  uint16_t sessionId = 42;
  const uint8_t data[] = {1, 2, 3, 4, 5};
  size_t outSize = 0;

  auto buf = MessageProxyTransport::serializeDataMessage(
      mAllocator, srcHub, dstHub, sessionId, data, sizeof(data), outSize);

  ASSERT_NE(buf, nullptr);
  EXPECT_EQ(outSize, sizeof(DeviceMessageHeader) + sizeof(data));

  auto *header = reinterpret_cast<DeviceMessageHeader *>(buf.get());
  EXPECT_EQ(header->opcode, static_cast<uint8_t>(MessageProxyTransport::Opcode::Data));
  EXPECT_EQ(header->sessionId, sessionId);
  EXPECT_EQ(header->payloadLen, sizeof(data));
  EXPECT_EQ(header->srcHub, srcHub);
  EXPECT_EQ(header->dstHub, dstHub);

  EXPECT_EQ(std::memcmp(buf.get() + sizeof(DeviceMessageHeader), data, sizeof(data)), 0);
}

TEST_F(MessageProxyTransportTest, SerializeRegisterHub) {
  MessageHubId srcHub = 0x1122334455667788;
  message::MessageHubInfo info = {.id = 0x8877665544332211, .name = "TestHub"};
  size_t outSize = 0;

  auto buf = MessageProxyTransport::serializeRegisterHub(
      mAllocator, srcHub, info, outSize);

  ASSERT_NE(buf, nullptr);
  EXPECT_EQ(outSize, sizeof(DeviceMessageHeader));

  auto *header = reinterpret_cast<DeviceMessageHeader *>(buf.get());
  EXPECT_EQ(header->opcode, static_cast<uint8_t>(MessageProxyTransport::Opcode::RegisterHub));
  EXPECT_EQ(header->sessionId, 0);
  EXPECT_EQ(header->payloadLen, 0);
  EXPECT_EQ(header->srcHub, srcHub);
  EXPECT_EQ(header->dstHub, info.id);
}

TEST_F(MessageProxyTransportTest, SerializeSessionOpenRequest) {
  MessageHubId srcHub = 0x1122334455667788;
  MessageHubId dstHub = 0x8877665544332211;
  message::Session session(
      42,
      message::Endpoint(srcHub, 10),
      message::Endpoint(dstHub, 20),
      nullptr
  );
  size_t outSize = 0;

  auto buf = MessageProxyTransport::serializeSessionOpenRequest(
      mAllocator, srcHub, dstHub, session, outSize);

  ASSERT_NE(buf, nullptr);
  // Header + Payload (fromEndpoint + toEndpoint)
  EXPECT_EQ(outSize, sizeof(DeviceMessageHeader) + 4);

  auto *header = reinterpret_cast<DeviceMessageHeader *>(buf.get());
  EXPECT_EQ(header->opcode, static_cast<uint8_t>(
                                MessageProxyTransport::Opcode::SessionOpenRequest));
  EXPECT_EQ(header->sessionId, session.sessionId);
  EXPECT_EQ(header->payloadLen, 4);
  EXPECT_EQ(header->srcHub, srcHub);
  EXPECT_EQ(header->dstHub, dstHub);

  auto *payload = buf.get() + sizeof(DeviceMessageHeader);
  uint16_t fromEndpoint = *reinterpret_cast<uint16_t *>(payload);
  uint16_t toEndpoint = *reinterpret_cast<uint16_t *>(payload + 2);
  EXPECT_EQ(fromEndpoint, session.initiator.endpointId);
  EXPECT_EQ(toEndpoint, session.peer.endpointId);
}

TEST_F(MessageProxyTransportTest, SerializeSessionOpened) {
  MessageHubId srcHub = 0x1122334455667788;
  MessageHubId dstHub = 0x8877665544332211;
  SessionId sessionId = 42;
  size_t outSize = 0;

  auto buf = MessageProxyTransport::serializeSessionOpened(
      mAllocator, srcHub, dstHub, sessionId, outSize);

  ASSERT_NE(buf, nullptr);
  EXPECT_EQ(outSize, sizeof(DeviceMessageHeader));

  auto *header = reinterpret_cast<DeviceMessageHeader *>(buf.get());
  EXPECT_EQ(header->opcode, static_cast<uint8_t>(MessageProxyTransport::Opcode::SessionOpened));
  EXPECT_EQ(header->sessionId, sessionId);
  EXPECT_EQ(header->payloadLen, 0);
  EXPECT_EQ(header->srcHub, srcHub);
  EXPECT_EQ(header->dstHub, dstHub);
}

TEST_F(MessageProxyTransportTest, SerializeSessionClosed) {
  MessageHubId srcHub = 0x1122334455667788;
  MessageHubId dstHub = 0x8877665544332211;
  SessionId sessionId = 42;
  Reason reason = Reason::CLOSE_ENDPOINT_SESSION_REQUESTED;
  size_t outSize = 0;

  auto buf = MessageProxyTransport::serializeSessionClosed(
      mAllocator, srcHub, dstHub, sessionId, reason, outSize);

  ASSERT_NE(buf, nullptr);
  // Header + Payload (reason)
  EXPECT_EQ(outSize, sizeof(DeviceMessageHeader) + 1);

  auto *header = reinterpret_cast<DeviceMessageHeader *>(buf.get());
  EXPECT_EQ(header->opcode, static_cast<uint8_t>(MessageProxyTransport::Opcode::SessionClosed));
  EXPECT_EQ(header->sessionId, sessionId);
  EXPECT_EQ(header->payloadLen, 1);
  EXPECT_EQ(header->srcHub, srcHub);
  EXPECT_EQ(header->dstHub, dstHub);

  uint8_t payloadReason = *reinterpret_cast<uint8_t *>(buf.get() + sizeof(DeviceMessageHeader));
  EXPECT_EQ(payloadReason, static_cast<uint8_t>(reason));
}

TEST_F(MessageProxyTransportTest, DeserializeDataMessage) {
  MockMessageProxy proxy(mTransport, mRouter);
  MessageHubId srcHub = 0x1122334455667788;
  MessageHubId dstHub = 0x8877665544332211;
  uint16_t sessionId = 42;
  const uint8_t data[] = {1, 2, 3, 4, 5};
  size_t size = 0;

  auto buf = MessageProxyTransport::serializeDataMessage(
      mAllocator, srcHub, dstHub, sessionId, data, sizeof(data), size);

  MessageProxyTransport::deserializeAndInject(&proxy, buf.get(), size);

  ASSERT_TRUE(proxy.lastSendMessage.has_value());
  EXPECT_EQ(proxy.lastSendMessage->hubId, srcHub);
  EXPECT_EQ(proxy.lastSendMessage->sessionId, sessionId);
  EXPECT_EQ(proxy.lastSendMessage->data.size(), sizeof(data));
  EXPECT_EQ(std::memcmp(proxy.lastSendMessage->data.data(), data, sizeof(data)), 0);
}

TEST_F(MessageProxyTransportTest, DeserializeRegisterHub) {
  MockMessageProxy proxy(mTransport, mRouter);
  MessageHubId srcHub = 0x1122334455667788;
  message::MessageHubInfo info = {.id = 0x8877665544332211, .name = "TestHub"};
  size_t size = 0;

  auto buf = MessageProxyTransport::serializeRegisterHub(
      mAllocator, srcHub, info, size);

  MessageProxyTransport::deserializeAndInject(&proxy, buf.get(), size);

  ASSERT_TRUE(proxy.lastRegisterHub.has_value());
  EXPECT_EQ(proxy.lastRegisterHub->hubId, srcHub);
}

TEST_F(MessageProxyTransportTest, DeserializeSessionOpenRequest) {
  MockMessageProxy proxy(mTransport, mRouter);
  MessageHubId srcHub = 0x1122334455667788;
  MessageHubId dstHub = 0x8877665544332211;
  message::Session session(
      0x8042,
      message::Endpoint(srcHub, 10),
      message::Endpoint(dstHub, 20),
      nullptr
  );
  size_t size = 0;

  auto buf = MessageProxyTransport::serializeSessionOpenRequest(
      mAllocator, srcHub, dstHub, session, size);

  MessageProxyTransport::deserializeAndInject(&proxy, buf.get(), size);

  ASSERT_TRUE(proxy.lastOpenSession.has_value());
  EXPECT_EQ(proxy.lastOpenSession->hubId, srcHub);
  EXPECT_EQ(proxy.lastOpenSession->endpointId, session.initiator.endpointId);
  EXPECT_EQ(proxy.lastOpenSession->destinationHubId, dstHub);
  EXPECT_EQ(proxy.lastOpenSession->destinationEndpointId, session.peer.endpointId);
  EXPECT_EQ(proxy.lastOpenSession->sessionId, session.sessionId);
}

TEST_F(MessageProxyTransportTest, DeserializeSessionOpened) {
  MockMessageProxy proxy(mTransport, mRouter);
  MessageHubId srcHub = 0x1122334455667788;
  MessageHubId dstHub = 0x8877665544332211;
  SessionId sessionId = 42;
  size_t size = 0;

  auto buf = MessageProxyTransport::serializeSessionOpened(
      mAllocator, srcHub, dstHub, sessionId, size);

  MessageProxyTransport::deserializeAndInject(&proxy, buf.get(), size);

  ASSERT_TRUE(proxy.lastAckSession.has_value());
  EXPECT_EQ(proxy.lastAckSession->hubId, srcHub);
  EXPECT_EQ(proxy.lastAckSession->sessionId, sessionId);
}

TEST_F(MessageProxyTransportTest, DeserializeSessionClosed) {
  MockMessageProxy proxy(mTransport, mRouter);
  MessageHubId srcHub = 0x1122334455667788;
  MessageHubId dstHub = 0x8877665544332211;
  SessionId sessionId = 42;
  Reason reason = Reason::CLOSE_ENDPOINT_SESSION_REQUESTED;
  size_t size = 0;

  auto buf = MessageProxyTransport::serializeSessionClosed(
      mAllocator, srcHub, dstHub, sessionId, reason, size);

  MessageProxyTransport::deserializeAndInject(&proxy, buf.get(), size);

  ASSERT_TRUE(proxy.lastCloseSession.has_value());
  EXPECT_EQ(proxy.lastCloseSession->hubId, srcHub);
  EXPECT_EQ(proxy.lastCloseSession->sessionId, sessionId);
  EXPECT_EQ(proxy.lastCloseSession->reason, reason);
}

TEST_F(MessageProxyTransportTest, PrimaryRoleAnnouncesProactively) {
  mTransport.role = MessageProxyTransport::PeerRole::Primary;
  MockMessageProxy proxy(mTransport, mRouter);
  proxy.onTransportReady(&mTransport);
}

TEST_F(MessageProxyTransportTest, SecondaryRoleWaitsForDiscovery) {
  mTransport.role = MessageProxyTransport::PeerRole::Secondary;
  MockMessageProxy proxy(mTransport, mRouter);
  proxy.onTransportReady(&mTransport);
}

class MessageProxyTest : public ::testing::Test {
 protected:
  MockTransport mTransport;
  message::MessageRouterWithStorage<6, 10> mRouter;
  MessageProxy mProxy{mTransport, mRouter};
};

TEST_F(MessageProxyTest, RegisterHubDefaultGeneratedName) {
  MessageHubId hubId = 0x123456789ABCDEF0;
  EXPECT_EQ(mProxy.registerHub(hubId, nullptr), pw::OkStatus());

  auto *hub = mProxy.getHubById(hubId);
  ASSERT_NE(hub, nullptr);
  EXPECT_STREQ(hub->getName(), "Hub0x123456789abcdef0");
}

TEST_F(MessageProxyTest, RegisterHubDataLifetimeSafety) {
  MessageHubId hubId = 0xAABBCCDDEEFF0011;
  char stackNameBuffer[32];
  std::snprintf(stackNameBuffer, sizeof(stackNameBuffer), "TempTransportHub");

  // 1. Register remote hub passing temporary stack name buffer
  EXPECT_EQ(mProxy.registerHub(hubId, stackNameBuffer), pw::OkStatus());

  // 2. Corrupt/overwrite temporary stack buffer to simulate transport deallocation/reuse
  std::memset(stackNameBuffer, 0xFF, sizeof(stackNameBuffer));

  // 3. Verify MessageProxy's registered hub still retains the intact original string
  auto *hub = mProxy.getHubById(hubId);
  ASSERT_NE(hub, nullptr);
  EXPECT_STREQ(hub->getName(), "TempTransportHub");
}

TEST_F(MessageProxyTest, RegisterHubMaxCapacityExhausted) {
  char name[16];
  for (size_t i = 0; i < CHRE_MESSAGE_ROUTER_MAX_MESSAGE_HUBS; ++i) {
    snprintf(name, sizeof(name), "Hub%" PRIuMAX, static_cast<uintmax_t>(i + 1));
    EXPECT_EQ(mProxy.registerHub(i + 1, name), pw::OkStatus());
  }
  EXPECT_EQ(mProxy.registerHub(999, "ExtraHub"), pw::Status::ResourceExhausted());
}

TEST_F(MessageProxyTest, InvalidHubTargetErrorPaths) {
  MessageHubId invalidHubId = 0xDEADBEEF;

  EXPECT_EQ(mProxy.unregisterHub(invalidHubId), pw::Status::NotFound());

  message::EndpointInfo info(1, "EP", 1, message::EndpointType::GENERIC, 0);
  DynamicVector<message::ServiceInfo> services;
  EXPECT_EQ(mProxy.registerEndpoint(invalidHubId, info, std::move(services)),
            pw::Status::NotFound());
  EXPECT_EQ(mProxy.unregisterEndpoint(invalidHubId, 1), pw::Status::NotFound());
  EXPECT_EQ(mProxy.ackSession(invalidHubId, 1), pw::Status::NotFound());
  EXPECT_EQ(mProxy.closeSession(invalidHubId, 1, message::Reason::CLOSE_ENDPOINT_SESSION_REQUESTED),
            pw::Status::NotFound());
}

TEST_F(MessageProxyTest, HubRegistrationAndEndpointOperations) {
  MessageHubId hubId = 1;
  EXPECT_EQ(mProxy.registerHub(hubId, "Hub1"), pw::OkStatus());

  message::EndpointInfo epInfo(10, "EP10", 1, message::EndpointType::GENERIC, 0);
  DynamicVector<message::ServiceInfo> services;

  EXPECT_EQ(mProxy.registerEndpoint(hubId, epInfo, std::move(services)), pw::OkStatus());

  auto *hub = mProxy.getHubById(hubId);
  ASSERT_NE(hub, nullptr);
  EXPECT_EQ(hub->getId(), hubId);
  EXPECT_STREQ(hub->getName(), "Hub1");

  EXPECT_EQ(mProxy.ackSession(hubId, 42), pw::OkStatus());

  EXPECT_EQ(mProxy.unregisterEndpoint(hubId, 10), pw::OkStatus());
  EXPECT_EQ(mProxy.unregisterHub(hubId), pw::OkStatus());
  EXPECT_EQ(mProxy.getHubById(hubId), nullptr);
}

// Loopback transport implementation for testing cross-router proxy communication
class LoopbackTransport : public MessageProxyTransport {
 public:
  MessageProxy *peerProxy = nullptr;
  pw::Allocator &allocator;
  message::MessageHubId localHubId = 0;

  explicit LoopbackTransport(pw::Allocator &alloc) : allocator(alloc) {}

  PeerRole getPeerRole() const override { return PeerRole::Primary; }

  struct QueuedPacket {
    MessageProxy *targetProxy;
    pw::UniquePtr<std::byte[]> data;
    size_t size;
  };

  DynamicVector<QueuedPacket> mPacketQueue;
  bool mDelivering = false;

  void deliver(pw::UniquePtr<std::byte[]> buf, size_t size) {
    if (peerProxy == nullptr || buf == nullptr) return;

    mPacketQueue.push_back({.targetProxy = peerProxy, .data = std::move(buf), .size = size});
    if (!mDelivering) {
      mDelivering = true;
      while (!mPacketQueue.empty()) {
        auto pkt = std::move(mPacketQueue.front());
        mPacketQueue.erase(0);
        deserializeAndInject(pkt.targetProxy, pkt.data.get(), pkt.size);
      }
      mDelivering = false;
    }
  }

  bool sendMessage(message::MessageHubId destHubId, uint16_t sessionId,
                   const void *data, size_t size, uint32_t messageType,
                   uint32_t permissions) override {
    (void)messageType;
    (void)permissions;
    if (peerProxy == nullptr) return false;
    size_t outSize = 0;
    auto buf = serializeDataMessage(allocator, localHubId, destHubId, sessionId,
                                    data, size, outSize);
    deliver(std::move(buf), outSize);
    return true;
  }

  void onHubRegistered(const message::MessageHubInfo &info) override {
    if (peerProxy != nullptr) peerProxy->registerHub(info.id, info.name);
  }
  void onHubUnregistered(message::MessageHubId hubId) override {
    if (peerProxy != nullptr) peerProxy->unregisterHub(hubId);
  }
  void onEndpointRegistered(message::MessageHubId hubId,
                            const message::EndpointInfo &info) override {
    if (peerProxy != nullptr) {
      DynamicVector<message::ServiceInfo> services;
      peerProxy->registerEndpoint(hubId, info, std::move(services));
    }
  }
  void onEndpointUnregistered(message::MessageHubId hubId,
                              message::EndpointId endpointId) override {
    if (peerProxy != nullptr) peerProxy->unregisterEndpoint(hubId, endpointId);
  }
  void onEndpointService(message::MessageHubId hubId, message::EndpointId endpointId,
                         const message::ServiceInfo &service) override {
    (void)hubId;
    (void)endpointId;
    (void)service;
  }
  void onEndpointReady(message::MessageHubId hubId, message::EndpointId endpointId) override {
    (void)hubId;
    (void)endpointId;
  }
  void onSessionOpenRequest(message::MessageHubId destHubId,
                            const message::Session &session) override {
    if (peerProxy == nullptr) return;
    size_t outSize = 0;
    auto buf = serializeSessionOpenRequest(allocator, session.initiator.messageHubId,
                                           destHubId, session, outSize);
    deliver(std::move(buf), outSize);
  }
  void onSessionOpened(message::MessageHubId destHubId, message::SessionId sessionId) override {
    if (peerProxy == nullptr) return;
    size_t outSize = 0;
    auto buf = serializeSessionOpened(allocator, localHubId, destHubId, sessionId, outSize);
    deliver(std::move(buf), outSize);
  }
  void onSessionClosed(message::MessageHubId destHubId, message::SessionId sessionId,
                       message::Reason reason) override {
    if (peerProxy == nullptr) return;
    size_t outSize = 0;
    auto buf = serializeSessionClosed(allocator, localHubId, destHubId, sessionId, reason, outSize);
    deliver(std::move(buf), outSize);
  }
#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
  void onRegisterDataFlowSink(message::MessageHubId hubId,
                              message::DataFlowSinkRegistration &&registration) override {
    (void)hubId;
    (void)registration;
  }
  void onDataFlowSinkUnregistered(
      message::MessageHubId hubId,
      const message::DataFlowSinkUnregistration &unregistration) override {
    (void)hubId;
    (void)unregistration;
  }
  void onDataFlowStopped(message::MessageHubId hubId,
                         const message::DataFlowStopped &stopped) override {
    (void)hubId;
    (void)stopped;
  }
  void onDataFlowAlert(message::MessageHubId hubId,
                       const message::DataFlowAlert &alert) override {
    (void)hubId;
    (void)alert;
  }
#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED
};

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
using MessageHubCallbackBase = message::MessageRouter::MessageHubCallbackV2;
#else
using MessageHubCallbackBase = message::MessageRouter::MessageHubCallback;
#endif

struct TestMessageHubCallback : public MessageHubCallbackBase,
                                public pw::Recyclable<TestMessageHubCallback> {
  std::string receivedData;
  message::SessionId lastOpenedSessionId = message::SESSION_ID_INVALID;
  message::MessageRouter::MessageHub *messageHub = nullptr;

  bool onMessageReceived(pw::UniquePtr<std::byte[]> &&data,
                         uint32_t /*messageType*/,
                         uint32_t /*messagePermissions*/,
                         const message::Session & /*session*/,
                         bool /*sentBySessionInitiator*/) override {
    if (data != nullptr) {
      receivedData.assign(reinterpret_cast<const char *>(data.get()));
    }
    return true;
  }

  void onSessionOpenRequest(const message::Session &session) override {
    lastOpenedSessionId = session.sessionId;
  }

  void onSessionOpened(const message::Session &session) override {
    lastOpenedSessionId = session.sessionId;
  }

  void onSessionClosed(const message::Session & /*session*/,
                       message::Reason /*reason*/) override {}
  void onHubRegistered(const message::MessageHubInfo & /*info*/) override {}
  void onHubUnregistered(message::MessageHubId /*hubId*/) override {}
  void onEndpointRegistered(message::MessageHubId /*hubId*/,
                            message::EndpointId /*endpointId*/) override {}
  void onEndpointUnregistered(message::MessageHubId /*hubId*/,
                              message::EndpointId /*endpointId*/) override {}

  void forEachEndpoint(
      const pw::Function<bool(const message::EndpointInfo &)> &fn) override {
    fn(message::EndpointInfo(10, "EP10", 1, message::EndpointType::GENERIC, 0));
    fn(message::EndpointInfo(20, "EP20", 1, message::EndpointType::GENERIC, 0));
  }
  std::optional<message::EndpointInfo> getEndpointInfo(
      message::EndpointId endpointId) override {
    return message::EndpointInfo(endpointId, "EP", 1, message::EndpointType::GENERIC, 0);
  }
  std::optional<message::EndpointId> getEndpointForService(
      const char *) override { return std::nullopt; }
  bool doesEndpointHaveService(message::EndpointId,
                               const char *) override { return false; }
  void forEachService(
      const pw::Function<bool(const message::EndpointInfo &,
                              const message::ServiceInfo &)> &) override {}

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
  void onRegisterDataFlowSink(
      message::DataFlowSinkRegistration &&) override {}
  void onDataFlowSinkUnregistered(
      const message::DataFlowSinkUnregistration &) override {}
  void onDataFlowStopped(const message::DataFlowStopped &) override {}
  void onDataFlowAlert(const message::DataFlowAlert &) override {}
#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED

  void pw_recycle() override { delete this; }
};

TEST(DualMessageRouterProxyTest, CrossRouterSessionAndMessageRelay) {
  chre::DefaultPwAllocator allocator;

  LoopbackTransport transportA(allocator);
  LoopbackTransport transportB(allocator);

  message::MessageRouterWithStorage<6, 10> routerA;
  message::MessageRouterWithStorage<6, 10> routerB;

  MessageProxy proxyA(transportA, routerA);
  MessageProxy proxyB(transportB, routerB);

  transportA.peerProxy = &proxyB;
  transportB.peerProxy = &proxyA;
  transportA.localHubId = 100;
  transportB.localHubId = 200;

  // 1. Setup local hubs & callbacks on each router
  auto callbackA = pw::MakeRefCounted<TestMessageHubCallback>();
  auto callbackB = pw::MakeRefCounted<TestMessageHubCallback>();

  message::MessageHubInfo hubInfoA = {.id = 100, .name = "HubA"};
  message::MessageHubInfo hubInfoB = {.id = 200, .name = "HubB"};

  auto localHubA = routerA.registerMessageHub(hubInfoA, callbackA);
  auto localHubB = routerB.registerMessageHub(hubInfoB, callbackB);

  ASSERT_TRUE(localHubA.has_value());
  ASSERT_TRUE(localHubB.has_value());

  callbackB->messageHub = &(*localHubB);

  localHubA->registerEndpoint(10);
  localHubB->registerEndpoint(20);

  // 2. Register remote hubs on proxies
  EXPECT_EQ(proxyA.registerHub(200, "HubB"), pw::OkStatus());
  EXPECT_EQ(proxyB.registerHub(100, "HubA"), pw::OkStatus());

  message::EndpointInfo epInfoB(20, "EP20", 1, message::EndpointType::GENERIC, 0);
  DynamicVector<message::ServiceInfo> servicesB;
  EXPECT_EQ(proxyA.registerEndpoint(200, epInfoB, std::move(servicesB)), pw::OkStatus());

  message::EndpointInfo epInfoA(10, "EP10", 1, message::EndpointType::GENERIC, 0);
  DynamicVector<message::ServiceInfo> servicesA;
  EXPECT_EQ(proxyB.registerEndpoint(100, epInfoA, std::move(servicesA)), pw::OkStatus());

  // 3. Open session from HubA (100:10) to HubB (200:20)
  message::SessionId sessionId = localHubA->openSession(10, 200, 20);
  EXPECT_NE(sessionId, message::SESSION_ID_INVALID);
  EXPECT_NE(callbackB->lastOpenedSessionId, message::SESSION_ID_INVALID);

  localHubB->onSessionOpenComplete(callbackB->lastOpenedSessionId);

  // 4. Send message from HubA to HubB across proxies
  std::string payload = "Hello Cross Router!";
  auto dataBuf = allocator.MakeUnique<std::byte[]>(payload.size() + 1);
  ASSERT_NE(dataBuf, nullptr);
  std::memcpy(dataBuf.get(), payload.c_str(), payload.size() + 1);
  EXPECT_TRUE(localHubA->sendMessage(std::move(dataBuf), 0, 0, sessionId, 10));

  EXPECT_EQ(callbackB->receivedData, payload);
}

}  // namespace
}  // namespace chre

#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
