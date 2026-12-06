/*
 * Copyright (C) 2022 The Android Open Source Project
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

#include <algorithm>
#include <cinttypes>
#include <cstdint>

#include "chre_api_test_manager.h"

#include "chre.h"

#ifndef LOG_TAG
#define LOG_TAG "[ChreApiTest]"
#endif

#include "chre/util/nanoapp/tagged_log.h"
#include "chre/util/nanoapp/wifi.h"
#include "chre/util/time.h"

namespace {

constexpr uint64_t kSyncFunctionTimeout =
    5 * chre::kOneSecondInNanoseconds +
    100 * chre::kOneMillisecondInNanoseconds;

/**
 * The following constants are defined in chre_api_test.options.
 */
constexpr uint32_t kThreeAxisDataReadingsMaxCount = 10;
constexpr uint32_t kChreBleAdvertisementReportMaxCount = 10;
constexpr uint32_t kChreWifiScanResultMaxCount = 10;
constexpr uint32_t kChreAudioDataEventMaxSampleBufferSize = 200;

/**
 * Helper function to construct a CHRE BLE socket disconnection event
 * protobuf message with a successful status for a given socket ID.
 *
 * @param socketId The ID of the socket that was disconnected.
 * @return Populated chre_rpc_ChreBleSocketDisconnectionEvent message.
 */
chre_rpc_ChreBleSocketDisconnectionEvent getSocketDisconnectionEvent(
    uint64_t socketId) {
  return chre_rpc_ChreBleSocketDisconnectionEvent{
      .status = true,
      .socketId = socketId,
  };
}

}  // namespace

/**
 * Closes the writer and invalidates the writer.
 *
 * @param T                   the RPC message type.
 * @param writer              the RPC ServerWriter.
 */
template <typename T>
void ChreApiTestService::finishAndCloseWriter(
    Optional<ChreApiTestService::ServerWriter<T>> &writer) {
  CHRE_ASSERT(writer.has_value());

  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  writer->Finish();
  writer.reset();
}

/**
 * Writes a message to the writer, then closes the writer and invalidates the
 * writer.
 *
 * @param T                   the RPC message type.
 * @param writer              the RPC ServerWriter.
 * @param message             the message to write.
 */
template <typename T>
void ChreApiTestService::sendFinishAndCloseWriter(
    Optional<ChreApiTestService::ServerWriter<T>> &writer, const T &message) {
  CHRE_ASSERT(writer.has_value());

  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  pw::Status status = writer->Write(message);
  CHRE_ASSERT(status.ok());
  finishAndCloseWriter(writer);
}

/**
 * Sends a failure message. If there is not a valid writer, this returns
 * without doing anything.
 *
 * @param T                   the RPC message type.
 * @param writer              the RPC ServerWriter.
 */
template <typename T>
void ChreApiTestService::sendFailureAndFinishCloseWriter(
    Optional<ChreApiTestService::ServerWriter<T>> &writer) {
  CHRE_ASSERT(writer.has_value());

  T message;
  message.status = false;
  sendFinishAndCloseWriter(writer, message);
}

template <>
void ChreApiTestService::sendFailureAndFinishCloseWriter<
    chre_rpc_GeneralEventsMessage>(
    Optional<ChreApiTestService::ServerWriter<chre_rpc_GeneralEventsMessage>>
        &writer) {
  CHRE_ASSERT(writer.has_value());

  std::memset(&mGeneralEventsMessage, 0, sizeof(mGeneralEventsMessage));
  mGeneralEventsMessage.status = false;
  sendFinishAndCloseWriter(writer, mGeneralEventsMessage);
}
// Start ChreApiTestService RPC generated functions

pw::Status ChreApiTestService::ChreBleGetCapabilities(
    const google_protobuf_Empty &request, chre_rpc_Capabilities &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreBleGetCapabilities(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreBleGetFilterCapabilities(
    const google_protobuf_Empty &request, chre_rpc_Capabilities &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreBleGetFilterCapabilities(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreWifiGetCapabilities(
    const google_protobuf_Empty &request, chre_rpc_Capabilities &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreWifiGetCapabilities(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreGnssGetCapabilities(
    const google_protobuf_Empty &request, chre_rpc_Capabilities &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreGnssGetCapabilities(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreWifiConfigureScanMonitorAsync(
    const chre_rpc_ChreWifiConfigureScanMonitorAsyncInput &request,
    chre_rpc_Status &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreWifiConfigureScanMonitorAsync(request,
                                                               response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreWifiRequestScanAsync(
    const chre_rpc_ChreWifiRequestScanAsyncInput &request,
    chre_rpc_Status &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreWifiRequestScanAsync(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreWwanGetCapabilities(
    const google_protobuf_Empty &request, chre_rpc_Capabilities &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreWwanGetCapabilities(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreSensorGetCapabilities(
    const google_protobuf_Empty &request, chre_rpc_Capabilities &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreSensorGetCapabilities(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreSensorFindDefault(
    const chre_rpc_ChreSensorFindDefaultInput &request,
    chre_rpc_ChreSensorFindDefaultOutput &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreSensorFindDefault(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreGetSensorInfo(
    const chre_rpc_ChreHandleInput &request,
    chre_rpc_ChreGetSensorInfoOutput &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreGetSensorInfo(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreGetSensorSamplingStatus(
    const chre_rpc_ChreHandleInput &request,
    chre_rpc_ChreGetSensorSamplingStatusOutput &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreGetSensorSamplingStatus(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreSensorConfigure(
    const chre_rpc_ChreSensorConfigureInput &request,
    chre_rpc_Status &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreSensorConfigure(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreSensorConfigureModeOnly(
    const chre_rpc_ChreSensorConfigureModeOnlyInput &request,
    chre_rpc_Status &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreSensorConfigureModeOnly(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreAudioGetSource(
    const chre_rpc_ChreHandleInput &request,
    chre_rpc_ChreAudioGetSourceOutput &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreAudioGetSource(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreAudioConfigureSource(
    const chre_rpc_ChreAudioConfigureSourceInput &request,
    chre_rpc_Status &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreAudioConfigureSource(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreAudioGetStatus(
    const chre_rpc_ChreHandleInput &request,
    chre_rpc_ChreAudioGetStatusOutput &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreAudioGetStatus(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreConfigureHostEndpointNotifications(
    const chre_rpc_ChreConfigureHostEndpointNotificationsInput &request,
    chre_rpc_Status &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreConfigureHostEndpointNotifications(request,
                                                                    response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreGetHostEndpointInfo(
    const chre_rpc_ChreGetHostEndpointInfoInput &request,
    chre_rpc_ChreGetHostEndpointInfoOutput &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreGetHostEndpointInfo(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

pw::Status ChreApiTestService::ChreBleSocketSend(
    const chre_rpc_ChreBleSocketPacket &request,
    chre_rpc_ChreBleSocketSendStatus &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  return validateInputAndCallChreBleSocketSend(request, response)
             ? pw::OkStatus()
             : pw::Status::InvalidArgument();
}

// End ChreApiTestService RPC generated functions

// Start ChreApiTestService RPC sync functions

void ChreApiTestService::ChreBleStartScanSync(
    const chre_rpc_ChreBleStartScanAsyncInput &request,
    ServerWriter<chre_rpc_GeneralSyncMessage> &writer) {
  if (mWriter.has_value()) {
    mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    writer.Finish();
    TLOGE("ChreBleStartScanSync: a sync message already exists");
    return;
  }

  mWriter = std::move(writer);
  mRequestType = CHRE_BLE_REQUEST_TYPE_START_SCAN;

  chre_rpc_Status status;
  if (!validateInputAndCallChreBleStartScanAsync(request, status) ||
      !status.status) {
    TLOGE("ChreBleStartScanSync: status: false (error)");
    sendFailureAndFinishCloseWriter(mWriter);
    return;
  }

  startRpcSyncTimer(mWriter);
}

void ChreApiTestService::ChreBleStartScanSyncV1_9(
    const chre_rpc_ChreBleStartScanAsyncInputV1_9 &request,
    ServerWriter<chre_rpc_GeneralSyncMessage> &writer) {
  if (mWriter.has_value()) {
    mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    writer.Finish();
    TLOGE("ChreBleStartScanSyncV1_9: a sync message already exists");
    return;
  }

  mWriter = std::move(writer);
  mRequestType = CHRE_BLE_REQUEST_TYPE_START_SCAN;

  chre_rpc_Status status;
  if (!validateInputAndCallChreBleStartScanAsyncV1_9(request, status) ||
      !status.status) {
    TLOGE("ChreBleStartScanSyncV1_9: status: false (error)");
    sendFailureAndFinishCloseWriter(mWriter);
    return;
  }

  startRpcSyncTimer(mWriter);
}

void ChreApiTestService::ChreBleStopScanSync(
    const google_protobuf_Empty &request,
    ServerWriter<chre_rpc_GeneralSyncMessage> &writer) {
  if (mWriter.has_value()) {
    mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    writer.Finish();
    TLOGE("ChreBleStopScanSync: a sync message already exists");
    return;
  }

  mWriter = std::move(writer);
  mRequestType = CHRE_BLE_REQUEST_TYPE_STOP_SCAN;

  chre_rpc_Status status;
  if (!validateInputAndCallChreBleStopScanAsync(request, status) ||
      !status.status) {
    TLOGE("ChreBleStopScanSync: status: false (error)");
    sendFailureAndFinishCloseWriter(mWriter);
    return;
  }

  startRpcSyncTimer(mWriter);
}

void ChreApiTestService::ChreBleStopScanSyncV1_9(
    const google_protobuf_Empty &request,
    ServerWriter<chre_rpc_GeneralSyncMessage> &writer) {
  if (mWriter.has_value()) {
    mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    writer.Finish();
    TLOGE("ChreBleStopScanSyncV1_9: a sync message already exists");
    return;
  }

  mWriter = std::move(writer);
  mRequestType = CHRE_BLE_REQUEST_TYPE_STOP_SCAN;

  chre_rpc_Status status;
  if (!validateInputAndCallChreBleStopScanAsyncV1_9(request, status) ||
      !status.status) {
    TLOGE("ChreBleStopScanSyncV1_9: status: false (error)");
    sendFailureAndFinishCloseWriter(mWriter);
    return;
  }

  startRpcSyncTimer(mWriter);
}

void ChreApiTestService::ChreBleReadRssiSync(
    const chre_rpc_ChreBleReadRssiRequest &request,
    ServerWriter<chre_rpc_ChreBleReadRssiEvent> &writer) {
  if (mRssiWriter.has_value()) {
    mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    writer.Finish();
    TLOGE("ChreBleReadRssiSync: a sync message already exists");
    return;
  }

  mRssiWriter = std::move(writer);
  chre_rpc_Status status;
  if (!validateInputAndCallChreBleReadRssiAsync(request, status) ||
      !status.status) {
    TLOGE("ChreBleReadRssiSync: status false (error)");
    sendFailureAndFinishCloseWriter(mRssiWriter);
    return;
  }

  startRpcSyncTimer(mRssiWriter);
}

void ChreApiTestService::ChreBleSocketOpenedSync(
    const google_protobuf_Empty &,
    ServerWriter<chre_rpc_ChreBleSocketConnectionEvent> &writer) {
  if (mSocketOpenedWriter.has_value()) {
    mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    writer.Finish();
    TLOGE("ChreBleSocketOpenedSync: a sync message already exists");
    return;
  }

  mSocketOpenedWriter = std::move(writer);
  if (mSocketTracker.has_value()) {
    sendFinishAndCloseWriter(mSocketOpenedWriter, mSocketTracker->socketInfo);
    return;
  }

  startRpcSyncTimer(mSocketOpenedWriter);
}

void ChreApiTestService::ChreBleSocketReceiveSync(
    const google_protobuf_Empty &,
    ServerWriter<chre_rpc_ChreBleSocketPacketEvent> &writer) {
  if (mSocketReceiveWriter.has_value()) {
    mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    writer.Finish();
    TLOGE("ChreBleSocketReceiveSync: a sync message already exists");
    return;
  }
  mSocketReceiveWriter = std::move(writer);

  if (mSocketReceivePacket.has_value()) {
    sendFinishAndCloseWriter(mSocketReceiveWriter,
                             mSocketReceivePacket.value());
    mSocketReceivePacket.reset();
    return;
  }

  startRpcSyncTimer(mSocketReceiveWriter);
}

void ChreApiTestService::ChreBleSocketClosedSync(
    const google_protobuf_Empty &,
    ServerWriter<chre_rpc_ChreBleSocketDisconnectionEvent> &writer) {
  if (mSocketClosedWriter.has_value()) {
    mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    writer.Finish();
    TLOGE("ChreBleSocketClosedSync: a sync message already exists");
    return;
  }

  mSocketClosedWriter = std::move(writer);
  if (!mSocketTracker.has_value()) {
    TLOGE(
        "ChreBleSocketClosedSync: socket has not been opened or socket closure "
        "has already been checked");
    sendFailureAndFinishCloseWriter(mSocketClosedWriter);
    return;
  }
  if (!mSocketTracker->connected) {
    sendFinishAndCloseWriter(
        mSocketClosedWriter,
        getSocketDisconnectionEvent(mSocketTracker->socketInfo.socketId));
    mSocketTracker.reset();
    return;
  }
  startRpcSyncTimer(mSocketClosedWriter);
}

// End ChreApiTestService RPC sync functions

// Start ChreApiTestService event functions

void ChreApiTestService::GatherEvents(
    const chre_rpc_GatherEventsInput &request,
    ServerWriter<chre_rpc_GeneralEventsMessage> &writer) {
  if (mEventWriter.has_value()) {
    TLOGE("GatherEvents: an event gathering call already exists");
    mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    writer.Finish();
    return;
  }

  if (request.eventTypes_count == 0) {
    TLOGE("GatherEvents: request.eventTypes_count == 0");
    mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    writer.Finish();
    return;
  }

  for (uint32_t i = 0; i < request.eventTypes_count; ++i) {
    if (request.eventTypes[i] < std::numeric_limits<uint16_t>::min() ||
        request.eventTypes[i] > std::numeric_limits<uint16_t>::max()) {
      TLOGE("GatherEvents: invalid request.eventTypes at index: %" PRIu32, i);
      mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
      writer.Finish();
      return;
    }

    mEventTypes[i] = static_cast<uint16_t>(request.eventTypes[i]);
    TLOGD("GatherEvents: Watching for events with type: %" PRIu16,
          mEventTypes[i]);
  }

  mEventWriter = std::move(writer);
  CHRE_ASSERT(mEventTimerHandle == CHRE_TIMER_INVALID);
  mEventTimerHandle = chreTimerSet(
      request.timeoutInNs, &mEventTimerHandle /* cookie */, true /* oneShot */);
  if (mEventTimerHandle == CHRE_TIMER_INVALID) {
    TLOGE("GatherEvents: Cannot set the event timer");
    sendFailureAndFinishCloseWriter(mEventWriter);
    mEventTimerHandle = CHRE_TIMER_INVALID;
  } else {
    mEventTypeCount = request.eventTypes_count;
    mEventExpectedCount = request.eventCount;
    mEventSentCount = 0;
    TLOGD("GatherEvents: mEventTypeCount: %" PRIu32
          " mEventExpectedCount: %" PRIu32,
          mEventTypeCount, mEventExpectedCount);
  }
}

// End ChreApiTestService event functions

void ChreApiTestService::handleBleAsyncResult(const chreAsyncResult *result) {
  if (result == nullptr || !mWriter.has_value()) {
    return;
  }

  if (result->requestType == mRequestType) {
    chreTimerCancel(mSyncTimerHandle);
    mSyncTimerHandle = CHRE_TIMER_INVALID;

    chre_rpc_GeneralSyncMessage generalSyncMessage;
    generalSyncMessage.status = result->success;
    sendFinishAndCloseWriter(mWriter, generalSyncMessage);
    TLOGD("Active BLE sync function: status: %s",
          generalSyncMessage.status ? "true" : "false");
  }
}

void ChreApiTestService::handleBleRssiReadEvent(
    const chreBleReadRssiEvent *event) {
  if (event == nullptr || !mRssiWriter.has_value()) {
    return;
  }
  chreTimerCancel(mSyncTimerHandle);
  mSyncTimerHandle = CHRE_TIMER_INVALID;

  chre_rpc_ChreBleReadRssiEvent rssiEvent;
  rssiEvent.connectionHandle = event->connectionHandle;
  rssiEvent.rssi = event->rssi;
  rssiEvent.status = true;
  sendFinishAndCloseWriter(mRssiWriter, rssiEvent);
  TLOGD("CHRE BLE Read RSSI result: connectionHandle= %" PRIu16 ", rssi=%d",
        event->connectionHandle, event->rssi);
}

void ChreApiTestService::fillChreWifiScanResult(
    chre_rpc_ChreWifiScanResult &protoResult,
    const chreWifiScanResult &result) {
  // SSID
  size_t ssidLen = MIN(result.ssidLen, CHRE_WIFI_SSID_MAX_LEN);
  std::memcpy(protoResult.ssid, result.ssid, ssidLen);
  protoResult.ssid[ssidLen] = '\0';  // Null terminate

  // BSSID
  std::memcpy(protoResult.bssid.bytes, result.bssid, CHRE_WIFI_BSSID_LEN);
  protoResult.bssid.size = CHRE_WIFI_BSSID_LEN;

  protoResult.venueGroup = result.venueGroup;
  protoResult.venueType = result.venueType;
  protoResult.rssi = result.rssi;
  protoResult.band = result.band;
  protoResult.primaryChannel = result.primaryChannel;
  protoResult.centerFreqPrimary = result.centerFreqPrimary;
  protoResult.centerFreqSecondary = result.centerFreqSecondary;
  protoResult.channelWidth = result.channelWidth;
  protoResult.securityMode = result.securityMode;
  protoResult.flags = result.flags;
  protoResult.ageMs = result.ageMs;
  protoResult.capabilityInfo = result.capabilityInfo;
  protoResult.radioChain = result.radioChain;
  protoResult.rssiChain0 = result.rssiChain0;
  protoResult.rssiChain1 = result.rssiChain1;
}

chre_rpc_ChreWifiScanEvent &ChreApiTestService::initChreWifiScanEventMessage(
    const chreWifiScanEvent *event) {
  std::memset(&mGeneralEventsMessage, 0, sizeof(mGeneralEventsMessage));
  mGeneralEventsMessage.status = true;
  mGeneralEventsMessage.which_data =
      chre_rpc_GeneralEventsMessage_chreWifiScanEvent_tag;

  auto &protoEvent = mGeneralEventsMessage.data.chreWifiScanEvent;
  protoEvent.totalNumResults = event->resultTotal;
  protoEvent.eventIndex = event->eventIndex;
  protoEvent.version = event->version;
  protoEvent.scanType = event->scanType;
  protoEvent.ssidSetSize = event->ssidSetSize;
  protoEvent.scannedFreqListLen = event->scannedFreqListLen;
  protoEvent.referenceTime = event->referenceTime;
  protoEvent.radioChainPref = event->radioChainPref;

  uint32_t numFreqs =
      MIN(static_cast<uint32_t>(CHRE_WIFI_FREQUENCY_LIST_MAX_LEN),
          static_cast<uint32_t>(event->scannedFreqListLen));
  protoEvent.scannedFreqList_count = static_cast<pb_size_t>(numFreqs);
  for (uint32_t i = 0; i < numFreqs; ++i) {
    protoEvent.scannedFreqList[i] = event->scannedFreqList[i];
  }
  return protoEvent;
}

bool ChreApiTestService::handleChreWifiScanEvent(
    const chreWifiScanEvent *event) {
  TLOGI("Handle chreWifiScanEvent result %" PRIu8 "/%" PRIu8,
        event->resultCount, event->resultTotal);
  uint32_t totalResults = event->resultCount;
  uint32_t resultsRemaining = totalResults;
  uint32_t resultIdx = 0;

  if (totalResults == 0) {
    auto &protoEvent = initChreWifiScanEventMessage(event);
    protoEvent.results_count = 0;
    sendPartialGeneralEventToHost(mGeneralEventsMessage);
  } else {
    while (resultsRemaining > 0) {
      auto &protoEvent = initChreWifiScanEventMessage(event);

      uint32_t numResultsToSend =
          MIN(kChreWifiScanResultMaxCount, resultsRemaining);
      protoEvent.results_count = static_cast<pb_size_t>(numResultsToSend);

      for (uint32_t i = 0; i < numResultsToSend; ++i) {
        fillChreWifiScanResult(protoEvent.results[i],
                               event->results[resultIdx++]);
      }

      sendPartialGeneralEventToHost(mGeneralEventsMessage);
      resultsRemaining -= numResultsToSend;
    }
  }

  return closePartialGeneralEventToHost();
}

bool ChreApiTestService::handleChreAudioDataEvent(
    const chreAudioDataEvent *data) {
  // send the metadata
  std::memset(&mGeneralEventsMessage, 0, sizeof(mGeneralEventsMessage));
  mGeneralEventsMessage.data.chreAudioDataMetadata.version = data->version;
  mGeneralEventsMessage.data.chreAudioDataMetadata.reserved =
      0;  // Must be set to 0 always
  mGeneralEventsMessage.data.chreAudioDataMetadata.handle = data->handle;
  mGeneralEventsMessage.data.chreAudioDataMetadata.timestamp = data->timestamp;
  mGeneralEventsMessage.data.chreAudioDataMetadata.sampleRate =
      data->sampleRate;
  mGeneralEventsMessage.data.chreAudioDataMetadata.sampleCount =
      data->sampleCount;
  mGeneralEventsMessage.data.chreAudioDataMetadata.format = data->format;
  mGeneralEventsMessage.status = true;
  mGeneralEventsMessage.which_data =
      chre_rpc_GeneralEventsMessage_chreAudioDataMetadata_tag;
  sendPartialGeneralEventToHost(mGeneralEventsMessage);

  // send the samples
  std::memset(&mGeneralEventsMessage, 0, sizeof(mGeneralEventsMessage));
  mGeneralEventsMessage.status = false;

  uint32_t totalSamples = data->sampleCount;
  uint32_t maxSamplesPerMessage =
      data->format == CHRE_AUDIO_DATA_FORMAT_16_BIT_SIGNED_PCM
          ? kChreAudioDataEventMaxSampleBufferSize / 2
          : kChreAudioDataEventMaxSampleBufferSize;
  uint32_t samplesRemainingAfterSend = totalSamples > maxSamplesPerMessage
                                           ? totalSamples - maxSamplesPerMessage
                                           : 0;

  uint32_t numSamplesToSend = MIN(maxSamplesPerMessage, totalSamples);
  uint32_t sampleIdx = 0;
  for (int id = 0; numSamplesToSend > 0; id++) {
    mGeneralEventsMessage.data.chreAudioDataSamples.id =
        static_cast<uint32_t>(id);

    // assign data
    if (data->format == CHRE_AUDIO_DATA_FORMAT_8_BIT_U_LAW) {
      mGeneralEventsMessage.data.chreAudioDataSamples.samples.size =
          static_cast<pb_size_t>(numSamplesToSend);
      std::memcpy(mGeneralEventsMessage.data.chreAudioDataSamples.samples.bytes,
                  &data->samplesULaw8[sampleIdx], numSamplesToSend);

      mGeneralEventsMessage.status = true;
      mGeneralEventsMessage.which_data =
          chre_rpc_GeneralEventsMessage_chreAudioDataSamples_tag;
    } else if (data->format == CHRE_AUDIO_DATA_FORMAT_16_BIT_SIGNED_PCM) {
      // send double the bytes since each sample is 2B
      mGeneralEventsMessage.data.chreAudioDataSamples.samples.size =
          static_cast<pb_size_t>(numSamplesToSend * 2);
      std::memcpy(mGeneralEventsMessage.data.chreAudioDataSamples.samples.bytes,
                  &data->samplesS16[sampleIdx], numSamplesToSend * 2);

      mGeneralEventsMessage.status = true;
      mGeneralEventsMessage.which_data =
          chre_rpc_GeneralEventsMessage_chreAudioDataSamples_tag;
    } else {
      TLOGE("Chre audio data event: format %" PRIu8 " unknown", data->format);
      return false;
    }

    sendPartialGeneralEventToHost(mGeneralEventsMessage);

    sampleIdx += numSamplesToSend;
    if (samplesRemainingAfterSend > maxSamplesPerMessage) {
      numSamplesToSend = maxSamplesPerMessage;
      samplesRemainingAfterSend =
          samplesRemainingAfterSend - maxSamplesPerMessage;
    } else {
      numSamplesToSend = samplesRemainingAfterSend;
      samplesRemainingAfterSend = 0;
    }
  }
  closePartialGeneralEventToHost();
  return true;
}

bool ChreApiTestService::sendGeneralEventToHost(
    const chre_rpc_GeneralEventsMessage &message) {
  sendPartialGeneralEventToHost(message);
  return closePartialGeneralEventToHost();
}

void ChreApiTestService::sendPartialGeneralEventToHost(
    const chre_rpc_GeneralEventsMessage &message) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  pw::Status status = mEventWriter->Write(message);
  CHRE_ASSERT(status.ok());
}

bool ChreApiTestService::closePartialGeneralEventToHost() {
  ++mEventSentCount;

  if (mEventSentCount == mEventExpectedCount) {
    chreTimerCancel(mEventTimerHandle);
    mEventTimerHandle = CHRE_TIMER_INVALID;
    finishAndCloseWriter(mEventWriter);
    TLOGD("GatherEvents: Finish");
    return false;
  }
  return true;
}

void ChreApiTestService::handleGatheringEvent(uint16_t eventType,
                                              const void *eventData) {
  if (!mEventWriter.has_value()) {
    return;
  }

  bool matchedEvent = false;
  for (uint32_t i = 0; i < mEventTypeCount; ++i) {
    if (mEventTypes[i] == eventType) {
      matchedEvent = true;
      break;
    }
  }
  if (!matchedEvent) {
    TLOGD("GatherEvents: Received event with type: %" PRIu16
          " that did not match any gathered events",
          eventType);
    return;
  }

  TLOGD("Gather events Received matching event with type: %" PRIu16, eventType);

  bool messageSent = false;
  std::memset(&mGeneralEventsMessage, 0, sizeof(mGeneralEventsMessage));
  mGeneralEventsMessage.status = false;
  switch (eventType) {
    case CHRE_EVENT_SENSOR_ACCELEROMETER_DATA: {
      mGeneralEventsMessage.status = true;
      mGeneralEventsMessage.which_data =
          chre_rpc_GeneralEventsMessage_chreSensorThreeAxisData_tag;

      const auto *data =
          static_cast<const struct chreSensorThreeAxisData *>(eventData);
      mGeneralEventsMessage.data.chreSensorThreeAxisData.header.baseTimestamp =
          data->header.baseTimestamp;
      mGeneralEventsMessage.data.chreSensorThreeAxisData.header.sensorHandle =
          data->header.sensorHandle;
      mGeneralEventsMessage.data.chreSensorThreeAxisData.header.readingCount =
          data->header.readingCount;
      mGeneralEventsMessage.data.chreSensorThreeAxisData.header.accuracy =
          data->header.accuracy;
      mGeneralEventsMessage.data.chreSensorThreeAxisData.header.reserved =
          data->header.reserved;

      uint32_t numReadings =
          MIN(data->header.readingCount, kThreeAxisDataReadingsMaxCount);
      mGeneralEventsMessage.data.chreSensorThreeAxisData.readings_count =
          static_cast<pb_size_t>(numReadings);
      for (uint32_t i = 0; i < numReadings; ++i) {
        mGeneralEventsMessage.data.chreSensorThreeAxisData.readings[i]
            .timestampDelta = data->readings[i].timestampDelta;
        mGeneralEventsMessage.data.chreSensorThreeAxisData.readings[i].x =
            data->readings[i].x;
        mGeneralEventsMessage.data.chreSensorThreeAxisData.readings[i].y =
            data->readings[i].y;
        mGeneralEventsMessage.data.chreSensorThreeAxisData.readings[i].z =
            data->readings[i].z;
      }
      break;
    }
    case CHRE_EVENT_SENSOR_SAMPLING_CHANGE: {
      const auto *data =
          static_cast<const struct chreSensorSamplingStatusEvent *>(eventData);
      mGeneralEventsMessage.data.chreSensorSamplingStatusEvent.sensorHandle =
          data->sensorHandle;
      mGeneralEventsMessage.data.chreSensorSamplingStatusEvent.status.interval =
          data->status.interval;
      mGeneralEventsMessage.data.chreSensorSamplingStatusEvent.status.latency =
          data->status.latency;
      mGeneralEventsMessage.data.chreSensorSamplingStatusEvent.status.enabled =
          data->status.enabled;

      mGeneralEventsMessage.status = true;
      mGeneralEventsMessage.which_data =
          chre_rpc_GeneralEventsMessage_chreSensorSamplingStatusEvent_tag;
      break;
    }
    case CHRE_EVENT_HOST_ENDPOINT_NOTIFICATION: {
      const auto *data =
          static_cast<const struct chreHostEndpointNotification *>(eventData);
      mGeneralEventsMessage.data.chreHostEndpointNotification.hostEndpointId =
          data->hostEndpointId;
      mGeneralEventsMessage.data.chreHostEndpointNotification.notificationType =
          data->notificationType;

      mGeneralEventsMessage.status = true;
      mGeneralEventsMessage.which_data =
          chre_rpc_GeneralEventsMessage_chreHostEndpointNotification_tag;
      break;
    }
    case CHRE_EVENT_BLE_ADVERTISEMENT: {
      const auto *data =
          static_cast<const struct chreBleAdvertisementEvent *>(eventData);
      mGeneralEventsMessage.data.chreBleAdvertisementEvent.reserved =
          data->reserved;

      uint32_t numReports =
          MIN(kChreBleAdvertisementReportMaxCount, data->numReports);
      mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports_count =
          static_cast<pb_size_t>(numReports);
      for (uint32_t i = 0; i < numReports; ++i) {
        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .timestamp = data->reports[i].timestamp;
        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .eventTypeAndDataStatus = data->reports[i].eventTypeAndDataStatus;
        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .addressType = data->reports[i].addressType;

        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .address.size = CHRE_BLE_ADDRESS_LEN;
        std::memcpy(
            mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
                .address.bytes,
            data->reports[i].address, CHRE_BLE_ADDRESS_LEN);

        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .primaryPhy = data->reports[i].primaryPhy;
        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .secondaryPhy = data->reports[i].secondaryPhy;
        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .advertisingSid = data->reports[i].advertisingSid;
        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .txPower = data->reports[i].txPower;
        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .periodicAdvertisingInterval =
            data->reports[i].periodicAdvertisingInterval;
        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i].rssi =
            data->reports[i].rssi;
        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .directAddressType = data->reports[i].directAddressType;

        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .directAddress.size = CHRE_BLE_ADDRESS_LEN;
        std::memcpy(
            mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
                .directAddress.bytes,
            data->reports[i].directAddress, CHRE_BLE_ADDRESS_LEN);

        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .data.size = data->reports[i].dataLength;
        std::memcpy(
            mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
                .data.bytes,
            data->reports[i].data, data->reports[i].dataLength);

        mGeneralEventsMessage.data.chreBleAdvertisementEvent.reports[i]
            .reserved = data->reports[i].reserved;
      }

      mGeneralEventsMessage.status = true;
      mGeneralEventsMessage.which_data =
          chre_rpc_GeneralEventsMessage_chreBleAdvertisementEvent_tag;
      break;
    }
    case CHRE_EVENT_AUDIO_SAMPLING_CHANGE: {
      const auto *data =
          static_cast<const struct chreAudioSourceStatusEvent *>(eventData);
      mGeneralEventsMessage.data.chreAudioSourceStatusEvent.handle =
          data->handle;
      mGeneralEventsMessage.data.chreAudioSourceStatusEvent.status.enabled =
          data->status.enabled;
      mGeneralEventsMessage.data.chreAudioSourceStatusEvent.status.suspended =
          data->status.suspended;

      mGeneralEventsMessage.status = true;
      mGeneralEventsMessage.which_data =
          chre_rpc_GeneralEventsMessage_chreAudioSourceStatusEvent_tag;
      break;
    }
    case CHRE_EVENT_AUDIO_DATA: {
      const auto *data =
          static_cast<const struct chreAudioDataEvent *>(eventData);
      messageSent = handleChreAudioDataEvent(data);
      break;
    }
    case CHRE_EVENT_WIFI_SCAN_RESULT: {
      const auto *data =
          static_cast<const struct chreWifiScanEvent *>(eventData);
      messageSent = handleChreWifiScanEvent(data);
      break;
    }
    case CHRE_EVENT_WIFI_ASYNC_RESULT: {
      const auto *data = static_cast<const struct chreAsyncResult *>(eventData);
      messageSent = handleChreAsyncResult(data);
      break;
    }
    case CHRE_EVENT_MESSAGE_FROM_HOST: {
      TLOGD(
          "GatherEvents: Received CHRE_EVENT_MESSAGE_FROM_HOST, no message "
          "sent");
      break;
    }
    default: {
      TLOGE("GatherEvents: event type: %" PRIu16 " not implemented", eventType);
    }
  }

  // If we already sent the message, we have nothing else to send.
  if (messageSent) {
    return;
  }

  if (!mGeneralEventsMessage.status) {
    TLOGW(
        "GatherEvents: unable to create message for event with type: %" PRIu16,
        eventType);
    return;
  }

  sendGeneralEventToHost(mGeneralEventsMessage);
}

bool ChreApiTestService::handleChreAsyncResult(const chreAsyncResult *event) {
  std::memset(&mGeneralEventsMessage, 0, sizeof(mGeneralEventsMessage));
  mGeneralEventsMessage.status = true;
  mGeneralEventsMessage.which_data =
      chre_rpc_GeneralEventsMessage_chreAsyncResult_tag;
  mGeneralEventsMessage.data.chreAsyncResult.requestType = event->requestType;
  mGeneralEventsMessage.data.chreAsyncResult.success = event->success;
  mGeneralEventsMessage.data.chreAsyncResult.errorCode = event->errorCode;
  mGeneralEventsMessage.data.chreAsyncResult.reserved = event->reserved;
  mGeneralEventsMessage.data.chreAsyncResult.cookie =
      reinterpret_cast<uintptr_t>(event->cookie);
  return sendGeneralEventToHost(mGeneralEventsMessage);
}

void ChreApiTestService::handleTimerEvent(const void *cookie) {
  if (cookie == &mSyncTimerHandle) {
    if (mWriter.has_value()) {
      sendFailureAndFinishCloseWriter(mWriter);
      TLOGD("Active sync function: status: false (timeout)");
    } else if (mRssiWriter.has_value()) {
      sendFailureAndFinishCloseWriter(mRssiWriter);
      TLOGD("RSSI sync function: status = false (timeout)");
    } else if (mSocketOpenedWriter.has_value()) {
      sendFailureAndFinishCloseWriter(mSocketOpenedWriter);
      TLOGD("Socket opened sync function: status = false (timeout)");
    } else if (mSocketReceiveWriter.has_value()) {
      sendFailureAndFinishCloseWriter(mSocketReceiveWriter);
      TLOGD("Socket receive sync function: status = false (timeout)");
    } else if (mSocketClosedWriter.has_value()) {
      sendFailureAndFinishCloseWriter(mSocketClosedWriter);
      TLOGD("Socket closed sync function: status = false (timeout)");
    }
    mSyncTimerHandle = CHRE_TIMER_INVALID;
  } else if (cookie == &mEventTimerHandle) {
    if (mEventWriter.has_value()) {
      finishAndCloseWriter(mEventWriter);
      TLOGD("Timeout for event collection");
    }
    mEventTimerHandle = CHRE_TIMER_INVALID;
  }
}

template <typename T>
void ChreApiTestService::startRpcSyncTimer(
    Optional<ChreApiTestService::ServerWriter<T>> &writer) {
  CHRE_ASSERT(mSyncTimerHandle == CHRE_TIMER_INVALID);
  mSyncTimerHandle = chreTimerSet(
      kSyncFunctionTimeout, &mSyncTimerHandle /* cookie */, true /* oneShot */);
  if (mSyncTimerHandle == CHRE_TIMER_INVALID) {
    TLOGE("Cannot set the sync timer for RPC request");
    sendFailureAndFinishCloseWriter(writer);
  }
}

void ChreApiTestService::handleBleSocketConnectionEvent(
    const chreBleSocketConnectionEvent *data) {
  mSocketTracker = SocketTracker{
      .socketInfo = chre_rpc_ChreBleSocketConnectionEvent{},
      .connected = true,
  };
  mSocketTracker->socketInfo.status = true;
  mSocketTracker->socketInfo.socketId = data->socketId;
  if (data->socketName != nullptr) {
    mSocketTracker->socketInfo.socketName.size =
        MIN(100, sizeof(data->socketName));
    std::memcpy(mSocketTracker->socketInfo.socketName.bytes, data->socketName,
                mSocketTracker->socketInfo.socketName.size);
  } else {
    mSocketTracker->socketInfo.socketName.size = 0;
  }
  mSocketTracker->socketInfo.maxTxPacketLength = data->maxTxPacketLength;
  mSocketTracker->socketInfo.maxRxPacketLength = data->maxRxPacketLength;

  TLOGI("Accepting socketId: %" PRIu64, mSocketTracker->socketInfo.socketId);
  chreBleSocketAccept(mSocketTracker->socketInfo.socketId);
  if (mSocketOpenedWriter.has_value()) {
    chreTimerCancel(mSyncTimerHandle);
    mSyncTimerHandle = CHRE_TIMER_INVALID;

    chre_rpc_ChreBleSocketConnectionEvent message = mSocketTracker->socketInfo;
    sendFinishAndCloseWriter(mSocketOpenedWriter, message);
  }
}

void ChreApiTestService::handleBleSocketPacketEvent(
    const chreBleSocketPacketEvent *event) {
  if (!mSocketTracker.has_value()) {
    TLOGE(
        "Received socket packet event for untracked socket with "
        "socketId: %" PRIu64,
        event->socketId);
    return;
  }
  if (event->socketId != mSocketTracker->socketInfo.socketId) {
    TLOGE("Received socket packet for socketId: %" PRIu64
          ", expecting socketId: %" PRIu64,
          event->socketId, mSocketTracker->socketInfo.socketId);
    return;
  }
  TLOGD("Received socket packet for socketId %" PRIu64, event->socketId);

  mSocketReceivePacket = chre_rpc_ChreBleSocketPacketEvent{
      .status = true,
      .packet = chre_rpc_ChreBleSocketPacket{},
  };
  mSocketReceivePacket->packet.socketId = event->socketId;
  if (event->length > kMaxSocketDataLength) {
    LOGW("Received BLE socket packet length (%" PRIu16
         ") exceeds max buffer (%zu), truncating data",
         event->length, kMaxSocketDataLength);
  }
  mSocketReceivePacket->packet.data.size =
      MIN(event->length, kMaxSocketDataLength);
  std::memcpy(mSocketReceivePacket->packet.data.bytes, event->data,
              mSocketReceivePacket->packet.data.size);

  if (mSocketReceiveWriter.has_value()) {
    chreTimerCancel(mSyncTimerHandle);
    mSyncTimerHandle = CHRE_TIMER_INVALID;

    sendFinishAndCloseWriter(mSocketReceiveWriter,
                             mSocketReceivePacket.value());
    mSocketReceivePacket.reset();
  }
}

void ChreApiTestService::handleBleSocketDisconnectionEvent(
    const chreBleSocketDisconnectionEvent *data) {
  if (!mSocketTracker.has_value()) {
    TLOGE(
        "Received socket disconnection event for untracked socket with "
        "socketId: %" PRIu64,
        data->socketId);
    return;
  }
  if (mSocketTracker->socketInfo.socketId != data->socketId) {
    TLOGE("Received socket disconnection event for socketId: %" PRIu64
          ", expecting socketId: %" PRIu64,
          data->socketId, mSocketTracker->socketInfo.socketId);
    return;
  }
  TLOGD("Received socket disconnection event for socketId: %" PRIu64,
        data->socketId);
  mSocketTracker->connected = false;
  if (mSocketClosedWriter.has_value()) {
    chreTimerCancel(mSyncTimerHandle);
    mSyncTimerHandle = CHRE_TIMER_INVALID;

    sendFinishAndCloseWriter(mSocketClosedWriter,
                             getSocketDisconnectionEvent(data->socketId));
    mSocketTracker.reset();
  }
}

// Start ChreApiTestManager functions

bool ChreApiTestManager::start() {
  chre::RpcServer::Service service = {.service = mChreApiTestService,
                                      .id = 0x61002d392de8430a,
                                      .version = 0x01000000};
  if (!mServer.registerServices(1, &service)) {
    TLOGE("Error while registering the service");
    return false;
  }

  return true;
}

void ChreApiTestService::end() {
  if (mEventTimerHandle != CHRE_TIMER_INVALID) {
    chreTimerCancel(mEventTimerHandle);
    mEventTimerHandle = CHRE_TIMER_INVALID;
  }

  if (mSyncTimerHandle != CHRE_TIMER_INVALID) {
    chreTimerCancel(mSyncTimerHandle);
    mSyncTimerHandle = CHRE_TIMER_INVALID;
  }

  if (mEventWriter.has_value()) {
    finishAndCloseWriter(mEventWriter);
  }

  if (mWriter.has_value()) {
    finishAndCloseWriter(mWriter);
  }

  if (mRssiWriter.has_value()) {
    finishAndCloseWriter(mRssiWriter);
  }

  if (mSocketOpenedWriter.has_value()) {
    finishAndCloseWriter(mSocketOpenedWriter);
  }

  if (mSocketReceiveWriter.has_value()) {
    finishAndCloseWriter(mSocketReceiveWriter);
  }

  if (mSocketClosedWriter.has_value()) {
    finishAndCloseWriter(mSocketClosedWriter);
  }

  mSocketTracker.reset();
  mSocketSendPacket.reset();
  mSocketReceivePacket.reset();
  mReceivedSocketDisconnect = false;
  mEventTypeCount = 0;
  mEventExpectedCount = 0;
  mEventSentCount = 0;
}

void ChreApiTestManager::end() {
  mChreApiTestService.end();
  mServer.close();
}

void ChreApiTestManager::handleEvent(uint32_t senderInstanceId,
                                     uint16_t eventType,
                                     const void *eventData) {
  if (!mServer.handleEvent(senderInstanceId, eventType, eventData)) {
    TLOGE("An RPC error occurred");
  }

  mChreApiTestService.handleGatheringEvent(eventType, eventData);

  switch (eventType) {
    case CHRE_EVENT_BLE_ASYNC_RESULT:
      mChreApiTestService.handleBleAsyncResult(
          static_cast<const chreAsyncResult *>(eventData));
      break;
    case CHRE_EVENT_BLE_RSSI_READ:
      mChreApiTestService.handleBleRssiReadEvent(
          static_cast<const chreBleReadRssiEvent *>(eventData));
      break;
    case CHRE_EVENT_TIMER:
      mChreApiTestService.handleTimerEvent(eventData);
      break;
    case CHRE_EVENT_BLE_SOCKET_CONNECTION:
      mChreApiTestService.handleBleSocketConnectionEvent(
          static_cast<const chreBleSocketConnectionEvent *>(eventData));
      break;
    case CHRE_EVENT_BLE_SOCKET_PACKET:
      mChreApiTestService.handleBleSocketPacketEvent(
          static_cast<const chreBleSocketPacketEvent *>(eventData));
      break;
    case CHRE_EVENT_BLE_SOCKET_DISCONNECTION:
      mChreApiTestService.handleBleSocketDisconnectionEvent(
          static_cast<const chreBleSocketDisconnectionEvent *>(eventData));
      break;
    default: {
      // ignore
    }
  }
}

void ChreApiTestManager::setPermissionForNextMessage(uint32_t permission) {
  mServer.setPermissionForNextMessage(permission);
}

// End ChreApiTestManager functions
