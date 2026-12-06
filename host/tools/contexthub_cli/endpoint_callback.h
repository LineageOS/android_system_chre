/*
 * Copyright (C) 2025 The Android Open Source Project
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

#include <condition_variable>
#include <future>
#include <map>
#include <mutex>
#include <queue>
#include <unordered_set>
#include <vector>

#include <aidl/android/hardware/contexthub/BnContextHubCallback.h>
#include <aidl/android/hardware/contexthub/BnEndpointCallback.h>
#include <aidl/android/hardware/contexthub/ContextHubMessage.h>
#include <aidl/android/hardware/contexthub/HostEndpointInfo.h>
#include <aidl/android/hardware/contexthub/IContextHub.h>
#include <aidl/android/hardware/contexthub/IContextHubCallback.h>
#include <aidl/android/hardware/contexthub/NanoappBinary.h>
#include <android/binder_process.h>
#include "synchronized_queue.h"

namespace android::chre::contexthub_cli {

using aidl::android::hardware::contexthub::AsyncEventType;
using aidl::android::hardware::contexthub::BnContextHubCallback;
using aidl::android::hardware::contexthub::BnEndpointCallback;
using aidl::android::hardware::contexthub::ContextHubInfo;
using aidl::android::hardware::contexthub::DataFlowId;
using aidl::android::hardware::contexthub::DataFlowSinkRegistrationParams;
using aidl::android::hardware::contexthub::EndpointId;
using aidl::android::hardware::contexthub::EndpointInfo;
using aidl::android::hardware::contexthub::HostEndpointInfo;
using aidl::android::hardware::contexthub::HubInfo;
using aidl::android::hardware::contexthub::IContextHub;
using aidl::android::hardware::contexthub::IContextHubCallback;
using aidl::android::hardware::contexthub::IContextHubDefault;
using aidl::android::hardware::contexthub::IEndpointCallback;
using aidl::android::hardware::contexthub::IEndpointCallbackDefault;
using aidl::android::hardware::contexthub::IEndpointCommunication;
using aidl::android::hardware::contexthub::Message;
using aidl::android::hardware::contexthub::MessageDeliveryStatus;
using aidl::android::hardware::contexthub::NanoappBinary;
using aidl::android::hardware::contexthub::NanoappInfo;
using aidl::android::hardware::contexthub::NanSessionRequest;
using aidl::android::hardware::contexthub::Reason;
using aidl::android::hardware::contexthub::Service;
using aidl::android::hardware::contexthub::Setting;
using aidl::android::hardware::contexthub::VendorHubInfo;
using ndk::ScopedAStatus;

const VendorHubInfo kVendorHubInfo = {
    .name = "contexthub_cli_hub",
    .version = 1,
};

const HubInfo kHubInfo = {
    .hubId = 0xbeefbeef,
    .hubDetails = kVendorHubInfo,
};

class EndpointCallback : public BnEndpointCallback {
 public:
  ScopedAStatus onEndpointStarted(
      const std::vector<EndpointInfo> &in_endpointInfos) override;

  ScopedAStatus onEndpointStopped(const std::vector<EndpointId> &in_endpointIds,
                                  Reason in_reason) override;

  ScopedAStatus onMessageReceived(int32_t in_sessionId,
                                  const Message &in_msg) override;

  ScopedAStatus onMessageDeliveryStatusReceived(
      int32_t in_sessionId, const MessageDeliveryStatus &in_msgStatus) override;
  ScopedAStatus onEndpointSessionOpenRequest(
      int32_t in_sessionId, const EndpointId &in_destination,
      const EndpointId &in_initiator,
      const std::optional<std::string> &in_serviceDescriptor) override;

  ScopedAStatus onCloseEndpointSession(int32_t in_sessionId,
                                       Reason in_reason) override;

  ScopedAStatus onEndpointSessionOpenComplete(int32_t in_sessionId) override;

  ScopedAStatus onDataFlowHostSinkRegistered(
      const DataFlowSinkRegistrationParams &in_params) override;

  ScopedAStatus onDataFlowOffloadEndpointUnregistered(
      const DataFlowId &in_dataFlowId, const EndpointId &in_endpointId,
      const std::vector<EndpointId> &in_destinationIds) override;

  /**
   * @brief Checks if a session exists for the given host and nanoapp.
   */
  int32_t getSessionId(uint16_t hostId, uint64_t targetEndpointId) const {
    auto it = mSessions.find({hostId, targetEndpointId});
    return (it != mSessions.end()) ? it->second : -1;
  }

  /**
   * @brief Adds a session to the tracking map.
   */
  void addSession(uint16_t hostId, uint64_t targetEndpointId,
                  int32_t sessionId) {
    mSessions[{hostId, targetEndpointId}] = sessionId;
  }

  /**
   * @brief Removes a session from the tracking map.
   */
  void removeSession(int32_t sessionId) {
    for (auto it = mSessions.begin(); it != mSessions.end(); ++it) {
      if (it->second == sessionId) {
        mSessions.erase(it);
        break;
      }
    }
  }

  /**
   * @brief Checks if an endpoint is registered on this hub.
   */
  bool isEndpointRegistered(uint16_t endpointId) const {
    return mRegisteredEndpoints.contains(endpointId);
  }

  /**
   * @brief Marks an endpoint as registered.
   */
  void markEndpointRegistered(uint16_t endpointId) {
    mRegisteredEndpoints.insert(endpointId);
  }

  /**
   * @brief Unmarks an endpoint as registered.
   */
  void unmarkEndpointRegistered(uint16_t endpointId) {
    mRegisteredEndpoints.erase(endpointId);
  }

  /**
   * @brief Prepares the callback to track a new session request.
   *
   * WARNING: Clients MUST call this method immediately before invoking
   * IEndpointCommunication::openEndpointSession() to clear any stale state.
   */
  void resetSessionOpenPromise() {
    mSessionOpenPromise = std::promise<int32_t>{};
  }

  /**
   * @brief Retrieves the future containing the newly established Session ID.
   *
   * @return A std::future that will yield the assigned Session ID once the
   * HAL successfully opens the session.
   */
  std::future<int32_t> getSessionOpenFuture() {
    return mSessionOpenPromise.get_future();
  }

  /**
   * @brief Retrieves an inbound message from the synchronized queue.
   *
   * Blocks the calling thread until a message is received from the HAL or
   * the timeout expires.
   *
   * @param message Out parameter to store the received message.
   * @param timeout The maximum time to wait for a message.
   * @return true if a message was successfully retrieved, false on timeout.
   */
  bool popMessage(Message &message, std::chrono::milliseconds timeout) {
    return mMessageQueue.pop(message, timeout);
  }

  /**
   * @brief Clears all pending messages from the queue.
   */
  void flushMessages() {
    mMessageQueue.flush();
  }

 private:
  std::promise<int32_t> mSessionOpenPromise;
  SynchronizedQueue<Message> mMessageQueue;

  // Map from {HostEndpointId, TargetEndpointId} to SessionId
  std::map<std::pair<uint16_t, uint64_t>, int32_t> mSessions;

  // Set of registered HostEndpointIds on this hub
  std::unordered_set<uint16_t> mRegisteredEndpoints;
};

class EndpointHelper {
 public:
  static void printEndpoints(std::vector<EndpointInfo> &endpoints);
};

}  // namespace android::chre::contexthub_cli
