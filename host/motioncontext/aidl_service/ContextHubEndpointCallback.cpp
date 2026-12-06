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

#include "ContextHubEndpointCallback.h"

#define LOG_TAG "ContextHubEndpointCallback"

#include <log/log.h>
#include <mutex>

#include "MotionContextChreClientImpl.h"
#include "MessageUtils.h"
#include "unimoc.pb.h"

namespace aidl::android::hardware::motioncontext {

using ::ndk::ScopedAStatus;

ScopedAStatus ContextHubEndpointCallback::onEndpointStarted(
    const std::vector<EndpointInfo> &endpointInfos) {
  ALOGD("%s", __func__);
  mChreClientImpl.onEndpointStarted(endpointInfos);
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubEndpointCallback::onEndpointStopped(
    const std::vector<EndpointId> &endpointIds, Reason reason) {
  ALOGD("%s. reason: %d", __func__, reason);
  mChreClientImpl.onEndpointStopped(endpointIds, reason);
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubEndpointCallback::onMessageReceived(
    int32_t sessionId, const Message &message) {
  ALOGD("Received motion event with session id: %d, type: %d, size: %zu",
        sessionId, message.type, message.content.size());
  mChreClientImpl.onMessageReceived(sessionId, message);
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubEndpointCallback::onMessageDeliveryStatusReceived(
    int32_t /* sessionId */, const MessageDeliveryStatus & /* msgStatus */) {
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubEndpointCallback::onEndpointSessionOpenRequest(
    int32_t sessionId, const EndpointId & /*destination*/,
    const EndpointId & /*initiator*/,
    const std::optional<std::string> &serviceDescriptor) {
  mChreClientImpl.onEndpointSessionOpenRequest(sessionId, serviceDescriptor);
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubEndpointCallback::onCloseEndpointSession(
    int32_t sessionId, Reason reason) {
  mChreClientImpl.onCloseEndpointSession(sessionId, reason);
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubEndpointCallback::onEndpointSessionOpenComplete(
    int32_t sessionId) {
  mChreClientImpl.onEndpointSessionOpenComplete(sessionId);
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubEndpointCallback::onDataFlowHostSinkRegistered(
    const DataFlowSinkRegistrationParams & /*params*/) {
  ALOGW("Received unexpected onDataFlowHostSinkRegistered()");
  return ScopedAStatus::ok();
}

ScopedAStatus ContextHubEndpointCallback::onDataFlowOffloadEndpointUnregistered(
    const DataFlowId & /*dataFlowId*/, const EndpointId & /*endpointId*/,
    const std::vector<EndpointId> & /*destinationIds*/) {
  ALOGW("Received unexpected onDataFlowOffloadEndpointUnregistered()");
  return ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::motioncontext
