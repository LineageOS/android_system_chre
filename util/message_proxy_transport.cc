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

#include "chre/util/message_proxy_transport.h"

#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED

#include <cstring>

#include "chre/platform/log.h"
#include "chre/platform/memory.h"
#include "chre/util/message_proxy.h"

namespace chre {

pw::UniquePtr<std::byte[]> MessageProxyTransport::serializeDataMessage(
    pw::Allocator &allocator, message::MessageHubId sourceHubId,
    message::MessageHubId destHubId, uint16_t sessionId, const void *data,
    size_t size, size_t &outSize) {
  outSize = sizeof(DeviceMessageHeader) + size;
  auto buffer = allocator.MakeUnique<std::byte[]>(outSize);
  if (buffer == nullptr) return nullptr;

  auto *header = reinterpret_cast<DeviceMessageHeader *>(buffer.get());
  header->opcode = static_cast<uint8_t>(Opcode::Data);
  header->reserved = 0;
  header->sessionId = sessionId;
  header->payloadLen = static_cast<uint32_t>(size);
  header->srcHub = sourceHubId;
  header->dstHub = destHubId;

  std::memcpy(buffer.get() + sizeof(DeviceMessageHeader), data, size);
  return buffer;
}

pw::UniquePtr<std::byte[]> MessageProxyTransport::serializeRegisterHub(
    pw::Allocator &allocator, message::MessageHubId sourceHubId,
    const message::MessageHubInfo &info, size_t &outSize) {
  outSize = sizeof(DeviceMessageHeader);
  auto buffer = allocator.MakeUnique<std::byte[]>(outSize);
  if (buffer == nullptr) return nullptr;

  auto *header = reinterpret_cast<DeviceMessageHeader *>(buffer.get());
  header->opcode = static_cast<uint8_t>(Opcode::RegisterHub);
  header->reserved = 0;
  header->sessionId = 0;
  header->payloadLen = 0;
  header->srcHub = sourceHubId;
  header->dstHub = info.id;

  return buffer;
}

pw::UniquePtr<std::byte[]>
MessageProxyTransport::serializeSessionOpenRequest(
    pw::Allocator &allocator, message::MessageHubId sourceHubId,
    message::MessageHubId destHubId, const message::Session &session,
    size_t &outSize) {
  outSize =
      sizeof(DeviceMessageHeader) + sizeof(DeviceMessageSessionRequestPayload);
  auto buffer = allocator.MakeUnique<std::byte[]>(outSize);
  if (buffer == nullptr) return nullptr;

  auto *header = reinterpret_cast<DeviceMessageHeader *>(buffer.get());
  header->opcode = static_cast<uint8_t>(Opcode::SessionOpenRequest);
  header->reserved = 0;
  header->sessionId = session.sessionId;
  header->payloadLen = sizeof(DeviceMessageSessionRequestPayload);
  header->srcHub = sourceHubId;
  header->dstHub = destHubId;

  auto *payload = reinterpret_cast<DeviceMessageSessionRequestPayload *>(
      buffer.get() + sizeof(DeviceMessageHeader));
  payload->fromEndpoint = static_cast<uint16_t>(session.initiator.endpointId);
  payload->toEndpoint = static_cast<uint16_t>(session.peer.endpointId);

  return buffer;
}

pw::UniquePtr<std::byte[]> MessageProxyTransport::serializeSessionOpened(
    pw::Allocator &allocator, message::MessageHubId sourceHubId,
    message::MessageHubId destHubId, message::SessionId sessionId,
    size_t &outSize) {
  outSize = sizeof(DeviceMessageHeader);
  auto buffer = allocator.MakeUnique<std::byte[]>(outSize);
  if (buffer == nullptr) return nullptr;

  auto *header = reinterpret_cast<DeviceMessageHeader *>(buffer.get());
  header->opcode = static_cast<uint8_t>(Opcode::SessionOpened);
  header->reserved = 0;
  header->sessionId = sessionId;
  header->payloadLen = 0;
  header->srcHub = sourceHubId;
  header->dstHub = destHubId;

  return buffer;
}

pw::UniquePtr<std::byte[]> MessageProxyTransport::serializeSessionClosed(
    pw::Allocator &allocator, message::MessageHubId sourceHubId,
    message::MessageHubId destHubId, message::SessionId sessionId,
    message::Reason reason, size_t &outSize) {
  outSize =
      sizeof(DeviceMessageHeader) + sizeof(DeviceMessageSessionClosedPayload);
  auto buffer = allocator.MakeUnique<std::byte[]>(outSize);
  if (buffer == nullptr) return nullptr;

  auto *header = reinterpret_cast<DeviceMessageHeader *>(buffer.get());
  header->opcode = static_cast<uint8_t>(Opcode::SessionClosed);
  header->reserved = 0;
  header->sessionId = sessionId;
  header->payloadLen = sizeof(DeviceMessageSessionClosedPayload);
  header->srcHub = sourceHubId;
  header->dstHub = destHubId;

  auto *payload = reinterpret_cast<DeviceMessageSessionClosedPayload *>(
      buffer.get() + sizeof(DeviceMessageHeader));
  payload->reason = static_cast<uint8_t>(reason);

  return buffer;
}

void MessageProxyTransport::deserializeAndInject(
    MessageProxy *proxy, const void *message, size_t len) {
  if (len < sizeof(DeviceMessageHeader)) return;

  const auto *header = static_cast<const DeviceMessageHeader *>(message);
  size_t payloadLen = len - sizeof(DeviceMessageHeader);
  if (header->payloadLen != payloadLen) {
    LOGE("Message header payload length mismatch: header %" PRIu32 " vs buffer %zu",
         header->payloadLen, payloadLen);
    return;
  }

  const void *payload =
      static_cast<const uint8_t *>(message) + sizeof(DeviceMessageHeader);
  auto opcode = static_cast<Opcode>(header->opcode);

  switch (opcode) {
    case Opcode::Data:
      // TODO(b/406803626): Send messageType and permissions over transport.
      proxy->sendMessage(
          header->srcHub, header->sessionId,
          pw::span<const std::byte>(static_cast<const std::byte *>(payload), payloadLen),
          /* messageType= */ 0, /* permissions= */ 0, /* isReliable= */ false,
          /* sequenceNumber= */ 0);
      break;

    case Opcode::RegisterHub:
      proxy->registerHub(header->srcHub);
      break;

    case Opcode::SessionOpenRequest: {
      if (payloadLen < sizeof(DeviceMessageSessionRequestPayload)) break;
      auto *req = static_cast<const DeviceMessageSessionRequestPayload *>(payload);
      message::SessionId reqSessionId = header->sessionId;
      if (reqSessionId < message::MessageRouter::kDefaultReservedSessionId) {
        reqSessionId = message::SESSION_ID_INVALID;
      }
      proxy->openSession(header->srcHub, req->fromEndpoint, header->dstHub,
                         req->toEndpoint, reqSessionId, nullptr);
      break;
    }

    case Opcode::SessionOpened: {
      proxy->ackSession(header->srcHub, header->sessionId);
      break;
    }

    case Opcode::SessionClosed: {
      if (payloadLen < sizeof(DeviceMessageSessionClosedPayload)) break;
      auto *req = static_cast<const DeviceMessageSessionClosedPayload *>(payload);
      proxy->closeSession(header->srcHub, header->sessionId,
                          static_cast<message::Reason>(req->reason));
      break;
    }

    default:
      LOGW("Received message with unknown opcode %d", header->opcode);
      break;
  }
}

}  // namespace chre

#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
