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

#include <aidl/android/hardware/motioncontext/BnMotionContextClient.h>
#include <aidl/android/hardware/motioncontext/ErrorCode.h>
#include <aidl/android/hardware/motioncontext/IMotionContextCallback.h>
#include <aidl/android/hardware/motioncontext/MotionEvent.h>
#include <aidl/android/hardware/motioncontext/MotionState.h>
#include <aidl/android/hardware/motioncontext/MotionSubscription.h>

#include <memory>
#include <mutex>
#include <vector>

#include "ClientHandlerCallbacks.h"

namespace aidl::android::hardware::motioncontext {

/**
 * @class ClientHandler
 * @brief Proxy class representing a registered client.
 *
 * Usage:
 * This class implements the BnMotionContextClient AIDL interface. It is
 * returned to the remote client upon registration via `MotionContextService`
 * and allows the caller to configure subscriptions and acknowledge events. It
 * holds a weak reference back to the MotionContextService (via
 * ClientHandlerCallbacks) to forward those requests.
 *
 * Lifetime:
 * Created when a client successfully registers with the MotionContextService.
 * Instances are held in a remote binder reference by the calling app. The
 * MotionContextService manages their creation and tracks their death status (to
 * clean up subscriptions if a remote process dies). The instance survives as
 * long as the remote client holds the strong binder reference.
 *
 * Thread-safety:
 * AIDL binder threads may invoke methods on this handler concurrently. Methods
 * forward calls to the thread-safe ClientHandlerCallbacks interface.
 */
class ClientHandler : public BnMotionContextClient {
 public:
  /**
   * @brief Constructs a ClientHandler instance.
   * @param callbacks Weak pointer to the internal callbacks interface of the
   * MotionContextService service.
   * @param clientId The unique ID assigned to this client.
   */
  ClientHandler(std::weak_ptr<ClientHandlerCallbacks> callbacks,
                int32_t clientId);
  ~ClientHandler();

  /**
   * @brief Gets the client ID of this client.
   * @return The client ID.
   */
  int32_t getClientId() const {
    return mClientId;
  }

  /**
   * @brief Configures motion subscriptions for this client.
   * @param in_subscriptions The list of motion subscriptions.
   * @param in_cookie A cookie to be returned with associated events/errors.
   * @return ScopedAStatus::ok() on success.
   */
  ::ndk::ScopedAStatus configureMotionSubscription(
      const std::vector<MotionSubscription> &in_subscriptions,
      int32_t in_cookie) override;

  /**
   * @brief Acknowledges that a motion event has been received and processed.
   * @param sequenceNumber The sequence number of the event.
   * @return ScopedAStatus::ok() on success.
   */
  ::ndk::ScopedAStatus ackEvent(int32_t sequenceNumber) override;

 private:
  // Callbacks to the parent service. A weak_ptr is used to avoid circular
  // references blocking clean shutdown.
  std::weak_ptr<ClientHandlerCallbacks> mCallbacks;
  int32_t mClientId;
};

}  // namespace aidl::android::hardware::motioncontext
