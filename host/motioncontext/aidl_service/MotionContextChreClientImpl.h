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

#include <aidl/android/hardware/contexthub/IContextHub.h>
#include <aidl/android/hardware/contexthub/NanoappBinary.h>
#include <aidl/android/hardware/motioncontext/IMotionContext.h>

#include "ContextHubCallback.h"
#include "ContextHubEndpointCallback.h"
#include "MotionContextChreClient.h"
#include "chre_host/hal_client.h"

#include <mutex>

#include <android-base/thread_annotations.h>

namespace aidl::android::hardware::motioncontext {

using ::aidl::android::hardware::contexthub::EndpointId;
using ::aidl::android::hardware::contexthub::EndpointInfo;
using ::aidl::android::hardware::contexthub::HubInfo;
using ::aidl::android::hardware::contexthub::IContextHub;
using ::aidl::android::hardware::contexthub::Message;
using ::aidl::android::hardware::contexthub::Reason;
using ::aidl::android::hardware::contexthub::VendorHubInfo;
using ::aidl::android::hardware::motioncontext::IMotionContext;
using ::android::chre::HalClient;
using ::android::chre::IEndpointCommunication;

/**
 * @class MotionContextChreClientImpl
 * @brief Concrete implementation of MotionContextChreClient that runs on the Android Host (AP)
 * and communicates with the CHRE (Context Hub Runtime Environment) daemon/HAL.
 *
 * This class serves as the bridge between the MotionContext AIDL Service (running on the AP)
 * and the Unimoc Nanoapp (running on the CHRE processor). It uses the `android::chre::HalClient`
 * library to handle the underlying IPC with the Context Hub HAL, managing session lifecycles,
 * endpoint registration, and message transport.
 *
 * Usage:
 * Instantiated as a singleton and used by ContextHubEndpointCallback and
 * MotionContextService to handle HAL connections and message
 * serialization/deserialization with the Unimoc nanoapp.
 *
 * Lifetime:
 * Designed as a process-level singleton instance returned by Instance(). It
 * persists across the entire lifecycle of the daemon process.
 *
 * Thread-safety:
 * All public methods and internal state mutations involve synchronization using
 * mClientMutex. Callbacks from the CHRE HAL are guaranteed to be serialized
 * safely.
 */
class MotionContextChreClientImpl : public MotionContextChreClient {
 public:
  /**
   * @return A singleton instance of MotionContextChreClientImpl.
   */
  static MotionContextChreClientImpl &Instance() {
    static auto *instance = new MotionContextChreClientImpl();
    return *instance;
  };

  /**
   * Starts the Unimoc endpoint. This will connect to the CHRE HAL, register the
   * MotionContextService HAL endpoint, find the Unimoc endpoint, and open a
   * session to it.
   *
   * @return true if the endpoint was successfully started.
   */
  bool startUnimocEndpoint() override;

  /**
   * Stops the Unimoc endpoint. This will disable the Unimoc nanoapp, close the
   * session, and unregister the MotionContextService HAL endpoint.
   */
  void stopUnimocEndpoint() override;

  /**
   * Sends a motion subscription request to the Unimoc nanoapp.
   *
   * @param in_subscriptions The list of motion subscriptions.
   * @param client_id The client ID.
   * @param in_cookie The cookie to be returned in the motion event.
   */
  void sendSubscriptionRequest(
      const std::vector<MotionSubscription> &in_subscriptions,
      int32_t client_id, int32_t in_cookie) override;

  /**
   * @brief Sets the callbacks to receive events and errors from CHRE.
   * @param callbacks The callbacks to set.
   */
  void setCallbacks(Callbacks callbacks) override {
    std::lock_guard<std::mutex> lock(mClientMutex);
    mCallbacks = std::move(callbacks);
  }

 private:
  friend class MotionContextChreClientTestPeer;
  friend class ContextHubEndpointCallback;

  // The service descriptor of the Unified Motion Context service
  constexpr static char kUnimocServiceDescriptor[] =
      "com.google.android.motioncontext";

  // The name of the MotionContextService HAL
  constexpr static char kMotionContextHalName[] =
      "android.hardware.motioncontext-service.generic";

  // The hub ID of the MotionContextService HAL
  constexpr static uint64_t kMotionContextHalHubId = 0x706700106D000000L;

  MotionContextChreClientImpl() {
    VendorHubInfo vendorHubInfo;
    vendorHubInfo.name = kMotionContextHalName;
    vendorHubInfo.version = 1;
    mMotionContextHalHubInfo.hubId = kMotionContextHalHubId;
    mMotionContextHalHubInfo.hubDetails = vendorHubInfo;
    HalClient::EndpointInfoBuilder builder(
        EndpointId{.id = 1, .hubId = kMotionContextHalHubId},
        kMotionContextHalName);
    mMotionContextHalEndpointInfo = builder.build();
  };
  ~MotionContextChreClientImpl() {};

  // Used by ContextHubEndpointCallback
  // Corresponds to the IEndpointCallback interface implementation.
  void onEndpointStarted(const std::vector<EndpointInfo> &endpointInfos);
  void onEndpointStopped(const std::vector<EndpointId> &endpointIds,
                         Reason reason);
  void onMessageReceived(int32_t sessionId, const Message &message);
  void onEndpointSessionOpenRequest(
      int32_t sessionId, const std::optional<std::string> &serviceDescriptor);
  void onCloseEndpointSession(int32_t sessionId, Reason reason);
  void onEndpointSessionOpenComplete(int32_t sessionId);

  // Helper functions to manage service connections
  bool connectChreClient() REQUIRES(mClientMutex);
  bool initCallbacks() REQUIRES(mClientMutex);
  bool initHalClient() REQUIRES(mClientMutex);
  bool registerEndpointHub() REQUIRES(mClientMutex);
  bool requestSessionIdRange() REQUIRES(mClientMutex);
  std::optional<EndpointInfo> findUnimocEndpoint(
      const std::vector<EndpointInfo> &endpoints);
  bool findUnimocEndpoint() REQUIRES(mClientMutex);
  bool openSession() REQUIRES(mClientMutex);
  bool enableUnimocNanoapp() REQUIRES(mClientMutex);

  Callbacks mCallbacks GUARDED_BY(mClientMutex);
  std::mutex mClientMutex;
  std::shared_ptr<HalClient> mClient GUARDED_BY(mClientMutex);
  std::shared_ptr<ContextHubCallback> mCallback GUARDED_BY(mClientMutex);
  std::shared_ptr<ContextHubEndpointCallback> mEndpointCallback
      GUARDED_BY(mClientMutex);
  std::shared_ptr<IEndpointCommunication> mEndpointCommunication
      GUARDED_BY(mClientMutex);
  HubInfo mMotionContextHalHubInfo GUARDED_BY(mClientMutex);
  EndpointInfo mMotionContextHalEndpointInfo GUARDED_BY(mClientMutex);
  bool mIsMotionContextHalEndpointRegistered GUARDED_BY(mClientMutex) = false;
  std::optional<EndpointInfo> mUnimocEndpointInfo GUARDED_BY(mClientMutex);
  int mSessionId GUARDED_BY(mClientMutex) =
      ::android::chre::IEndpointCommunication::SESSION_ID_INVALID;
  bool mIsSessionOpen GUARDED_BY(mClientMutex) = false;
};

}  // namespace aidl::android::hardware::motioncontext