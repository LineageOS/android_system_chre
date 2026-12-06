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

#include <aidl/android/hardware/contexthub/BnContextHubCallback.h>
#include <aidl/android/hardware/contexthub/IContextHub.h>
#include <condition_variable>
#include <future>
#include <mutex>
#include <queue>
#include <unordered_set>

#include "nanoapp_helper.h"
#include "synchronized_queue.h"

namespace android::chre::contexthub_cli {

using aidl::android::hardware::contexthub::AsyncEventType;
using aidl::android::hardware::contexthub::BnContextHubCallback;
using aidl::android::hardware::contexthub::ContextHubInfo;
using aidl::android::hardware::contexthub::ContextHubMessage;
using aidl::android::hardware::contexthub::HostEndpointInfo;
using aidl::android::hardware::contexthub::IContextHub;
using aidl::android::hardware::contexthub::MessageDeliveryStatus;
using aidl::android::hardware::contexthub::NanoappBinary;
using aidl::android::hardware::contexthub::NanoappInfo;
using aidl::android::hardware::contexthub::NanSessionRequest;
using aidl::android::hardware::contexthub::Setting;
using ndk::ScopedAStatus;

/** Default Context Hub ID used for commands when not specified otherwise. */
constexpr uint32_t kContextHubId = 0;

/** Default host endpoint ID used for plugins. */
constexpr uint16_t kDefaultHostEndpointId = 1;

/** Transaction ID used for nanoapp load operations. */
constexpr int32_t kLoadTransactionId = 1;

/** Transaction ID used for nanoapp unload operations. */
constexpr int32_t kUnloadTransactionId = 2;

/**
 * Timeout threshold for HAL operations like load/unload.
 *
 * Although the AIDL definition specifies a 30s cap, the multiclient HAL
 * might enforce a shorter timeout (e.g., 5s) to prevent blocking other clients.
 */
constexpr auto kTimeOutThresholdInSec = std::chrono::seconds(5);

/**
 * Implements the IContextHubCallback AIDL interface to receive asynchronous
 * responses and events from the Context Hub HAL.
 *
 * This class handles callbacks related to nanoapp information, messages,
 * transaction results, and other events. It uses a std::promise to signal
 * the main thread when a callback is received.
 */
class ContextHubCallback final : public BnContextHubCallback {
 public:
  explicit ContextHubCallback(const std::array<uint8_t, 16> &uuid)
      : mUuid(uuid) {}

  /**
   * See IContextHubCallback.aidl#handleNanoappInfo.
   */
  ScopedAStatus handleNanoappInfo(
      const std::vector<NanoappInfo> &appInfo) override;

  /**
   * See IContextHubCallback.aidl#handleContextHubMessage.
   */
  ScopedAStatus handleContextHubMessage(
      const ContextHubMessage &message,
      const std::vector<std::string> & /*msgContentPerms*/) override;

  /**
   * See IContextHubCallback.aidl#handleContextHubAsyncEvent.
   */
  ScopedAStatus handleContextHubAsyncEvent(AsyncEventType event) override;

  /**
   * See IContextHubCallback.aidl#handleTransactionResult.
   */
  ScopedAStatus handleTransactionResult(int32_t transactionId,
                                        bool success) override;

  /**
   * See IContextHubCallback.aidl#handleNanSessionRequest.
   */
  ScopedAStatus handleNanSessionRequest(
      const NanSessionRequest & /* request */) override;

  /**
   * See IContextHubCallback.aidl#handleMessageDeliveryStatus.
   */
  ScopedAStatus handleMessageDeliveryStatus(
      char16_t /* hostEndPointId */,
      const MessageDeliveryStatus & /* messageDeliveryStatus */) override;

  /**
   * See IContextHubCallback.aidl#getUuid.
   */
  ScopedAStatus getUuid(std::array<uint8_t, 16> *out_uuid) override;

  /**
   * See IContextHubCallback.aidl#getName.
   */
  ScopedAStatus getName(std::string *out_name) override;

  /**
   * @brief Checks if a host endpoint is already connected.
   */
  bool isEndpointConnected(uint16_t hostEndpointId) const {
    return mConnectedEndpoints.contains(hostEndpointId);
  }

  /**
   * @brief Marks a host endpoint as connected.
   */
  void markEndpointConnected(uint16_t hostEndpointId) {
    mConnectedEndpoints.insert(hostEndpointId);
  }

  /**
   * @brief Marks a host endpoint as disconnected.
   */
  void markEndpointDisconnected(uint16_t hostEndpointId) {
    mConnectedEndpoints.erase(hostEndpointId);
  }

  /**
   * Resets the internal promise, allowing the main thread to wait for the next
   * callback.
   */
  void resetPromise();

  /**
   * @brief Retrieves a message from the queue.
   *
   * Blocks until a message is available or the timeout expires.
   *
   * @param message Out parameter to store the message.
   * @param timeout The maximum time to wait.
   * @return true if a message was retrieved, false on timeout.
   */
  bool popMessage(ContextHubMessage &message,
                  std::chrono::milliseconds timeout) {
    return mMessageQueue.pop(message, timeout);
  }

  /**
   * @brief Clears all pending messages from the queue.
   */
  void flushMessages() {
    mMessageQueue.flush();
  }

  /**
   * A promise used to signal the main thread when a callback is received.
   *
   * TODO(b/247124878):
   * This promise is shared among all the HAL callbacks to simplify the
   * implementation. This is based on the assumption that every command should
   * get a response before timeout and the first callback triggered is for the
   * response.
   *
   * In very rare cases, however, the assumption doesn't hold:
   *  - multiple callbacks are triggered by a command and come back out of order
   *  - one command is timed out and the user typed in another command then the
   *  first callback for the first command is triggered
   * Once we have a chance we should consider refactor this design to let each
   * callback use their specific promises.
   */
  std::promise<void> promise;

 private:
  std::array<uint8_t, 16> mUuid;

  SynchronizedQueue<ContextHubMessage> mMessageQueue;

  std::unordered_set<uint16_t> mConnectedEndpoints;
};
}  // namespace android::chre::contexthub_cli
