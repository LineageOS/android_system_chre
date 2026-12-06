/*
 * Copyright (C) 2017 The Android Open Source Project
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

#include "chre/platform/host_link.h"

#include "chre/core/event_loop_manager.h"
#include "chre/platform/linux/pal_ble.h"
#include "chre/platform/shared/host_protocol_chre.h"
#include "chre/util/dynamic_vector.h"
#include "pw_span/span.h"

namespace chre {

void HostLink::flushMessagesSentByNanoapp(uint64_t /* appId */) {
  // (empty)
}

bool HostLink::sendMessage(const MessageToHost *message) {
  // Just drop the message since we do not have a real host to send the message
  if (message->isReliable) {
    EventLoopManagerSingleton::get()->getHostCommsManager().completeTransaction(
        message->messageSequenceNumber, CHRE_ERROR_NONE);
  } else {
    EventLoopManagerSingleton::get()
        ->getHostCommsManager()
        .onMessageToHostComplete(message);
  }
  return true;
}

bool HostLink::sendMessageDeliveryStatus(uint32_t /* messageSequenceNumber */,
                                         uint8_t /* errorCode */) {
  // Just drop the message delivery status since we do not have a
  // real host to send the status
  return true;
}

bool HostLink::sendBtSocketGetCapabilitiesResponse(
    uint32_t leCocNumberOfSupportedSockets, uint32_t leCocMtu,
    uint32_t rfcommNumberOfSupportedSockets, uint32_t rfcommMaxFrameSize) {
  setSocketCapabilities(
      BtSocketCapabilities{leCocNumberOfSupportedSockets, leCocMtu,
                           rfcommNumberOfSupportedSockets, rfcommMaxFrameSize});
  return true;
}

bool HostLink::sendBtSocketOpenResponse(uint64_t /*socketId*/, bool success,
                                        const char *reason) {
  setSocketOpenSuccess(success);
  setSocketOpenFailureReason(reason);
  return true;
}

bool HostLink::sendBtSocketClose(uint64_t /*socketId*/,
                                 const char * /*reason*/) {
  incrementSocketClosureCount();
  return true;
}

void HostLinkBase::sendNanConfiguration(bool enable) {
#if defined(CHRE_WIFI_SUPPORT_ENABLED) && defined(CHRE_WIFI_NAN_SUPPORT_ENABLED)
  EventLoopManagerSingleton::get()
      ->getWifiRequestManager()
      .updateNanAvailability(enable);
#else
  UNUSED_VAR(enable);
#endif
}

void HostMessageHandlers::handleNanoappMessage(
    uint64_t /* appId */, uint32_t /* messageType */,
    uint16_t /* hostEndpoint */, const void * /* messageData */,
    size_t /* messageDataLen */, bool /* isReliable */,
    uint32_t /* messageSequenceNumber */) {}

void HostMessageHandlers::handleMessageDeliveryStatus(
    uint32_t /* messageSequenceNumber */, uint8_t /* errorCode */) {}

void HostMessageHandlers::handleHubInfoRequest(uint16_t /* hostClientId */) {}

void HostMessageHandlers::handleNanoappListRequest(
    uint16_t /* hostClientId */) {}

void HostMessageHandlers::handlePulseRequest() {}

void HostMessageHandlers::handleLoadNanoappRequest(
    uint16_t /* hostClientId */, uint32_t /* transactionId */,
    uint64_t /* appId */, uint32_t /* appVersion */, uint32_t /* appFlags */,
    uint32_t /* targetApiVersion */, const void * /* buffer */,
    size_t /* bufferLen */, const char * /* appFileName */,
    uint32_t /* fragmentId */, size_t /* appBinaryLen */,
    bool /* respondBeforeStart */) {}

void HostMessageHandlers::handleUnloadNanoappRequest(
    uint16_t /* hostClientId */, uint32_t /* transactionId */,
    uint64_t /* appId */, bool /* allowSystemNanoappUnload */) {}

void HostMessageHandlers::handleTimeSyncMessage(int64_t /* offset */) {}

void HostMessageHandlers::handleDebugDumpRequest(uint16_t /* hostClientId */) {}

void HostMessageHandlers::handleSettingChangeMessage(
    fbs::Setting /* setting */, fbs::SettingState /* state */) {}

void HostMessageHandlers::handleSelfTestRequest(uint16_t /* hostClientId */) {}

void HostMessageHandlers::handleNanConfigurationUpdate(bool /* enabled */) {}

void HostMessageHandlers::handleBtSocketOpen(
    uint64_t /* hubId */, const BleL2capCocSocketData & /* socketData */,
    const char * /* name */, uint32_t /* psm */) {}

void HostMessageHandlers::handleBtSocketOpen(
    uint64_t /* hubId */, const BtRfcommChannelSocketData & /* socketData */,
    const char * /* name */, uint32_t /* psm */) {}

void HostMessageHandlers::handleBtSocketCapabilitiesRequest() {}

void HostMessageHandlers::handleBtSocketClosed(uint64_t /* socketId */) {}

void HostMessageHandlers::sendFragmentResponse(
    uint16_t /* hostClientId */, uint32_t /* transactionId */,
    uint32_t /* fragmentId */, bool /* success */) {}

void HostMessageHandlers::handleDebugConfiguration(
    const fbs::DebugConfiguration *debugConfiguration) {
  EventLoopManagerSingleton::get()
      ->getSystemHealthMonitor()
      .setFatalErrorOnCheckFailure(
          debugConfiguration->health_monitor_failure_crash());
}

}  // namespace chre
