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

#include <cstddef>
#include <cstdint>
#include "chre_api/chre.h"

namespace chre::cli_world {

/**
 * @brief Manages a secure handshake protocol with host clients.
 *
 * Demonstrates basic bidirectional communication by receiving a challenge
 * payload from the host, applying a simple XOR cipher, and returning the
 * response to verify connectivity and endpoint routing.
 */
class HandshakeManager {
 public:
  /**
   * @brief Handles a handshake challenge sent via legacy connectionless
   * messaging.
   * @param msg The raw message data received from the host.
   */
  void handleChallenge(const chreMessageFromHostData *msg);

 private:
  void processChallenge(const uint8_t *challenge, size_t size,
                        uint8_t *response);
};

}  // namespace chre::cli_world
