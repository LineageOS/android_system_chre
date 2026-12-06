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

#include "endpoint_echo_test_initiator_manager.h"

#ifndef LOG_TAG
#define LOG_TAG "[EndpointEchoTestInitiator]"
#endif

#include "chre/util/nanoapp/tagged_log.h"
#include "chre_api/chre.h"

#include "pb.h"
#include "pb_encode.h"

#include <cstring>
#include <utility>

void EndpointEchoTestInitiatorService::RunNanoappToNanoappTest(
    const google_protobuf_Empty & /* request */,
    EndpointEchoTestInitiatorService::ServerWriter<
        chre_rpc_InitiatorReturnStatus> &writer) {
  EndpointEchoTestInitiatorManagerSingleton::get()->startTest(
      std::move(writer));
}

bool EndpointEchoTestInitiatorManager::start() {
  bool endpointSupported = (chreGetCapabilities() &
                            CHRE_CAPABILITIES_GENERIC_ENDPOINT_MESSAGES) != 0;
  if (endpointSupported) {
    chre::RpcServer::Service service = {
        .service = mEndpointEchoTestInitiatorService,
        .id = 0xb157d6b46418c40c,
        .version = 0x01000000};
    if (!mServer.registerServices(1, &service)) {
      TLOGE("Error while registering the service");
      return false;
    }
  }
  return true;
}

void EndpointEchoTestInitiatorManager::end() {
  bool endpointSupported = (chreGetCapabilities() &
                            CHRE_CAPABILITIES_GENERIC_ENDPOINT_MESSAGES) != 0;
  if (endpointSupported) {
    chreMsgConfigureEndpointReadyEvents(CHRE_MSG_HUB_ID_ANY, kTestEchoNanoappId,
                                        /* enable= */ false);
    chreMsgConfigureServiceReadyEvents(
        CHRE_MSG_HUB_ID_ANY, kTestEchoServiceDescriptor, /* enable= */ false);
  }
  mServer.close();
}

void EndpointEchoTestInitiatorManager::handleEvent(uint32_t senderInstanceId,
                                                   uint16_t eventType,
                                                   const void *eventData) {
  mServer.handleEvent(senderInstanceId, eventType, eventData);

  if (handleEventNanoappToNanoappTest(eventType, eventData)) {
    return;
  }
}

void EndpointEchoTestInitiatorManager::startTest(
    EndpointEchoTestInitiatorService::ServerWriter<
        chre_rpc_InitiatorReturnStatus> &&writer) {
  if (mTestInProgress) {
    TLOGE("Test already in progress");
    sendTestStatus(writer, /* success= */ false, "Test already in progress");
    return;
  }

  TLOGD("Started nanoapp-to-nanoapp message echo test");

  mTestInProgress = true;
  mWriter = std::move(writer);
  mTimerHandle =
      chreTimerSet(kTestTimeout.toRawNanoseconds(), /* cookie= */ nullptr,
                   /* oneShot= */ true);
  if (mTimerHandle == CHRE_TIMER_INVALID) {
    failTest("Failed to set test timeout timer");
    return;
  }

  if (!chreMsgConfigureEndpointReadyEvents(
          CHRE_MSG_HUB_ID_ANY, kTestEchoNanoappId, /* enable= */ true) ||
      !chreMsgConfigureServiceReadyEvents(CHRE_MSG_HUB_ID_ANY,
                                          kTestEchoServiceDescriptor,
                                          /* enable= */ true)) {
    failTest("Failed to configure ready events");
    return;
  }

  runNanoappToNanoappTest(TestPhase::kWaitForServiceReady);
}

bool EndpointEchoTestInitiatorManager::handleEventNanoappToNanoappTest(
    uint16_t eventType, const void *eventData) {
  switch (eventType) {
    case CHRE_EVENT_MSG_ENDPOINT_READY: {
      auto *endpointInfo =
          static_cast<const chreMsgEndpointReadyEvent *>(eventData);
      if (endpointInfo->endpointId == kTestEchoNanoappId) {
        TLOGD("Discovered test echo endpoint");
        mTargetHubId = endpointInfo->hubId;
        mTargetEndpointId = endpointInfo->endpointId;
        mTargetEndpointReady = true;

        if (mTestInProgress && mPhase == TestPhase::kWaitForServiceReady &&
            mTargetServiceReady) {
          runNanoappToNanoappTest(TestPhase::kOpenSession);
        }
      }
      return true;
    }
    case CHRE_EVENT_MSG_SERVICE_READY: {
      auto *serviceInfo =
          static_cast<const chreMsgServiceReadyEvent *>(eventData);
      if (std::strcmp(serviceInfo->serviceDescriptor,
                      kTestEchoServiceDescriptor) == 0) {
        TLOGD("Discovered test echo service");
        mTargetHubId = serviceInfo->hubId;
        mTargetEndpointId = serviceInfo->endpointId;
        mTargetServiceReady = true;

        if (mTestInProgress && mPhase == TestPhase::kWaitForServiceReady &&
            mTargetEndpointReady) {
          runNanoappToNanoappTest(TestPhase::kOpenSession);
        }
      }
      return true;
    }
    case CHRE_EVENT_MSG_SESSION_OPENED: {
      if (!mTestInProgress) {
        return false;
      }
      auto *info = static_cast<const chreMsgSessionInfo *>(eventData);
      if (info->hubId != mTargetHubId ||
          info->endpointId != mTargetEndpointId ||
          std::strcmp(info->serviceDescriptor, kTestEchoServiceDescriptor) !=
              0) {
        failTest("Received session opened event for invalid session");
      } else {
        mSessionId = info->sessionId;
        if (mSessionId == CHRE_MSG_SESSION_ID_INVALID) {
          failTest(
              "Received a corrupted session opened event with an invalid "
              "session ID");
        } else {
          runNanoappToNanoappTest(TestPhase::kSendMessage);
        }
      }
      return true;
    }
    case CHRE_EVENT_MSG_SESSION_CLOSED: {
      if (!mTestInProgress) {
        return false;
      }
      if (mSessionId == CHRE_MSG_SESSION_ID_INVALID) {
        failTest("Session open rejected by the target nanoapp");
      } else {
        auto *info = static_cast<const chreMsgSessionInfo *>(eventData);
        if (info->sessionId != mSessionId) {
          failTest("Received session closed event for invalid session");
        } else {
          mSessionId = CHRE_MSG_SESSION_ID_INVALID;
          if (mPhase == TestPhase::kCloseSession) {
            passTest();
          } else {
            failTest("Session closed prematurely by the target");
          }
        }
      }
      return true;
    }
    case CHRE_EVENT_MSG_FROM_ENDPOINT: {
      if (!mTestInProgress) {
        return false;
      }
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

      runNanoappToNanoappTest(TestPhase::kCloseSession);
      return true;
    }
    case CHRE_EVENT_TIMER: {
      if (!mTestInProgress) {
        return false;
      }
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

void EndpointEchoTestInitiatorManager::runNanoappToNanoappTest(
    TestPhase phase) {
  mPhase = phase;
  switch (phase) {
    case TestPhase::kWaitForServiceReady: {
      if (mTargetServiceReady && mTargetEndpointReady) {
        runNanoappToNanoappTest(TestPhase::kOpenSession);
      }
      break;
    }
    case TestPhase::kOpenSession: {
      bool success = chreMsgSessionOpenAsync(mTargetHubId, mTargetEndpointId,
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
      bool success = chreMsgSessionCloseAsync(mSessionId);
      if (!success) {
        failTest("Failed to close session");
      }
      break;
    }
    default: {
      failTest("Invalid test part");
    }
  }
}

void EndpointEchoTestInitiatorManager::sendTestStatus(
    EndpointEchoTestInitiatorService::ServerWriter<
        chre_rpc_InitiatorReturnStatus> &writer,
    bool success, const char *errorMessage) {
  chre_rpc_InitiatorReturnStatus status =
      chre_rpc_InitiatorReturnStatus_init_default;
  status.status = success;

  status.error_message.funcs.encode = [](pb_ostream_t *stream,
                                         const pb_field_t *field,
                                         void *const *arg) {
    const char *msg = static_cast<const char *>(*arg);
    if (msg == nullptr) {
      return true;
    }
    return pb_encode_tag_for_field(stream, field) &&
           pb_encode_string(stream, reinterpret_cast<const pb_byte_t *>(msg),
                            std::strlen(msg));
  };
  status.error_message.arg = const_cast<char *>(errorMessage);

  mServer.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
  if (writer.Write(status) != pw::OkStatus()) {
    TLOGE("Failed to send test status");
  } else {
    mServer.setPermissionForNextMessage(CHRE_MESSAGE_PERMISSION_NONE);
    writer.Finish();
  }
}

void EndpointEchoTestInitiatorManager::sendTestStatus(
    bool success, const char *errorMessage) {
  if (!mWriter.has_value()) {
    TLOGE("No writer available to send test status");
    return;
  }

  if (mTimerHandle != CHRE_TIMER_INVALID) {
    chreTimerCancel(mTimerHandle);
    mTimerHandle = CHRE_TIMER_INVALID;
  }

  chreMsgConfigureEndpointReadyEvents(CHRE_MSG_HUB_ID_ANY, kTestEchoNanoappId,
                                      /* enable= */ false);
  chreMsgConfigureServiceReadyEvents(
      CHRE_MSG_HUB_ID_ANY, kTestEchoServiceDescriptor, /* enable= */ false);

  sendTestStatus(*mWriter, success, errorMessage);
  mWriter.reset();

  mTestInProgress = false;
  mTargetEndpointReady = false;
  mTargetServiceReady = false;

  TLOGD("Finished nanoapp-to-nanoapp message test");
}

void EndpointEchoTestInitiatorManager::passTest() {
  sendTestStatus(/* success= */ true, /* errorMessage= */ "");
}

void EndpointEchoTestInitiatorManager::failTest(const char *errorMessage) {
  sendTestStatus(/* success= */ false, errorMessage);
}
