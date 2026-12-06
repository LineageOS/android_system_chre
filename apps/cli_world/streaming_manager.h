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
#include "chre_api/chre.h"

namespace chre::cli_world {

/**
 * @brief Manages periodic data streaming to the host.
 *
 * Demonstrates how to use CHRE timers to continuously generate and send
 * simulated sensor data samples back to the host over a specified duration.
 */
class StreamingManager {
 public:
  /**
   * @brief Starts the streaming process.
   *
   * @param message The payload containing the requested duration in
   * milliseconds.
   * @param messageSize The size of the payload.
   * @param hostEndpointId The legacy host endpoint ID to send data to.
   * @param sessionId The active session ID (if using session-based messaging).
   * @return true if streaming successfully started.
   */
  bool start(const void *message, size_t messageSize, uint16_t hostEndpointId,
             uint16_t sessionId);
  /**
   * @brief Stops an active stream and resets internal counters.
   */
  void stop();
  /**
   * @brief Invoked when the periodic CHRE timer fires to send the next sample.
   * @param eventData The cookie passed during timer registration (sequence
   * counter).
   */
  void handleTimerEvent(const void *eventData);

 private:
  uint32_t mTimerHandle = CHRE_TIMER_INVALID;
  uint32_t mTimerSequence = 0;
  uint32_t mCount = 0;
  uint32_t mDurationMs = 0;
  uint32_t mElapsedMs = 0;
  uint16_t mHostEndpointId = 0;
  uint16_t mSessionId = CHRE_MSG_SESSION_ID_INVALID;

  static constexpr uint32_t kStreamPeriodMs = 500;

  void sendSample();
  void sendComplete();
};

}  // namespace chre::cli_world
