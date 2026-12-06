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

#include "rpc_manager.h"
#include "chre/util/nanoapp/log.h"

#define LOG_TAG "[CliWorld][Rpc]"

namespace chre::cli_world {

bool RpcManager::init() {
  chre::RpcServer::Service service = {.service = mCliWorldService,
                                      .id = 0x7b2a9e4d1c8f63a5,
                                      .version = 0x01000000};
  if (!mRpcServer.registerServices(1 /*numServices*/, &service)) {
    LOGE("Error while registering the service");
    return false;
  }
  return true;
}

void RpcManager::handleEvent(uint32_t senderInstanceId, uint16_t eventType,
                             const void *eventData) {
  if (eventType == CHRE_EVENT_RPC_REQUEST ||
      eventType == CHRE_EVENT_HOST_ENDPOINT_NOTIFICATION ||
      eventType == CHRE_EVENT_NANOAPP_STOPPED) {
    mRpcServer.handleEvent(senderInstanceId, eventType, eventData);
  } else if (eventType == CHRE_EVENT_MESSAGE_FROM_HOST) {
    auto *msg = static_cast<const chreMessageFromHostData *>(eventData);
    if (msg->messageType == CHRE_MESSAGE_TYPE_RPC) {
      // We could extract channel ID here for logging if needed,
      // but passing to handleEvent is sufficient for functionality.
      mRpcServer.handleEvent(senderInstanceId, eventType, eventData);
    }
  }
}

}  // namespace chre::cli_world
