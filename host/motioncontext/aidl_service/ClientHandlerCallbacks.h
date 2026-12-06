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

#include <aidl/android/hardware/motioncontext/MotionSubscription.h>
#include <cstdint>
#include <vector>

namespace aidl::android::hardware::motioncontext {

/**
 * @class ClientHandlerCallbacks
 * @brief Internal callback interface for ClientHandler to communicate with
 * MotionContextService.
 *
 * Usage:
 * This interface is implemented by MotionContextService. Individual client
 * proxies (ClientHandler) hold a weak pointer to this interface to trigger
 * centralized actions, such as forwarding subscription requests to the HAL or
 * handling event acknowledgments.
 *
 * Lifetime:
 * Inherits the lifetime of the implementing MotionContextService (the main
 * daemon). It remains alive for the duration of the service process.
 *
 * Thread-safety:
 * Implementations MUST be thread-safe. Methods are invoked asynchronously from
 * various binder threads executing on behalf of individual ClientHandler
 * instances.
 */
class ClientHandlerCallbacks {
 public:
  virtual ~ClientHandlerCallbacks() = default;

  /**
   * @brief Forwards a subscription request from a client to the main service.
   * @param in_subscriptions The list of motion subscriptions.
   * @param client_id The ID of the client making the request.
   * @param in_cookie The cookie associated with the request.
   */
  virtual void sendSubscriptionRequest(
      const std::vector<MotionSubscription> &in_subscriptions,
      int32_t client_id, int32_t in_cookie) = 0;

  /**
   * @brief Acknowledges that a client has processed a motion event.
   * @param sequenceNumber The sequence number of the acknowledged event.
   * @param client_id The ID of the client acknowledging the event.
   */
  virtual void ackEvent(int32_t sequenceNumber, int32_t client_id) = 0;

  /**
   * @brief Removes a client from the service upon graceful disconnect.
   * @param client_id The ID of the client to remove.
   */
  virtual void removeClient(int32_t client_id) = 0;
};

}  // namespace aidl::android::hardware::motioncontext
