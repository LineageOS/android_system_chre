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

#include "chre/util/message_proxy.h"

#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED

#include <cinttypes>
#include <cstring>
#include <utility>

#include "chre/core/event_loop_manager.h"
#include "chre/platform/assert.h"
#include "chre/platform/log.h"
#include "chre/platform/memory.h"
#include "chre/util/lock_guard.h"
#include "chre/util/macros.h"
#include "chre/util/system/system_callback_type.h"

namespace chre {

using ::chre::message::EndpointId;
using ::chre::message::EndpointInfo;
using ::chre::message::MessageRouterSingleton;
using ::chre::message::ServiceInfo;

MessageProxy::MessageProxy(MessageProxyTransport &transport,
                           message::MessageRouter &router,
                           size_t maxHubs)
    : mTransport(&transport), mMaxHubs(maxHubs), mRouter(&router) {
  CHRE_ASSERT(mMaxHubs <= CHRE_MESSAGE_ROUTER_MAX_MESSAGE_HUBS);
}

message::MessageRouter *MessageProxy::getRouter() const {
  return mRouter != nullptr ? mRouter : MessageRouterSingleton::get();
}

MessageProxy::~MessageProxy() {
  reset();
}

void MessageProxy::setTransport(MessageProxyTransport *transport) {
  CHRE_ASSERT((mTransport == nullptr || mTransport == transport) &&
              transport != nullptr);
  mTransport = transport;
}

void MessageProxy::reset() {
  pw::Vector<pw::IntrusivePtr<Hub>, CHRE_MESSAGE_ROUTER_MAX_MESSAGE_HUBS> hubs;
  {
    LockGuard<Mutex> lock(mHubsLock);
    hubs = std::move(mHubs);
  }
  for (auto &hub : hubs) {
    hub->clear();
  }
}

pw::Status MessageProxy::registerHub(pw::IntrusivePtr<Hub> hub,
                                     const message::MessageHubInfo &info) {
  message::MessageHubInfo infoToRegister = info;
  infoToRegister.name = hub->getName();

  {
    LockGuard<Mutex> lock(mHubsLock);
    if (mHubs.size() >= mMaxHubs) {
      LOGE("No space to register new hub 0x%" PRIx64 " (limit %zu)", info.id, mMaxHubs);
      return pw::Status::ResourceExhausted();
    }
  }

  std::optional<message::MessageRouter::MessageHub> routerHub;
#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
  if (infoToRegister.sharedDataCapabilities.dataFlowsSupported) {
    routerHub = getRouter()->registerMessageHubV2(infoToRegister, hub);
  } else {
    routerHub = getRouter()->registerMessageHub(infoToRegister, hub);
  }
#else
  infoToRegister.sharedDataCapabilities.dataFlowsSupported = false;
  routerHub = getRouter()->registerMessageHub(infoToRegister, hub);
#endif

  if (!routerHub) {
    LOGE("Failed to register hub 0x%" PRIx64, info.id);
    return pw::Status::Unknown();
  }

  hub->setMessageHub(std::move(*routerHub));

  {
    LockGuard<Mutex> lock(mHubsLock);
    if (mHubs.size() >= mMaxHubs) {
      LOGE("No space to register hub 0x%" PRIx64 " (limit %zu) after MR reg",
           info.id, mMaxHubs);
      hub->clear();
      return pw::Status::ResourceExhausted();
    }
    mHubs.push_back(hub);
  }

  LOGI("Registered Proxy Message Hub 0x%" PRIx64, info.id);
  if (mTransport != nullptr &&
      mTransport->getPeerRole() == MessageProxyTransport::PeerRole::Secondary &&
      !mHasSyncedLocalHubs) {
    LOGI("Remote hub registered on Secondary transport, announcing local state");
    mHasSyncedLocalHubs = true;
    syncLocalHubs();
  }
  return pw::OkStatus();
}

pw::Status MessageProxy::unregisterHub(message::MessageHubId hubId) {
  pw::IntrusivePtr<Hub> hub;
  {
    LockGuard<Mutex> lock(mHubsLock);
    for (auto it = mHubs.begin(); it != mHubs.end(); ++it) {
      if ((*it)->getId() == hubId) {
        hub = *it;
        mHubs.erase(it);
        break;
      }
    }
  }
  if (hub != nullptr) {
    hub->clear();
    return pw::OkStatus();
  }
  LOGE("No hub 0x%" PRIx64 " for unregister", hubId);
  return pw::Status::NotFound();
}

pw::Status MessageProxy::registerEndpoint(
    message::MessageHubId hubId, const message::EndpointInfo &info,
    DynamicVector<message::ServiceInfo> &&services) {
  pw::IntrusivePtr<Hub> hub = findHub(hubId);
  if (hub != nullptr) {
    return hub->addEndpoint(info, std::move(services));
  } else {
    LOGE("No hub 0x%" PRIx64 " for add endpoint", hubId);
    return pw::Status::NotFound();
  }
}

pw::Status MessageProxy::unregisterEndpoint(message::MessageHubId hubId,
                                            message::EndpointId id) {
  pw::IntrusivePtr<Hub> hub = findHub(hubId);
  if (hub != nullptr) {
    pw::Status status = hub->removeEndpoint(id);
    if (status.ok()) {
      hub->getMessageHub().unregisterEndpoint(id);
    }
    return status;
  } else {
    LOGE("No hub 0x%" PRIx64 " for unregister endpoint", hubId);
    return pw::Status::NotFound();
  }
}

pw::Status MessageProxy::openSession(message::MessageHubId hubId,
                                     message::EndpointId endpointId,
                                     message::MessageHubId destinationHubId,
                                     message::EndpointId destinationEndpointId,
                                     message::SessionId sessionId,
                                     const char *serviceDescriptor) {
  pw::IntrusivePtr<Hub> hub = findHub(hubId);
  if (hub != nullptr) {
    message::SessionId assignedSessionId = hub->getMessageHub().openSession(
        endpointId, destinationHubId, destinationEndpointId,
        serviceDescriptor, sessionId);
    if (assignedSessionId == message::SESSION_ID_INVALID ||
        (sessionId != message::SESSION_ID_INVALID && assignedSessionId != sessionId)) {
      onSessionClosed(hub.get(), sessionId,
                      message::Reason::OPEN_ENDPOINT_SESSION_REQUEST_REJECTED);
      return pw::Status::Unknown();
    }
    return pw::OkStatus();
  } else {
    LOGE("No hub 0x%" PRIx64 " for open session", hubId);
    return pw::Status::NotFound();
  }
}

namespace {
thread_local bool sInAckSession = false;
}  // namespace

pw::Status MessageProxy::ackSession(message::MessageHubId hubId,
                                    message::SessionId sessionId) {
  pw::IntrusivePtr<Hub> hub = findHub(hubId);
  if (hub != nullptr) {
    sInAckSession = true;
    hub->getMessageHub().onSessionOpenComplete(sessionId);
    sInAckSession = false;
    return pw::OkStatus();
  } else {
    LOGE("No hub 0x%" PRIx64 " for ack session", hubId);
    return pw::Status::NotFound();
  }
}

pw::Status MessageProxy::closeSession(message::MessageHubId hubId,
                                      message::SessionId sessionId,
                                      message::Reason reason) {
  pw::IntrusivePtr<Hub> hub = findHub(hubId);
  if (hub != nullptr) {
    hub->getMessageHub().closeSession(sessionId, reason);
    return pw::OkStatus();
  } else {
    LOGE("No hub 0x%" PRIx64 " for close session", hubId);
    return pw::Status::NotFound();
  }
}



// --- Hub Implementation ---

MessageProxy::Hub::Hub(MessageProxy *proxy, const char *name,
                       message::MessageHubId hubId, bool isInternal)
    : mHubId(hubId), mProxy(proxy), mIsInternal(isInternal) {
  if (name != nullptr) {
    std::strncpy(kName, name, message::MessageHubInfo::kMaxNameLength);
    kName[message::MessageHubInfo::kMaxNameLength] = 0;
  } else {
    kName[0] = 0;
  }
}

MessageProxy::Hub::~Hub() {
  CHRE_ASSERT_LOG(!mMessageHub.isRegistered(),
                  "Hub destroyed while registered");
}

void MessageProxy::Hub::clear() {
  if (mMessageHub.isRegistered()) {
    mMessageHub.unregister();
  }

  LockGuard<Mutex> proxyLock(mProxyLock);
  LockGuard<Mutex> endpointsLock(mEndpointsLock);

  while (!mEndpoints.empty()) {
    auto &endpoint = mEndpoints.front();
    mEndpoints.pop_front();
    if (mProxy) {
      mProxy->mEndpointPool.deallocate(&endpoint);
    }
  }
  mProxy = nullptr;
}

pw::Status MessageProxy::Hub::addEndpoint(const EndpointInfo &info,
                                          DynamicVector<ServiceInfo> &&services) {
  {
    LockGuard<Mutex> proxyLock(mProxyLock);
    LockGuard<Mutex> endpointsLock(mEndpointsLock);

    if (mProxy == nullptr) {
      LOGE("MessageProxy is null");
      return pw::Status::FailedPrecondition();
    }

    Endpoint *endpoint = mProxy->mEndpointPool.allocate(info, std::move(services));
    if (endpoint == nullptr) {
      LOGE("Failed to allocate endpoint");
      return pw::Status::ResourceExhausted();
    }

    mEndpoints.push_back(*endpoint);
  }
  mMessageHub.registerEndpoint(info.id);
  return pw::OkStatus();
}

pw::Status MessageProxy::Hub::removeEndpoint(message::EndpointId id) {
  LockGuard<Mutex> proxyLock(mProxyLock);
  LockGuard<Mutex> endpointsLock(mEndpointsLock);

  Endpoint *endpoint = nullptr;
  for (auto it = mEndpoints.begin(), eraseIt = mEndpoints.before_begin();
       it != mEndpoints.end(); ++it, ++eraseIt) {
    if (it->kInfo.id == id) {
      mEndpoints.erase_after(eraseIt);
      endpoint = &(*it);
      break;
    }
  }
  if (endpoint != nullptr) {
    if (mProxy != nullptr) {
      mProxy->mEndpointPool.deallocate(endpoint);
    }
    return pw::OkStatus();
  }
  return pw::Status::NotFound();
}

bool MessageProxy::Hub::onMessageReceived(pw::UniquePtr<std::byte[]> &&data,
                                          uint32_t messageType,
                                          uint32_t messagePermissions,
                                          const message::Session &session,
                                          bool /*sentBySessionInitiator*/) {
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    return mProxy->onMessageReceived(mHubId, std::move(data), messageType,
                                    messagePermissions, session);
  }
  return false;
}

void MessageProxy::Hub::onSessionOpenRequest(const message::Session &session) {
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    mProxy->onSessionOpenRequest(this, session);
  }
}

void MessageProxy::Hub::onSessionOpened(const message::Session &session) {
  if (sInAckSession) return;
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    mProxy->onSessionOpened(this, session.sessionId);
  }
}

void MessageProxy::Hub::onSessionClosed(const message::Session &session,
                                        message::Reason reason) {
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    mProxy->onSessionClosed(this, session.sessionId, reason);
  }
}

void MessageProxy::Hub::forEachEndpoint(
    const pw::Function<bool(const message::EndpointInfo &)> &function) {
  LockGuard<Mutex> lock(mEndpointsLock);
  for (const auto &endpoint : mEndpoints)
    if (function(endpoint.kInfo)) break;
}

std::optional<message::EndpointInfo> MessageProxy::Hub::getEndpointInfo(
    message::EndpointId endpointId) {
  LockGuard<Mutex> lock(mEndpointsLock);
  for (const auto &endpoint : mEndpoints) {
    if (endpoint.kInfo.id == endpointId) {
      return endpoint.kInfo;
    }
  }
  return {};
}

std::optional<message::EndpointId> MessageProxy::Hub::getEndpointForService(
    const char *serviceDescriptor) {
  LockGuard<Mutex> lock(mEndpointsLock);
  for (const auto &endpoint : mEndpoints) {
    for (const auto &service : endpoint.mServices) {
      if (!std::strcmp(serviceDescriptor, service.serviceDescriptor))
        return endpoint.kInfo.id;
    }
  }
  return {};
}

bool MessageProxy::Hub::doesEndpointHaveService(message::EndpointId endpointId,
                                                const char *serviceDescriptor) {
  LockGuard<Mutex> lock(mEndpointsLock);
  for (const auto &endpoint : mEndpoints) {
    if (endpoint.kInfo.id != endpointId) continue;
    for (const auto &service : endpoint.mServices) {
      if (!std::strcmp(serviceDescriptor, service.serviceDescriptor))
        return true;
    }
    return false;
  }
  return false;
}

void MessageProxy::Hub::forEachService(
    const pw::Function<bool(const message::EndpointInfo &,
                            const message::ServiceInfo &)> &function) {
  LockGuard<Mutex> lock(mEndpointsLock);
  for (const auto &endpoint : mEndpoints) {
    for (const auto &service : endpoint.mServices)
      function(endpoint.kInfo, service);
  }
}

void MessageProxy::Hub::onHubRegistered(const message::MessageHubInfo &info) {
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    mProxy->onHubRegistered(this, info);
  }
}
void MessageProxy::Hub::onHubUnregistered(message::MessageHubId hubId) {
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    mProxy->onHubUnregistered(this, hubId);
  }
}
void MessageProxy::Hub::onEndpointRegistered(message::MessageHubId hubId,
                                             message::EndpointId endpointId) {
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    mProxy->onEndpointRegistered(this, hubId, endpointId);
  }
}

void MessageProxy::Hub::onEndpointUnregistered(message::MessageHubId hubId,
                                               message::EndpointId endpointId) {
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    mProxy->onEndpointUnregistered(this, hubId, endpointId);
  }
}

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
void MessageProxy::Hub::onRegisterDataFlowSink(
    message::DataFlowSinkRegistration &&registration) {
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    mProxy->onRegisterDataFlowSink(this, std::move(registration));
  }
}

void MessageProxy::Hub::onDataFlowSinkUnregistered(
    const message::DataFlowSinkUnregistration &unregistration) {
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    mProxy->onDataFlowSinkUnregistered(this, unregistration);
  }
}

void MessageProxy::Hub::onDataFlowStopped(
    const message::DataFlowStopped &stopped) {
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    mProxy->onDataFlowStopped(this, stopped);
  }
}

void MessageProxy::Hub::onDataFlowAlert(const message::DataFlowAlert &alert) {
  LockGuard<Mutex> lock(mProxyLock);
  if (mProxy != nullptr) {
    mProxy->onDataFlowAlert(this, alert);
  }
}
#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED

pw::Status MessageProxy::registerHub(message::MessageHubId hubId, const char *name) {
  const char *finalName = name;
  char generatedName[message::MessageHubInfo::kMaxNameLength];

  if (finalName == nullptr) {
    snprintf(generatedName, sizeof(generatedName), "Hub0x%" PRIx64, hubId);
    finalName = generatedName;
  }

  auto hubPtr = mMsgAllocator.MakeUnique<Hub>(this, finalName, hubId);
  if (hubPtr == nullptr) {
    LOG_OOM();
    return pw::Status::ResourceExhausted();
  }

  pw::IntrusivePtr<Hub> hub(hubPtr.Release());
  message::MessageHubInfo info = {
      .id = hubId,
      .name = hub->getName(),
      .sharedDataCapabilities = {},
  };
  return registerHub(std::move(hub), info);
}

MessageProxy::Hub *MessageProxy::getHubById(message::MessageHubId hubId) {
  return findHub(hubId).get();
}

pw::Status MessageProxy::sendMessage(message::MessageHubId hubId,
                                     message::SessionId sessionId,
                                     pw::span<const std::byte> data, uint32_t type,
                                     uint32_t permissions, bool /* isReliable */,
                                     uint32_t /* sequenceNumber */) {
  // TODO(b/406803626): Implement reliable message support.
  auto event = MakeUnique<InboundMessageEvent>();
  if (event.isNull()) {
    LOG_OOM();
    return pw::Status::ResourceExhausted();
  }

  auto dataCopy = mMsgAllocator.MakeUnique<std::byte[]>(data.size());
  if (dataCopy == nullptr) {
    LOG_OOM();
    return pw::Status::ResourceExhausted();
  }
  std::memcpy(dataCopy.get(), data.data(), data.size());

  event->proxy = this;
  event->sourceHubId = hubId;
  event->sessionId = sessionId;
  event->messageType = type;
  event->permissions = permissions;
  event->data = std::move(dataCopy);
  event->size = data.size();

  if (message::MessageRouterSingleton::isInitialized() &&
      EventLoopManagerSingleton::isInitialized() &&
      EventLoopManagerSingleton::get()->getEventLoop().isRunning()) {
    if (!EventLoopManagerSingleton::get()->deferCallback(
            SystemCallbackType::MessageProxyInboundMessage, std::move(event),
            inboundMessageCallback)) {
      LOGE("Failed to defer inbound message callback");
      return pw::Status::ResourceExhausted();
    }
  } else {
    handleInboundMessage(*event);
  }
  return pw::OkStatus();
}

void MessageProxy::inboundMessageCallback(
    SystemCallbackType /* type */, UniquePtr<InboundMessageEvent> &&event) {
  if (!event.isNull() && event->proxy != nullptr) {
    event->proxy->handleInboundMessage(*event);
  }
}

void MessageProxy::handleInboundMessage(InboundMessageEvent &event) {
  pw::IntrusivePtr<Hub> hub = findHub(event.sourceHubId);
  if (hub != nullptr) {
    hub->getMessageHub().sendMessage(std::move(event.data),
                                     event.messageType,
                                     event.permissions,
                                     event.sessionId);
    return;
  }
  LOGE("Received deferred message from unknown proxy hub 0x%016" PRIx64,
       event.sourceHubId);
}

bool MessageProxy::onMessageReceived(message::MessageHubId hubId,
                                     pw::UniquePtr<std::byte[]> &&data,
                                     uint32_t messageType,
                                     uint32_t messagePermissions,
                                     const message::Session &session) {
  return mTransport->sendMessage(hubId, session.sessionId, data.get(), data.size(),
                                 messageType, messagePermissions);
}

void MessageProxy::onSessionOpenRequest(Hub *hub,
                                       const message::Session &session) {
  mTransport->onSessionOpenRequest(hub->getId(), session);
}

void MessageProxy::onSessionOpened(Hub *hub, message::SessionId sessionId) {
  mTransport->onSessionOpened(hub->getId(), sessionId);
}

void MessageProxy::onSessionClosed(Hub *hub, message::SessionId sessionId,
                                   message::Reason reason) {
  mTransport->onSessionClosed(hub->getId(), sessionId, reason);
}

void MessageProxy::onHubRegistered(Hub *hub,
                                   const message::MessageHubInfo &info) {
  if (info.id != hub->getId()) {
    mTransport->onHubRegistered(info);
  }
}

void MessageProxy::onHubUnregistered(Hub *hub, message::MessageHubId hubId) {
  if (hubId != hub->getId()) {
    mTransport->onHubUnregistered(hubId);
  }
}

void MessageProxy::onEndpointRegistered(Hub *hub,
                                        message::MessageHubId messageHubId,
                                        message::EndpointId endpointId) {
  if (messageHubId != hub->getId()) {
    auto info = getRouter()->getEndpointInfo(messageHubId, endpointId);
    if (info) {
      // Step 1: Relay endpoint header & metadata over transport.
      mTransport->onEndpointRegistered(messageHubId, *info);

      // Step 2: Relay each RPC service associated with this endpoint.
      struct ServiceRelayContext {
        MessageProxy *proxy;
        message::MessageHubId hubId;
        message::EndpointId endpointId;
      } ctx{this, messageHubId, endpointId};
      getRouter()->forEachService(
          [&ctx](
              const message::MessageHubInfo &hubInfo,
              const message::EndpointInfo &endpointInfo,
              const message::ServiceInfo &service) {
            if (ctx.hubId != hubInfo.id) return false;
            if (ctx.endpointId != endpointInfo.id) return false;
            ctx.proxy->mTransport->onEndpointService(hubInfo.id, endpointInfo.id,
                                                     service);
            return false;
          });

      // Step 3: Signal remote transport that endpoint registration & service discovery is complete.
      mTransport->onEndpointReady(messageHubId, endpointId);
    }
  }
}

void MessageProxy::onEndpointUnregistered(Hub *hub,
                                          message::MessageHubId messageHubId,
                                          message::EndpointId endpointId) {
  if (messageHubId != hub->getId()) {
    mTransport->onEndpointUnregistered(messageHubId, endpointId);
  }
}

pw::IntrusivePtr<MessageProxy::Hub> MessageProxy::findHub(
    message::MessageHubId hubId) {
  LockGuard<Mutex> lock(mHubsLock);
  for (auto &hub : mHubs) {
    if (hub->getId() == hubId) {
      return hub;
    }
  }
  return nullptr;
}

bool MessageProxy::isRemoteHub(message::MessageHubId hubId) {
  return findHub(hubId) != nullptr;
}

void MessageProxy::onTransportReady(MessageProxyTransport *transport) {
  CHRE_ASSERT(transport != nullptr);
  if (mTransport == nullptr) {
    mTransport = transport;
  }
  if (transport->getPeerRole() == MessageProxyTransport::PeerRole::Primary &&
      !mHasSyncedLocalHubs) {
    LOGI("Peer is Primary, announcing local hubs proactively");
    mHasSyncedLocalHubs = true;
    syncLocalHubs();
  } else {
    LOGI("Peer is Secondary, waiting for remote discovery");
  }
}

void MessageProxy::syncLocalHubs() {
  getRouter()->forEachMessageHub([this](const message::MessageHubInfo &info) {
    if (!isRemoteHub(info.id)) {
      mTransport->onHubRegistered(info);
    }
    return false; // continue
  });

  getRouter()->forEachEndpoint(
      [this](const message::MessageHubInfo &hub,
             const message::EndpointInfo &endpoint) {
        if (!isRemoteHub(hub.id)) {
          mTransport->onEndpointRegistered(hub.id, endpoint);
        }
      });

  getRouter()->forEachService(
      [this](const message::MessageHubInfo &hub,
             const message::EndpointInfo &endpoint,
             const message::ServiceInfo &service) {
        if (!isRemoteHub(hub.id)) {
          mTransport->onEndpointService(hub.id, endpoint.id, service);
        }
        return false;  // continue
      });

  getRouter()->forEachEndpoint(
      [this](const message::MessageHubInfo &hub,
             const message::EndpointInfo &endpoint) {
        if (!isRemoteHub(hub.id)) {
          mTransport->onEndpointReady(hub.id, endpoint.id);
        }
  });
}

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
void MessageProxy::onRegisterDataFlowSink(
    Hub *hub, message::DataFlowSinkRegistration &&registration) {
  mTransport->onRegisterDataFlowSink(hub->getId(), std::move(registration));
}

void MessageProxy::onDataFlowSinkUnregistered(
    Hub *hub, const message::DataFlowSinkUnregistration &unregistration) {
  mTransport->onDataFlowSinkUnregistered(hub->getId(), unregistration);
}

void MessageProxy::onDataFlowStopped(
    Hub *hub, const message::DataFlowStopped &stopped) {
  mTransport->onDataFlowStopped(hub->getId(), stopped);
}

void MessageProxy::onDataFlowAlert(
    Hub *hub, const message::DataFlowAlert &alert) {
  mTransport->onDataFlowAlert(hub->getId(), alert);
}
#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED

void MessageProxy::Hub::pw_recycle() {
  memoryFreeAndDestroy(this);
}


}  // namespace chre

#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
