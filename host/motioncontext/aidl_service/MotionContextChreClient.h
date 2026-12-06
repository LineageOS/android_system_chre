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

#include <aidl/android/hardware/motioncontext/ErrorCode.h>
#include <aidl/android/hardware/motioncontext/MotionEvent.h>
#include <aidl/android/hardware/motioncontext/MotionSubscription.h>
#include <functional>
#include <vector>

namespace aidl::android::hardware::motioncontext {

/**
 * @class MotionContextChreClient
 * @brief Interface for the provider of the MotionContext service to communicate
 * with the CHRE nanoapp.
 *
 * This interface defines the methods required to communicate with the Unimoc
 * nanoapp running on CHRE, including starting/stopping endpoints and sending
 * subscriptions.
 */
class MotionContextChreClient {
 public:
  /**
   * @brief Callback type for delivering motion events.
   * @param client_id The ID of the receiving client.
   * @param event The motion event to be delivered.
   */
  using MotionEventCallback = std::function<void(
      int32_t client_id,
      const aidl::android::hardware::motioncontext::MotionEvent &event)>;

  /**
   * @brief Callback type for delivering motion context errors.
   * @param client_id The ID of the receiving client.
   * @param errorCode The error code.
   * @param cookie The cookie associated with the request that caused the error.
   */
  using MotionContextErrorCallback = std::function<void(
      int32_t client_id,
      aidl::android::hardware::motioncontext::ErrorCode errorCode,
      int32_t cookie)>;

  /**
   * @struct Callbacks
   * @brief Struct holding all callbacks for MotionContextChreClient.
   */
  struct Callbacks {
    MotionEventCallback onMotionEvent;  ///< Callback for motion events.
    MotionContextErrorCallback onMotionContextError;  ///< Callback for errors.
  };

  virtual ~MotionContextChreClient() = default;

  /**
   * @brief Starts the Unimoc endpoint connection.
   * @return True if successfully started, false otherwise.
   */
  virtual bool startUnimocEndpoint() = 0;

  /**
   * @brief Stops the Unimoc endpoint connection.
   */
  virtual void stopUnimocEndpoint() = 0;

  /**
   * @brief Sends a subscription request to the Unimoc nanoapp. When the criteria for one or more of
   * the subscriptions is met, the nanoapp will send a motion event back to the service through the
   * MotionEventCallback callback registered with setCallbacks().
   *
   * @param in_subscriptions List of motion subscriptions.
   * @param client_id ID of the client making the request.
   * @param in_cookie Cookie to be returned with response/events.
   */
  virtual void sendSubscriptionRequest(
      const std::vector<MotionSubscription> &in_subscriptions,
      int32_t client_id, int32_t in_cookie) = 0;

  /**
   * @brief Sets the callbacks to receive events and errors from CHRE.
   * @param callbacks The callbacks to set.
   */
  virtual void setCallbacks(Callbacks callbacks) = 0;
};

}  // namespace aidl::android::hardware::motioncontext
