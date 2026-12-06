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

#ifndef CHRE_API_TEST_SENSORS_MANAGER_H_
#define CHRE_API_TEST_SENSORS_MANAGER_H_

#include <cinttypes>
#include <cstdint>

#include "chre/re.h"
#include "chre/util/pigweed/rpc_server.h"
#include "chre/util/singleton.h"
#include "chre_api/chre.h"
#include "chre_api_test_sensors.rpc.pb.h"

using ::chre::Optional;

class ChreApiTestSensorsManager;

/**
 * Contains signature-generated RPC functions for the ChreApiTestSensors
 * service.
 */
class ChreApiTestSensorsService final
    : public chre::rpc::pw_rpc::nanopb::ChreApiTestSensorsService::Service<
          ChreApiTestSensorsService> {
 public:
  explicit ChreApiTestSensorsService(ChreApiTestSensorsManager &manager)
      : mManager(manager) {}

  /**
   * Finds the default sensor and returns the handle in the output.
   */
  pw::Status ChreSensorFindDefault(
      const chre_rpc_ChreSensorFindDefaultSensorInput &request,
      chre_rpc_ChreSensorFindDefaultSensorOutput &response);

  /**
   * Configures a given sensor and waits for configure complete event.
   */
  void ChreSensorConfigureSync(
      const chre_rpc_ChreSensorConfigureAsyncInput &request,
      pw::rpc::NanopbUnaryResponder<chre_rpc_ChreSensorConfigureCompleteEvent>
          &responder);

  /**
   * Handles a timer event from CHRE.
   *
   * @param cookie              the cookie from the event.
   */
  void handleTimerEvent(const void *cookie);

  /**
   * Handles a sensor configure complete event from CHRE.
   *
   * @param eventData           the event data.
   */
  void handleSensorConfigureCompleteEvent(
      const chreSensorConfigureCompleteEvent *eventData);

 private:
  void startRpcSyncTimer(
      Optional<pw::rpc::NanopbUnaryResponder<
          chre_rpc_ChreSensorConfigureCompleteEvent>> &responder);

  void sendFailureAndFinishResponder(
      Optional<pw::rpc::NanopbUnaryResponder<
          chre_rpc_ChreSensorConfigureCompleteEvent>> &responder);

  void sendFinishResponder(
      Optional<pw::rpc::NanopbUnaryResponder<
          chre_rpc_ChreSensorConfigureCompleteEvent>> &responder,
      const chre_rpc_ChreSensorConfigureCompleteEvent &message);

  /*
   * Variables to control synchronization for ChreSensorConfigureSync.
   */
  Optional<
      pw::rpc::NanopbUnaryResponder<chre_rpc_ChreSensorConfigureCompleteEvent>>
      mSensorConfigureResponder;
  uint32_t mSensorConfigureTimerHandle = CHRE_TIMER_INVALID;

  /**
   * Reference to the parent manager instance. This reference must remain
   * valid throughout the lifetime of this service object.
   */
  ChreApiTestSensorsManager &mManager;
};

/**
 * Handles RPC requests for the CHRE API Test Sensors nanoapp.
 */
class ChreApiTestSensorsManager {
 public:
  ChreApiTestSensorsManager() : mChreApiTestSensorsService(*this) {}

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
  ChreApiTestSensorsService mChreApiTestSensorsService;
};

typedef chre::Singleton<ChreApiTestSensorsManager>
    ChreApiTestSensorsManagerSingleton;

#endif  // CHRE_API_TEST_SENSORS_MANAGER_H_
