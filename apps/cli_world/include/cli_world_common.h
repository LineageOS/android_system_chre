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

namespace chre::cli_world {

/**
 * @brief Identifiers for the messages exchanged between the host and the
 * nanoapp.
 *
 * This enum defines the communication protocol used by the cli_world plugins
 * (both legacy and session-based) to orchestrate data streaming and handshakes.
 */

/**
 * The key used for the simple XOR cipher in the handshake protocol to verify
 * connectivity.
 */
inline constexpr uint8_t kHandshakeKey = 0xAA;

}  // namespace chre::cli_world
