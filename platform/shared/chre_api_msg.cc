/*
 * Copyright (C) 2024 The Android Open Source Project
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

#include "chre/core/event_loop_manager.h"
#include "chre/core/wakeup_reason.h"
#include "chre/core/wakeup_stats_manager.h"
#include "chre/platform/context.h"
#include "chre/platform/log.h"
#include "chre/platform/shared/memory.h"
#include "chre/util/macros.h"
#include "chre_api/chre/common.h"
#include "chre_api/chre/event.h"
#include "chre_api/chre/msg.h"

#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>

using ::chre::EventLoop;
using ::chre::EventLoopManager;
using ::chre::EventLoopManagerSingleton;
using ::chre::forceDramAccess;
using ::chre::getCurrentEventLoop;
using ::chre::GlobalApiLockGuard;
using ::chre::MultiThreadingApiMutex;
using ::chre::Nanoapp;
using ::chre::WakeupReason;
using ::chre::WakeupStatsManager;

#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
namespace {

// Called prior to all CHRE message API calls.
void chreMsgPreApiCall() {
#ifdef CHRE_MESSAGE_ROUTER_HP_SUPPORT_ENABLED
  forceDramAccess();
#endif  // CHRE_MESSAGE_ROUTER_HP_SUPPORT_ENABLED
}

}  // namespace
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED

DLL_EXPORT bool chreMsgGetEndpointInfo(uint64_t hubId, uint64_t endpointId,
                                       struct chreMsgEndpointInfo *info) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  chreMsgPreApiCall();
  EventLoopManager::validateChreApiCall(__func__);
  GlobalApiLockGuard lock;
  return info != nullptr && EventLoopManagerSingleton::get()
                                ->getChreMessageHubManager()
                                .getEndpointInfo(hubId, endpointId, *info);
#else
  UNUSED_VAR(hubId);
  UNUSED_VAR(endpointId);
  UNUSED_VAR(info);
  return false;
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
}

DLL_EXPORT bool chreMsgConfigureEndpointReadyEvents(uint64_t hubId,
                                                    uint64_t endpointId,
                                                    bool enable) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  chreMsgPreApiCall();
  Nanoapp *nanoapp = EventLoopManager::validateChreApiCall(__func__);
  GlobalApiLockGuard lock;
  return EventLoopManagerSingleton::get()
      ->getChreMessageHubManager()
      .configureReadyEvents(nanoapp->getInstanceId(), nanoapp->getAppId(),
                            hubId, endpointId,
                            /* serviceDescriptor= */ nullptr, enable);
#else
  UNUSED_VAR(hubId);
  UNUSED_VAR(endpointId);
  UNUSED_VAR(enable);
  return false;
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
}

DLL_EXPORT bool chreMsgConfigureServiceReadyEvents(
    uint64_t hubId, const char *serviceDescriptor, bool enable) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  chreMsgPreApiCall();
  Nanoapp *nanoapp = EventLoopManager::validateChreApiCall(__func__);
  GlobalApiLockGuard lock;
  return EventLoopManagerSingleton::get()
      ->getChreMessageHubManager()
      .configureReadyEvents(nanoapp->getInstanceId(), nanoapp->getAppId(),
                            hubId,
                            /* endpointId= */ CHRE_MSG_ENDPOINT_ID_INVALID,
                            serviceDescriptor, enable);
#else
  UNUSED_VAR(hubId);
  UNUSED_VAR(serviceDescriptor);
  UNUSED_VAR(enable);
  return false;
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
}

DLL_EXPORT bool chreMsgSessionGetInfo(uint16_t sessionId,
                                      struct chreMsgSessionInfo *info) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  chreMsgPreApiCall();
  Nanoapp *nanoapp = EventLoopManager::validateChreApiCall(__func__);
  GlobalApiLockGuard lock;
  return info != nullptr &&
         EventLoopManagerSingleton::get()
             ->getChreMessageHubManager()
             .getSessionInfo(nanoapp->getAppId(), sessionId, *info);
#else
  UNUSED_VAR(sessionId);
  UNUSED_VAR(info);
  return false;
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
}

DLL_EXPORT bool chreMsgPublishServices(
    const struct chreMsgServiceInfo *services, size_t numServices) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  chreMsgPreApiCall();
  Nanoapp *nanoapp = EventLoopManager::validateChreApiCall(__func__);
  EventLoop *eventLoop = getCurrentEventLoop();
  CHRE_ASSERT(eventLoop != nullptr);
  if (!nanoapp->isInNanoappStart()) {
    LOGE("chreMsgPublishServices must be called from nanoappStart");
    return false;
  }
  if (eventLoop->currentNanoappIsStopping()) {
    LOGW("Rejecting service publish from app instance %" PRIu16
         " because it's stopping",
         nanoapp->getInstanceId());
    return false;
  }
  GlobalApiLockGuard lock;
  return EventLoopManagerSingleton::get()
      ->getChreMessageHubManager()
      .publishServices(nanoapp->getAppId(), services, numServices);
#else
  UNUSED_VAR(services);
  UNUSED_VAR(numServices);
  return false;
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
}

DLL_EXPORT bool chreMsgSessionOpenAsync(uint64_t hubId, uint64_t endpointId,
                                        const char *serviceDescriptor) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  chreMsgPreApiCall();
  Nanoapp *nanoapp = EventLoopManager::validateChreApiCall(__func__);
  EventLoop *eventLoop = getCurrentEventLoop();
  CHRE_ASSERT(eventLoop != nullptr);
  if (eventLoop->currentNanoappIsStopping()) {
    LOGW("Rejecting session open from app instance %" PRIu16
         " because it's stopping",
         nanoapp->getInstanceId());
    return false;
  }
  GlobalApiLockGuard lock;
  return EventLoopManagerSingleton::get()
      ->getChreMessageHubManager()
      .openDefaultSessionAsync(nanoapp->getAppId(), hubId, endpointId,
                               serviceDescriptor);
#else
  UNUSED_VAR(hubId);
  UNUSED_VAR(endpointId);
  UNUSED_VAR(serviceDescriptor);
  return false;
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
}

DLL_EXPORT bool chreMsgSessionCloseAsync(uint16_t sessionId) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  chreMsgPreApiCall();
  Nanoapp *nanoapp = EventLoopManager::validateChreApiCall(__func__);
  GlobalApiLockGuard lock;
  return EventLoopManagerSingleton::get()
      ->getChreMessageHubManager()
      .closeSession(nanoapp->getAppId(), sessionId);
#else
  UNUSED_VAR(sessionId);
  return false;
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
}

DLL_EXPORT bool chreMsgSend(void *message, size_t messageSize,
                            uint32_t messageType, uint16_t sessionId,
                            uint32_t messagePermissions,
                            chreMessageFreeFunction *freeCallback) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  bool success = false;
  bool asyncFreeScheduled = false;
  chreMsgPreApiCall();
  {
    // Note that we place the GlobalApiLockGuard here to avoid holding
    // the lock when freeCallback is invoked.
    Nanoapp *nanoapp = EventLoopManager::validateChreApiCall(__func__);
    EventLoop *eventLoop = getCurrentEventLoop();
    CHRE_ASSERT(eventLoop != nullptr);
    if (eventLoop->currentNanoappIsStopping()) {
      LOGW("Rejecting message from app instance %" PRIu16
           " because it's stopping",
           nanoapp->getInstanceId());
    } else {
      GlobalApiLockGuard lock;
      WakeupStatsManager &wakeupStatsManager =
          EventLoopManagerSingleton::get()->getWakeupStatsManager();
      bool wokeHost = false;

      struct chreMsgSessionInfo sessionInfo;
      struct chreMsgEndpointInfo endpointInfo;
      auto &messageHubManager =
          EventLoopManagerSingleton::get()->getChreMessageHubManager();
      if (messageHubManager.getSessionInfo(nanoapp->getAppId(), sessionId,
                                           sessionInfo) &&
          messageHubManager.getEndpointInfo(
              sessionInfo.hubId, sessionInfo.endpointId, endpointInfo)) {
        if (endpointInfo.type == CHRE_MSG_ENDPOINT_TYPE_HOST_FRAMEWORK ||
            endpointInfo.type == CHRE_MSG_ENDPOINT_TYPE_HOST_APP ||
            endpointInfo.type == CHRE_MSG_ENDPOINT_TYPE_HOST_NATIVE) {
          wokeHost = wakeupStatsManager.willWakeupHost();
        }
      }

      success = messageHubManager.sendMessage(
          message, messageSize, messageType, sessionId, messagePermissions,
          freeCallback, nanoapp->getAppId(), asyncFreeScheduled);

      if (success && wokeHost) {
        wakeupStatsManager.blameWakeup(nanoapp, WakeupReason::NANOAPP_MESSAGE);
      }
    }
  }
  if (!asyncFreeScheduled && freeCallback != nullptr) {
    freeCallback(message, messageSize);
  }
  return success;
#else
  UNUSED_VAR(messageType);
  UNUSED_VAR(sessionId);
  UNUSED_VAR(messagePermissions);
  if (freeCallback != nullptr) {
    freeCallback(message, messageSize);
  }
  return false;
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
}
