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

#ifndef CHRE_UTIL_MESSAGE_PROXY_TRANSPORT_H_
#define CHRE_UTIL_MESSAGE_PROXY_TRANSPORT_H_

#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED

#include "chre/util/non_copyable.h"
#include "chre/util/system/message_router.h"
#include "pw_allocator/allocator.h"
#include "pw_allocator/unique_ptr.h"

#include <cstddef>
#include <cstdint>

namespace chre {

class MessageProxy;

/**
 * Opcodes for the DeviceMessage protocol framing.
 */
enum class Opcode : uint8_t {
  Data = 0,
  RegisterHub = 1,
  UnregisterHub = 2,
  RegisterEndpoint = 3,
  UnregisterEndpoint = 4,
  OpenSessionRequest = 5,
  SessionOpened = 6,
  SessionClosed = 7,
};

/**
 * Packed header for DeviceMessage protocol wire packets (little-endian).
 */
struct __attribute__((packed)) DeviceMessageHeader {
  uint8_t opcode;       // Protocol Opcode (see Opcode enum)
  uint8_t reserved;     // Reserved padding byte
  uint16_t sessionId;   // Session Identifier
  uint32_t payloadLen;  // Payload length following this header
  uint64_t srcHub;      // Source MessageHub ID
  uint64_t dstHub;      // Destination MessageHub ID
};

/**
 * Packed wire payload for OpenSessionRequest protocol messages (little-endian).
 */
struct __attribute__((packed)) DeviceMessageSessionRequestPayload {
  uint16_t fromEndpoint;  // Initiating Endpoint ID
  uint16_t toEndpoint;    // Target Destination Endpoint ID
};

/**
 * Packed wire payload for SessionClosed protocol messages (little-endian).
 */
struct __attribute__((packed)) DeviceMessageSessionClosedPayload {
  uint8_t reason;  // Reason code for session closure (message::Reason)
};

/**
 * Base class for a physical or logical transport link connecting two MessageProxies.
 *
 * Architecture & Sequence Flow:
 * ==============================
 *
 *   +-------------------+                     +-------------------+
 *   |   MessageRouter   |                     |   MessageRouter   |
 *   |    (Local Hub)    |                     |   (Remote Hub)    |
 *   +---------+---------+                     +---------+---------+
 *             |                                         |
 *   +---------v---------+                     +---------v---------+
 *   |   MessageProxy    |                     |   MessageProxy    |
 *   +---------+---------+                     +---------+---------+
 *             |                                         |
 *   +---------v---------+     Wire Packets    +---------v---------+
 *   |  ProxyTransport   |====================>|  ProxyTransport   |
 *   +-------------------+  (Little-Endian)    +-------------------+
 *
 * Ownership & Lifetime:
 * - MessageProxy holds a reference to MessageProxyTransport.
 * - Incoming transport blobs are parsed via MessageProxyTransport::deserializeAndInject
 *   and dispatched directly to the associated MessageProxy instance.
 *
 * Endianness:
 * - Packed header (DeviceMessageHeader) and protocol payloads use little-endian byte ordering,
 *   matching target ARM/x86 host and embedded DSP architectures.
 */
class MessageProxyTransport : public NonCopyable {
 public:
  enum class PeerRole {
    Primary,    // Proactively announce local state
    Secondary,  // Wait for remote discovery, then announce
  };

  virtual ~MessageProxyTransport() = default;

  /**
   * @return The role of the local proxy on this transport link.
   */
  virtual PeerRole getPeerRole() const = 0;

  virtual bool sendMessage(message::MessageHubId destHubId, uint16_t sessionId,
                           const void *data, size_t size, uint32_t messageType,
                           uint32_t permissions) = 0;

  virtual void onHubRegistered(const message::MessageHubInfo &info) = 0;
  virtual void onHubUnregistered(message::MessageHubId hubId) = 0;

  virtual void onEndpointRegistered(message::MessageHubId hubId,
                                    const message::EndpointInfo &info) = 0;
  virtual void onEndpointUnregistered(message::MessageHubId hubId,
                                      message::EndpointId endpointId) = 0;
  virtual void onEndpointService(message::MessageHubId hubId,
                                 message::EndpointId endpointId,
                                 const message::ServiceInfo &service) = 0;
  virtual void onEndpointReady(message::MessageHubId hubId,
                               message::EndpointId endpointId) = 0;

  virtual void onSessionOpenRequest(message::MessageHubId destHubId,
                                    const message::Session &session) = 0;
  virtual void onSessionOpened(message::MessageHubId destHubId,
                               message::SessionId sessionId) = 0;
  virtual void onSessionClosed(message::MessageHubId destHubId,
                               message::SessionId sessionId,
                               message::Reason reason) = 0;

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
  virtual void onRegisterDataFlowSink(message::MessageHubId hubId,
      message::DataFlowSinkRegistration &&registration) = 0;
  virtual void onDataFlowSinkUnregistered(message::MessageHubId hubId,
      const message::DataFlowSinkUnregistration &unregistration) = 0;
  virtual void onDataFlowStopped(message::MessageHubId hubId,
      const message::DataFlowStopped &stopped) = 0;
  virtual void onDataFlowAlert(message::MessageHubId hubId,
      const message::DataFlowAlert &alert) = 0;
#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED

  enum class Opcode : uint8_t {
    Data = 1,
    RegisterHub = 2,
    SessionOpenRequest = 3,
    SessionOpened = 4,
    SessionClosed = 5,
  };

  static pw::UniquePtr<std::byte[]> serializeDataMessage(
      pw::Allocator &allocator, message::MessageHubId sourceHubId,
      message::MessageHubId destHubId, uint16_t sessionId, const void *data,
      size_t size, size_t &outSize);

  static pw::UniquePtr<std::byte[]> serializeRegisterHub(
      pw::Allocator &allocator, message::MessageHubId sourceHubId,
      const message::MessageHubInfo &info, size_t &outSize);

  static pw::UniquePtr<std::byte[]> serializeSessionOpenRequest(
      pw::Allocator &allocator, message::MessageHubId sourceHubId,
      message::MessageHubId destHubId, const message::Session &session,
      size_t &outSize);

  static pw::UniquePtr<std::byte[]> serializeSessionOpened(
      pw::Allocator &allocator, message::MessageHubId sourceHubId,
      message::MessageHubId destHubId, message::SessionId sessionId,
      size_t &outSize);

  static pw::UniquePtr<std::byte[]> serializeSessionClosed(
      pw::Allocator &allocator, message::MessageHubId sourceHubId,
      message::MessageHubId destHubId, message::SessionId sessionId,
      message::Reason reason, size_t &outSize);

  /**
   * Deserializes an inbound wire packet received by the underlying physical/logical
   * transport and dispatches the decoded payload directly into the target MessageProxy.
   *
   * @param proxy Pointer to the MessageProxy instance bound to this transport.
   * @param message Raw wire packet buffer (starting with DeviceMessageHeader).
   * @param len Total length of the raw packet buffer.
   */
  static void deserializeAndInject(MessageProxy *proxy,
                                   const void *message, size_t len);
};

}  // namespace chre

#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED

#endif  // CHRE_UTIL_MESSAGE_PROXY_TRANSPORT_H_
