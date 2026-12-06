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

#ifndef CHRE_API_TEST_MANAGER_H_
#define CHRE_API_TEST_MANAGER_H_

#include <cinttypes>
#include <cstdint>

#include "chre/re.h"
#include "chre/util/dynamic_vector.h"
#include "chre/util/pigweed/rpc_server.h"
#include "chre/util/singleton.h"
#include "chre_api/chre.h"
#include "chre_api_test.rpc.pb.h"

using ::chre::Optional;

class ChreApiTestManager;

/**
 * Contains signature-generated RPC functions for the ChreApiTest service.
 */
class ChreApiTestService final
    : public chre::rpc::pw_rpc::nanopb::ChreApiTestService::Service<
          ChreApiTestService> {
 public:
  explicit ChreApiTestService(ChreApiTestManager &manager)
      : mManager(manager) {}
  /**
   * Returns the BLE capabilities.
   */
  pw::Status ChreBleGetCapabilities(const google_protobuf_Empty &request,
                                    chre_rpc_Capabilities &response);

  /**
   * Returns the BLE filter capabilities.
   */
  pw::Status ChreBleGetFilterCapabilities(const google_protobuf_Empty &request,
                                          chre_rpc_Capabilities &response);

  /**
   * Returns the WiFi capabilities.
   */
  pw::Status ChreWifiGetCapabilities(const google_protobuf_Empty &request,
                                     chre_rpc_Capabilities &response);

  /**
   * Returns the GNSS capabilities.
   */
  pw::Status ChreGnssGetCapabilities(const google_protobuf_Empty &request,
                                     chre_rpc_Capabilities &response);

  /**
   * Configures WiFi scan monitoring.
   */
  pw::Status ChreWifiConfigureScanMonitorAsync(
      const chre_rpc_ChreWifiConfigureScanMonitorAsyncInput &request,
      chre_rpc_Status &response);

  /**
   * Triggers an active WiFi scan.
   */
  pw::Status ChreWifiRequestScanAsync(
      const chre_rpc_ChreWifiRequestScanAsyncInput &request,
      chre_rpc_Status &response);

  /**
   * Returns the WWAN capabilities.
   */
  pw::Status ChreWwanGetCapabilities(const google_protobuf_Empty &request,
                                     chre_rpc_Capabilities &response);

  /**
   * Returns the Sensor capabilities.
   */
  pw::Status ChreSensorGetCapabilities(const google_protobuf_Empty &request,
                                       chre_rpc_Capabilities &response);

  /**
   * Finds the default sensor and returns the handle in the output.
   */
  pw::Status ChreSensorFindDefault(
      const chre_rpc_ChreSensorFindDefaultInput &request,
      chre_rpc_ChreSensorFindDefaultOutput &response);

  /**
   * Gets the sensor information.
   */
  pw::Status ChreGetSensorInfo(const chre_rpc_ChreHandleInput &request,
                               chre_rpc_ChreGetSensorInfoOutput &response);

  /**
   * Gets the sensor sampling status for a given sensor.
   */
  pw::Status ChreGetSensorSamplingStatus(
      const chre_rpc_ChreHandleInput &request,
      chre_rpc_ChreGetSensorSamplingStatusOutput &response);

  /**
   * Configures a given sensor.
   */
  pw::Status ChreSensorConfigure(
      const chre_rpc_ChreSensorConfigureInput &request,
      chre_rpc_Status &response);

  /**
   * Configures the mode for a sensor.
   */
  pw::Status ChreSensorConfigureModeOnly(
      const chre_rpc_ChreSensorConfigureModeOnlyInput &request,
      chre_rpc_Status &response);

  /**
   * Gets the audio source information.
   */
  pw::Status ChreAudioGetSource(const chre_rpc_ChreHandleInput &request,
                                chre_rpc_ChreAudioGetSourceOutput &response);

  /**
   * Configures delivery of audio data to the current nanoapp.
   */
  pw::Status ChreAudioConfigureSource(
      const chre_rpc_ChreAudioConfigureSourceInput &request,
      chre_rpc_Status &response);

  /**
   * Gets the current chreAudioSourceStatus struct for a given audio handle.
   */
  pw::Status ChreAudioGetStatus(const chre_rpc_ChreHandleInput &request,
                                chre_rpc_ChreAudioGetStatusOutput &response);

  /**
   * Configures host endpoint notification.
   */
  pw::Status ChreConfigureHostEndpointNotifications(
      const chre_rpc_ChreConfigureHostEndpointNotificationsInput &request,
      chre_rpc_Status &response);

  /**
   * Gets the host endpoint info for a given host endpoint id.
   */
  pw::Status ChreGetHostEndpointInfo(
      const chre_rpc_ChreGetHostEndpointInfoInput &request,
      chre_rpc_ChreGetHostEndpointInfoOutput &response);

  /**
   * Sends a packet to the socket and gets the send status.
   */
  pw::Status ChreBleSocketSend(const chre_rpc_ChreBleSocketPacket &request,
                               chre_rpc_ChreBleSocketSendStatus &response);

  /**
   * Starts a BLE scan synchronously. Waits for the
   * CHRE_EVENT_BLE_ASYNC_RESULT event.
   */
  void ChreBleStartScanSync(const chre_rpc_ChreBleStartScanAsyncInput &request,
                            ServerWriter<chre_rpc_GeneralSyncMessage> &writer);

  /**
   * Starts a BLE scan synchronously using the v1.9 APIs. Waits for the
   * CHRE_EVENT_BLE_ASYNC_RESULT event.
   */
  void ChreBleStartScanSyncV1_9(
      const chre_rpc_ChreBleStartScanAsyncInputV1_9 &request,
      ServerWriter<chre_rpc_GeneralSyncMessage> &writer);

  /**
   * Stops a BLE scan synchronously. Waits for the CHRE_EVENT_BLE_ASYNC_RESULT
   * event.
   */
  void ChreBleStopScanSync(const google_protobuf_Empty &request,
                           ServerWriter<chre_rpc_GeneralSyncMessage> &writer);

  /**
   * Stops a BLE scan synchronously using the v1.9 APIs. Waits for the
   * CHRE_EVENT_BLE_ASYNC_RESULT event.
   */
  void ChreBleStopScanSyncV1_9(
      const google_protobuf_Empty &request,
      ServerWriter<chre_rpc_GeneralSyncMessage> &writer);

  /**
   * Starts to read the RSSI
   */
  void ChreBleReadRssiSync(const chre_rpc_ChreBleReadRssiRequest &request,
                           ServerWriter<chre_rpc_ChreBleReadRssiEvent> &writer);

  /**
   * Waits for the CHRE_EVENT_BLE_SOCKET_CONNECTION event.
   */
  void ChreBleSocketOpenedSync(
      const google_protobuf_Empty &request,
      ServerWriter<chre_rpc_ChreBleSocketConnectionEvent> &writer);

  /**
   * Waits for the CHRE_EVENT_BLE_SOCKET_PACKET event.
   */
  void ChreBleSocketReceiveSync(
      const google_protobuf_Empty &request,
      ServerWriter<chre_rpc_ChreBleSocketPacketEvent> &writer);

  /**
   * Waits for the CHRE_EVENT_BLE_SOCKET_DISCONNECTION event.
   */
  void ChreBleSocketClosedSync(
      const google_protobuf_Empty &request,
      ServerWriter<chre_rpc_ChreBleSocketDisconnectionEvent> &writer);

  /**
   * Gathers events that match the input filter before the timeout in ns or
   * the max event count.
   */
  void GatherEvents(const chre_rpc_GatherEventsInput &request,
                    ServerWriter<chre_rpc_GeneralEventsMessage> &writer);

  /**
   * Handles a BLE event from CHRE.
   *
   * @param result              the event result.
   */
  void handleBleAsyncResult(const chreAsyncResult *result);

  /**
   * Handles a BLE event from CHRE.
   *
   * @param event              the event result.
   */
  void handleBleRssiReadEvent(const chreBleReadRssiEvent *event);

  /**
   * Gathers the event if there is an existing event writer.
   *
   * @param eventType           the event type.
   * @param eventData           the event data.
   */
  void handleGatheringEvent(uint16_t eventType, const void *eventData);

  /**
   * Handles a timer event from CHRE.
   *
   * @param cookie              the cookie from the event.
   */
  void handleTimerEvent(const void *cookie);

  /**
   * Handles host endpoint notification event from CHRE.
   *
   * @param data                the data from event.
   */
  void handleHostEndpointNotificationEvent(
      const chreHostEndpointNotification *data);

  /**
   * Cleans up all pending writers and timers as part of nanoappEnd.
   */
  void end();

  /**
   * Handles BLE socket connection event from CHRE.
   *
   * @param data                the data from the event.
   */
  void handleBleSocketConnectionEvent(const chreBleSocketConnectionEvent *data);

  /**
   * Handles BLE socket packet event from CHRE.
   *
   * @param data                the data from the event.
   */
  void handleBleSocketPacketEvent(const chreBleSocketPacketEvent *data);

  /**
   * Handles BLE socket disconnection event from CHRE.
   *
   * @param data                the data from the event.
   */
  void handleBleSocketDisconnectionEvent(
      const chreBleSocketDisconnectionEvent *data);

 private:
  template <typename T>
  void finishAndCloseWriter(
      Optional<ChreApiTestService::ServerWriter<T>> &writer);

  template <typename T>
  void sendFinishAndCloseWriter(
      Optional<ChreApiTestService::ServerWriter<T>> &writer, const T &message);

  template <typename T>
  void sendFailureAndFinishCloseWriter(
      Optional<ChreApiTestService::ServerWriter<T>> &writer);

  /**
   * Sets the synchronous timer for the active sync message. Sends a failure
   * message and closes the writer if unsuccessful.
   *
   * @param writer Writer to close if operation is unsuccessful.
   */
  template <typename T>
  void startRpcSyncTimer(Optional<ChreApiTestService::ServerWriter<T>> &writer);

  /**
   * The following functions validate the RPC input: request, calls the
   * underlying function, and sets the return value in response.
   *
   * @param request              the request.
   * @param response             the response.
   * @return                     true if the input was validated correctly;
   *                             false otherwise.
   */
  bool validateInputAndCallChreBleGetCapabilities(
      const google_protobuf_Empty &request, chre_rpc_Capabilities &response);

  bool validateInputAndCallChreBleGetFilterCapabilities(
      const google_protobuf_Empty &request, chre_rpc_Capabilities &response);

  bool validateInputAndCallChreWifiGetCapabilities(
      const google_protobuf_Empty &request, chre_rpc_Capabilities &response);

  bool validateInputAndCallChreGnssGetCapabilities(
      const google_protobuf_Empty &request, chre_rpc_Capabilities &response);

  bool validateInputAndCallChreWifiConfigureScanMonitorAsync(
      const chre_rpc_ChreWifiConfigureScanMonitorAsyncInput &request,
      chre_rpc_Status &response);

  bool validateInputAndCallChreWifiRequestScanAsync(
      const chre_rpc_ChreWifiRequestScanAsyncInput &request,
      chre_rpc_Status &response);

  bool validateInputAndCallChreWwanGetCapabilities(
      const google_protobuf_Empty &request, chre_rpc_Capabilities &response);

  bool validateInputAndCallChreSensorGetCapabilities(
      const google_protobuf_Empty &request, chre_rpc_Capabilities &response);

  bool validateInputAndCallChreBleStartScanAsync(
      const chre_rpc_ChreBleStartScanAsyncInput &request,
      chre_rpc_Status &response);

  bool validateInputAndCallChreBleStartScanAsyncV1_9(
      const chre_rpc_ChreBleStartScanAsyncInputV1_9 &request,
      chre_rpc_Status &response);

  bool validateInputAndCallChreBleStopScanAsync(
      const google_protobuf_Empty &request, chre_rpc_Status &response);

  bool validateInputAndCallChreBleStopScanAsyncV1_9(
      const google_protobuf_Empty &request, chre_rpc_Status &response);

  bool validateInputAndCallChreBleReadRssiAsync(
      const chre_rpc_ChreBleReadRssiRequest &request,
      chre_rpc_Status &response);

  bool validateInputAndCallChreSensorFindDefault(
      const chre_rpc_ChreSensorFindDefaultInput &request,
      chre_rpc_ChreSensorFindDefaultOutput &response);

  bool validateInputAndCallChreGetSensorInfo(
      const chre_rpc_ChreHandleInput &request,
      chre_rpc_ChreGetSensorInfoOutput &response);

  bool validateInputAndCallChreGetSensorSamplingStatus(
      const chre_rpc_ChreHandleInput &request,
      chre_rpc_ChreGetSensorSamplingStatusOutput &response);

  bool validateInputAndCallChreSensorConfigure(
      const chre_rpc_ChreSensorConfigureInput &request,
      chre_rpc_Status &response);

  bool validateInputAndCallChreSensorConfigureModeOnly(
      const chre_rpc_ChreSensorConfigureModeOnlyInput &request,
      chre_rpc_Status &response);

  bool validateInputAndCallChreAudioGetSource(
      const chre_rpc_ChreHandleInput &request,
      chre_rpc_ChreAudioGetSourceOutput &response);

  bool validateInputAndCallChreAudioConfigureSource(
      const chre_rpc_ChreAudioConfigureSourceInput &request,
      chre_rpc_Status &response);

  bool validateInputAndCallChreAudioGetStatus(
      const chre_rpc_ChreHandleInput &request,
      chre_rpc_ChreAudioGetStatusOutput &response);

  bool validateInputAndCallChreConfigureHostEndpointNotifications(
      const chre_rpc_ChreConfigureHostEndpointNotificationsInput &request,
      chre_rpc_Status &response);

  bool validateInputAndCallChreGetHostEndpointInfo(
      const chre_rpc_ChreGetHostEndpointInfoInput &request,
      chre_rpc_ChreGetHostEndpointInfoOutput &response);

  bool validateInputAndCallChreBleSocketSend(
      const chre_rpc_ChreBleSocketPacket &request,
      chre_rpc_ChreBleSocketSendStatus &response);

  /**
   * Handle assigning the data to the GeneralEventsMessage proto received from
   * a CHRE_AUDIO_DATA_EVENT event.
   *
   * @param message     The message proto to fill in.
   * @param data        The data received in the event.
   */
  bool handleChreAudioDataEvent(const chreAudioDataEvent *data);

  /**
   * Handle assigning the data to the GeneralEventsMessage proto received from
   * a CHRE_WIFI_SCAN_RESULT event.
   *
   * @param event       The data received in the event.
   */
  bool handleChreWifiScanEvent(const chreWifiScanEvent *event);

  /**
   * Handle assigning the data to the GeneralEventsMessage proto received from
   * a CHRE_ASYNC_RESULT event.
   *
   * @param event       The data received in the event.
   */
  bool handleChreAsyncResult(const chreAsyncResult *event);

  /**
   * Initializes mGeneralEventsMessage for a WiFi scan event.
   *
   * @param event       The data received in the event.
   * @return            A reference to the initialized ChreWifiScanEvent proto.
   */
  chre_rpc_ChreWifiScanEvent &initChreWifiScanEventMessage(
      const chreWifiScanEvent *event);

  /**
   * Fills in a ChreWifiScanResult proto from a chreWifiScanResult struct.
   *
   * @param protoResult The proto message to fill in.
   * @param result      The data received in the event.
   */
  void fillChreWifiScanResult(chre_rpc_ChreWifiScanResult &protoResult,
                              const chreWifiScanResult &result);

  /**
   * Handle sending a single message to host. Asserts success on event write.
   *
   * @param message     The message proto to send.
   * @return            False if we have written the number of expected events.
   */
  bool sendGeneralEventToHost(const chre_rpc_GeneralEventsMessage &message);

  /**
   * Handle sending part of a single message to host.
   * Used for sending events larger than CHRE_MESSAGE_TO_HOST_MAX_SIZE.
   * Asserts success on event write.
   *
   * @param message     The message proto to send.
   */
  void sendPartialGeneralEventToHost(
      const chre_rpc_GeneralEventsMessage &message);

  /**
   * Handles checking if we need to finish sending events.
   * Must be used after calls to sendPartialGeneralEventToHost.
   *
   * @param message     The message proto to send.
   * @return            False if we have written the number of expected events.
   */
  bool closePartialGeneralEventToHost();

  /**
   * Validates the BLE scan filters and creates a generic filter in the
   * outputScanFilters array. scanFilters and outputScanFilters must be of size
   * scanFilterCount or greater.
   *
   * @param scanFilters          the input scan filters.
   * @param outputScanFilters    the output scan filters.
   * @param scanFilterCount      the number of scan filters.
   * @return                     whether the validation was successful.
   */
  bool validateBleScanFilters(const chre_rpc_ChreBleGenericFilter *scanFilters,
                              chreBleGenericFilter *outputScanFilters,
                              uint32_t scanFilterCount);

  constexpr static uint32_t kMaxNumEventTypes =
      10;  // declared in chre_api_test.options

  constexpr static size_t kMaxSocketDataLength = 256;

  struct SocketTracker {
    chre_rpc_ChreBleSocketConnectionEvent socketInfo;
    bool connected = true;
  };

  /**
   * Used for sync API calls where a ChreAsyncResult is expected.
   * Only one sync API call may be made at a time.
   */
  Optional<ServerWriter<chre_rpc_GeneralSyncMessage>> mWriter;

  /**
   * Timer used for sync API calls.
   */
  uint32_t mSyncTimerHandle = CHRE_TIMER_INVALID;

  /**
   * Request type associated with the current sync API call.
   */
  uint8_t mRequestType;

  /**
   * Used for synchronous RSSI requests.
   */
  Optional<ServerWriter<chre_rpc_ChreBleReadRssiEvent>> mRssiWriter;

  /**
   * Used for synchronous CHRE BLE Socket Opened request.
   */
  Optional<ServerWriter<chre_rpc_ChreBleSocketConnectionEvent>>
      mSocketOpenedWriter;

  /**
   * Used for synchronous CHRE BLE Receive request.
   */
  Optional<ServerWriter<chre_rpc_ChreBleSocketPacketEvent>>
      mSocketReceiveWriter;

  /**
   * Used for synchronous CHRE BLE Socket Closed request.
   */
  Optional<ServerWriter<chre_rpc_ChreBleSocketDisconnectionEvent>>
      mSocketClosedWriter;

  Optional<SocketTracker> mSocketTracker;

  Optional<chre_rpc_ChreBleSocketPacket> mSocketSendPacket;

  Optional<chre_rpc_ChreBleSocketPacketEvent> mSocketReceivePacket;

  /**
   * Whether the nanoapp has received a CHRE_EVENT_BLE_SOCKET_DISCONNECTION
   * event.
   */
  bool mReceivedSocketDisconnect = false;

  /*
   * Variables to control synchronization for sync events calls.
   * Only one sync event call may be made at a time.
   */
  Optional<ServerWriter<chre_rpc_GeneralEventsMessage>> mEventWriter;
  uint32_t mEventTimerHandle = CHRE_TIMER_INVALID;
  uint16_t mEventTypes[kMaxNumEventTypes];
  uint32_t mEventTypeCount;
  uint32_t mEventExpectedCount;
  uint32_t mEventSentCount;

  /**
   * Buffer to hold the WiFi frequency list for asynchronous scan requests.
   */
  uint32_t mWifiFrequencyListBuffer[CHRE_WIFI_FREQUENCY_LIST_MAX_LEN];

  /**
   * General events message.
   */
  chre_rpc_GeneralEventsMessage mGeneralEventsMessage;

  /**
   * Reference to the parent manager instance. This reference must remain
   * valid throughout the lifetime of this service object.
   */
  ChreApiTestManager &mManager;
};

/**
 * Handles RPC requests for the CHRE API Test nanoapp.
 */
class ChreApiTestManager {
 public:
  /**
   * Initializes the mChreApiTestService member with a reference to this
   * manager instance, ensuring RPC callbacks interact with the correct server.
   */
  ChreApiTestManager() : mChreApiTestService(*this) {}

  /**
   * Allows the manager to do any init necessary as part of nanoappStart.
   */
  bool start();

  /**
   * Allows the manager to do any cleanup necessary as part of nanoappEnd.
   */
  void end();

  /**
   * Handle a CHRE event.
   *
   * @param senderInstanceId    the instand ID that sent the event.
   * @param eventType           the type of the event.
   * @param eventData           the data for the event.
   */
  void handleEvent(uint32_t senderInstanceId, uint16_t eventType,
                   const void *eventData);

  /**
   * Sets the permission for the next server message.
   *
   * @params permission Bitmasked CHRE_MESSAGE_PERMISSION_.
   */
  void setPermissionForNextMessage(uint32_t permission);

 private:
  // RPC server.
  chre::RpcServer mServer;

  // pw_rpc service used to process the RPCs.
  ChreApiTestService mChreApiTestService;
};

class ChreApiTestManagerApp1 : public ChreApiTestManager {};
typedef chre::Singleton<ChreApiTestManagerApp1> ChreApiTestManagerSingleton;

#ifdef CHRE_NANOAPP_INTERNAL
class ChreApiTestManagerApp2 : public ChreApiTestManager {};
typedef chre::Singleton<ChreApiTestManagerApp2> ChreApiTest2ManagerSingleton;
#endif  // CHRE_NANOAPP_INTERNAL

#endif  // CHRE_API_TEST_MANAGER_H_
