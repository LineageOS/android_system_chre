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

#include <aidl/android/hardware/contexthub/AsyncEventType.h>
#include <aidl/android/hardware/contexthub/BnContextHubCallback.h>
#include <aidl/android/hardware/contexthub/ContextHubMessage.h>
#include <aidl/android/hardware/contexthub/MessageDeliveryStatus.h>
#include <aidl/android/hardware/contexthub/NanSessionRequest.h>
#include <aidl/android/hardware/contexthub/NanoappInfo.h>
#include <string>
#include <vector>

namespace aidl::android::hardware::motioncontext {

/**
 * @class ContextHubCallback
 * @brief Handles core callbacks from the Context Hub HAL framework.
 *
 * Usage:
 * Implements the BnContextHubCallback interface required by the CHRE HAL client
 * library. Registered by MotionContextChreClientImpl during HAL initialization to receive
 * hub-level events. Within the motioncontext service, this acts mostly as a
 * logging sink or stub, as the primary payload data is routed through
 * ContextHubEndpointCallback instead.
 *
 * Lifetime:
 * Has the same lifetime as the underlying HalClient connection in
 * MotionContextChreClientImpl (which ties to the daemon lifecycle). Kept alive by a
 * shared_ptr managed by the HAL client framework.
 *
 * Thread-safety:
 * Thread-safe. Callbacks are invoked concurrently via the binder thread pool
 * originating from the CHRE HAL service.
 */
class ContextHubCallback
    : public ::aidl::android::hardware::contexthub::BnContextHubCallback {
 public:
  explicit ContextHubCallback(const std::string &clientName);

  ::ndk::ScopedAStatus handleNanoappInfo(
      const std::vector<::aidl::android::hardware::contexthub::NanoappInfo>
          &appInfo) override;

  ::ndk::ScopedAStatus handleContextHubMessage(
      const ::aidl::android::hardware::contexthub::ContextHubMessage &message,
      const std::vector<std::string> & /*msgContentPerms*/) override;

  ::ndk::ScopedAStatus handleContextHubAsyncEvent(
      ::aidl::android::hardware::contexthub::AsyncEventType event) override;

  ::ndk::ScopedAStatus handleTransactionResult(int32_t transactionId,
                                               bool success) override;

  ::ndk::ScopedAStatus handleNanSessionRequest(
      const ::aidl::android::hardware::contexthub::NanSessionRequest
          & /* request */) override;

  ::ndk::ScopedAStatus handleMessageDeliveryStatus(
      char16_t /* hostEndPointId */,
      const ::aidl::android::hardware::contexthub::MessageDeliveryStatus
          & /* messageDeliveryStatus */) override;

  ::ndk::ScopedAStatus getUuid(std::array<uint8_t, 16> *out_uuid) override;

  ::ndk::ScopedAStatus getName(std::string *out_name) override;

 private:
  std::string mClientName;
};

}  // namespace aidl::android::hardware::motioncontext
