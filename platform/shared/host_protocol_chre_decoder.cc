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

#include "chre/platform/shared/host_protocol_chre.h"

#include <inttypes.h>
#include <string.h>
#include <cstdint>

#include "chre/platform/log.h"
#include "chre/platform/shared/fbs/host_messages_generated.h"
#include "chre/util/dynamic_vector.h"
#include "chre/util/macros.h"
#include "chre/util/system/message_common.h"

using flatbuffers::Offset;

namespace chre {

using message::DataFlowId;
using message::Endpoint;
using message::EndpointId;
using message::EndpointInfo;
using message::EndpointType;
using message::MessageHubId;
using message::MessageHubInfo;
using message::Reason;
using message::RpcFormat;
using message::ServiceInfo;
using message::Session;
using message::SessionId;
using message::SharedDataCapabilities;
using message::SharedDataSupportVersion;

namespace {

void populateLeCocChannelInfo(const fbs::BtSocketOpen *btSocketOpen) {
  const auto *leCocChannelInfo =
      static_cast<const fbs::LeCocChannelInfo *>(btSocketOpen->channelInfo());
  const char *name = getStringFromByteVector(btSocketOpen->name());
  HostMessageHandlers::handleBtSocketOpen(
      static_cast<uint64_t>(btSocketOpen->hubId()),
      BleL2capCocSocketData{
          .socketId = static_cast<uint64_t>(btSocketOpen->socketId()),
          .endpointId = static_cast<uint64_t>(btSocketOpen->endpointId()),
          .connectionHandle =
              static_cast<uint16_t>(btSocketOpen->aclConnectionHandle()),
          .rxConfig =
              L2capCocConfig{
                  .cid = static_cast<uint16_t>(leCocChannelInfo->localCid()),
                  .mtu = static_cast<uint16_t>(leCocChannelInfo->localMtu()),
                  .mps = static_cast<uint16_t>(leCocChannelInfo->localMps()),
                  .credits = static_cast<uint16_t>(
                      leCocChannelInfo->initialRxCredits())},
          .txConfig =
              L2capCocConfig{
                  .cid = static_cast<uint16_t>(leCocChannelInfo->remoteCid()),
                  .mtu = static_cast<uint16_t>(leCocChannelInfo->remoteMtu()),
                  .mps = static_cast<uint16_t>(leCocChannelInfo->remoteMps()),
                  .credits = static_cast<uint16_t>(
                      leCocChannelInfo->initialTxCredits())},
      },
      name, static_cast<uint32_t>(leCocChannelInfo->psm()));
}

void populateRfcommChannelInfo(const fbs::BtSocketOpen *btSocketOpen) {
  const auto *rfcommChannelInfo =
      static_cast<const fbs::RfcommChannelInfo *>(btSocketOpen->channelInfo());
  const char *name = getStringFromByteVector(btSocketOpen->name());
  HostMessageHandlers::handleBtSocketOpen(
      static_cast<uint64_t>(btSocketOpen->hubId()),
      BtRfcommChannelSocketData{
          .socketId = static_cast<uint64_t>(btSocketOpen->socketId()),
          .endpointId = static_cast<uint64_t>(btSocketOpen->endpointId()),
          .connectionHandle =
              static_cast<uint16_t>(btSocketOpen->aclConnectionHandle()),
          .dlci = static_cast<uint8_t>(rfcommChannelInfo->dlci()),
          .muxInitiator =
              static_cast<uint8_t>(rfcommChannelInfo->muxInitiator()),
          .rxConfig =
              RfcommChannelConfig{
                  .cid = static_cast<uint16_t>(rfcommChannelInfo->localCid()),
                  .mtu = static_cast<uint16_t>(rfcommChannelInfo->localMtu()),
                  .maxFrameSize =
                      static_cast<uint16_t>(rfcommChannelInfo->maxFrameSize()),
                  .credits = static_cast<uint8_t>(
                      rfcommChannelInfo->initialRxCredits())},
          .txConfig =
              RfcommChannelConfig{
                  .cid = static_cast<uint16_t>(rfcommChannelInfo->remoteCid()),
                  .mtu = static_cast<uint16_t>(rfcommChannelInfo->remoteMtu()),
                  .maxFrameSize =
                      static_cast<uint16_t>(rfcommChannelInfo->maxFrameSize()),
                  .credits = static_cast<uint8_t>(
                      rfcommChannelInfo->initialTxCredits())},
      },
      name, 0 /* psm */);
}

}  // namespace

// This is similar to getStringFromByteVector in host_protocol_host.h. Ensure
// that method's implementation is kept in sync with this.
const char *getStringFromByteVector(const flatbuffers::Vector<int8_t> *vec) {
  constexpr int8_t kNullChar = static_cast<int8_t>('\0');
  const char *str = nullptr;

  // Check that the vector is present, non-empty, and null-terminated
  if (vec != nullptr && vec->size() > 0 &&
      (*vec)[vec->size() - 1] == kNullChar) {
    str = reinterpret_cast<const char *>(vec->Data());
  }

  return str;
}

bool HostProtocolChre::decodeMessageFromHost(const void *message,
                                             size_t messageLen) {
  bool success = verifyMessage(message, messageLen);
  if (!success) {
    LOGE("Dropping invalid/corrupted message from host (length %zu)",
         messageLen);
  } else {
    const fbs::MessageContainer *container = fbs::GetMessageContainer(message);
    uint16_t hostClientId = container->host_addr()->client_id();

    switch (container->message_type()) {
      case fbs::ChreMessage::NanoappMessage: {
        const auto *nanoappMsg =
            static_cast<const fbs::NanoappMessage *>(container->message());
        // Required field; verifier ensures that this is not null (though it
        // may be empty)
        const flatbuffers::Vector<uint8_t> *msgData = nanoappMsg->message();
        if (msgData == nullptr) {
          LOGE("NanoappMessage message is missing");
          success = false;
          break;
        }
        HostMessageHandlers::handleNanoappMessage(
            nanoappMsg->app_id(), nanoappMsg->message_type(),
            nanoappMsg->host_endpoint(), msgData->data(), msgData->size(),
            nanoappMsg->is_reliable(), nanoappMsg->message_sequence_number());
        break;
      }

      case fbs::ChreMessage::MessageDeliveryStatus: {
        const auto *status = static_cast<const fbs::MessageDeliveryStatus *>(
            container->message());
        HostMessageHandlers::handleMessageDeliveryStatus(
            status->message_sequence_number(),
            static_cast<uint8_t>(status->error_code()));
        break;
      }

      case fbs::ChreMessage::HubInfoRequest:
        HostMessageHandlers::handleHubInfoRequest(hostClientId);
        break;

      case fbs::ChreMessage::NanoappListRequest:
        HostMessageHandlers::handleNanoappListRequest(hostClientId);
        break;

      case fbs::ChreMessage::LoadNanoappRequest: {
        const auto *request =
            static_cast<const fbs::LoadNanoappRequest *>(container->message());
        const flatbuffers::Vector<uint8_t> *appBinary = request->app_binary();
        if (appBinary == nullptr) {
          LOGE("LoadNanoappRequest app_binary is missing");
          success = false;
          break;
        }
        const char *appBinaryFilename =
            getStringFromByteVector(request->app_binary_file_name());
        HostMessageHandlers::handleLoadNanoappRequest(
            hostClientId, request->transaction_id(), request->app_id(),
            request->app_version(), request->app_flags(),
            request->target_api_version(), appBinary->data(), appBinary->size(),
            appBinaryFilename, request->fragment_id(),
            request->total_app_size(), request->respond_before_start());
        break;
      }

      case fbs::ChreMessage::UnloadNanoappRequest: {
        const auto *request = static_cast<const fbs::UnloadNanoappRequest *>(
            container->message());
        HostMessageHandlers::handleUnloadNanoappRequest(
            hostClientId, request->transaction_id(), request->app_id(),
            request->allow_system_nanoapp_unload());
        break;
      }

      case fbs::ChreMessage::TimeSyncMessage: {
        const auto *request =
            static_cast<const fbs::TimeSyncMessage *>(container->message());
        HostMessageHandlers::handleTimeSyncMessage(request->offset());
        break;
      }

      case fbs::ChreMessage::DebugDumpRequest:
        HostMessageHandlers::handleDebugDumpRequest(hostClientId);
        break;

      case fbs::ChreMessage::SettingChangeMessage: {
        const auto *settingMessage =
            static_cast<const fbs::SettingChangeMessage *>(
                container->message());
        HostMessageHandlers::handleSettingChangeMessage(
            settingMessage->setting(), settingMessage->state());
        break;
      }

      case fbs::ChreMessage::SelfTestRequest: {
        HostMessageHandlers::handleSelfTestRequest(hostClientId);
        break;
      }

      case fbs::ChreMessage::HostEndpointConnected: {
        const auto *connectedMessage =
            static_cast<const fbs::HostEndpointConnected *>(
                container->message());
        struct chreHostEndpointInfo info = {};
        info.hostEndpointId = connectedMessage->host_endpoint();
        info.hostEndpointType = connectedMessage->type();
        const char *packageName =
            getStringFromByteVector(connectedMessage->package_name());
        if (packageName != nullptr && strlen(packageName) > 0) {
          info.isNameValid = true;
          size_t copyLen =
              MIN(strlen(packageName),
                  static_cast<size_t>(CHRE_MAX_ENDPOINT_NAME_LEN - 1));
          memcpy(&info.packageName[0], packageName, copyLen);
          info.packageName[copyLen] = '\0';
        } else {
          info.isNameValid = false;
        }
        const char *attributionTag =
            getStringFromByteVector(connectedMessage->attribution_tag());
        if (attributionTag != nullptr && strlen(attributionTag) > 0) {
          info.isTagValid = true;
          size_t copyLen =
              MIN(strlen(attributionTag),
                  static_cast<size_t>(CHRE_MAX_ENDPOINT_TAG_LEN - 1));
          memcpy(&info.attributionTag[0], attributionTag, copyLen);
          info.attributionTag[copyLen] = '\0';
        } else {
          info.isTagValid = false;
        }

        HostMessageHandlers::handleHostEndpointConnected(info);
        break;
      }

      case fbs::ChreMessage::HostEndpointDisconnected: {
        const auto *disconnectedMessage =
            static_cast<const fbs::HostEndpointDisconnected *>(
                container->message());
        HostMessageHandlers::handleHostEndpointDisconnected(
            disconnectedMessage->host_endpoint());
        break;
      }

      case fbs::ChreMessage::NanConfigurationUpdate: {
        const auto *nanConfigUpdateMessage =
            static_cast<const fbs::NanConfigurationUpdate *>(
                container->message());
        HostMessageHandlers::handleNanConfigurationUpdate(
            nanConfigUpdateMessage->enabled());
        break;
      }

      case fbs::ChreMessage::DebugConfiguration: {
        const auto *debugConfiguration =
            static_cast<const fbs::DebugConfiguration *>(container->message());
        HostMessageHandlers::handleDebugConfiguration(debugConfiguration);
        break;
      }

      case fbs::ChreMessage::PulseRequest: {
        HostMessageHandlers::handlePulseRequest();
        break;
      }

      case fbs::ChreMessage::BtSocketOpen: {
        const auto *btSocketOpen =
            static_cast<const fbs::BtSocketOpen *>(container->message());
        if (btSocketOpen->channelInfo() == nullptr) {
          LOGE("BtSocketOpen channelInfo is missing");
          success = false;
        } else if (btSocketOpen->channelInfo_type() ==
                   fbs::ChannelInfo::LeCocChannelInfo) {
          populateLeCocChannelInfo(btSocketOpen);
          success = true;
        } else if (btSocketOpen->channelInfo_type() ==
                   fbs::ChannelInfo::RfcommChannelInfo) {
          populateRfcommChannelInfo(btSocketOpen);
          success = true;
        } else {
          LOGW("Unsupported BT Socket Open Channel Info Type %" PRIu8,
               static_cast<uint8_t>(btSocketOpen->channelInfo_type()));
          success = false;
        }
        break;
      }

      case fbs::ChreMessage::BtSocketCapabilitiesRequest: {
        HostMessageHandlers::handleBtSocketCapabilitiesRequest();
        success = true;
        break;
      }

      case fbs::ChreMessage::BtSocketCloseResponse: {
        const auto *btSocketCloseResponse =
            static_cast<const fbs::BtSocketCloseResponse *>(
                container->message());
        LOGD("Received BT Socket close response for socketId=%" PRIu64,
             btSocketCloseResponse->socketId());
        HostMessageHandlers::handleBtSocketClosed(
            static_cast<uint64_t>(btSocketCloseResponse->socketId()));
        success = true;
        break;
      }

#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
      case fbs::ChreMessage::GetMessageHubsAndEndpointsRequest:
        HostMessageHandlers::handleGetMessageHubsAndEndpointsRequest();
        break;

      case fbs::ChreMessage::RegisterMessageHub: {
        const auto *msg =
            static_cast<const fbs::RegisterMessageHub *>(container->message());
        if (msg->hub() == nullptr) {
          LOGE("RegisterMessageHub hub is missing");
          success = false;
          break;
        }
        MessageHubInfo hub{.id = static_cast<MessageHubId>(msg->hub()->id())};
        if (msg->hub()->details_type() ==
                fbs::MessageHubDetails::VendorHubInfo &&
            msg->hub()->details_as_VendorHubInfo() != nullptr) {
          hub.name = getStringFromByteVector(
              msg->hub()->details_as_VendorHubInfo()->name());
        } else if (msg->hub()->details_type() ==
                       fbs::MessageHubDetails::HubInfoResponse &&
                   msg->hub()->details_as_HubInfoResponse() != nullptr) {
          hub.name = getStringFromByteVector(
              msg->hub()->details_as_HubInfoResponse()->name());
        } else {
          LOGE("RegisterMessageHub invalid or missing details");
          success = false;
          break;
        }
        if (msg->hub()->sharedDataCapabilities() != nullptr) {
          hub.sharedDataCapabilities = {
              .dataFlowsSupported =
                  msg->hub()->sharedDataCapabilities()->dataFlowsSupported()};
        }
        HostMessageHandlers::handleRegisterMessageHub(hub);
        break;
      }

      case fbs::ChreMessage::UnregisterMessageHub: {
        const auto *msg = static_cast<const fbs::UnregisterMessageHub *>(
            container->message());
        HostMessageHandlers::handleUnregisterMessageHub(msg->id());
        break;
      }

      case fbs::ChreMessage::RegisterEndpoint: {
        const auto *regEndpoint =
            static_cast<const fbs::RegisterEndpoint *>(container->message());
        if (regEndpoint->endpoint() == nullptr ||
            regEndpoint->endpoint()->id() == nullptr) {
          LOGE("RegisterEndpoint missing endpoint or ID");
          success = false;
          break;
        }
        const auto *fbsEndpoint = regEndpoint->endpoint();
        auto *maybeName = getStringFromByteVector(fbsEndpoint->name());
        auto *maybeTag = getStringFromByteVector(fbsEndpoint->tag());

        std::optional<SharedDataSupportVersion> sharedDataSupportVersion;
        if (fbsEndpoint->sharedDataSupportVersion() != nullptr &&
            fbsEndpoint->sharedDataSupportVersion()->version() != nullptr) {
          sharedDataSupportVersion = SharedDataSupportVersion{
              .version = {.major = fbsEndpoint->sharedDataSupportVersion()
                                       ->version()
                                       ->major(),
                          .minor = fbsEndpoint->sharedDataSupportVersion()
                                       ->version()
                                       ->minor(),
                          .patch = fbsEndpoint->sharedDataSupportVersion()
                                       ->version()
                                       ->patch()},
              .minimumCompatibleMajorVersion =
                  fbsEndpoint->sharedDataSupportVersion()
                      ->minimumCompatibleMajorVersion()};
        }

        EndpointInfo endpoint(
            fbsEndpoint->id()->id(), maybeName ? maybeName : "",
            fbsEndpoint->version(),
            static_cast<EndpointType>(fbsEndpoint->type()),
            fbsEndpoint->required_permissions(), maybeTag ? maybeTag : "",
            sharedDataSupportVersion);
        DynamicVector<ServiceInfo> services;
        if (fbsEndpoint->services() && fbsEndpoint->services()->size()) {
          if (!services.reserve(fbsEndpoint->services()->size())) {
            LOG_OOM();
          } else {
            for (const auto &service : *fbsEndpoint->services()) {
              if (service == nullptr) continue;
              auto *serviceDescriptor =
                  getStringFromByteVector(service->descriptor());
              if (!serviceDescriptor) continue;
              auto size = strlen(serviceDescriptor) + 1;
              auto *buf = static_cast<char *>(memoryAlloc(size));
              if (!buf) {
                LOG_OOM();
                break;
              }
              memcpy(buf, serviceDescriptor, size);
              services.emplace_back(buf, service->major_version(),
                                    service->minor_version(),
                                    static_cast<RpcFormat>(service->format()));
            }
          }
        }
        HostMessageHandlers::handleRegisterEndpoint(
            fbsEndpoint->id()->hubId(), endpoint, std::move(services));
        break;
      }

      case fbs::ChreMessage::UnregisterEndpoint: {
        const auto *msg =
            static_cast<const fbs::UnregisterEndpoint *>(container->message());
        if (msg->endpoint() == nullptr) {
          LOGE("UnregisterEndpoint missing endpoint");
          success = false;
          break;
        }
        HostMessageHandlers::handleUnregisterEndpoint(msg->endpoint()->hubId(),
                                                      msg->endpoint()->id());
        break;
      }

      case fbs::ChreMessage::OpenEndpointSessionRequest: {
        const auto *msg = static_cast<const fbs::OpenEndpointSessionRequest *>(
            container->message());
        if (msg->fromEndpoint() == nullptr || msg->toEndpoint() == nullptr) {
          LOGE("OpenEndpointSessionRequest missing endpoints");
          success = false;
          break;
        }
        HostMessageHandlers::handleOpenEndpointSessionRequest(
            msg->fromEndpoint()->hubId(), msg->fromEndpoint()->id(),
            msg->toEndpoint()->hubId(), msg->toEndpoint()->id(),
            msg->session_id(),
            getStringFromByteVector(msg->serviceDescriptor()));
        break;
      }

      case fbs::ChreMessage::EndpointSessionOpened: {
        const auto *msg = static_cast<const fbs::EndpointSessionOpened *>(
            container->message());
        HostMessageHandlers::handleEndpointSessionOpened(msg->host_hub_id(),
                                                         msg->session_id());
        break;
      }

      case fbs::ChreMessage::EndpointSessionClosed: {
        const auto *msg = static_cast<const fbs::EndpointSessionClosed *>(
            container->message());
        HostMessageHandlers::handleEndpointSessionClosed(
            msg->host_hub_id(), msg->session_id(),
            static_cast<Reason>(msg->reason()));
        break;
      }

      case fbs::ChreMessage::EndpointSessionMessage: {
        const auto *msg = static_cast<const fbs::EndpointSessionMessage *>(
            container->message());
        if (msg->data() == nullptr) {
          LOGE("EndpointSessionMessage data is missing");
          success = false;
          break;
        }
        pw::span<const std::byte> data = {
            reinterpret_cast<const std::byte *>(msg->data()->data()),
            msg->data()->size()};
        // TODO(b/552620694): Define enum for flags in host_messages.fbs.
        HostMessageHandlers::handleEndpointSessionMessage(
            msg->host_hub_id(), msg->session_id(), data, msg->type(),
            msg->permissions(), (msg->flags() & 0x1) != 0,
            msg->sequence_number());
        break;
      }

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
      case fbs::ChreMessage::RegisterDataFlowSink: {
        const auto *msg = static_cast<const fbs::RegisterDataFlowSink *>(
            container->message());
        if (msg->dataFlowId() == nullptr || msg->sourceId() == nullptr ||
            msg->sinkId() == nullptr) {
          LOGE("RegisterDataFlowSink missing IDs");
          success = false;
          break;
        }
        message::DataFlowSinkRegistration reg;
        reg.dataFlowId = {.hubId = static_cast<message::MessageHubId>(
                              msg->dataFlowId()->hubId()),
                          .id = static_cast<uint32_t>(msg->dataFlowId()->id())};
        reg.sourceId = {
            static_cast<message::MessageHubId>(msg->sourceId()->hubId()),
            static_cast<message::EndpointId>(msg->sourceId()->id())};
        reg.sinkId = {
            static_cast<message::MessageHubId>(msg->sinkId()->hubId()),
            static_cast<message::EndpointId>(msg->sinkId()->id())};
        reg.primaryRegionId = msg->primaryRegionId();
        reg.metadataOffset = msg->metadataOffset();
        reg.sinkMetadataRegionId = msg->sinkMetadataRegionId();
        reg.sinkMetadataOffset = msg->sinkMetadataOffset();

        std::optional<pw::span<const std::byte>> messageData;
        if (msg->msg()) {
          message::Message sessionMessage;
          sessionMessage.sessionId = msg->msg()->session_id();
          sessionMessage.messageType = msg->msg()->type();
          sessionMessage.messagePermissions = msg->msg()->permissions();
          sessionMessage.flags = msg->msg()->flags();
          sessionMessage.sequenceNumber = msg->msg()->sequence_number();

          if (msg->msg()->data()) {
            messageData = {
                reinterpret_cast<const std::byte *>(msg->msg()->data()->data()),
                msg->msg()->data()->size()};
          }

          reg.sessionMessage = std::move(sessionMessage);
        }

        HostMessageHandlers::handleRegisterDataFlowSink(std::move(reg),
                                                        messageData);
        break;
      }

      case fbs::ChreMessage::UnregisterDataFlowSink: {
        const auto *msg = static_cast<const fbs::UnregisterDataFlowSink *>(
            container->message());
        if (msg->dataFlowId() == nullptr || msg->endpointId() == nullptr) {
          LOGE("UnregisterDataFlowSink missing IDs");
          success = false;
          break;
        }
        message::DataFlowSinkUnregistration unreg;
        unreg.dataFlowId = {
            .hubId =
                static_cast<message::MessageHubId>(msg->dataFlowId()->hubId()),
            .id = static_cast<uint32_t>(msg->dataFlowId()->id())};
        unreg.endpoint = {
            static_cast<message::MessageHubId>(msg->endpointId()->hubId()),
            static_cast<message::EndpointId>(msg->endpointId()->id())};

        HostMessageHandlers::handleUnregisterDataFlowSink(unreg);
        break;
      }

      case fbs::ChreMessage::DataFlowStopped: {
        const auto *msg =
            static_cast<const fbs::DataFlowStopped *>(container->message());
        if (msg->dataFlowId() == nullptr) {
          LOGE("DataFlowStopped missing dataFlowId");
          success = false;
          break;
        }
        message::DataFlowStopped stopped;
        stopped.dataFlowId = {
            .hubId =
                static_cast<message::MessageHubId>(msg->dataFlowId()->hubId()),
            .id = static_cast<uint32_t>(msg->dataFlowId()->id())};

        DynamicVector<message::Endpoint> destinationEndpoints;
        if (msg->destinationIds()) {
          if (!destinationEndpoints.reserve(msg->destinationIds()->size())) {
            LOG_OOM();
          } else {
            for (const auto &id : *msg->destinationIds()) {
              if (id == nullptr) continue;
              destinationEndpoints.push_back(
                  {static_cast<message::MessageHubId>(id->hubId()),
                   static_cast<message::EndpointId>(id->id())});
            }
            stopped.destinationEndpoints =
                pw::span<message::Endpoint>(destinationEndpoints);
          }
        }

        HostMessageHandlers::handleDataFlowStopped(stopped);
        break;
      }

      case fbs::ChreMessage::DataFlowAlert: {
        const auto *msg =
            static_cast<const fbs::DataFlowAlert *>(container->message());
        if (msg->dataFlowId() == nullptr) {
          LOGE("DataFlowAlert missing dataFlowId");
          success = false;
          break;
        }
        message::DataFlowAlert alert;
        alert.dataFlowId = {
            .hubId =
                static_cast<message::MessageHubId>(msg->dataFlowId()->hubId()),
            .id = static_cast<uint32_t>(msg->dataFlowId()->id())};
        alert.waking = msg->waking();

        DynamicVector<message::Endpoint> receiverEndpoints;
        if (msg->receiverIds()) {
          if (!receiverEndpoints.reserve(msg->receiverIds()->size())) {
            LOG_OOM();
          } else {
            for (const auto &id : *msg->receiverIds()) {
              if (id == nullptr) continue;
              receiverEndpoints.push_back(
                  {static_cast<message::MessageHubId>(id->hubId()),
                   static_cast<message::EndpointId>(id->id())});
            }
            alert.receiverEndpoints =
                pw::span<message::Endpoint>(receiverEndpoints);
          }
        }

        HostMessageHandlers::handleDataFlowAlert(alert);
        break;
      }
#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED

      default:
        LOGW("Got invalid/unexpected message type %" PRIu8,
             static_cast<uint8_t>(container->message_type()));
        success = false;
    }
  }
  return success;
}

bool HostProtocolChre::getSettingFromFbs(fbs::Setting setting,
                                         Setting *chreSetting) {
  bool success = true;
  switch (setting) {
    case fbs::Setting::LOCATION:
      *chreSetting = Setting::LOCATION;
      break;
    case fbs::Setting::WIFI_AVAILABLE:
      *chreSetting = Setting::WIFI_AVAILABLE;
      break;
    case fbs::Setting::AIRPLANE_MODE:
      *chreSetting = Setting::AIRPLANE_MODE;
      break;
    case fbs::Setting::MICROPHONE:
      *chreSetting = Setting::MICROPHONE;
      break;
    case fbs::Setting::BLE_AVAILABLE:
      *chreSetting = Setting::BLE_AVAILABLE;
      break;
    default:
      LOGE("Unknown setting %" PRIu8, static_cast<uint8_t>(setting));
      success = false;
  }

  return success;
}

bool HostProtocolChre::getSettingEnabledFromFbs(fbs::SettingState state,
                                                bool *chreSettingEnabled) {
  bool success = true;
  switch (state) {
    case fbs::SettingState::DISABLED:
      *chreSettingEnabled = false;
      break;
    case fbs::SettingState::ENABLED:
      *chreSettingEnabled = true;
      break;
    default:
      LOGE("Unknown state %" PRIu8, static_cast<uint8_t>(state));
      success = false;
  }

  return success;
}

void HostProtocolChre::encodeHubInfoResponse(
    ChreFlatBufferBuilder &builder, const char *name, const char *vendor,
    const char *toolchain, uint32_t legacyPlatformVersion,
    uint32_t legacyToolchainVersion, float peakMips, float stoppedPower,
    float sleepPower, float peakPower, uint32_t maxMessageLen,
    uint64_t platformId, uint32_t version, uint16_t hostClientId,
    bool supportsReliableMessages) {
  auto nameOffset = addStringAsByteVector(builder, name);
  auto vendorOffset = addStringAsByteVector(builder, vendor);
  auto toolchainOffset = addStringAsByteVector(builder, toolchain);

  auto response = fbs::CreateHubInfoResponse(
      builder, nameOffset, vendorOffset, toolchainOffset, legacyPlatformVersion,
      legacyToolchainVersion, peakMips, stoppedPower, sleepPower, peakPower,
      maxMessageLen, platformId, version, supportsReliableMessages);
  finalize(builder, fbs::ChreMessage::HubInfoResponse, response.Union(),
           hostClientId);
}

void HostProtocolChre::encodePulseResponse(ChreFlatBufferBuilder &builder) {
  auto response = fbs::CreatePulseResponse(builder);
  finalize(builder, fbs::ChreMessage::PulseResponse, response.Union());
}

void HostProtocolChre::encodeLoadNanoappResponse(ChreFlatBufferBuilder &builder,
                                                 uint16_t hostClientId,
                                                 uint32_t transactionId,
                                                 bool success,
                                                 uint32_t fragmentId) {
  auto response = fbs::CreateLoadNanoappResponse(builder, transactionId,
                                                 success, fragmentId);
  finalize(builder, fbs::ChreMessage::LoadNanoappResponse, response.Union(),
           hostClientId);
}

void HostProtocolChre::encodeSelfTestResponse(ChreFlatBufferBuilder &builder,
                                              uint16_t hostClientId,
                                              bool success) {
  auto response = fbs::CreateSelfTestResponse(builder, success);
  finalize(builder, fbs::ChreMessage::SelfTestResponse, response.Union(),
           hostClientId);
}

void HostProtocolChre::encodeBtSocketOpenResponse(
    ChreFlatBufferBuilder &builder, uint64_t socketId, bool success,
    const char *reason) {
  if (reason == nullptr) {
    reason = "";
  }
  auto reasonOffset = addStringAsByteVector(builder, reason);
  auto socketOpenResponse = fbs::CreateBtSocketOpenResponse(
      builder, static_cast<int64_t>(socketId),
      success ? fbs::BtSocketOpenStatus::SUCCESS
              : fbs::BtSocketOpenStatus::FAILURE,
      reasonOffset);
  finalize(builder, fbs::ChreMessage::BtSocketOpenResponse,
           socketOpenResponse.Union());
}

void HostProtocolChre::encodeBtSocketGetCapabilitiesResponse(
    ChreFlatBufferBuilder &builder, uint32_t leCocNumberOfSupportedSockets,
    uint32_t leCocMtu, uint32_t rfcommNumberOfSupportedSockets,
    uint32_t rfcommMaxFrameSize) {
  auto leCocCapabilities = fbs::CreateBtSocketLeCocCapabilities(
      builder, static_cast<int32_t>(leCocNumberOfSupportedSockets),
      static_cast<int32_t>(leCocMtu));
  auto rfcommCapabilities = fbs::CreateBtSocketRfcommCapabilities(
      builder, static_cast<int32_t>(rfcommNumberOfSupportedSockets),
      static_cast<int32_t>(rfcommMaxFrameSize));
  auto socketCapabilitiesResponse = fbs::CreateBtSocketCapabilitiesResponse(
      builder, leCocCapabilities, rfcommCapabilities);
  finalize(builder, fbs::ChreMessage::BtSocketCapabilitiesResponse,
           socketCapabilitiesResponse.Union());
}

void HostProtocolChre::encodeGetMessageHubsAndEndpointsResponse(
    ChreFlatBufferBuilder &builder) {
  auto msg = fbs::CreateGetMessageHubsAndEndpointsResponse(builder);
  finalize(builder, fbs::ChreMessage::GetMessageHubsAndEndpointsResponse,
           msg.Union());
}

void HostProtocolChre::encodeRegisterMessageHub(ChreFlatBufferBuilder &builder,
                                                const MessageHubInfo &hub) {
  auto vendorHub = fbs::CreateVendorHubInfo(
      builder, addStringAsByteVector(builder, hub.name));

  auto sharedDataCapabilities = fbs::CreateSharedDataCapabilities(
      builder, hub.sharedDataCapabilities.dataFlowsSupported);

  auto fbsHub =
      fbs::CreateMessageHub(builder, static_cast<int64_t>(hub.id),
                            fbs::MessageHubDetails::VendorHubInfo,
                            vendorHub.Union(), sharedDataCapabilities);
  auto msg = fbs::CreateRegisterMessageHub(builder, fbsHub);
  finalize(builder, fbs::ChreMessage::RegisterMessageHub, msg.Union());
}

void HostProtocolChre::encodeUnregisterMessageHub(
    ChreFlatBufferBuilder &builder, MessageHubId id) {
  auto msg = fbs::CreateUnregisterMessageHub(builder, static_cast<int64_t>(id));
  finalize(builder, fbs::ChreMessage::UnregisterMessageHub, msg.Union());
}

void HostProtocolChre::encodeRegisterEndpoint(ChreFlatBufferBuilder &builder,
                                              MessageHubId hub,
                                              const EndpointInfo &endpoint) {
  auto id = fbs::CreateEndpointId(builder, static_cast<int64_t>(hub),
                                  static_cast<int64_t>(endpoint.id));

  Offset<fbs::SharedDataSupportVersion> sharedDataSupportVersion;
  if (endpoint.sharedDataSupportVersion.has_value()) {
    auto version = fbs::SharedDataLibraryVersion(
        endpoint.sharedDataSupportVersion->version.major,
        endpoint.sharedDataSupportVersion->version.minor,
        endpoint.sharedDataSupportVersion->version.patch);
    sharedDataSupportVersion = fbs::CreateSharedDataSupportVersion(
        builder, &version,
        endpoint.sharedDataSupportVersion->minimumCompatibleMajorVersion);
  }

  auto info = fbs::CreateEndpointInfo(
      builder, id, static_cast<fbs::EndpointType>(endpoint.type),
      addStringAsByteVector(builder, endpoint.name), endpoint.version,
      endpoint.requiredPermissions, 0 /* services */,
      addStringAsByteVector(builder, endpoint.tag), sharedDataSupportVersion);
  auto msg = fbs::CreateRegisterEndpoint(builder, info);
  finalize(builder, fbs::ChreMessage::RegisterEndpoint, msg.Union());
}

void HostProtocolChre::encodeAddServiceToEndpoint(
    ChreFlatBufferBuilder &builder, MessageHubId hub, EndpointId endpoint,
    const ServiceInfo &service) {
  auto id = fbs::CreateEndpointId(builder, static_cast<int64_t>(hub),
                                  static_cast<int64_t>(endpoint));
  auto serviceDescriptor =
      addStringAsByteVector(builder, service.serviceDescriptor);
  auto fbsService = fbs::CreateService(
      builder, static_cast<fbs::RpcFormat>(service.format), serviceDescriptor,
      service.majorVersion, service.minorVersion);
  auto msg = fbs::CreateAddServiceToEndpoint(builder, id, fbsService);
  finalize(builder, fbs::ChreMessage::AddServiceToEndpoint, msg.Union());
}

void HostProtocolChre::encodeEndpointReady(ChreFlatBufferBuilder &builder,
                                           MessageHubId hub,
                                           EndpointId endpoint) {
  auto id = fbs::CreateEndpointId(builder, static_cast<int64_t>(hub),
                                  static_cast<int64_t>(endpoint));
  auto msg = fbs::CreateEndpointReady(builder, id);
  finalize(builder, fbs::ChreMessage::EndpointReady, msg.Union());
}

void HostProtocolChre::encodeUnregisterEndpoint(ChreFlatBufferBuilder &builder,
                                                MessageHubId hub,
                                                EndpointId endpoint) {
  auto id = fbs::CreateEndpointId(builder, static_cast<int64_t>(hub),
                                  static_cast<int64_t>(endpoint));
  auto msg = fbs::CreateUnregisterEndpoint(builder, id);
  finalize(builder, fbs::ChreMessage::UnregisterEndpoint, msg.Union());
}

void HostProtocolChre::encodeOpenEndpointSessionRequest(
    ChreFlatBufferBuilder &builder, const Session &session) {
  auto fromEndpoint = fbs::CreateEndpointId(
      builder, static_cast<int64_t>(session.initiator.messageHubId),
      static_cast<int64_t>(session.initiator.endpointId));
  auto toEndpoint = fbs::CreateEndpointId(
      builder, static_cast<int64_t>(session.peer.messageHubId),
      static_cast<int64_t>(session.peer.endpointId));
  auto msg = fbs::CreateOpenEndpointSessionRequest(
      builder, static_cast<int64_t>(session.peer.messageHubId),
      session.sessionId, fromEndpoint, toEndpoint,
      addStringAsByteVector(builder, session.serviceDescriptor));
  finalize(builder, fbs::ChreMessage::OpenEndpointSessionRequest, msg.Union());
}

void HostProtocolChre::encodeEndpointSessionOpened(
    ChreFlatBufferBuilder &builder, MessageHubId hub, SessionId session) {
  auto msg = fbs::CreateEndpointSessionOpened(
      builder, static_cast<int64_t>(hub), session);
  finalize(builder, fbs::ChreMessage::EndpointSessionOpened, msg.Union());
}

void HostProtocolChre::encodeEndpointSessionClosed(
    ChreFlatBufferBuilder &builder, MessageHubId hub, SessionId session,
    Reason reason) {
  auto msg = fbs::CreateEndpointSessionClosed(
      builder, static_cast<int64_t>(hub), session,
      static_cast<fbs::Reason>(reason));
  finalize(builder, fbs::ChreMessage::EndpointSessionClosed, msg.Union());
}

void HostProtocolChre::encodeEndpointSessionMessage(
    ChreFlatBufferBuilder &builder, MessageHubId hub, SessionId session,
    pw::UniquePtr<std::byte[]> &&data, uint32_t type, uint32_t permissions) {
  auto dataVec = builder.CreateVector(reinterpret_cast<uint8_t *>(data.get()),
                                      data.size());
  auto msg = fbs::CreateEndpointSessionMessage(
      builder, static_cast<int64_t>(hub), session, type, permissions, dataVec);
  finalize(builder, fbs::ChreMessage::EndpointSessionMessage, msg.Union());
}

void HostProtocolChre::encodeEndpointSessionMessageDeliveryStatus(
    ChreFlatBufferBuilder &builder, message::MessageHubId hub,
    message::SessionId session, uint32_t messageId, uint8_t status) {
  auto messageDeliveryStatus = fbs::CreateMessageDeliveryStatus(
      builder, messageId, static_cast<int8_t>(status));
  auto msg = fbs::CreateEndpointSessionMessageDeliveryStatus(
      builder, static_cast<int64_t>(hub), session, messageDeliveryStatus);
  finalize(builder, fbs::ChreMessage::EndpointSessionMessageDeliveryStatus,
           msg.Union());
}

void HostProtocolChre::encodeRegisterDataFlowSink(
    ChreFlatBufferBuilder &builder, const DataFlowId &dataFlowId,
    const Endpoint &source, const Endpoint &sink, int32_t primaryRegionId,
    uint32_t metadataOffset, int32_t sinkMetadataRegionId,
    uint32_t sinkMetadataOffset, const message::Message *sessionMessage) {
  auto fbsDataFlowId = fbs::CreateDataFlowId(
      builder, static_cast<int64_t>(dataFlowId.hubId), dataFlowId.id);
  auto fbsSourceId =
      fbs::CreateEndpointId(builder, static_cast<int64_t>(source.messageHubId),
                            static_cast<int64_t>(source.endpointId));
  auto fbsSinkId =
      fbs::CreateEndpointId(builder, static_cast<int64_t>(sink.messageHubId),
                            static_cast<int64_t>(sink.endpointId));
  flatbuffers::Offset<fbs::EndpointSessionMessage> fbsSessionMessage;
  if (sessionMessage) {
    fbsSessionMessage = fbs::CreateEndpointSessionMessage(
        builder, static_cast<int64_t>(sessionMessage->sender.messageHubId),
        sessionMessage->sessionId, sessionMessage->messageType,
        sessionMessage->messagePermissions,
        builder.CreateVector(
            reinterpret_cast<const uint8_t *>(sessionMessage->data.get()),
            sessionMessage->data.size()));
  }
  auto msg = fbs::CreateRegisterDataFlowSink(
      builder, fbsDataFlowId, fbsSourceId, fbsSinkId, primaryRegionId,
      metadataOffset, sinkMetadataRegionId, sinkMetadataOffset,
      fbsSessionMessage);
  finalize(builder, fbs::ChreMessage::RegisterDataFlowSink, msg.Union());
}

void HostProtocolChre::encodeUnregisterDataFlowSink(
    ChreFlatBufferBuilder &builder, const DataFlowId &dataFlowId,
    const Endpoint &endpoint) {
  auto fbsDataFlowId = fbs::CreateDataFlowId(
      builder, static_cast<int64_t>(dataFlowId.hubId), dataFlowId.id);
  auto fbsEndpointId = fbs::CreateEndpointId(
      builder, static_cast<int64_t>(endpoint.messageHubId),
      static_cast<int64_t>(endpoint.endpointId));
  auto msg =
      fbs::CreateUnregisterDataFlowSink(builder, fbsDataFlowId, fbsEndpointId);
  finalize(builder, fbs::ChreMessage::UnregisterDataFlowSink, msg.Union());
}

void HostProtocolChre::encodeDataFlowStopped(
    ChreFlatBufferBuilder &builder, const DataFlowId &dataFlowId,
    std::optional<pw::span<const Endpoint>> destinationEndpoints) {
  auto fbsDataFlowId = fbs::CreateDataFlowId(
      builder, static_cast<int64_t>(dataFlowId.hubId), dataFlowId.id);

  flatbuffers::Offset<flatbuffers::Vector<flatbuffers::Offset<fbs::EndpointId>>>
      destinationIdsVec;
  if (destinationEndpoints.has_value()) {
    DynamicVector<Offset<fbs::EndpointId>> fbsDestinationIds;
    if (!fbsDestinationIds.reserve(destinationEndpoints->size())) {
      LOG_OOM();
    } else {
      for (const auto &id : *destinationEndpoints) {
        fbsDestinationIds.push_back(fbs::CreateEndpointId(
            builder, static_cast<int64_t>(id.messageHubId),
            static_cast<int64_t>(id.endpointId)));
      }
    }
    destinationIdsVec =
        builder.CreateVector<Offset<fbs::EndpointId>>(fbsDestinationIds);
  }

  auto msg =
      fbs::CreateDataFlowStopped(builder, fbsDataFlowId, destinationIdsVec);
  finalize(builder, fbs::ChreMessage::DataFlowStopped, msg.Union());
}

void HostProtocolChre::encodeDataFlowAlert(
    ChreFlatBufferBuilder &builder, const DataFlowId &dataFlowId,
    pw::span<const Endpoint> receiverEndpoints, bool waking) {
  auto fbsDataFlowId = fbs::CreateDataFlowId(
      builder, static_cast<int64_t>(dataFlowId.hubId), dataFlowId.id);

  DynamicVector<Offset<fbs::EndpointId>> fbsReceiverIds;
  if (!fbsReceiverIds.reserve(receiverEndpoints.size())) {
    LOG_OOM();
  } else {
    for (const auto &endpoint : receiverEndpoints) {
      fbsReceiverIds.push_back(fbs::CreateEndpointId(
          builder, static_cast<int64_t>(endpoint.messageHubId),
          static_cast<int64_t>(endpoint.endpointId)));
    }
  }
  auto receiverIdsVec =
      builder.CreateVector<Offset<fbs::EndpointId>>(fbsReceiverIds);

  auto msg =
      fbs::CreateDataFlowAlert(builder, fbsDataFlowId, receiverIdsVec, waking);
  finalize(builder, fbs::ChreMessage::DataFlowAlert, msg.Union());
}

}  // namespace chre
