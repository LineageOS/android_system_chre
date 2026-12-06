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

#include "plugin_context.h"
#include <array>
#include <iostream>

namespace android::chre::contexthub_cli {

using aidl::android::hardware::contexthub::ContextHubMessage;
using aidl::android::hardware::contexthub::EndpointId;
using aidl::android::hardware::contexthub::Message;

PluginContext::PluginContext(
    uint16_t hostEndpointId, uint64_t targetEndpointId, uint64_t targetHubId,
    std::shared_ptr<aidl::android::hardware::contexthub::IContextHub>
        contextHub,
    std::shared_ptr<ContextHubCallback> callback,
    std::shared_ptr<EndpointCallback> endpointCallback,
    std::shared_ptr<aidl::android::hardware::contexthub::IEndpointCommunication>
        communication,
    MessagingModel messagingModel, const char *serviceDescriptor)
    : mHostEndpointId(hostEndpointId),
      mTargetEndpointId(targetEndpointId),
      mTargetHubId(targetHubId),
      mContextHub(contextHub),
      mCallback(callback),
      mEndpointCallback(endpointCallback),
      mCommunication(communication),
      mMessagingModel(messagingModel),
      mServiceDescriptor(serviceDescriptor) {}

std::optional<int64_t> PluginContext::getRemoteHubId() {
  std::vector<EndpointInfo> endpoints;
  auto status = mContextHub->getEndpoints(&endpoints);
  if (!status.isOk()) {
    std::cerr << "Failed to get endpoints from HAL: " << status.getMessage()
              << std::endl;
    return std::nullopt;
  }
  for (const auto &endpoint : endpoints) {
    if (endpoint.id.id == static_cast<int64_t>(mTargetEndpointId)) {
      return endpoint.id.hubId;
    }
  }
  return std::nullopt;
}

bool PluginContext::sendSessionMessage(const PluginMessage &message) {
  if (mCommunication == nullptr) {
    std::cerr << "Session communication not initialized." << std::endl;
    return false;
  }

  // 1. Ensure Endpoint is registered on this hub
  if (!mEndpointCallback->isEndpointRegistered(mHostEndpointId)) {
    EndpointInfo hostEndpoint;
    hostEndpoint.id.id = mHostEndpointId;
    hostEndpoint.id.hubId = kHubInfo.hubId;
    hostEndpoint.type = EndpointInfo::EndpointType::APP;
    hostEndpoint.name = "contexthub_cli";
    hostEndpoint.version = 1;

    auto status = mCommunication->registerEndpoint(hostEndpoint);
    if (!status.isOk()) {
      std::cerr << "Failed to register endpoint: " << status.getMessage()
                << std::endl;
      return false;
    }
    mEndpointCallback->markEndpointRegistered(mHostEndpointId);
  }

  // 2. Ensure Session is open
  int32_t sessionId =
      mEndpointCallback->getSessionId(mHostEndpointId, mTargetEndpointId);
  if (sessionId == -1) {
    std::cout << "Opening session from 0x" << std::hex << mHostEndpointId
              << " to endpoint 0x" << mTargetEndpointId << "..." << std::endl;
    if (mTargetHubId == HUB_ID_ANY) {
      auto resolvedHubId = getRemoteHubId();
      if (resolvedHubId) {
        mTargetHubId = *resolvedHubId;
        std::cout << "Resolved hub ID to 0x" << mTargetHubId << std::endl;
      } else {
        std::cerr << "Failed to resolve hub ID for endpoint 0x" << std::hex
                  << mTargetEndpointId << std::dec << std::endl;
        return false;
      }
    }

    std::array<int32_t, 2> range;
    auto status = mCommunication->requestSessionIdRange(1, &range);
    if (!status.isOk()) {
      std::cerr << "Failed to request session ID range." << std::endl;
      return false;
    }
    int32_t requestedSessionId = range[0];

    EndpointId initiator = {.id = mHostEndpointId, .hubId = kHubInfo.hubId};
    EndpointId destination = {
        .id = static_cast<int64_t>(mTargetEndpointId),
        .hubId = static_cast<int64_t>(mTargetHubId),
    };

    std::optional<std::string> descriptorOpt = std::nullopt;
    if (mServiceDescriptor != nullptr) {
      descriptorOpt = mServiceDescriptor;
    }

    mEndpointCallback->resetSessionOpenPromise();
    status = mCommunication->openEndpointSession(
        requestedSessionId, destination, initiator, descriptorOpt);
    if (!status.isOk()) {
      std::cerr << "Failed to open endpoint session: " << status.getMessage()
                << " (exception: " << status.getExceptionCode()
                << ", service_error: " << status.getServiceSpecificError()
                << ")" << std::endl;
      return false;
    }

    // Block until session opened
    auto future = mEndpointCallback->getSessionOpenFuture();
    if (future.wait_for(kTimeOutThresholdInSec) != std::future_status::ready) {
      std::cerr << "Timed out waiting for session open." << std::endl;
      return false;
    }

    sessionId = future.get();
    mEndpointCallback->addSession(mHostEndpointId, mTargetEndpointId,
                                  sessionId);
  }

  // 3. Send message over session
  Message msg;
  msg.sequenceNumber = 0;  // Default sequence number
  msg.flags = 0;
  msg.type = static_cast<int32_t>(message.messageType);
  msg.content = std::vector<uint8_t>(
      message.messageBody, message.messageBody + message.messageBodySize);

  auto status = mCommunication->sendMessageToEndpoint(sessionId, msg);
  if (!status.isOk()) {
    std::cerr << "Failed to send session message: " << status.getMessage()
              << " (error code: " << status.getServiceSpecificError() << ")"
              << std::endl;
  }
  return status.isOk();
}

bool PluginContext::sendLegacyMessage(const PluginMessage &message) {
  // Ensure legacy endpoint is connected
  if (!mCallback->isEndpointConnected(mHostEndpointId)) {
    aidl::android::hardware::contexthub::HostEndpointInfo info = {
        .hostEndpointId = static_cast<char16_t>(mHostEndpointId),
        .type =
            aidl::android::hardware::contexthub::HostEndpointInfo::Type::NATIVE,
        .packageName = "contexthub_cli",
    };
    auto status = mContextHub->onHostEndpointConnected(info);
    if (!status.isOk()) {
      std::cerr << "Failed to connect host endpoint: " << status.getMessage()
                << std::endl;
      return false;
    }
    mCallback->markEndpointConnected(mHostEndpointId);
  }

  ContextHubMessage contextHubMessage = {
      .nanoappId = static_cast<int64_t>(mTargetEndpointId),
      .hostEndPoint = static_cast<char16_t>(mHostEndpointId),
      .messageType = static_cast<int32_t>(message.messageType),
      .messageBody = std::vector<uint8_t>(
          message.messageBody, message.messageBody + message.messageBodySize),
      .permissions = {},
  };
  auto status = mContextHub->sendMessageToHub(kContextHubId, contextHubMessage);
  if (!status.isOk()) {
    std::cerr << "Failed to send legacy message: " << status.getMessage()
              << " (error code: " << status.getServiceSpecificError() << ")"
              << std::endl;
  }
  return status.isOk();
}

bool PluginContext::sendMessage(const PluginMessage &message) {
  if (mMessagingModel == MessagingModel::SESSION) {
    return sendSessionMessage(message);
  } else {
    return sendLegacyMessage(message);
  }
}

bool PluginContext::receiveSessionMessage(PluginMessage &message,
                                          uint32_t timeoutMs) {
  Message sessionMessage;
  if (mEndpointCallback->popMessage(sessionMessage,
                                    std::chrono::milliseconds(timeoutMs))) {
    message.messageType = sessionMessage.type;
    mLastReceivedMessageBody = sessionMessage.content;
    message.messageBody = mLastReceivedMessageBody.data();
    message.messageBodySize = mLastReceivedMessageBody.size();
    return true;
  }
  std::cerr << "Timed out waiting for session message." << std::endl;
  return false;
}

bool PluginContext::receiveLegacyMessage(PluginMessage &message,
                                         uint32_t timeoutMs) {
  ContextHubMessage halMessage;
  if (mCallback->popMessage(halMessage, std::chrono::milliseconds(timeoutMs))) {
    message.messageType = halMessage.messageType;
    mLastReceivedMessageBody = halMessage.messageBody;
    message.messageBody = mLastReceivedMessageBody.data();
    message.messageBodySize = mLastReceivedMessageBody.size();
    return true;
  }
  std::cerr << "Timed out waiting for legacy message." << std::endl;
  return false;
}

bool PluginContext::receiveMessage(PluginMessage &message, uint32_t timeoutMs) {
  if (mMessagingModel == MessagingModel::SESSION) {
    return receiveSessionMessage(message, timeoutMs);
  } else {
    return receiveLegacyMessage(message, timeoutMs);
  }
}

}  // namespace android::chre::contexthub_cli
