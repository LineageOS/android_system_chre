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

/**
 * @file cli_world.cc
 *
 * The CLI World nanoapp demonstrates and tests various CHRE capabilities:
 * - Pigweed RPC integration for remote procedure calls.
 * - Data streaming to host or endpoints.
 * - Handshake protocol with host or endpoints.
 *
 * It serves as a sample and test application for interacting with CHRE
 * via a command-line interface or similar host-side tools, such as
 * [contexthub_cli](host/tools/contexthub_cli).
 */

#include <cinttypes>
#include <cstdint>
#include <cstring>

#include "chre/util/macros.h"
#include "chre/util/nanoapp/log.h"
#include "chre/util/pigweed/rpc_server.h"
#include "chre/util/time.h"
#include "chre_api/chre.h"
#include "cli_world.rpc.pb.h"
#include "cli_world_commands.pb.h"
#include "cli_world_common.h"
#include "handshake_manager.h"
#include "rpc_manager.h"
#include "streaming_manager.h"

#define LOG_TAG "[CliWorld]"

#ifdef CHRE_NANOAPP_INTERNAL
namespace chre {
namespace {
#endif  // CHRE_NANOAPP_INTERNAL

chre::cli_world::StreamingManager gStreamingManager;
chre::cli_world::HandshakeManager gHandshakeManager;
chre::cli_world::RpcManager gRpcManager;

// Entry points in global namespace for loadable nanoapp
bool nanoappStart() {
  LOGI("App started as instance %" PRIu32, chreGetInstanceId());
  return gRpcManager.init();
}

void nanoappHandleEvent(uint32_t senderInstanceId, uint16_t eventType,
                        const void *eventData) {
  LOGI("nanoappHandleEvent: eventType=%" PRIu16, eventType);

  // Delegate RPC events first
  gRpcManager.handleEvent(senderInstanceId, eventType, eventData);

  switch (eventType) {
    case CHRE_EVENT_TIMER:
      gStreamingManager.handleTimerEvent(eventData);
      break;

    case CHRE_EVENT_MESSAGE_FROM_HOST: {
      auto *msg = static_cast<const chreMessageFromHostData *>(eventData);
      LOGI("Got message from host with type %" PRIu32 " size %" PRIu32,
           msg->messageType, msg->messageSize);

      switch (msg->messageType) {
        case chre_cli_world_Command_STREAMING_START: {
          gStreamingManager.start(msg->message, msg->messageSize,
                                  msg->hostEndpoint,
                                  CHRE_MSG_SESSION_ID_INVALID);
          break;
        }
        case chre_cli_world_Command_HANDSHAKE_CHALLENGE:
          gHandshakeManager.handleChallenge(msg);
          break;
        case chre_cli_world_Command_HANDSHAKE_ACK:
          LOGI("Received Handshake ACK from host, endpoint 0x%" PRIx16,
               msg->hostEndpoint);
          break;
        default:
          break;
      }
      break;
    }

    case CHRE_EVENT_MSG_SESSION_OPENED: {
      auto *info = static_cast<const chreMsgSessionInfo *>(eventData);
      LOGI("Session opened: id=%" PRIu16 ", endpoint=0x%" PRIx64,
           info->sessionId, info->endpointId);

      break;
    }

    case CHRE_EVENT_MSG_SESSION_CLOSED: {
      auto *info = static_cast<const chreMsgSessionInfo *>(eventData);
      LOGI("Session closed: id=%" PRIu16 ", reason=%" PRIu8, info->sessionId,
           info->reason);

      break;
    }

    case CHRE_EVENT_MSG_FROM_ENDPOINT: {
      auto *msg =
          static_cast<const chreMsgMessageFromEndpointData *>(eventData);
      LOGI("Got message from endpoint with type %" PRIu32
           " size %zu"
           " session %" PRIu16,
           msg->messageType, msg->messageSize, msg->sessionId);

      switch (msg->messageType) {
        case chre_cli_world_Command_STREAMING_START: {
          gStreamingManager.start(msg->message, msg->messageSize, 0,
                                  msg->sessionId);
          break;
        }

        case chre_cli_world_Command_HANDSHAKE_ACK:
          LOGI("Received Handshake ACK from session %" PRIu16, msg->sessionId);
          break;
        default:
          break;
      }
      break;
    }

    default:
      break;
  }
}

void nanoappEnd() {
  gStreamingManager.stop();
  LOGI("Stopped");
}

#ifdef CHRE_NANOAPP_INTERNAL
}  // anonymous namespace
}  // namespace chre

#include "chre/platform/static_nanoapp_init.h"
#include "chre/util/nanoapp/app_id.h"
#include "chre/util/system/napp_permissions.h"

CHRE_STATIC_NANOAPP_INIT(CliWorld, 0x0123456789000017, 1,
                         chre::NanoappPermissions::CHRE_PERMS_NONE);
#endif  // CHRE_NANOAPP_INTERNAL
