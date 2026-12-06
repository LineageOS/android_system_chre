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

#include "location/lbs/contexthub/test_suite/chre_fake_api/chre_api_msg_fake.h"

#include <cstddef>
#include <cstdint>

#include "chre/core/chre_message_hub_manager.h"
#include "chre/core/event_loop_manager.h"
#include "chre/platform/shared/memory.h"
#include "chre/util/macros.h"
#include "chre_api/chre/msg.h"
#include "location/lbs/contexthub/test_suite/chre_fake_api/chre_api_fake_provider.h"

using ::chre::EventLoopManager;
using ::chre::EventLoopManagerSingleton;
using ::chre::GlobalApiLockGuard;
using ::chre::Nanoapp;
using lbs::contexthub::FakeChreApiProvider;

DLL_EXPORT bool chreMsgGetEndpointInfo(uint64_t hubId, uint64_t endpointId,
                                       struct chreMsgEndpointInfo* info) {
  FakeChreApiProvider::GetInstance()->GetFakeDetector()->chreMsgGetEndpointInfo(
      hubId, endpointId, info);
  return FakeChreApiProvider::GetInstance()
      ->GetChreApiMsgFunctions()
      ->GetEndpointInfo(hubId, endpointId, info);
}

DLL_EXPORT bool chreMsgConfigureEndpointReadyEvents(uint64_t hubId,
                                                    uint64_t endpointId,
                                                    bool enable) {
  FakeChreApiProvider::GetInstance()
      ->GetFakeDetector()
      ->chreMsgConfigureEndpointReadyEvents(hubId, endpointId, enable);
  return FakeChreApiProvider::GetInstance()
      ->GetChreApiMsgFunctions()
      ->ConfigureEndpointReadyEvents(hubId, endpointId, enable);
}

DLL_EXPORT bool chreMsgConfigureServiceReadyEvents(
    uint64_t hubId, const char* serviceDescriptor, bool enable) {
  FakeChreApiProvider::GetInstance()
      ->GetFakeDetector()
      ->chreMsgConfigureServiceReadyEvents(hubId, serviceDescriptor, enable);
  return FakeChreApiProvider::GetInstance()
      ->GetChreApiMsgFunctions()
      ->ConfigureServiceReadyEvents(hubId, serviceDescriptor, enable);
}

DLL_EXPORT bool chreMsgSessionGetInfo(uint16_t sessionId,
                                      struct chreMsgSessionInfo* info) {
  FakeChreApiProvider::GetInstance()->GetFakeDetector()->chreMsgSessionGetInfo(
      sessionId, info);
  return FakeChreApiProvider::GetInstance()
      ->GetChreApiMsgFunctions()
      ->SessionGetInfo(sessionId, info);
}

DLL_EXPORT bool chreMsgPublishServices(
    const struct chreMsgServiceInfo* services, size_t numServices) {
  FakeChreApiProvider::GetInstance()->GetFakeDetector()->chreMsgPublishServices(
      services, numServices);
  return FakeChreApiProvider::GetInstance()
      ->GetChreApiMsgFunctions()
      ->PublishServices(services, numServices);
}

DLL_EXPORT bool chreMsgSessionOpenAsync(uint64_t hubId, uint64_t endpointId,
                                        const char* serviceDescriptor) {
  FakeChreApiProvider::GetInstance()
      ->GetFakeDetector()
      ->chreMsgSessionOpenAsync(hubId, endpointId, serviceDescriptor);
  return FakeChreApiProvider::GetInstance()
      ->GetChreApiMsgFunctions()
      ->SessionOpenAsync(hubId, endpointId, serviceDescriptor);
}

DLL_EXPORT bool chreMsgSessionCloseAsync(uint16_t sessionId) {
  FakeChreApiProvider::GetInstance()
      ->GetFakeDetector()
      ->chreMsgSessionCloseAsync(sessionId);
  return FakeChreApiProvider::GetInstance()
      ->GetChreApiMsgFunctions()
      ->SessionCloseAsync(sessionId);
}

DLL_EXPORT bool chreMsgSend(void* message, size_t messageSize,
                            uint32_t messageType, uint16_t sessionId,
                            uint32_t messagePermissions,
                            chreMessageFreeFunction* freeCallback) {
  FakeChreApiProvider::GetInstance()->GetFakeDetector()->chreMsgSend(
      message, messageSize, messageType, sessionId, messagePermissions,
      freeCallback);
  return FakeChreApiProvider::GetInstance()->GetChreApiMsgFunctions()->Send(
      message, messageSize, messageType, sessionId, messagePermissions,
      freeCallback);
}

namespace lbs::contexthub {

// static
bool ChreApiMsgFunctionsImpl::GetEndpointInfo(uint64_t hubId,
                                              uint64_t endpointId,
                                              chreMsgEndpointInfo* info) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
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

// static
bool ChreApiMsgFunctionsImpl::ConfigureEndpointReadyEvents(uint64_t hubId,
                                                           uint64_t endpointId,
                                                           bool enable) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  Nanoapp* nanoapp = EventLoopManager::validateChreApiCall(__func__);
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

// static
bool ChreApiMsgFunctionsImpl::ConfigureServiceReadyEvents(
    uint64_t hubId, const char* serviceDescriptor, bool enable) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  Nanoapp* nanoapp = EventLoopManager::validateChreApiCall(__func__);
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

// static
bool ChreApiMsgFunctionsImpl::SessionGetInfo(uint16_t sessionId,
                                             chreMsgSessionInfo* info) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  GlobalApiLockGuard lock;
  Nanoapp* nanoapp = EventLoopManager::validateChreApiCall(__func__);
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

// static
bool ChreApiMsgFunctionsImpl::PublishServices(
    const chreMsgServiceInfo* services, size_t numServices) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  GlobalApiLockGuard lock;
  Nanoapp* nanoapp = EventLoopManager::validateChreApiCall(__func__);
  return EventLoopManagerSingleton::get()
      ->getChreMessageHubManager()
      .publishServices(nanoapp->getAppId(), services, numServices);
#else
  UNUSED_VAR(services);
  UNUSED_VAR(numServices);
  return false;
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
}

// static
bool ChreApiMsgFunctionsImpl::SessionOpenAsync(uint64_t hubId,
                                               uint64_t endpointId,
                                               const char* serviceDescriptor) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  GlobalApiLockGuard lock;
  Nanoapp* nanoapp = EventLoopManager::validateChreApiCall(__func__);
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

// static
bool ChreApiMsgFunctionsImpl::SessionCloseAsync(uint16_t sessionId) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  GlobalApiLockGuard lock;
  Nanoapp* nanoapp = EventLoopManager::validateChreApiCall(__func__);
  return EventLoopManagerSingleton::get()
      ->getChreMessageHubManager()
      .closeSession(nanoapp->getAppId(), sessionId);
#else
  UNUSED_VAR(sessionId);
  return false;
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
}

// static
bool ChreApiMsgFunctionsImpl::Send(void* message, size_t messageSize,
                                   uint32_t messageType, uint16_t sessionId,
                                   uint32_t messagePermissions,
                                   chreMessageFreeFunction* freeCallback) {
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
  bool asyncFreeScheduled = false;
  bool success = false;
  {
    // Note that we place the GlobalApiLockGuard here to avoid holding
    // the lock when freeCallback is invoked.
    GlobalApiLockGuard lock;
    Nanoapp* nanoapp = EventLoopManager::validateChreApiCall(__func__);
    success = EventLoopManagerSingleton::get()
                  ->getChreMessageHubManager()
                  .sendMessage(message, messageSize, messageType, sessionId,
                               messagePermissions, freeCallback,
                               nanoapp->getAppId(), asyncFreeScheduled);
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

ChreApiMsgFunctions::ChreApiMsgFunctions() {
  GetEndpointInfo = ChreApiMsgFunctionsImpl::GetEndpointInfo;
  ConfigureEndpointReadyEvents =
      ChreApiMsgFunctionsImpl::ConfigureEndpointReadyEvents;
  ConfigureServiceReadyEvents =
      ChreApiMsgFunctionsImpl::ConfigureServiceReadyEvents;
  SessionGetInfo = ChreApiMsgFunctionsImpl::SessionGetInfo;
  PublishServices = ChreApiMsgFunctionsImpl::PublishServices;
  SessionOpenAsync = ChreApiMsgFunctionsImpl::SessionOpenAsync;
  SessionCloseAsync = ChreApiMsgFunctionsImpl::SessionCloseAsync;
  Send = ChreApiMsgFunctionsImpl::Send;
}

}  // namespace lbs::contexthub
