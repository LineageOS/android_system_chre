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

#include "handshake_manager.h"
#include "chre/util/nanoapp/log.h"
#include "cli_world_commands.pb.h"
#include "cli_world_common.h"
#include "pb.h"
#include "pb_decode.h"
#include "pb_encode.h"

#include <cstring>

#define LOG_TAG "[CliWorld][Handshake]"

namespace chre::cli_world {

void HandshakeManager::processChallenge(const uint8_t *challenge, size_t size,
                                        uint8_t *response) {
  for (size_t i = 0; i < size; ++i) {
    response[i] = challenge[i] ^ kHandshakeKey;
  }
}

void HandshakeManager::handleChallenge(const chreMessageFromHostData *msg) {
  chre_cli_world_HandshakeChallenge challenge =
      chre_cli_world_HandshakeChallenge_init_default;
  pb_istream_t stream = pb_istream_from_buffer(
      static_cast<const pb_byte_t *>(msg->message), msg->messageSize);
  if (!pb_decode(&stream, chre_cli_world_HandshakeChallenge_fields,
                 &challenge)) {
    LOGE("Failed to decode HandshakeChallenge.");
    return;
  }

  if (challenge.challenge.size == 0) {
    LOGE("Empty handshake challenge.");
    return;
  }

  chre_cli_world_HandshakeResponse response =
      chre_cli_world_HandshakeResponse_init_default;
  // The host endpoint ID is explicitly packed into the protobuf payload because
  // the Android HAL mutates or strips the routing headers before the response
  // reaches the client.
  response.host_endpoint = msg->hostEndpoint;
  response.response.size = challenge.challenge.size;

  processChallenge(challenge.challenge.bytes, challenge.challenge.size,
                   response.response.bytes);

  size_t encodedSize;
  if (!pb_get_encoded_size(
          &encodedSize, chre_cli_world_HandshakeResponse_fields, &response)) {
    LOGE("Failed to get HandshakeResponse size.");
    return;
  }

  pb_byte_t *responsePayload =
      static_cast<pb_byte_t *>(chreHeapAlloc(encodedSize));
  if (responsePayload == nullptr) {
    LOGE("Failed to allocate memory for handshake response.");
    return;
  }

  pb_ostream_t outStream = pb_ostream_from_buffer(responsePayload, encodedSize);
  if (!pb_encode(&outStream, chre_cli_world_HandshakeResponse_fields,
                 &response)) {
    LOGE("Failed to encode HandshakeResponse.");
    chreHeapFree(responsePayload);
    return;
  }

  bool success = chreSendMessageToHostEndpoint(
      responsePayload, encodedSize, chre_cli_world_Command_HANDSHAKE_RESPONSE,
      msg->hostEndpoint, [](void *ptr, size_t /*size*/) { chreHeapFree(ptr); });

  LOGI("Sent handshake response, success: %d", success);
}

}  // namespace chre::cli_world
