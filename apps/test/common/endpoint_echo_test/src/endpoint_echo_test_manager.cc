/*
 * Copyright (C) 2025 The Android Open Source Project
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

#include "endpoint_echo_test_manager.h"

#include "chre/util/nanoapp/data_flow_sink.h"
#include "chre/util/nanoapp/data_flow_source.h"

#ifndef LOG_TAG
#define LOG_TAG "[EndpointEchoTest]"
#endif

#include "chre/util/nanoapp/tagged_log.h"
#include "chre/util/unique_ptr.h"
#include "chre_api/chre.h"

#include "pb.h"
#include "pb_encode.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "chre/util/random.h"

void EndpointEchoTestService::RunNanoappToHostTest(
    const google_protobuf_Empty & /* request */,
    EndpointEchoTestService::ServerWriter<chre_rpc_ReturnStatus> &writer) {
  EndpointEchoTestManagerSingleton::get()->startTest(std::move(writer));
}

void EndpointEchoTestService::RunNanoappGetEndpointInfoTest(
    const chre_rpc_HostEndpointInfo &request,
    EndpointEchoTestService::ServerWriter<chre_rpc_ReturnStatus> &writer) {
  EndpointEchoTestManagerSingleton::get()->startTest(std::move(writer),
                                                     request);
}

void EndpointEchoTestService::RunHostToNanoappPerformanceTest(
    const chre_rpc_PerformanceTestConfig &request,
    EndpointEchoTestService::ServerWriter<chre_rpc_PerformanceTestResult>
        &writer) {
  EndpointEchoTestManagerSingleton::get()->startPerformanceTest(
      request, std::move(writer));
}

void EndpointEchoTestService::RunNanoappToHostPerformanceTest(
    const chre_rpc_PerformanceTestConfig &request,
    EndpointEchoTestService::ServerWriter<chre_rpc_PerformanceTestResult>
        &writer) {
  EndpointEchoTestManagerSingleton::get()->startNanoappToHostPerformanceTest(
      request, std::move(writer));
}

bool EndpointEchoTestManager::start() {
  bool endpointSupported = (chreGetCapabilities() &
                            CHRE_CAPABILITIES_GENERIC_ENDPOINT_MESSAGES) != 0;
  if (endpointSupported) {
    chre::RpcServer::Service service = {.service = mEndpointEchoTestService,
                                        .id = 0xb157d6b46418c40b,
                                        .version = 0x01000000};
    if (!mServer.registerServices(1, &service)) {
      TLOGE("Error while registering the service");
      return false;
    }

    if (!chreMsgPublishServices(&kTestEchoService, /* numServices= */ 1)) {
      TLOGE("Failed to publish test echo service");
      return false;
    }
  }
  chre::DataFlowManagerSingleton::init(*this);
  return true;
}

void EndpointEchoTestManager::end() {
  chre::DataFlowManagerSingleton::deinit();
  mServer.close();
}

void EndpointEchoTestManager::handleEvent(uint32_t senderInstanceId,
                                          uint16_t eventType,
                                          const void *eventData) {
  if (!mServer.handleEvent(senderInstanceId, eventType, eventData)) {
    TLOGE("An RPC error occurred");
  }

  // Handle data flow related events.
  if (chre::DataFlowManagerSingleton::get()->handleDataFlowEvent(eventType,
                                                                 eventData)) {
    return;
  }

  // Handle the nanoapp-initiated part of the test first. This is done before
  // the host-initiated part of the test as during the host-initiated part of
  // the test, the nanoapp acts as a simple echo service with no control
  // information.
  if (handleEventNanoappToHostTest(senderInstanceId, eventType, eventData)) {
    return;
  }

  if (eventType == kPushPerformanceElementsEvent) {
    if (mPerformanceTestInProgress && !mPushedAllElements) {
      pushNanoappToHostPerformanceElementsRemaining();
    }
    return;
  }

  if (handleEventHostToNanoappTest(senderInstanceId, eventType, eventData)) {
    return;
  }

  TLOGE("Unexpected event type %" PRIu16, eventType);
}

void EndpointEchoTestManager::setPermissionForNextMessage(uint32_t permission) {
  mServer.setPermissionForNextMessage(permission);
}

void EndpointEchoTestManager::startTest(
    EndpointEchoTestService::ServerWriter<chre_rpc_ReturnStatus> &&writer,
    chre::Optional<chre_rpc_HostEndpointInfo> hostEndpointInfo) {
  if (mNanoappToHostTestInProgress) {
    TLOGE("Test already in progress");
    sendTestStatus(writer, false, "Test already in progress");
    return;
  }

  if (hostEndpointInfo.has_value()) {
    TLOGD("Started endpoint info verification test");
  } else {
    TLOGD("Started nanoapp-initiated message echo test");
  }

  mNanoappToHostTestInProgress = true;
  mWriter = std::move(writer);
  mHostEndpointInfo = std::move(hostEndpointInfo);
  mTimerHandle =
      chreTimerSet(kTestTimeout.toRawNanoseconds(), /* cookie= */ nullptr,
                   /* oneShot= */ true);
  if (mTimerHandle == CHRE_TIMER_INVALID) {
    failTest("Failed to set test timeout timer");
    return;
  }

  runNanoappToHostTest(TestPhase::kWaitForService);
}

bool EndpointEchoTestManager::handleEventNanoappToHostTest(
    uint32_t /* senderInstanceId */, uint16_t eventType,
    const void *eventData) {
  if (!mNanoappToHostTestInProgress) {
    // Only handle these events if we are in the nanoapp-initiated part of the
    // test. Otherwise, we should allow the other handlers a chance to handle
    // the event.
    return false;
  }

  switch (eventType) {
    case CHRE_EVENT_MSG_SERVICE_READY: {
      auto *info = static_cast<const chreMsgServiceReadyEvent *>(eventData);
      if (info->hubId == CHRE_MSG_HUB_ID_ANDROID &&
          std::strcmp(info->serviceDescriptor, kTestEchoServiceDescriptor) ==
              0) {
        runNanoappToHostTest(TestPhase::kOpenSession);
      }
      return true;
    }
    case CHRE_EVENT_MSG_SESSION_OPENED: {
      auto *info = static_cast<const chreMsgSessionInfo *>(eventData);
      if (info->hubId != CHRE_MSG_HUB_ID_ANDROID ||
          std::strcmp(info->serviceDescriptor, kTestEchoServiceDescriptor) !=
              0) {
        failTest("Received session opened event for invalid session");
      } else {
        mSessionId = info->sessionId;
        if (mSessionId == CHRE_MSG_SESSION_ID_INVALID) {
          failTest(
              "Received a corrupted session opened event with an invalid "
              "session ID");
        } else if (mHostEndpointInfo.has_value()) {
          validateEndpointInfo(info);
          runNanoappToHostTest(TestPhase::kCloseSession);
        } else {
          runNanoappToHostTest(TestPhase::kSendMessage);
        }
      }
      return true;
    }
    case CHRE_EVENT_MSG_SESSION_CLOSED: {
      if (mSessionId == CHRE_MSG_SESSION_ID_INVALID) {
        failTest("Session open rejected by the host");
      } else {
        auto *info = static_cast<const chreMsgSessionInfo *>(eventData);
        if (info->sessionId != mSessionId) {
          failTest("Received session closed event for invalid session");
        } else {
          mSessionId = CHRE_MSG_SESSION_ID_INVALID;
          passTest();
        }
      }
      return true;
    }
    case CHRE_EVENT_MSG_FROM_ENDPOINT: {
      auto *msg =
          static_cast<const chreMsgMessageFromEndpointData *>(eventData);
      if (msg->sessionId != mSessionId) {
        failTest("Received message from invalid session ID");
        return true;
      }
      if (msg->messageSize != sizeof(mMessageBuffer)) {
        failTest("Received message with invalid size");
        return true;
      }

      auto *message = static_cast<const uint8_t *>(msg->message);
      for (uint8_t i = 0; i < sizeof(mMessageBuffer); ++i) {
        if (message[i] != mMessageBuffer[i]) {
          failTest("Received message with invalid payload");
          return true;
        }
      }

      runNanoappToHostTest(TestPhase::kCloseSession);
      return true;
    }
    case CHRE_EVENT_TIMER: {
      if (mTimerHandle == CHRE_TIMER_INVALID) {
        TLOGE("Received timer event when no timer is set");
      } else {
        mTimerHandle = CHRE_TIMER_INVALID;
        failTest("Test timed out");
      }
      return true;
    }
  }
  return false;
}

bool EndpointEchoTestManager::handleEventHostToNanoappTest(
    uint32_t /* senderInstanceId */, uint16_t eventType,
    const void *eventData) {
  switch (eventType) {
    case CHRE_EVENT_MSG_FROM_ENDPOINT: {
      auto *msg =
          static_cast<const chreMsgMessageFromEndpointData *>(eventData);
      if (!mOpenSession.has_value()) {
        TLOGE("Received message when no session opened");
      } else if (mOpenSession->sessionId != msg->sessionId) {
        TLOGE("Message from invalid session ID: expected %" PRIu16
              " received %" PRIu16,
              mOpenSession->sessionId, msg->sessionId);
      } else {
        uint8_t *messageBuffer = static_cast<uint8_t *>(
            chreHeapAlloc(static_cast<uint32_t>(msg->messageSize)));
        if (msg->messageSize != 0 && messageBuffer == nullptr) {
          TLOGE("Failed to allocate memory for message buffer");
        } else {
          std::memcpy(static_cast<void *>(messageBuffer),
                      const_cast<void *>(msg->message), msg->messageSize);
          bool success = chreMsgSend(
              messageBuffer, msg->messageSize, msg->messageType, msg->sessionId,
              msg->messagePermissions,
              [](void *message, size_t /* size */) { chreHeapFree(message); });
          if (!success) {
            TLOGE("Echo service failed to echo message");
          }
        }
      }
      return true;
    }
    case CHRE_EVENT_MSG_SESSION_OPENED: {
      [[fallthrough]];
    }
    case CHRE_EVENT_MSG_SESSION_CLOSED: {
      bool open = (eventType == CHRE_EVENT_MSG_SESSION_OPENED);
      auto *info = static_cast<const chreMsgSessionInfo *>(eventData);
      TLOGD("Session %s (id=%" PRIu16 "): hub ID 0x%" PRIx64
            ", endpoint ID 0x%" PRIx64,
            open ? "opened" : "closed", info->sessionId, info->hubId,
            info->endpointId);
      if (open) {
        mOpenSession = *info;
      } else {
        mOpenSession.reset();
      }
      return true;
    }
  }
  return false;
}

void EndpointEchoTestManager::runNanoappToHostTest(TestPhase phase) {
  switch (phase) {
    case TestPhase::kWaitForService: {
      bool success = chreMsgConfigureServiceReadyEvents(
          CHRE_MSG_HUB_ID_ANDROID, kTestEchoServiceDescriptor,
          /* enable= */ true);
      if (!success) {
        failTest("Failed to configure service ready events");
      }
      break;
    }
    case TestPhase::kOpenSession: {
      bool success = chreMsgSessionOpenAsync(CHRE_MSG_HUB_ID_ANDROID,
                                             CHRE_MSG_ENDPOINT_ID_ANY,
                                             kTestEchoServiceDescriptor);
      if (!success) {
        failTest("Failed to open session");
      }
      break;
    }
    case TestPhase::kSendMessage: {
      for (uint8_t i = 0; i < sizeof(mMessageBuffer); ++i) {
        mMessageBuffer[i] = i;
      }

      bool success = chreMsgSend(
          static_cast<void *>(mMessageBuffer), sizeof(mMessageBuffer),
          /* messageType= */ 0, mSessionId, CHRE_MESSAGE_PERMISSION_NONE,
          [](void *, size_t) {});
      if (!success) {
        failTest("Failed to send message");
      }
      break;
    }
    case TestPhase::kCloseSession: {
      chreMsgConfigureServiceReadyEvents(CHRE_MSG_HUB_ID_ANDROID,
                                         kTestEchoServiceDescriptor,
                                         /* enable= */ false);
      bool success = chreMsgSessionCloseAsync(mSessionId);
      if (!success) {
        failTest("Failed to close session");
      }
      break;
    }
    default:
      failTest("Invalid test part");
  }
}

void EndpointEchoTestManager::sendPerformanceTestStatus(bool success,
                                                        uint64_t elapsedNs) {
  if (!mPerformanceTestWriter.has_value()) {
    TLOGE("No writer available to send performance test status");
    return;
  }

  chre_rpc_PerformanceTestResult result =
      chre_rpc_PerformanceTestResult_init_default;
  result.is_ack = false;
  result.is_success = success;
  result.elapsed_time_ns = elapsedNs;

  setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  CHRE_ASSERT(mPerformanceTestWriter->Write(result).ok());
  setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  mPerformanceTestWriter->Finish();
  mPerformanceTestInProgress = false;

  mDataFlowSink.reset();
  mVariableDataFlowSink.reset();
  mPerformanceDataBuffer.reset();
}

void EndpointEchoTestManager::sendTestStatus(
    EndpointEchoTestService::ServerWriter<chre_rpc_ReturnStatus> &writer,
    bool success, const char *errorMessage) {
  chre_rpc_ReturnStatus status = chre_rpc_ReturnStatus_init_default;
  status.status = success;

  status.error_message.funcs.encode =
      [](pb_ostream_t *stream, const pb_field_t *field, void *const *arg) {
        const char *errorMessage = static_cast<const char *>(*arg);
        return pb_encode_tag_for_field(stream, field) &&
               pb_encode_string(stream,
                                reinterpret_cast<const uint8_t *>(errorMessage),
                                strlen(errorMessage));
      };
  status.error_message.arg = const_cast<char *>(errorMessage);

  setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  if (!writer.Write(status).ok()) {
    TLOGE("Failed to write status message");
  }
  setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  writer.Finish();
}

void EndpointEchoTestManager::sendTestStatus(bool success,
                                             const char *errorMessage) {
  if (mPerformanceTestInProgress) {
    sendPerformanceTestStatus(success, /* elapsedNs= */ 0);
    return;
  }

  if (!mWriter.has_value()) {
    TLOGE("No writer available to send test status");
    return;
  }

  if (mTimerHandle != CHRE_TIMER_INVALID) {
    chreTimerCancel(mTimerHandle);
    mTimerHandle = CHRE_TIMER_INVALID;
  }

  sendTestStatus(*mWriter, success, errorMessage);
  mWriter.reset();

  mNanoappToHostTestInProgress = false;

  TLOGD("Finished nanoapp-initiated message test");
}

void EndpointEchoTestManager::passTest() {
  sendTestStatus(/* success= */ true, /* errorMessage= */ "");
}

void EndpointEchoTestManager::failTest(const char *errorMessage) {
  sendTestStatus(/* success= */ false, errorMessage);
}

void EndpointEchoTestManager::validateEndpointInfo(
    const chreMsgSessionInfo *info) {
  struct chreMsgEndpointInfo endpointInfo;
  if (!chreMsgGetEndpointInfo(info->hubId, info->endpointId, &endpointInfo)) {
    failTest("Failed to get endpoint info");
  } else if (std::strcmp(endpointInfo.name, mHostEndpointInfo->expected_name) !=
             0) {
    TLOGE("Name mismatch: expected %s, actual %s",
          mHostEndpointInfo->expected_name, endpointInfo.name);
    failTest("Endpoint name mismatch");
  } else if (endpointInfo.type != mHostEndpointInfo->expected_type) {
    TLOGE("Type mismatch: expected %" PRIu32 ", actual %" PRIu32,
          mHostEndpointInfo->expected_type, endpointInfo.type);
    failTest("Endpoint type mismatch");
  } else if (endpointInfo.version != mHostEndpointInfo->expected_version) {
    TLOGE("Version mismatch: expected %" PRIu32 ", actual %" PRIu32,
          mHostEndpointInfo->expected_version, endpointInfo.version);
    failTest("Endpoint version mismatch");
  } else if (chreGetApiVersion() >= CHRE_API_VERSION_1_12) {
    if (std::strlen(mHostEndpointInfo->expected_name) > 0 &&
        !endpointInfo.isNameValid) {
      TLOGE("Expected isNameValid=1 for Name: %s",
            mHostEndpointInfo->expected_name);
      failTest("Endpoint name is invalid");
    } else if (std::strlen(mHostEndpointInfo->expected_tag) > 0 &&
               !endpointInfo.isTagValid) {
      TLOGE("Expected isTagValid=1 for Tag: %s",
            mHostEndpointInfo->expected_tag);
      failTest("Endpoint tag is invalid");
    } else if (std::strcmp(endpointInfo.tag, mHostEndpointInfo->expected_tag) !=
               0) {
      TLOGE("Tag mismatch: expected %s, actual %s",
            mHostEndpointInfo->expected_tag, endpointInfo.tag);
      failTest("Endpoint tag mismatch");
    }
  }
  TLOGD("Completed host endpoint info validation");
}

void EndpointEchoTestManager::closeDataFlows() {
  if (mPerformanceTestInProgress ||
      (mMessageDataFlowStopped && mEchoDataFlowSinkStopped)) {
    mDataFlowSink.reset();
    mVariableDataFlowSink.reset();
    resetNanoappToHostPerformanceSources();
    mMessageDataFlowStopped = false;
    mEchoDataFlowSinkStopped = false;
    mIsRemoteSinkConfigured = false;
  }
}

void EndpointEchoTestManager::onDataFlowSinkRegistered(
    const chreDataFlowSinkInfo &info) {
  TLOGI("Data flow sink created: hubId=%" PRIx64 ", endpointId=%" PRIx64
        ", dataFlowId=%" PRIu32 ", elementSize=%" PRIu32
        ", performanceTestInProgress=%s",
        info.hubId, info.endpointId, info.dataFlowId, info.elementSize,
        mPerformanceTestInProgress ? "true" : "false");

  if (mPerformanceTestInProgress) {
    mStartTimestampNs = chreGetTime();
    mPerformanceDataFlowElementSize = info.elementSize;
  } else {
    mMessageDataFlowEndpointId = info.endpointId;
  }
  mHostEndpointId = info.endpointId;

  if (info.elementSize == CHRE_DATA_FLOW_ELEMENT_SIZE_VARIABLE) {
    if (!initVariableSizeDataFlow(info)) {
      failTest("Failed to initialize VariableDataFlow");
    }
  } else {
    if (!initFixedSizeDataFlow(info)) {
      failTest("Failed to initialize DataFlow");
    }
  }
}

bool EndpointEchoTestManager::initVariableSizeDataFlow(
    const chreDataFlowSinkInfo &info) {
  if (!mPerformanceTestInProgress) {
    TLOGI("Creating VariableDataFlowSource");
    auto source = chre::VariableDataFlowSource::createAsync(
        CHRE_DATA_FLOW_SINK_DOMAIN_HOST_AVAILABLE, 0, 0,
        CHRE_MESSAGE_PERMISSION_NONE, 1024, 16384, "EchoVariableDataFlow",
        mSourceCallback);
    if (!source.ok()) {
      TLOGE("Failed to create VariableDataFlowSource");
      return false;
    }
    mVariableDataFlowSource = std::move(source.value());
  }

  TLOGI("Creating VariableDataFlowSink");
  auto sink = chre::VariableDataFlowSink::create(info, mSinkCallback);
  if (!sink.ok()) {
    TLOGE("Failed to create VariableDataFlowSink");
    return false;
  }
  mVariableDataFlowSink = std::move(sink.value());
  return true;
}

bool EndpointEchoTestManager::initFixedSizeDataFlow(
    const chreDataFlowSinkInfo &info) {
  if (!mPerformanceTestInProgress) {
    // The source is only used for the echo test, not the performance test.
    TLOGI("Creating DataFlowSource");
    auto source = chre::DataFlowSource<uint8_t>::createAsync(
        CHRE_DATA_FLOW_SINK_DOMAIN_HOST_AVAILABLE, 0, 0,
        CHRE_MESSAGE_PERMISSION_NONE, 1024, 16384, "EchoDataFlow",
        mSourceCallback);
    if (!source.ok()) {
      TLOGE("Failed to create DataFlowSource");
      return false;
    }
    mDataFlowSource = std::move(source.value());
  }

  TLOGI("Creating DataFlowSink");
  auto sink = chre::DataFlowSink<uint8_t>::create(info, mSinkCallback);
  if (!sink.ok()) {
    TLOGE("Failed to create DataFlowSink: %s", sink.status().str());
    return false;
  }
  mDataFlowSink = std::move(sink.value());
  return true;
}

void EndpointEchoTestManager::EndpointEchoDataFlowSinkCallback::onDataAlert(
    const chre::DataFlowSinkBase &sink) {
  if (mManager.mPerformanceTestInProgress) {
    mManager.handlePerformanceDataAlert(sink);
    return;
  }

  TLOGI("Received data flow alert");
  if (!mManager.mIsRemoteSinkConfigured) {
    TLOGE("Received data flow alert before sink configure done");
    mManager.failTest("Received data flow alert before sink configure done");
    return;
  }

  if (mManager.mVariableDataFlowSink.has_value() &&
      &sink == &mManager.mVariableDataFlowSink.value()) {
    mManager.handleVariableSizeDataAlert();
  } else if (mManager.mDataFlowSink.has_value() &&
             &sink == &mManager.mDataFlowSink.value()) {
    mManager.handleFixedSizeDataAlert();
  } else {
    TLOGE("No data flow sink configured");
    mManager.failTest("No data flow sink configured");
  }
}

void EndpointEchoTestManager::handleVariableSizeDataAlert() {
  auto offsetResult = mVariableDataFlowSink->getOffset();
  if (!offsetResult.ok()) {
    TLOGE("Failed to get offset from data flow sink");
    failTest("Failed to get offset from data flow sink");
    return;
  }
  uint32_t offset = offsetResult.value();
  TLOGI("Data flow sink offset is %" PRIu32, offset);

  while (offset > 0) {
    auto headSizeResult = mVariableDataFlowSink->getHeadSize();
    if (headSizeResult.status().IsUnavailable()) {
      TLOGI("Data flow sink head size returned UNAVAILABLE, breaking");
      break;
    } else if (!headSizeResult.ok()) {
      TLOGE("Failed to get head size from data flow sink with status %d",
            static_cast<int>(headSizeResult.status().code()));
      mMessageDataFlowStopped = true;
      mEchoDataFlowSinkStopped = true;
      closeDataFlows();
      failTest("Failed to get head size from data flow sink");
      return;
    }

    uint32_t numBytes = headSizeResult.value();
    if (numBytes == 0) {
      TLOGE("Failed to handle variable data flow alert, numBytes == 0");
      failTest("Failed to handle variable data flow alert, numBytes == 0");
      return;
    }

    auto buffer = chre::MakeUniqueArray<uint8_t[]>(numBytes);
    if (buffer.isNull()) {
      TLOGE("Failed to allocate memory for popping element");
      failTest("Failed to allocate memory for popping element");
      return;
    }

    pw::ByteSpan element(reinterpret_cast<std::byte *>(buffer.get()), numBytes);
    auto popStatus = mVariableDataFlowSink->pop(element);
    if (!popStatus.ok()) {
      TLOGE("Failed to pop from data flow sink with status %d",
            static_cast<int>(popStatus.code()));
      mMessageDataFlowStopped = true;
      mEchoDataFlowSinkStopped = true;
      closeDataFlows();
      failTest("Failed to pop from data flow sink");
      return;
    }

    TLOGI("Popped %" PRIu32 " bytes from data flow sink", numBytes);

    if (!mVariableDataFlowSource.has_value()) {
      TLOGE("No VariableDataFlowSource available to push");
      failTest("No VariableDataFlowSource available to push");
      return;
    }

    if (!mVariableDataFlowSource->push(pw::span<const std::byte>(element))
             .ok()) {
      TLOGE("Failed to push to VariableDataFlowSource");
      failTest("Failed to push to VariableDataFlowSource");
      return;
    }
    TLOGI("Pushed %" PRIu32 " bytes to VariableDataFlowSource", numBytes);

    auto newOffsetResult = mVariableDataFlowSink->getOffset();
    if (!newOffsetResult.ok()) {
      TLOGE("Failed to get offset from data flow sink");
      failTest("Failed to get offset from data flow sink");
      return;
    }
    offset = newOffsetResult.value();
    TLOGI("Remaining offset is %" PRIu32, offset);
  }
}

void EndpointEchoTestManager::handleFixedSizeDataAlert() {
  auto offsetResult = mDataFlowSink->getOffset();
  if (!offsetResult.ok()) {
    TLOGE("Failed to get offset from data flow sink");
    failTest("Failed to get offset from data flow sink");
    return;
  }
  uint32_t offset = offsetResult.value();
  TLOGI("Data flow sink offset is %" PRIu32, offset);

  while (offset > 0) {
    auto peekResult = mDataFlowSink->peek(offset);
    if (peekResult.status().IsUnavailable()) {
      TLOGI("Data flow sink peek returned UNAVAILABLE, breaking");
      break;
    } else if (!peekResult.ok()) {
      TLOGE("Failed to peek from data flow sink with status %d",
            static_cast<int>(peekResult.status().code()));
      mMessageDataFlowStopped = true;
      mEchoDataFlowSinkStopped = true;
      closeDataFlows();
      failTest("Failed to peek from data flow sink");
      return;
    }
    pw::span<const uint8_t> data = peekResult.value();
    uint32_t numBytes = data.size();

    TLOGI("Peeked %" PRIu32 " bytes from data flow sink", numBytes);

    if (!mDataFlowSource.has_value()) {
      TLOGE("No DataFlowSource available to push");
      failTest("No DataFlowSource available to push");
      return;
    }

    auto pushResult = mDataFlowSource->push(data, /* allOrNothing= */ true);
    if (!pushResult.ok()) {
      TLOGE("Failed to push to DataFlowSource");
      failTest("Failed to push to DataFlowSource");
      return;
    }
    numBytes = pushResult.value();
    TLOGI("Pushed %" PRIu32 " elements to DataFlowSource", numBytes);

    if (!mDataFlowSink->release(numBytes).ok()) {
      TLOGE("Failed to release from data flow sink");
      failTest("Failed to release from data flow sink");
      return;
    }
    auto newOffsetResult = mDataFlowSink->getOffset();
    if (!newOffsetResult.ok()) {
      TLOGE("Failed to get offset from data flow sink");
      failTest("Failed to get offset from data flow sink");
      return;
    }
    offset = newOffsetResult.value();
    TLOGI("Remaining offset is %" PRIu32, offset);
  }
}

void EndpointEchoTestManager::handleVariableSizePerformanceDataAlert() {
  if (!mVariableDataFlowSink.has_value()) {
    return;
  }
  auto offsetResult = mVariableDataFlowSink->getOffset();
  if (offsetResult.ok()) {
    uint32_t offset = offsetResult.value();
    while (offset > 0) {
      auto headSizeResult = mVariableDataFlowSink->getHeadSize();
      if (headSizeResult.status().IsUnavailable() || !headSizeResult.ok()) {
        break;
      }
      uint32_t numBytes = headSizeResult.value();
      if (numBytes == 0) {
        break;
      }
      CHRE_ASSERT(mMaxElementSize >= numBytes);
      pw::ByteSpan element(
          reinterpret_cast<std::byte *>(mPerformanceDataBuffer.get()),
          numBytes);
      if (!mVariableDataFlowSink->pop(element).ok()) {
        break;
      }
      mElementsReceivedCount++;

      auto newOffsetResult = mVariableDataFlowSink->getOffset();
      if (!newOffsetResult.ok()) {
        break;
      }
      offset = newOffsetResult.value();
    }
  }
}

void EndpointEchoTestManager::handleFixedSizePerformanceDataAlert() {
  if (!mDataFlowSink.has_value()) {
    return;
  }
  auto offsetResult = mDataFlowSink->getOffset();
  if (offsetResult.ok()) {
    uint32_t offset = offsetResult.value();
    uint32_t elementSize = mMaxElementSize == 0 ? 1 : mMaxElementSize;
    while (offset >= elementSize) {
      CHRE_ASSERT(mMaxElementSize >= elementSize);
      pw::span<uint8_t> element(mPerformanceDataBuffer.get(), elementSize);
      if (!mDataFlowSink->pop(element).ok()) {
        break;
      }
      mElementsReceivedCount++;

      auto newOffsetResult = mDataFlowSink->getOffset();
      if (!newOffsetResult.ok()) {
        break;
      }
      offset = newOffsetResult.value();
    }
  }
}

void EndpointEchoTestManager::handlePerformanceDataAlert(
    const chre::DataFlowSinkBase &sink) {
  if (mVariableDataFlowSink.has_value() &&
      &sink == &mVariableDataFlowSink.value()) {
    handleVariableSizePerformanceDataAlert();
  } else if (mDataFlowSink.has_value() && &sink == &mDataFlowSink.value()) {
    handleFixedSizePerformanceDataAlert();
  }

  if (mElementsReceivedCount >= mExpectedElements) {
    uint64_t elapsedNs = chreGetTime() - mStartTimestampNs;
    sendPerformanceTestStatus(/* success= */ true, elapsedNs);
    TLOGI("Performance test completed. Elapsed time: %" PRIu64 " ns",
          elapsedNs);
  }
}

void EndpointEchoTestManager::EndpointEchoDataFlowSinkCallback::onSourceStopped(
    const chre::DataFlowSinkBase &sink) {
  if (mManager.mPerformanceTestInProgress) {
    TLOGW("Source unexpectedly stopped during performance test");
    return;
  }

  if (!mManager.mIsRemoteSinkConfigured ||
      (mManager.mVariableDataFlowSink.has_value() &&
       &sink != &mManager.mVariableDataFlowSink.value()) ||
      (mManager.mDataFlowSink.has_value() &&
       &sink != &mManager.mDataFlowSink.value())) {
    TLOGE(
        "Received source stopped before sink configure done or for unexpected "
        "data flow");
    mManager.failTest(
        "Received source stopped before sink configure done or for unexpected "
        "data flow");
    return;
  }
  TLOGI("Data flow stopped");
  mManager.mMessageDataFlowStopped = true;
  mManager.closeDataFlows();
}

void EndpointEchoTestManager::EndpointEchoDataFlowSourceCallback::
    onSourceCreated(const chre::DataFlowSourceBase &source, pw::Status status) {
  LOGI("Source created: status=%d, dataFlowId=%" PRIu32,
       static_cast<int>(status.code()), source.dataFlowId());

  if (!status.ok()) {
    LOGE("Failed to create echo data flow, status=%d",
         static_cast<int>(status.code()));
    if (mManager.mPerformanceTestInProgress) {
      mManager.sendNanoappToHostPerformanceTestStatus(false);
    } else {
      mManager.failTest("Failed to create echo data flow");
    }
    return;
  }

  if (mManager.mPerformanceTestInProgress) {
    LOGI("Adding host sink to Nanoapp-to-host data flow");
    uint32_t highWatermark =
        std::max<uint32_t>(1, kMaxQueueCapacityBytes / 2);
    chreDataFlowSinkPolicy policy{
        .newDataAlertPolicy =
            CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_HIGH_WATER_MARK,
        .newDataAlertPolicyData = {.highWatermark = highWatermark},
        .overwritePolicy = CHRE_DATA_FLOW_SINK_OVERWRITE_POLICY_DISALLOWED};
    status = source.addSinkAsync(CHRE_MSG_HUB_ID_ANDROID, mManager.mHostEndpointId, policy);
    if (!status.ok()) {
      LOGE("Failed to add host sink, status=%d", static_cast<int>(status.code()));
      mManager.sendNanoappToHostPerformanceTestStatus(false);
    }
    return;
  }

  // Add a sink to the data flow.
  bool isVariableDataFlow =
      mManager.mVariableDataFlowSource.has_value() &&
      mManager.mVariableDataFlowSource->dataFlowId() == source.dataFlowId();
  TLOGI("Adding sink to data flow (variable-size data: %d)",
        isVariableDataFlow);
  chreDataFlowSinkPolicy policy{
      .newDataAlertPolicy = CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_STREAMING,
      .newDataAlertPolicyData = {0},
      .overwritePolicy = CHRE_DATA_FLOW_SINK_OVERWRITE_POLICY_DISALLOWED};
  uint64_t hubId = isVariableDataFlow ? mManager.mVariableDataFlowSink->hubId()
                                      : mManager.mDataFlowSink->hubId();
  status =
      source.addSinkAsync(hubId, mManager.mMessageDataFlowEndpointId, policy);
  if (!status.ok()) {
    TLOGE("Failed to add sink to data flow, status=%d",
          static_cast<int>(status.code()));
    mManager.failTest("Failed to add sink to data flow");
  }
}

void EndpointEchoTestManager::EndpointEchoDataFlowSourceCallback::
    onSinkConfigured(const chre::DataFlowSourceBase & /* source */,
                     uint64_t /* sinkHubId */, uint64_t /* sinkEndpointId */,
                     pw::Status status) {
  LOGI("Sink configured: status=%d", static_cast<int>(status.code()));

  if (!status.ok()) {
    LOGE("Failed to configure echo data flow sink, status=%d",
         static_cast<int>(status.code()));
    if (mManager.mPerformanceTestInProgress) {
      mManager.sendNanoappToHostPerformanceTestStatus(false);
    } else {
      mManager.failTest("Failed to configure echo data flow sink");
    }
    return;
  }

  if (mManager.mPerformanceTestInProgress) {
    LOGI("Nanoapp-to-host sink configured. Pushing elements...");
    mManager.pushNanoappToHostPerformanceElements();
    return;
  }

  mManager.mIsRemoteSinkConfigured = true;
}

void EndpointEchoTestManager::EndpointEchoDataFlowSourceCallback::onSinkStopped(
    const chre::DataFlowSourceBase &source, uint64_t sinkHubId,
    uint64_t sinkEndpointId) {
  bool sourceMatch = false;
  if (mManager.mIsFixedSizeDataFlow && mManager.mDataFlowSource.has_value() &&
      mManager.mDataFlowSource->dataFlowId() == source.dataFlowId()) {
    sourceMatch = true;
  } else if (!mManager.mIsFixedSizeDataFlow && mManager.mVariableDataFlowSource.has_value() &&
             mManager.mVariableDataFlowSource->dataFlowId() == source.dataFlowId()) {
    sourceMatch = true;
  }

  if (mManager.mPerformanceTestInProgress && sourceMatch &&
      sinkHubId == CHRE_MSG_HUB_ID_ANDROID &&
      sinkEndpointId == mManager.mHostEndpointId) {
    if (mManager.mPushedAllElements) {
      LOGI("Sink stopped after pushing all elements. Completing test.");
      mManager.sendNanoappToHostPerformanceTestStatus(true);
    } else {
      LOGW("Unexpected sink stopped during performance test");
      mManager.sendNanoappToHostPerformanceTestStatus(false);
    }
    mManager.resetNanoappToHostPerformanceSources();
    return;
  }

  if (mManager.mPerformanceTestInProgress) {
    LOGW("onSinkStopped for nanoapp-to-host performance test but match failed");
    return;
  }

  TLOGI("Data flow sink stopped");
  mManager.mEchoDataFlowSinkStopped = true;
  mManager.closeDataFlows();
}

void EndpointEchoTestManager::EndpointEchoDataFlowSourceCallback::onDataAlert(
    const chre::DataFlowSourceBase & /* source */) {
  if (mManager.mPerformanceTestInProgress) {
    if (!mManager.mPushedAllElements) {
      mManager.pushNanoappToHostPerformanceElementsRemaining();
    }
    return;
  }

  if (!mManager.mIsRemoteSinkConfigured) {
    TLOGE("Received data flow alert before sink configure done");
    mManager.failTest("Received data flow alert before sink configure done");
    return;
  }
  TLOGI("Received data flow alert for source");
}

void EndpointEchoTestManager::startPerformanceTest(
    const chre_rpc_PerformanceTestConfig &config,
    EndpointEchoTestService::ServerWriter<chre_rpc_PerformanceTestResult>
        &&writer) {
  if (mPerformanceTestInProgress) {
    TLOGE("Performance test already in progress");
    return;
  }
  mPerformanceTestInProgress = true;

  // Reset any existing data flow interfaces to avoid interfering with
  // performance tests.
  closeDataFlows();

  mExpectedElements = config.num_elements;
  mIsFixedSizeDataFlow = config.is_fixed_size;
  mMinElementSize = config.min_element_size;
  mMaxElementSize = config.max_element_size;

  mPerformanceDataBuffer = chre::MakeUniqueArray<uint8_t[]>(mMaxElementSize);
  CHRE_ASSERT_NOT_NULL(mPerformanceDataBuffer.get());

  mElementsReceivedCount = 0;
  mStartTimestampNs = 0;
  mPerformanceTestWriter = std::move(writer);

  // Send initial ACK
  chre_rpc_PerformanceTestResult ack =
      chre_rpc_PerformanceTestResult_init_default;
  ack.is_ack = true;
  ack.is_success = true;
  setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  CHRE_ASSERT(mPerformanceTestWriter->Write(ack).ok());
}

void EndpointEchoTestManager::startNanoappToHostPerformanceTest(
    const chre_rpc_PerformanceTestConfig &config,
    EndpointEchoTestService::ServerWriter<chre_rpc_PerformanceTestResult>
        &&writer) {
  if (mPerformanceTestInProgress) {
    LOGE("Performance test already in progress");
    return;
  }
  mPerformanceTestInProgress = true;

  closeDataFlows();

  mExpectedElements = config.num_elements;
  mIsFixedSizeDataFlow = config.is_fixed_size;
  mMinElementSize = config.min_element_size;
  mMaxElementSize = config.max_element_size;

  mPerformanceDataBuffer = chre::MakeUniqueArray<uint8_t[]>(mMaxElementSize);
  mPerformanceGenerator = chre::SimpleRandom(kRandomSeed);
  CHRE_ASSERT_NOT_NULL(mPerformanceDataBuffer.get());

  mElementsReceivedCount = 0;
  mElementsPushedCount = 0;
  mPushedAllElements = false;
  mPerformanceTestWriter = std::move(writer);

  // Send initial ACK
  chre_rpc_PerformanceTestResult ack =
      chre_rpc_PerformanceTestResult_init_default;
  ack.is_ack = true;
  ack.is_success = true;
  setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  CHRE_ASSERT(mPerformanceTestWriter->Write(ack).ok());

  if (mHostEndpointId == 0) {
    LOGE("Host endpoint ID not known. Did host-to-nanoapp test run first?");
    sendNanoappToHostPerformanceTestStatus(false);
    return;
  }

  uint32_t currentMin =
      mExpectedElements *
      (mIsFixedSizeDataFlow ? mMaxElementSize : mMinElementSize);
  uint32_t currentMax =
      mIsFixedSizeDataFlow ? currentMin : mExpectedElements * mMaxElementSize;
  uint32_t minCapacityBytes = std::min(currentMin, kMaxQueueCapacityBytes);
  uint32_t maxCapacityBytes = std::min(currentMax, kMaxQueueCapacityBytes);

  if (mIsFixedSizeDataFlow) {
    LOGI("Creating Nanoapp-to-host fixed source: minCap=%" PRIu32
         ", maxCap=%" PRIu32,
         minCapacityBytes, maxCapacityBytes);
    auto source = chre::DataFlowSource<uint8_t>::createAsync(
        CHRE_DATA_FLOW_SINK_DOMAIN_HOST_AVAILABLE,
        /* minAverageWriteIntervalNs= */ 0,
        /* maxAverageWriteBandwidthBytesPerSecond= */ 0,
        CHRE_MESSAGE_PERMISSION_NONE, minCapacityBytes, maxCapacityBytes,
        "NanoappToHostPerfFixedSource", mSourceCallback);
    if (!source.ok()) {
      LOGE("Failed to create Nanoapp-to-host fixed source");
      sendNanoappToHostPerformanceTestStatus(false);
      return;
    }
    mDataFlowSource = std::move(source.value());
  } else {
    LOGI("Creating Nanoapp-to-host variable source: minCap=%" PRIu32
         ", maxCap=%" PRIu32,
         minCapacityBytes, maxCapacityBytes);
    auto source = chre::VariableDataFlowSource::createAsync(
        CHRE_DATA_FLOW_SINK_DOMAIN_HOST_AVAILABLE,
        /* minAverageWriteIntervalNs= */ 0,
        /* maxAverageWriteBandwidthBytesPerSecond= */ 0,
        CHRE_MESSAGE_PERMISSION_NONE, minCapacityBytes, maxCapacityBytes,
        "NanoappToHostPerfVarSource", mSourceCallback);
    if (!source.ok()) {
      LOGE("Failed to create Nanoapp-to-host variable source");
      sendNanoappToHostPerformanceTestStatus(false);
      return;
    }
    mVariableDataFlowSource = std::move(source.value());
  }
}

void EndpointEchoTestManager::resetNanoappToHostPerformanceSources() {
  mDataFlowSource.reset();
  mVariableDataFlowSource.reset();
  mPerformanceDataBuffer.reset();
}

void EndpointEchoTestManager::sendNanoappToHostPerformanceTestStatus(
    bool success) {
  if (!mPerformanceTestWriter.has_value()) {
    LOGE("No writer available to send nanoapp-to-host performance test status");
    return;
  }

  chre_rpc_PerformanceTestResult result =
      chre_rpc_PerformanceTestResult_init_default;
  result.is_ack = false;
  result.is_success = success;
  result.elapsed_time_ns = 0;

  setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  CHRE_ASSERT(mPerformanceTestWriter->Write(result).ok());
  setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  mPerformanceTestWriter->Finish();
  mPerformanceTestInProgress = false;

  if (!success) {
    resetNanoappToHostPerformanceSources();
  }
}

void EndpointEchoTestManager::pushNanoappToHostPerformanceElements() {
  LOGI("Starting Nanoapp-to-host elements push: expected=%" PRIu32
       ", fixed=%d, min=%" PRIu32 ", max=%" PRIu32,
       mExpectedElements, mIsFixedSizeDataFlow, mMinElementSize,
       mMaxElementSize);

  for (uint32_t i = 0; i < mMaxElementSize; i++) {
    mPerformanceDataBuffer[i] = (uint8_t)(i % 2);
  }

  pushNanoappToHostPerformanceElementsRemaining();
}

void EndpointEchoTestManager::pushNanoappToHostPerformanceElementsRemaining() {
  if (!mPerformanceTestInProgress) {
    return;
  }
  if (mIsFixedSizeDataFlow && !mDataFlowSource.has_value()) {
    return;
  }
  if (!mIsFixedSizeDataFlow && !mVariableDataFlowSource.has_value()) {
    return;
  }

  uint32_t batchCount = 0;
  while (mElementsPushedCount < mExpectedElements &&
         batchCount < kMaxBatchPushCount) {
    uint32_t elementSize =
        mIsFixedSizeDataFlow
            ? mMaxElementSize
            : mMinElementSize + mPerformanceGenerator() %
                                    (mMaxElementSize - mMinElementSize + 1);

    if (mIsFixedSizeDataFlow) {
      pw::span<const uint8_t> data(mPerformanceDataBuffer.get(), elementSize);
      auto pushResult = mDataFlowSource->push(data, /* allOrNothing= */ true);
      if (!pushResult.ok()) {
        if (pushResult.status() == pw::Status::Unavailable()) {
          LOGI("Fixed source queue full at element %" PRIu32 ". Yielding.",
               mElementsPushedCount);
          return;
        }
        LOGE("Failed to push fixed element %" PRIu32 ", status=%d",
             mElementsPushedCount,
             static_cast<int>(pushResult.status().code()));
        sendNanoappToHostPerformanceTestStatus(false);
        return;
      }
    } else {
      pw::span<const std::byte> data(
          reinterpret_cast<const std::byte *>(mPerformanceDataBuffer.get()),
          elementSize);
      auto status = mVariableDataFlowSource->push(data);
      if (!status.ok()) {
        if (status == pw::Status::Unavailable()) {
          LOGI("Variable source queue full at element %" PRIu32 ". Yielding.",
               mElementsPushedCount);
          return;
        }
        LOGE("Failed to push variable element %" PRIu32 ", status=%d",
             mElementsPushedCount, static_cast<int>(status.code()));
        sendNanoappToHostPerformanceTestStatus(false);
        return;
      }
    }

    ++mElementsPushedCount;
    ++batchCount;
  }

  if (mElementsPushedCount < mExpectedElements) {
    chreSendEvent(kPushPerformanceElementsEvent, /* eventData= */ nullptr,
                  /* freeCallback= */ nullptr, chreGetInstanceId());
    return;
  }

  LOGI("Done pushing Nanoapp-to-host elements. Total elements: %" PRIu32,
       mElementsPushedCount);
  mPushedAllElements = true;
}
