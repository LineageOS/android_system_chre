/*
 * Copyright (C) 2022 The Android Open Source Project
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

#include "chre/util/pigweed/chre_channel_output.h"

#include <cinttypes>
#include <cstdint>

#include "chre/util/nanoapp/assert.h"
#include "chre/util/nanoapp/callbacks.h"
#include "chre/util/nanoapp/log.h"
#include "chre/util/pigweed/rpc_common.h"
#include "chre/util/pigweed/rpc_helper.h"
#include "pw_rpc/channel.h"

#ifndef LOG_TAG
#define LOG_TAG "[ChreChannelOutput]"
#endif  // LOG_TAG

namespace chre {
namespace {

void nappMessageFreeCb(uint16_t /* eventType */, void *eventData) {
  chreHeapFree(eventData);
}

/**
 * Sends the buffer to the nanoapp.
 *
 * The buffer is first wrapped into a ChrePigweedNanoappMessage struct.
 *
 * @param targetInstanceId The nanoapp to send the message to
 * @param eventType The event to send to the nanoapp
 * @param buffer The buffer to send
 * @return The status of the operation
 */
pw::Status sendToNanoapp(uint32_t targetInstanceId, uint16_t eventType,
                         pw::span<const std::byte> buffer) {
  if (targetInstanceId == 0) {
    LOGE("Cannot send RPC buffer to undefined nanoapp");
    CHRE_ASSERT(false);
  }

  if (buffer.size() > 0) {
    auto *data = static_cast<ChrePigweedNanoappMessage *>(
        chreHeapAlloc(static_cast<uint32_t>(
            buffer.size() + sizeof(ChrePigweedNanoappMessage))));
    if (data == nullptr) {
      return PW_STATUS_RESOURCE_EXHAUSTED;
    }

    data->msgSize = buffer.size();
    memcpy(data->msg, buffer.data(), buffer.size());

    if (!chreSendEvent(eventType, data, nappMessageFreeCb, targetInstanceId)) {
      return PW_STATUS_INVALID_ARGUMENT;
    }
  }

  return PW_STATUS_OK;
}

}  // namespace

size_t ChreServerNanoappChannelOutput::MaximumTransmissionUnit() {
  return CHRE_MESSAGE_TO_HOST_MAX_SIZE - sizeof(ChrePigweedNanoappMessage);
}

pw::Status ChreServerNanoappChannelOutput::Send(
    pw::span<const std::byte> buffer) {
  // The permission is not enforced across nanoapps but we still need to
  // reset the value as it is only applicable to the next message.
  mPermission.getAndReset();

  pw::Result<uint32_t> channelId = pw::rpc::ExtractChannelId(buffer);
  if (!channelId.ok()) {
    LOGE("Failed to extract channel ID from RPC buffer");
    CHRE_ASSERT(false);
    return PW_STATUS_INVALID_ARGUMENT;
  }

  uint16_t clientInstanceId =
      static_cast<uint16_t>(channelId.value() & kRpcClientIdMask);

  if (clientInstanceId == 0) {
    LOGE("Cannot send RPC to undefined nanoapp client");
    CHRE_ASSERT(false);
  }

  return sendToNanoapp(clientInstanceId, CHRE_EVENT_RPC_RESPONSE, buffer);
}

void ChreClientNanoappChannelOutput::setServer(uint32_t instanceId) {
  if (instanceId <= kRpcNanoappMaxId) {
    mServerInstanceId = static_cast<uint16_t>(instanceId);
  } else {
    LOGE("Nanoapp instance ID %" PRIu32 " exceeds max %" PRIu32, instanceId,
         kRpcNanoappMaxId);
    CHRE_ASSERT(false);
  }
}

size_t ChreClientNanoappChannelOutput::MaximumTransmissionUnit() {
  return CHRE_MESSAGE_TO_HOST_MAX_SIZE - sizeof(ChrePigweedNanoappMessage);
}

pw::Status ChreClientNanoappChannelOutput::Send(
    pw::span<const std::byte> buffer) {
  if (mServerInstanceId == 0) {
    LOGE("Cannot send RPC to undefined nanoapp server");
    CHRE_ASSERT(false);
  }

  return sendToNanoapp(mServerInstanceId, CHRE_EVENT_RPC_REQUEST, buffer);
}

size_t ChreServerHostChannelOutput::MaximumTransmissionUnit() {
  return CHRE_MESSAGE_TO_HOST_MAX_SIZE - sizeof(ChrePigweedNanoappMessage);
}

pw::Status ChreServerHostChannelOutput::Send(pw::span<const std::byte> buffer) {
  pw::Result<uint32_t> channelId = pw::rpc::ExtractChannelId(buffer);
  if (!channelId.ok()) {
    LOGE("Failed to extract channel ID from RPC buffer");
    CHRE_ASSERT(false);
    return PW_STATUS_INVALID_ARGUMENT;
  }

  uint16_t hostEndpoint =
      static_cast<uint16_t>(channelId.value() & kRpcClientIdMask);

  if (hostEndpoint == CHRE_HOST_ENDPOINT_UNSPECIFIED) {
    LOGE("Host endpoint must be specified before sending a message");
    CHRE_ASSERT(false);
  }

  pw::Status returnCode = PW_STATUS_OK;

  if (buffer.size() > 0) {
    uint32_t permission = mPermission.getAndReset();
    uint8_t *data = static_cast<uint8_t *>(
        chreHeapAlloc(static_cast<uint32_t>(buffer.size())));
    if (data == nullptr) {
      returnCode = PW_STATUS_RESOURCE_EXHAUSTED;
    } else {
      memcpy(data, buffer.data(), buffer.size());
      if (!chreSendMessageWithPermissions(
              data, buffer.size(), CHRE_MESSAGE_TYPE_RPC, hostEndpoint,
              permission, heapFreeMessageCallback)) {
        returnCode = PW_STATUS_INVALID_ARGUMENT;
      }
    }
  }

  return returnCode;
}

}  // namespace chre
