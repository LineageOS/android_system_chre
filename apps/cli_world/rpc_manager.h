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

#pragma once

#include <cstdint>
#include "chre/util/pigweed/rpc_server.h"
#include "cli_world.rpc.pb.h"

namespace chre::cli_world {

/**
 * @brief Implementation of the Pigweed RPC service for cli_world.
 *
 * Provides a simple Ping method that increments the received number and returns
 * it.
 */
class CliWorldService final
    : public chre::rpc::pw_rpc::nanopb::CliWorldService::Service<
          CliWorldService> {
 public:
  CliWorldService(chre::RpcServer &server) : mServer(server) {}
  /**
   * @brief Handles a Ping request from the host.
   */
  pw::Status Ping(const chre_rpc_PingMessage &request,
                  chre_rpc_PingMessage &response) {
    mServer.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    response.number = request.number + 1;
    return pw::OkStatus();
  }

 private:
  chre::RpcServer &mServer;
};

/**
 * @brief Manages the Pigweed RPC server lifecycle and event routing.
 */
class RpcManager {
 public:
  RpcManager() : mCliWorldService(mRpcServer) {}
  /**
   * @brief Initializes the RPC server and registers the CliWorldService.
   * @return true if registration succeeds.
   */
  bool init();
  /**
   * @brief Routes CHRE events to the internal Pigweed RPC server.
   */
  void handleEvent(uint32_t senderInstanceId, uint16_t eventType,
                   const void *eventData);

 private:
  chre::RpcServer mRpcServer;
  CliWorldService mCliWorldService;
};

}  // namespace chre::cli_world
