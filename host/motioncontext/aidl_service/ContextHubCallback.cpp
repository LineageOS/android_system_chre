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

#include "ContextHubCallback.h"

#define LOG_TAG "ContextHubCallback"

#include <log/log.h>

namespace aidl::android::hardware::motioncontext {

using ::ndk::ScopedAStatus;

constexpr uint64_t kUnimocNanoappId = 0x476f6f676c00106d;

// 34a3a27e-9b83-4098-b564-e83b0c28106d
constexpr std::array<uint8_t, 16> kUuid = {0x34, 0xa3, 0xa2, 0x7e, 0x9b, 0x83,
                                           0x40, 0x98, 0xb5, 0x64, 0xe8, 0x3b,
                                           0x0c, 0x28, 0x10, 0x6d};

ContextHubCallback::ContextHubCallback(const std::string &clientName)
    : mClientName(clientName) {}

ScopedAStatus ContextHubCallback::handleNanoappInfo(
    const std::vector<contexthub::NanoappInfo> & /*appInfo*/) {
  ALOGD("%s", __func__);
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubCallback::handleContextHubMessage(
    const contexthub::ContextHubMessage &message,
    const std::vector<std::string> & /*msgContentPerms*/) {
  ALOGD("%s", __func__);
  if (message.nanoappId != kUnimocNanoappId) {
    return ScopedAStatus::ok();
  }

  ALOGE("Unhandled nanoapp message type: %u, status: %u, size: %zu",
        message.messageType, message.messageBody[0],
        message.messageBody.size());

  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubCallback::handleContextHubAsyncEvent(
    contexthub::AsyncEventType /*event*/) {
  ALOGD("%s", __func__);
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubCallback::handleTransactionResult(int32_t transactionId,
                                                          bool success) {
  ALOGD("transaction %u is %s", transactionId,
        success ? "successful" : "failed");
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubCallback::handleNanSessionRequest(
    const contexthub::NanSessionRequest & /* request */) {
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubCallback::handleMessageDeliveryStatus(
    char16_t /* hostEndPointId */,
    const contexthub::MessageDeliveryStatus & /* messageDeliveryStatus */) {
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubCallback::getUuid(std::array<uint8_t, 16> *out_uuid) {
  *out_uuid = kUuid;
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubCallback::getName(std::string *out_name) {
  *out_name = mClientName;
  return ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::motioncontext
