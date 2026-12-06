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

#include "streaming_manager.h"
#include "chre/util/nanoapp/log.h"
#include "chre/util/time.h"
#include "cli_world_commands.pb.h"
#include "cli_world_common.h"
#include "pb.h"
#include "pb_decode.h"
#include "pb_encode.h"

#include <cstring>

#define LOG_TAG "[CliWorld][Streaming]"

namespace chre::cli_world {

bool StreamingManager::start(const void *message, size_t messageSize,
                             uint16_t hostEndpointId, uint16_t sessionId) {
  chre_cli_world_StreamingStartRequest request =
      chre_cli_world_StreamingStartRequest_init_default;
  pb_istream_t stream = pb_istream_from_buffer(
      static_cast<const pb_byte_t *>(message), messageSize);
  if (!pb_decode(&stream, chre_cli_world_StreamingStartRequest_fields,
                 &request)) {
    LOGE("Failed to decode StreamingStartRequest.");
    return false;
  }
  uint32_t durationMs = request.duration_ms;

  LOGI("StreamingManager::start: duration=%u, endpoint=0x%x, session=%u",
       durationMs, hostEndpointId, sessionId);
  stop();  // Reset if already running
  mDurationMs = durationMs;
  mHostEndpointId = hostEndpointId;
  mSessionId = sessionId;

  mTimerSequence++;
  mTimerHandle = chreTimerSet(
      kStreamPeriodMs * chre::kOneMillisecondInNanoseconds,
      reinterpret_cast<void *>(static_cast<uintptr_t>(mTimerSequence)),
      false /* oneShot */);
  return true;
}

void StreamingManager::stop() {
  LOGI("StreamingManager::stop called");
  if (mTimerHandle != CHRE_TIMER_INVALID) {
    chreTimerCancel(mTimerHandle);
    mTimerHandle = CHRE_TIMER_INVALID;
  }
  mCount = 0;
  mDurationMs = 0;
  mElapsedMs = 0;
}

void StreamingManager::handleTimerEvent(const void *eventData) {
  uint32_t sequence =
      static_cast<uint32_t>(reinterpret_cast<uintptr_t>(eventData));
  if (sequence != mTimerSequence) {
    return;
  }

  mElapsedMs += kStreamPeriodMs;
  mCount++;

  sendSample();

  if (mElapsedMs >= mDurationMs) {
    stop();
    sendComplete();
  }
}

void StreamingManager::sendSample() {
  chre_cli_world_StreamingData data = chre_cli_world_StreamingData_init_default;
  data.count = mCount;

  size_t size;
  if (!pb_get_encoded_size(&size, chre_cli_world_StreamingData_fields, &data)) {
    LOGE("Failed to get StreamingData size.");
    return;
  }

  pb_byte_t *bytes = static_cast<pb_byte_t *>(chreHeapAlloc(size));
  if (bytes == nullptr) {
    LOGE("Failed to allocate memory for stream sample.");
    return;
  }

  pb_ostream_t stream = pb_ostream_from_buffer(bytes, size);
  if (!pb_encode(&stream, chre_cli_world_StreamingData_fields, &data)) {
    LOGE("Failed to encode StreamingData.");
    chreHeapFree(bytes);
    return;
  }

  bool success = false;
  if (mSessionId != CHRE_MSG_SESSION_ID_INVALID) {
    success =
        chreMsgSend(bytes, size, chre_cli_world_Command_STREAMING, mSessionId,
                    0 /* permissions */,
                    [](void *ptr, size_t /*size*/) { chreHeapFree(ptr); });
  } else {
    success = chreSendMessageToHostEndpoint(
        bytes, size, chre_cli_world_Command_STREAMING, mHostEndpointId,
        [](void *ptr, size_t /*size*/) { chreHeapFree(ptr); });
  }

  LOGI("Sent stream sample %u, success: %d", mCount, success);
}

void StreamingManager::sendComplete() {
  bool success = false;
  if (mSessionId != CHRE_MSG_SESSION_ID_INVALID) {
    success =
        chreMsgSend(nullptr, 0, chre_cli_world_Command_STREAMING_COMPLETE,
                    mSessionId, 0 /* permissions */, nullptr /* callback */);
  } else {
    success = chreSendMessageToHostEndpoint(
        nullptr, 0, chre_cli_world_Command_STREAMING_COMPLETE, mHostEndpointId,
        nullptr /* callback */);
  }
  LOGI("Streaming completed. Send success: %d", success);
}

}  // namespace chre::cli_world
