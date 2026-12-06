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

#ifndef CHRE_UTIL_MESSAGE_PROXY_H_
#define CHRE_UTIL_MESSAGE_PROXY_H_

#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED

#include <cinttypes>
#include <optional>

#include "chre/core/event_loop_manager.h"
#include "chre/platform/mutex.h"
#include "chre/util/dynamic_vector.h"
#include "chre/util/memory_pool.h"
#include "chre/util/non_copyable.h"
#include "chre/util/unique_ptr.h"
#include "chre/util/message_proxy_transport.h"
#include "chre/util/system/message_router.h"

#include "pw_allocator/allocator.h"
#include "pw_allocator/unique_ptr.h"
#include "pw_containers/intrusive_list.h"
#include "pw_containers/vector.h"
#include "pw_intrusive_ptr/intrusive_ptr.h"
#include "pw_intrusive_ptr/recyclable.h"
#include "pw_span/span.h"
#include "chre/util/pigweed/default_pw_allocator.h"
#include "pw_status/status.h"

#ifndef CHRE_MESSAGE_ROUTER_MAX_MESSAGE_HUBS
#error "CHRE_MESSAGE_ROUTER_MAX_MESSAGE_HUBS must be defined"
#endif

#ifndef CHRE_MESSAGE_ROUTER_MAX_HOST_ENDPOINTS
#error "CHRE_MESSAGE_ROUTER_MAX_HOST_ENDPOINTS must be defined"
#endif

namespace chre {

/**
 * Base class for a proxy that connects the local MessageRouter to external
 * message hubs (e.g., Host, Remote Device).
 *
 * Architecture, Lifetimes & Usage Flow:
 * =====================================
 * 1. Lifetime & Ownership:
 *    - MessageProxy takes a reference to MessageProxyTransport during construction.
 *    - Neither class strictly owns the other; both are instantiated by the platform
 *      subsystem (e.g., HAL / platform daemon / transport driver).
 *    - MessageProxy registers proxy Hub instances with the local MessageRouter.
 *
 * 2. Inbound Data Flow (Remote -> Transport -> MessageProxy -> MessageRouter):
 *    - The physical transport layer receives wire bytes from a remote peer device.
 *    - The transport layer calls MessageProxyTransport::deserializeAndInject(proxy, bytes, size).
 *    - deserializeAndInject parses the opcode and header, then calls the matching
 *      inbound method on MessageProxy (e.g., registerHub, openSession, sendMessage).
 *
 * 3. Outbound Data Flow (MessageRouter -> MessageProxy::Hub -> Transport -> Remote):
 *    - Local nanoapps or services send messages targeting remote endpoints via MessageRouter.
 *    - MessageRouter triggers callbacks on the registered proxy Hub instance
 *      (e.g., Hub::onMessageReceived, Hub::onSessionOpenRequest).
 *    - Hub forwards these callbacks to MessageProxy, which calls MessageProxyTransport
 *      serialization and transmission helpers (e.g., mTransport.sendMessage).
 */
class MessageProxy : public NonCopyable {
 public:
  class Hub;
  MessageProxy(MessageProxyTransport &transport,
               message::MessageRouter &router,
               size_t maxHubs = CHRE_MESSAGE_ROUTER_MAX_MESSAGE_HUBS);
  virtual ~MessageProxy();
  void setTransport(MessageProxyTransport *transport);

  pw::Allocator &getAllocator() {
    return mMsgAllocator;
  }

  /**
   * Resets the proxy, clearing all registered hubs and endpoints.
   */
  virtual void reset();

  /**
   * Inbound callback from transport: Registers a remote message hub with the proxy.
   *
   * @param hubId The unique identifier for the remote hub.
   * @param name Optional human-readable name for the hub.
   * @return pw::Status::Ok() on success.
   *         pw::Status::ResourceExhausted() if the maximum number of hubs is reached.
   *         pw::Status::Unknown() if registration fails.
   */
  virtual pw::Status registerHub(message::MessageHubId hubId, const char *name = nullptr);

  /**
   * Inbound callback from transport: Unregisters a remote message hub.
   *
   * @param hubId The identifier of the hub to unregister.
   * @return pw::Status::Ok() on success.
   *         pw::Status::NotFound() if the hub is not registered.
   */
  pw::Status unregisterHub(message::MessageHubId hubId);

  /**
   * Registers an endpoint associated with a remote hub.
   *
   * @param hubId The identifier of the remote hub.
   * @param info Information about the endpoint.
   * @param services Services provided by the endpoint.
   * @return pw::Status::Ok() on success.
   *         pw::Status::NotFound() if the hub is not registered.
   *         pw::Status::ResourceExhausted() if endpoint pool is full.
   */
  pw::Status registerEndpoint(message::MessageHubId hubId,
                              const message::EndpointInfo &info,
                              DynamicVector<message::ServiceInfo> &&services);

  /**
   * Unregisters an endpoint.
   *
   * @param hubId The identifier of the remote hub.
   * @param id The identifier of the endpoint to unregister.
   * @return pw::Status::Ok() on success.
   *         pw::Status::NotFound() if the hub or endpoint is not found.
   */
  pw::Status unregisterEndpoint(message::MessageHubId hubId, message::EndpointId id);

  /**
   * Initiates a session open request from a remote endpoint.
   *
   * @return pw::Status::Ok() on success.
   *         pw::Status::NotFound() if the hub is not found.
   */
  virtual pw::Status openSession(message::MessageHubId hubId, message::EndpointId endpointId,
                                 message::MessageHubId destinationHubId,
                                 message::EndpointId destinationEndpointId,
                                 message::SessionId sessionId, const char *serviceDescriptor);

  /**
   * Acknowledges a session open request.
   *
   * @return pw::Status::Ok() on success.
   *         pw::Status::NotFound() if the hub is not found.
   */
  virtual pw::Status ackSession(message::MessageHubId hubId, message::SessionId sessionId);

  /**
   * Closes a session.
   *
   * @return pw::Status::Ok() on success.
   *         pw::Status::NotFound() if the hub is not found.
   */
  virtual pw::Status closeSession(message::MessageHubId hubId, message::SessionId sessionId,
                                  message::Reason reason);

  /**
   * Retrieves a registered hub by its ID.
   *
   * @param hubId The identifier of the hub.
   * @return Pointer to the Hub, or nullptr if not found.
   */
  Hub *getHubById(message::MessageHubId hubId);

  /**
   * Called when the transport link is established and ready.
   *
   * If the peer role is Primary, proactively announces local hubs.
   * If the peer role is Secondary, waits for remote discovery.
   *
   * @param transport The transport that is ready.
   */
  void onTransportReady(MessageProxyTransport *transport);

  /**
   * Syncs locally registered hubs and endpoints to the transport.
   */
  void syncLocalHubs();

  // --- INBOUND (External Transport -> CHRE) ---
  /**
   * Sends a message from a remote hub to a local endpoint in CHRE.
   *
   * @param hubId The identifier of the remote hub.
   * @param sessionId The session ID.
   * @param data The message payload.
   * @param type The message type.
   * @param permissions The message permissions.
   * @param isReliable Whether the message is reliable.
   * @param sequenceNumber The sequence number for reliable messages.
   * @return pw::Status::Ok() on success.
   *         pw::Status::ResourceExhausted() if system event queue is full or OOM.
   *         pw::Status::NotFound() if the hub is not registered.
   */
  virtual pw::Status sendMessage(message::MessageHubId hubId,
                                 message::SessionId sessionId,
                                 pw::span<const std::byte> data, uint32_t type,
                                 uint32_t permissions, bool isReliable,
                                 uint32_t sequenceNumber);

  struct Endpoint : public pw::IntrusiveList<Endpoint>::Item {
    message::EndpointInfo kInfo;
    DynamicVector<message::ServiceInfo> mServices;
    DynamicVector<pw::UniquePtr<char[]>> mServiceDescriptors;

    explicit Endpoint(const message::EndpointInfo &info,
                      DynamicVector<message::ServiceInfo> &&services,
                      DynamicVector<pw::UniquePtr<char[]>> &&serviceDescriptors = {})
        : kInfo(info),
          mServices(std::move(services)),
          mServiceDescriptors(std::move(serviceDescriptors)) {}
  };

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
using MessageHubCallbackBase = message::MessageRouter::MessageHubCallbackV2;
#else
using MessageHubCallbackBase = message::MessageRouter::MessageHubCallback;
#endif

  class Hub : public MessageHubCallbackBase,
              public pw::Recyclable<Hub> {
   public:
    friend class pw::Recyclable<Hub>;

    Hub(MessageProxy *proxy, const char *name, message::MessageHubId hubId,
        bool isInternal = false);
    virtual ~Hub() override;

    void clear();

    pw::Status addEndpoint(const message::EndpointInfo &info,
                           DynamicVector<message::ServiceInfo> &&services);
    pw::Status removeEndpoint(message::EndpointId id);

    const char *getName() const {
      return kName;
    }

    message::MessageRouter::MessageHub &getMessageHub() {
      return mMessageHub;
    }
    void setMessageHub(message::MessageRouter::MessageHub &&messageHub) {
      mMessageHub = std::move(messageHub);
    }
    message::MessageHubId getId() const {
      return mHubId;
    }
    bool isInternal() const {
      return mIsInternal;
    }

   protected:
    bool onMessageReceived(pw::UniquePtr<std::byte[]> &&data,
                           uint32_t messageType, uint32_t messagePermissions,
                           const message::Session &session,
                           bool sentBySessionInitiator) override;
    void onSessionOpenRequest(const message::Session &session) override;
    void onSessionOpened(const message::Session &session) override;
    void onSessionClosed(const message::Session &session,
                         message::Reason reason) override;
    void forEachEndpoint(const pw::Function<bool(const message::EndpointInfo &)>
                             &function) override;
    std::optional<message::EndpointInfo> getEndpointInfo(
        message::EndpointId endpointId) override;
    std::optional<message::EndpointId> getEndpointForService(
        const char *serviceDescriptor) override;
    bool doesEndpointHaveService(message::EndpointId endpointId,
                                 const char *serviceDescriptor) override;
    void forEachService(const pw::Function<bool(const message::EndpointInfo &,
                                                const message::ServiceInfo &)>
                            &function) override;
    void onHubRegistered(const message::MessageHubInfo &info) override;
    void onHubUnregistered(message::MessageHubId hubId) override;
    void onEndpointRegistered(message::MessageHubId messageHubId,
                              message::EndpointId endpointId) override;
    void onEndpointUnregistered(message::MessageHubId messageHubId,
                                message::EndpointId endpointId) override;

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
    // Implementation of MessageHubCallbackV2
    void onRegisterDataFlowSink(
        message::DataFlowSinkRegistration &&registration) override;
    void onDataFlowSinkUnregistered(
        const message::DataFlowSinkUnregistration &unregistration) override;
    void onDataFlowStopped(const message::DataFlowStopped &stopped) override;
    void onDataFlowAlert(const message::DataFlowAlert &alert) override;
#endif

    void pw_recycle() override;

    char kName[message::MessageHubInfo::kMaxNameLength + 1];
    message::MessageHubId mHubId;
    message::MessageRouter::MessageHub mMessageHub;

    Mutex mProxyLock;
    MessageProxy *mProxy;

    Mutex mEndpointsLock;
    pw::IntrusiveList<Endpoint> mEndpoints;

    bool mIsInternal;
  };

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
  virtual void onRegisterDataFlowSink(
      Hub *hub, message::DataFlowSinkRegistration &&registration);
  virtual void onDataFlowSinkUnregistered(
      Hub *hub,
      const message::DataFlowSinkUnregistration &unregistration);
  virtual void onDataFlowStopped(Hub *hub,
                                 const message::DataFlowStopped &stopped);
  virtual void onDataFlowAlert(Hub *hub,
                               const message::DataFlowAlert &alert);
#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED

  const auto &getHubsForTest() const {
    return mHubs;
  }

 protected:
  // --- OUTBOUND (MessageRouter -> External Transport) ---
  virtual bool onMessageReceived(message::MessageHubId hubId,
                                 pw::UniquePtr<std::byte[]> &&data,
                                 uint32_t messageType,
                                 uint32_t messagePermissions,
                                 const message::Session &session);

  virtual void onSessionOpenRequest(Hub *hub,
                                    const message::Session &session);
  virtual void onSessionOpened(Hub *hub, message::SessionId sessionId);
  virtual void onSessionClosed(Hub *hub, message::SessionId sessionId,
                               message::Reason reason);

  virtual void onHubRegistered(Hub *hub,
                               const message::MessageHubInfo &info);
  virtual void onHubUnregistered(Hub *hub,
                                 message::MessageHubId hubId);
  virtual void onEndpointRegistered(Hub *hub,
                                    message::MessageHubId messageHubId,
                                    message::EndpointId endpointId);
  virtual void onEndpointUnregistered(Hub *hub,
                                      message::MessageHubId messageHubId,
                                      message::EndpointId endpointId);

  /**
   * Internal helper to register a hub object.
   */
  pw::Status registerHub(pw::IntrusivePtr<Hub> hub,
                         const message::MessageHubInfo &info);

  struct InboundMessageEvent {
    MessageProxy *proxy;
    message::MessageHubId sourceHubId;
    message::MessageHubId destHubId;
    message::SessionId sessionId;
    uint32_t messageType;
    uint32_t permissions;
    pw::UniquePtr<std::byte[]> data;
    size_t size;
  };

  static void inboundMessageCallback(SystemCallbackType type,
                                     UniquePtr<InboundMessageEvent> &&event);
  void handleInboundMessage(InboundMessageEvent &event);
  pw::IntrusivePtr<Hub> findHub(message::MessageHubId hubId);
  bool isRemoteHub(message::MessageHubId hubId);

  MessageProxyTransport *mTransport;
  size_t mMaxHubs;
  bool mHasSyncedLocalHubs = false;

  Mutex mHubsLock;
  // Store Hub pointers directly to avoid casting.
  pw::Vector<pw::IntrusivePtr<Hub>, CHRE_MESSAGE_ROUTER_MAX_MESSAGE_HUBS> mHubs;

 private:
  MemoryPool<Endpoint, CHRE_MESSAGE_ROUTER_MAX_HOST_ENDPOINTS> mEndpointPool;
  DefaultPwAllocator mMsgAllocator;
  message::MessageRouter *mRouter = nullptr;
  message::MessageRouter *getRouter() const;
};

}  // namespace chre

#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED

#endif  // CHRE_UTIL_MESSAGE_PROXY_H_
