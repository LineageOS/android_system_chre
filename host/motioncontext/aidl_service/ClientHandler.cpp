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

#include "ClientHandler.h"

#define LOG_TAG "MotionContextService"
#include <log/log.h>

namespace aidl::android::hardware::motioncontext {

using ::ndk::ScopedAStatus;

ClientHandler::ClientHandler(std::weak_ptr<ClientHandlerCallbacks> callbacks,
                             int32_t clientId)
    : mCallbacks(callbacks), mClientId(clientId) {}

ClientHandler::~ClientHandler() {
  if (auto callbacks = mCallbacks.lock()) {
    // Graceful disconnect cleanup
    callbacks->removeClient(mClientId);
  }
}

ScopedAStatus ClientHandler::configureMotionSubscription(
    const std::vector<MotionSubscription> &in_subscriptions,
    int32_t in_cookie) {
  if (auto callbacks = mCallbacks.lock()) {
    callbacks->sendSubscriptionRequest(in_subscriptions, mClientId, in_cookie);
  } else {
    ALOGW("Callbacks target is gone!");
  }
  return ScopedAStatus::ok();
}

ScopedAStatus ClientHandler::ackEvent(int32_t sequenceNumber) {
  if (auto callbacks = mCallbacks.lock()) {
    callbacks->ackEvent(sequenceNumber, mClientId);
  } else {
    ALOGW("Callbacks target is gone!");
  }
  return ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::motioncontext
