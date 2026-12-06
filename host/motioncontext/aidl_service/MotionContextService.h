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

#include <aidl/android/hardware/motioncontext/BnMotionContext.h>
#include <aidl/android/hardware/motioncontext/BnMotionContextClient.h>
#include <aidl/android/hardware/motioncontext/MotionSubscription.h>
#include <android-base/thread_annotations.h>
#include <android/binder_auto_utils.h>
#include <android/binder_ibinder.h>
#include "MotionContextChreClient.h"
#include "MotionContextChreClientImpl.h"
#include "ClientHandler.h"

#include <mutex>
#include <vector>

namespace aidl::android::hardware::motioncontext {

using ::ndk::ScopedAStatus;
using ::std::shared_ptr;

/**
 * @class MotionContextService
 * @brief Main implementation of the IMotionContext AIDL interface.
 *
 * Usage:
 * This is the root service object. It should be instantiated once during
 * startup and registered with the Android Service Manager. Once registered,
 * external apps bind to it to obtain ClientHandler proxies. It aggregates
 * requests and routes events from the underlying MotionContextChreClient to the
 * appropriately registered ClientHandler.
 *
 * Lifetime:
 * Process-level singleton. The instance lives for the duration of the hosting
 * process. It internally manages the lifecycle of all connected ClientHandler
 * instances and cleans up resources automatically when remote client processes
 * die.
 *
 * Thread-safety:
 * Thread-safe. All mutable internal state (e.g., client tracking, combined
 * callbacks) is guarded by mServiceMutex to safely handle concurrent remote
 * binder invocations and asynchronous callbacks coming up from the CHRE HAL.
 */
class MotionContextService : public BnMotionContext,
                             public ClientHandlerCallbacks {
 public:
  /**
   * @brief Constructs a MotionContextService service instance.
   * @param chreClient Shared pointer to the CHRE communication client.
   */
  explicit MotionContextService(std::shared_ptr<MotionContextChreClient> chreClient);
  ~MotionContextService();

  /**
   * @brief Static callback invoked when a client binder dies.
   * @param context Pointer to the DeathCookie associated with the client.
   */
  static void onClientDisconnected(void *context);

  /**
   * @brief Callback invoked by CHRE client when a motion event is received.
   * @param client_id The ID of the client for whom the event is intended.
   * @param event The motion event data.
   */
  void onMotionEvent(int32_t client_id, const MotionEvent &event)
      EXCLUDES(mServiceMutex);

  /**
   * @brief Callback invoked by CHRE client when an error occurs.
   * @param client_id The ID of the client associated with the error.
   * @param errorCode The error code.
   * @param cookie The cookie associated with the failed request.
   */
  void onMotionContextError(int32_t client_id, ErrorCode errorCode,
                            int32_t cookie) EXCLUDES(mServiceMutex);

  // ---------------------------------------------------------------------------
  // IMotionContext (BnMotionContext) Overrides
  // ---------------------------------------------------------------------------

  /**
   * @brief Registers a client with the service.
   * @param in_callback The callback interface provided by the client.
   * @param _aidl_return Output parameter to return the ClientHandler proxy.
   * @return ScopedAStatus::ok() on success.
   */
  ScopedAStatus registerClient(
      const shared_ptr<IMotionContextCallback> &in_callback,
      shared_ptr<IMotionContextClient> *_aidl_return) override
      EXCLUDES(mServiceMutex);

  // ---------------------------------------------------------------------------
  // ClientHandlerCallbacks Overrides
  // ---------------------------------------------------------------------------

  /**
   * @brief Forwards a subscription request to the CHRE client.
   * @param in_subscriptions The list of motion subscriptions.
   * @param client_id The ID of the client making the request.
   * @param in_cookie The cookie associated with the request.
   */
  void sendSubscriptionRequest(
      const std::vector<MotionSubscription> &in_subscriptions,
      int32_t client_id, int32_t in_cookie) override;

  /**
   * @brief Handles event acknowledgment from a client.
   * @param sequenceNumber The sequence number of the acknowledged event.
   * @param client_id The ID of the client acknowledging the event.
   */
  void ackEvent(int32_t sequenceNumber, int32_t client_id) override;

  /**
   * @brief Removes a client session by its ID.
   * @param clientId The ID of the client to remove.
   *
   * Locks mServiceMutex to safely modify the shared mSessions vector.
   */
  void removeClient(int32_t clientId) override EXCLUDES(mServiceMutex);

 private:
  /**
   * @struct DeathCookie
   * @brief Cookie passed to linkToDeath to identify the client on death
   * callback.
   */
  struct DeathCookie {
    std::weak_ptr<MotionContextService> service;
    int32_t clientId;
  };

  /**
   * @struct ClientSession
   * @brief Represents an active client session.
   */
  struct ClientSession {
    int32_t id;
    std::shared_ptr<IMotionContextCallback> callback;
    DeathCookie *cookie;
    AIBinder_DeathRecipient *deathRecipient;

    ClientSession(int32_t idIn,
                  std::shared_ptr<IMotionContextCallback> callbackIn,
                  DeathCookie *cookieIn,
                  AIBinder_DeathRecipient *deathRecipientIn)
        : id(idIn),
          callback(std::move(callbackIn)),
          cookie(cookieIn),
          deathRecipient(deathRecipientIn) {}

    ~ClientSession() {
      if (callback && cookie && deathRecipient) {
        AIBinder_unlinkToDeath(callback->asBinder().get(), deathRecipient, cookie);
      }
    }
  };

  std::shared_ptr<MotionContextChreClient> mChreClient;
  std::mutex mServiceMutex;
  int32_t mNextClientId GUARDED_BY(mServiceMutex) = 1;

  std::vector<std::unique_ptr<ClientSession>> mSessions GUARDED_BY(mServiceMutex);
  ndk::ScopedAIBinder_DeathRecipient mDeathRecipient;
};

}  // namespace aidl::android::hardware::motioncontext
