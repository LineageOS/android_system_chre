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

#include "MotionContextChreClientImpl.h"

#define LOG_TAG "MotionContextChreClientImpl"

#include <android/binder_manager.h>
#include <log/log.h>
#include <utils/SystemClock.h>
#include <cinttypes>
#include <string>

#include "MessageUtils.h"
#include "chre_host/hal_client.h"
#include "unimoc.pb.h"

namespace aidl::android::hardware::motioncontext {

using ::aidl::android::hardware::motioncontext::IMotionContext;
using ::android::chre::HostEndpointInfo;
using ::ndk::ScopedAStatus;

void MotionContextChreClientImpl::sendSubscriptionRequest(
    const std::vector<MotionSubscription> &in_subscriptions, int32_t client_id,
    int32_t in_cookie) {
  std::lock_guard<std::mutex> lock(mClientMutex);
  if (!mIsSessionOpen) {
    ALOGE("Session is not open, cannot send subscription request");
    return;
  }
  // Send the subscription request
  Message subscriptionRequestMsg = util::createMotionSubscriptionRequestMessage(
      in_subscriptions, client_id, in_cookie);
  if (!mEndpointCommunication
           ->sendMessageToEndpoint(mSessionId, subscriptionRequestMsg)
           .isOk()) {
    ALOGE("Failed to send motion subscription request message");
  }
}

bool MotionContextChreClientImpl::startUnimocEndpoint() {
  std::lock_guard<std::mutex> lock(mClientMutex);

  // TODO(b/474367129): Add retry mechanisms, or higher error reporting

  // Connect to the CHRE HAL if not connected.
  ALOGD("Connecting CHRE Client");
  if (!connectChreClient()) {
    return false;
  }

  // Register the MotionContextService HAL endpoint
  ALOGD("Registering CHRE Client");
  if (!mIsMotionContextHalEndpointRegistered) {
    mEndpointCommunication->registerEndpoint(mMotionContextHalEndpointInfo);
    mIsMotionContextHalEndpointRegistered = true;
  }

  // Try to find the endpoint now and open a session
  ALOGD("Finding Unimoc Endpoint");
  if (!findUnimocEndpoint()) {
    return false;
  }
  if (!openSession()) {
    return false;
  }

  ALOGI("Unimoc endpoint started");
  return true;
}

void MotionContextChreClientImpl::stopUnimocEndpoint() {
  std::lock_guard<std::mutex> lock(mClientMutex);

  // Disable the Unimoc nanoapp
  Message disableMsg = util::createDisableMotionContextMessage();
  if (mIsSessionOpen) {
    if (!mEndpointCommunication->sendMessageToEndpoint(mSessionId, disableMsg)
            .isOk()) {
      ALOGE("Failed to send disable motion context message");
    }
    mEndpointCommunication->closeEndpointSession(mSessionId,
                                                 Reason::ENDPOINT_GONE);
    mIsSessionOpen = false;
  }

  // Unregister the MotionContextService HAL endpoint
  if (mIsMotionContextHalEndpointRegistered) {
    mEndpointCommunication->unregisterEndpoint(mMotionContextHalEndpointInfo);
    mIsMotionContextHalEndpointRegistered = false;
  }

  // Reset the Unimoc endpoint info
  mUnimocEndpointInfo.reset();
}

bool MotionContextChreClientImpl::initCallbacks() {
  // Create Context Hub client callback
  if (mCallback == nullptr) {
    mCallback =
        ContextHubCallback::make<ContextHubCallback>(kMotionContextHalName);
    if (mCallback == nullptr) {
      ALOGE("Failed to create Context Hub client callback");
      return false;
    }
  }

  // Create the endpoint callback
  if (mEndpointCallback == nullptr) {
    mEndpointCallback =
        ContextHubEndpointCallback::make<ContextHubEndpointCallback>(*this);
    if (mEndpointCallback == nullptr) {
      ALOGE("Failed to create Context Hub endpoint callback");
      return false;
    }
  }
  return true;
}

bool MotionContextChreClientImpl::initHalClient() {
  // Create the client
  if (mClient == nullptr) {
    mClient = HalClient::create(mCallback);
    if (mClient == nullptr) {
      ALOGE("Failed to init the connection to HAL");
      return false;
    }
  }

  // Connect to CHRE HAL
  // TODO(b/474367129): Use connectInBackground to avoid blocking
  if (!mClient->isConnected()) {
    bool ret = mClient->connect();
    if (!ret) {
      ALOGE("Connect CHRE HAL failed");
      mClient = nullptr;
      return false;
    }
  }
  return true;
}

bool MotionContextChreClientImpl::registerEndpointHub() {
  // Register the endpoint hub
  if (mEndpointCommunication != nullptr) {
    ALOGE("Endpoint communication already exists");
  }
  if (!mClient
           ->registerEndpointHub(mEndpointCallback, mMotionContextHalHubInfo,
                                 &mEndpointCommunication)
           .isOk() ||
      mEndpointCommunication == nullptr) {
    ALOGE("Failed to register endpoint hub");
    return false;
  }
  return true;
}

bool MotionContextChreClientImpl::requestSessionIdRange() {
  // Request a session id range
  if (mSessionId ==
      ::android::chre::IEndpointCommunication::SESSION_ID_INVALID) {
    std::array<int32_t, 2> sessionIdRange;
    // Note, all clients of the motioncontext service share a common
    // MotionContextChreClientImpl, so only one SessionId is required.
    if (!mEndpointCommunication
             ->requestSessionIdRange(/* size= */ 1, &sessionIdRange)
             .isOk()) {
      ALOGE("Failed to request session id range");
      return false;
    }
    mSessionId = sessionIdRange[0];
    if (mSessionId ==
        ::android::chre::IEndpointCommunication::SESSION_ID_INVALID) {
      ALOGE("Failed to request session id range");
      return false;
    }
  }
  return true;
}

bool MotionContextChreClientImpl::connectChreClient() {
  return initCallbacks() && initHalClient() && registerEndpointHub() &&
         requestSessionIdRange();
}

std::optional<EndpointInfo> MotionContextChreClientImpl::findUnimocEndpoint(
    const std::vector<EndpointInfo> &endpoints) {
  for (const auto &endpoint : endpoints) {
    for (const auto &service : endpoint.services) {
      if (std::strcmp(service.serviceDescriptor.c_str(),
                      kUnimocServiceDescriptor) == 0) {
        return endpoint;
      }
    }
  }
  return std::nullopt;
}

void MotionContextChreClientImpl::onEndpointStarted(
    const std::vector<EndpointInfo> &endpointInfos) {
  std::lock_guard<std::mutex> lock(mClientMutex);
  std::optional<EndpointInfo> unimocEndpointInfo =
      findUnimocEndpoint(endpointInfos);
  if (unimocEndpointInfo.has_value()) {
    mUnimocEndpointInfo = unimocEndpointInfo;
    openSession();
  }
}

void MotionContextChreClientImpl::onEndpointStopped(
    const std::vector<EndpointId> &endpointIds, Reason /*reason*/) {
  std::lock_guard<std::mutex> lock(mClientMutex);

  if (!mUnimocEndpointInfo.has_value()) {
    return;
  }

  for (const auto &endpointId : endpointIds) {
    if (endpointId.id == mUnimocEndpointInfo->id.id &&
        endpointId.hubId == mUnimocEndpointInfo->id.hubId) {
      mUnimocEndpointInfo = std::nullopt;
      mIsSessionOpen = false;
      break;
    }
  }
}

void MotionContextChreClientImpl::onMessageReceived(int32_t sessionId,
                                       const Message &message) {
  std::lock_guard<std::mutex> lock(mClientMutex);
  if (sessionId != mSessionId) {
    ALOGW("Received message for unknown session id %d", sessionId);
    return;
  }

  auto errorCode =
      ::aidl::android::hardware::contexthub::ErrorCode::DESTINATION_NOT_FOUND;

  if (message.type == unimoc::MOTION_EVENT_CALLBACK) {
    unimoc::MotionEventCallback callback;
    if (util::parseMotionEventCallback(message, &callback)) {
      if (callback.has_client_id() && callback.has_motion_event()) {
        if (mCallbacks.onMotionEvent) {
          aidl::android::hardware::motioncontext::MotionEvent aidl_event =
              util::convertToAidlMotionEvent(callback.motion_event());
          mCallbacks.onMotionEvent(callback.client_id(), aidl_event);
          errorCode = ::aidl::android::hardware::contexthub::ErrorCode::OK;
        } else {
          ALOGE("No callback registered for motion event");
        }
      } else {
        ALOGE("Received incomplete motion event callback");
      }
    } else {
      ALOGE("Failed to parse motion event callback");
    }
  } else if (message.type == unimoc::MOTION_CONTEXT_ERROR_CALLBACK) {
    unimoc::MotionContextErrorCallback callback;
    if (util::parseMotionContextErrorCallback(message, &callback)) {
      if (callback.has_client_id() && callback.has_error() &&
          callback.has_cookie()) {
        if (mCallbacks.onMotionContextError) {
          aidl::android::hardware::motioncontext::ErrorCode aidl_error =
              util::convertToAidlErrorCode(callback.error());
          mCallbacks.onMotionContextError(callback.client_id(), aidl_error,
                                          callback.cookie());
          errorCode = ::aidl::android::hardware::contexthub::ErrorCode::OK;
        } else {
          ALOGE("No callback registered for motion context error");
        }
      } else {
        ALOGE("Received incomplete motion context error callback");
      }
    } else {
      ALOGE("Failed to parse motion context error callback");
    }
  }

  if (message.flags & Message::FLAG_REQUIRES_DELIVERY_STATUS) {
    MessageDeliveryStatus status = {
        .messageSequenceNumber = message.sequenceNumber,
        .errorCode = errorCode,
    };
    if (!mEndpointCommunication
             ->sendMessageDeliveryStatusToEndpoint(sessionId, status)
             .isOk()) {
      ALOGE("Failed to send message delivery status on session %" PRId32,
            sessionId);
    }
  }
}

void MotionContextChreClientImpl::onEndpointSessionOpenRequest(
    int32_t sessionId, const std::optional<std::string> &serviceDescriptor) {
  std::lock_guard<std::mutex> lock(mClientMutex);
  ALOGE(
      "Received unexpected onEndpointSessionOpenRequest(). Sessions should be "
      "exclusively opened by the host. Session id: %d, service descriptor: %s",
      sessionId, serviceDescriptor.value_or("").c_str());
  mEndpointCommunication->closeEndpointSession(
      sessionId, Reason::OPEN_ENDPOINT_SESSION_REQUEST_REJECTED);
}

void MotionContextChreClientImpl::onCloseEndpointSession(int32_t sessionId, Reason reason) {
  std::lock_guard<std::mutex> lock(mClientMutex);
  if (sessionId == mSessionId) {
    ALOGE("Unimoc endpoint session closed with reason %d",
          static_cast<int>(reason));
    mUnimocEndpointInfo = std::nullopt;
    mIsSessionOpen = false;
  }
}

void MotionContextChreClientImpl::onEndpointSessionOpenComplete(int32_t sessionId) {
  std::lock_guard<std::mutex> lock(mClientMutex);
  if (sessionId == mSessionId) {
    ALOGV("Unimoc endpoint session successfully opened");
    mIsSessionOpen = true;
    if (!enableUnimocNanoapp()) {
      ALOGE("Unimoc enable failed.");
      // TODO(b/474367129): Add retry mechanism, or higher error reporting
    }
  }
}

bool MotionContextChreClientImpl::findUnimocEndpoint() {
  if (!mUnimocEndpointInfo.has_value()) {
    std::vector<EndpointInfo> endpoints;
    if (!mClient->getEndpoints(&endpoints).isOk()) {
      ALOGE("Failed to get the list of endpoints");
      return false;
    }

    mUnimocEndpointInfo = findUnimocEndpoint(endpoints);
    if (!mUnimocEndpointInfo.has_value()) {
      ALOGW(
          "Failed to find the Unimoc endpoint. Will not connect until it is "
          "available.");
      return false;
    }
  }
  return true;
}

bool MotionContextChreClientImpl::openSession() {
  if (!mUnimocEndpointInfo.has_value()) {
    ALOGE("Unimoc endpoint info is not available, cannot open session");
    return false;
  }

  // Open a session request to the Unimoc endpoint
  if (!mIsSessionOpen &&
      !mEndpointCommunication
           ->openEndpointSession(mSessionId, mUnimocEndpointInfo.value().id,
                                 mMotionContextHalEndpointInfo.id,
                                 kUnimocServiceDescriptor)
           .isOk()) {
    ALOGE("Failed to open a session to the Unimoc endpoint");
    return false;
  }
  ALOGI("Opened a session request to the Unimoc endpoint");
  return true;
}

bool MotionContextChreClientImpl::enableUnimocNanoapp() {
  ALOGD("Enabling Unimoc nanoapp");
  if (!mIsSessionOpen) {
    LOG_ALWAYS_FATAL("Unimoc nanoapp enable called without open session");
  }

  Message enableMsg = util::createEnableMotionContextMessage();
  if (!mEndpointCommunication->sendMessageToEndpoint(mSessionId, enableMsg)
           .isOk()) {
    ALOGE("Failed to send enable motion context message");
    return false;
  }

  return true;
}

}  // namespace aidl::android::hardware::motioncontext