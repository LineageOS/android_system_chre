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

#include "chre_api_test_sensors_manager.h"

#include <algorithm>
#include <cinttypes>
#include <cstdint>

#include "chre.h"

#ifndef LOG_TAG
#define LOG_TAG "[ChreApiTestSensors]"
#endif

#include "chre/util/nanoapp/tagged_log.h"
#include "chre/util/time.h"

namespace {
constexpr uint64_t kSyncFunctionTimeout =
    CHRE_SENSOR_CONFIGURE_COMPLETE_TIMEOUT_NS +
    100 * chre::kOneMillisecondInNanoseconds;
}  // namespace

void ChreApiTestSensorsService::startRpcSyncTimer(
    Optional<pw::rpc::NanopbUnaryResponder<
        chre_rpc_ChreSensorConfigureCompleteEvent>> &responder) {
  CHRE_ASSERT(mSensorConfigureTimerHandle == CHRE_TIMER_INVALID);
  mSensorConfigureTimerHandle = chreTimerSet(
      kSyncFunctionTimeout, &mSensorConfigureTimerHandle /* cookie */,
      true /* oneShot */);
  if (mSensorConfigureTimerHandle == CHRE_TIMER_INVALID) {
    TLOGE("Cannot set the sync timer for RPC request");
    sendFailureAndFinishResponder(responder);
  }
}

void ChreApiTestSensorsService::sendFailureAndFinishResponder(
    Optional<pw::rpc::NanopbUnaryResponder<
        chre_rpc_ChreSensorConfigureCompleteEvent>> &responder) {
  CHRE_ASSERT(responder.has_value());

  chre_rpc_ChreSensorConfigureCompleteEvent message;
  message.sensorHandle = 0;
  message.errorCode = CHRE_ERROR_LAST;
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  pw::Status status = responder->Finish(message);
  CHRE_ASSERT(status.ok());
  responder.reset();
}

void ChreApiTestSensorsService::sendFinishResponder(
    Optional<pw::rpc::NanopbUnaryResponder<
        chre_rpc_ChreSensorConfigureCompleteEvent>> &responder,
    const chre_rpc_ChreSensorConfigureCompleteEvent &message) {
  CHRE_ASSERT(responder.has_value());

  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  pw::Status status = responder->Finish(message);
  CHRE_ASSERT(status.ok());
  responder.reset();
}

pw::Status ChreApiTestSensorsService::ChreSensorFindDefault(
    const chre_rpc_ChreSensorFindDefaultSensorInput &request,
    chre_rpc_ChreSensorFindDefaultSensorOutput &response) {
  mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);

  if (request.sensorType > std::numeric_limits<uint8_t>::max()) {
    return pw::Status::InvalidArgument();
  }

  auto sensorType = static_cast<uint8_t>(request.sensorType);
  response.foundSensor =
      chreSensorFindDefault(sensorType, &response.sensorHandle);

  TLOGD("ChreSensorFindDefault: foundSensor: %s, sensorHandle: %" PRIu32,
        response.foundSensor ? "true" : "false", response.sensorHandle);
  return pw::OkStatus();
}

void ChreApiTestSensorsService::ChreSensorConfigureSync(
    const chre_rpc_ChreSensorConfigureAsyncInput &request,
    pw::rpc::NanopbUnaryResponder<chre_rpc_ChreSensorConfigureCompleteEvent>
        &responder) {
  if (mSensorConfigureResponder.has_value()) {
    mManager.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    responder.Finish({}, pw::Status::FailedPrecondition());
    TLOGE("ChreSensorConfigureSync: a sync message already exists");
    return;
  }

  mSensorConfigureResponder = std::move(responder);
  auto mode = static_cast<chreSensorConfigureMode>(request.mode);

  bool status = chreSensorConfigureAsync(
      request.sensorHandle, mode, request.interval, request.latency, nullptr);

  TLOGD("ChreSensorConfigureSync: mode: %" PRIu32 ", interval: %" PRIu64
        ", latency: %" PRIu64 ", status: %s",
        request.mode, request.interval, request.latency,
        status ? "true" : "false");

  if (!status) {
    TLOGE("ChreSensorConfigureSync: status: false (error)");
    sendFailureAndFinishResponder(mSensorConfigureResponder);
    return;
  }

  startRpcSyncTimer(mSensorConfigureResponder);
}

void ChreApiTestSensorsService::handleTimerEvent(const void *cookie) {
  if (mSensorConfigureResponder.has_value() &&
      cookie == &mSensorConfigureTimerHandle) {
    TLOGE("ChreSensorConfigureSync: Timeout waiting for event");
    sendFailureAndFinishResponder(mSensorConfigureResponder);
    mSensorConfigureTimerHandle = CHRE_TIMER_INVALID;
  }
}

void ChreApiTestSensorsService::handleSensorConfigureCompleteEvent(
    const chreSensorConfigureCompleteEvent *eventData) {
  if (eventData == nullptr || !mSensorConfigureResponder.has_value()) {
    return;
  }

  chreTimerCancel(mSensorConfigureTimerHandle);
  mSensorConfigureTimerHandle = CHRE_TIMER_INVALID;

  chre_rpc_ChreSensorConfigureCompleteEvent response;
  response.sensorHandle = eventData->sensorHandle;
  response.errorCode = eventData->errorCode;

  sendFinishResponder(mSensorConfigureResponder, response);
  TLOGD("Sensor configure complete: handle: %" PRIu32 ", error: %" PRIu8,
        response.sensorHandle, eventData->errorCode);
}

bool ChreApiTestSensorsManager::start() {
  chre::RpcServer::Service service = {.service = mChreApiTestSensorsService,
                                      .id = 0x6e403759a8d83ed4,
                                      .version = 0x01000000};
  if (!mServer.registerServices(1, &service)) {
    TLOGE("Error while registering the service");
    return false;
  }

  return true;
}

void ChreApiTestSensorsManager::end() {
  mServer.close();
}

void ChreApiTestSensorsManager::handleEvent(uint32_t senderInstanceId,
                                            uint16_t eventType,
                                            const void *eventData) {
  if (!mServer.handleEvent(senderInstanceId, eventType, eventData)) {
    TLOGE("An RPC error occurred");
  }

  if (eventType == CHRE_EVENT_TIMER) {
    mChreApiTestSensorsService.handleTimerEvent(eventData);
  } else if (eventType == CHRE_EVENT_SENSOR_CONFIGURE_COMPLETE) {
    mChreApiTestSensorsService.handleSensorConfigureCompleteEvent(
        static_cast<const chreSensorConfigureCompleteEvent *>(eventData));
  }
}

void ChreApiTestSensorsManager::setPermissionForNextMessage(
    uint32_t permission) {
  mServer.setPermissionForNextMessage(permission);
}
