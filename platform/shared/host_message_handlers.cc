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

#include "chre/core/event_loop_manager.h"
#include "chre/core/host_endpoint_manager.h"
#include "chre/platform/shared/host_protocol_chre.h"
#include "chre/util/dynamic_vector.h"
#include "pw_span/span.h"

#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
#include "chre/core/host_message_hub_manager.h"
#endif

namespace chre {

void HostMessageHandlers::handleHostEndpointConnected(
    const struct chreHostEndpointInfo &info) {
  EventLoopManagerSingleton::get()
      ->getHostEndpointManager()
      .postHostEndpointConnected(info);
}

void HostMessageHandlers::handleHostEndpointDisconnected(
    uint16_t hostEndpointId) {
  EventLoopManagerSingleton::get()
      ->getHostEndpointManager()
      .postHostEndpointDisconnected(hostEndpointId);
}

#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
void HostMessageHandlers::handleGetMessageHubsAndEndpointsRequest() {
  EventLoopManagerSingleton::get()->getHostMessageHubManager().reset();
}

void HostMessageHandlers::handleRegisterMessageHub(
    const message::MessageHubInfo &hub) {
  EventLoopManagerSingleton::get()->getHostMessageHubManager().registerHub(hub);
}

void HostMessageHandlers::handleUnregisterMessageHub(message::MessageHubId id) {
  EventLoopManagerSingleton::get()->getHostMessageHubManager().unregisterHub(id);
}

void HostMessageHandlers::handleRegisterEndpoint(
    message::MessageHubId hubId, const message::EndpointInfo &endpoint,
    DynamicVector<message::ServiceInfo> &&services) {
  EventLoopManagerSingleton::get()->getHostMessageHubManager().registerEndpoint(
      hubId, endpoint, std::move(services));
}

void HostMessageHandlers::handleUnregisterEndpoint(
    message::MessageHubId hubId, message::EndpointId endpointId) {
  EventLoopManagerSingleton::get()
      ->getHostMessageHubManager()
      .unregisterEndpoint(hubId, endpointId);
}

void HostMessageHandlers::handleOpenEndpointSessionRequest(
    message::MessageHubId fromHubId, message::EndpointId fromEndpointId,
    message::MessageHubId toHubId, message::EndpointId toEndpointId,
    message::SessionId sessionId, const char *serviceDescriptor) {
  EventLoopManagerSingleton::get()->getHostMessageHubManager().openSession(
      fromHubId, fromEndpointId, toHubId, toEndpointId, sessionId,
      serviceDescriptor);
}

void HostMessageHandlers::handleEndpointSessionOpened(
    message::MessageHubId hubId, message::SessionId sessionId) {
  EventLoopManagerSingleton::get()->getHostMessageHubManager().ackSession(
      hubId, sessionId);
}

void HostMessageHandlers::handleEndpointSessionClosed(
    message::MessageHubId hubId, message::SessionId sessionId,
    message::Reason reason) {
  EventLoopManagerSingleton::get()->getHostMessageHubManager().closeSession(
      hubId, sessionId, reason);
}

void HostMessageHandlers::handleEndpointSessionMessage(
    message::MessageHubId hubId, message::SessionId sessionId,
    pw::span<const std::byte> data, uint32_t type, uint32_t permissions,
    bool isReliable, uint32_t sequenceNumber) {
  EventLoopManagerSingleton::get()->getHostMessageHubManager().sendMessage(
      hubId, sessionId, data, type, permissions, isReliable, sequenceNumber);
}

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
void HostMessageHandlers::handleRegisterDataFlowSink(
    message::DataFlowSinkRegistration &&reg,
    const std::optional<pw::span<const std::byte>> &messageData) {
  EventLoopManagerSingleton::get()
      ->getHostMessageHubManager()
      .registerDataFlowSink(std::move(reg), messageData);
}

void HostMessageHandlers::handleUnregisterDataFlowSink(
    const message::DataFlowSinkUnregistration &unreg) {
  EventLoopManagerSingleton::get()
      ->getHostMessageHubManager()
      .unregisterDataFlowSink(unreg);
}

void HostMessageHandlers::handleDataFlowStopped(
    const message::DataFlowStopped &stopped) {
  EventLoopManagerSingleton::get()
      ->getHostMessageHubManager()
      .reportDataFlowStopped(stopped);
}

void HostMessageHandlers::handleDataFlowAlert(
    const message::DataFlowAlert &alert) {
  EventLoopManagerSingleton::get()
      ->getHostMessageHubManager()
      .reportDataFlowAlert(alert);
}
#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED

}  // namespace chre
