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

#ifndef ENDPOINT_ECHO_TEST_INITIATOR_MANAGER_H_
#define ENDPOINT_ECHO_TEST_INITIATOR_MANAGER_H_

#include <cinttypes>
#include <cstdint>

#include "chre/util/optional.h"
#include "chre/util/pigweed/rpc_server.h"
#include "chre/util/singleton.h"
#include "chre/util/time.h"
#include "chre_api/chre.h"
#include "endpoint_echo_test_initiator.rpc.pb.h"

class EndpointEchoTestInitiatorService final
    : public chre::rpc::pw_rpc::nanopb::EndpointEchoTestInitiatorService::
          Service<EndpointEchoTestInitiatorService> {
 public:
  void RunNanoappToNanoappTest(
      const google_protobuf_Empty &request,
      ServerWriter<chre_rpc_InitiatorReturnStatus> &writer);
};

/**
 * Handles requests for the Endpoint Echo Test Initiator nanoapp.
 */
class EndpointEchoTestInitiatorManager {
 public:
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
   * Starts the nanoapp-to-nanoapp test.
   * @param writer            The writer to use to send the test status.
   */
  void startTest(EndpointEchoTestInitiatorService::ServerWriter<
                 chre_rpc_InitiatorReturnStatus> &&writer);

 private:
  /** The service descriptor for the echo service to connect to. */
  constexpr static char kTestEchoServiceDescriptor[] =
      "android.hardware.contexthub.test.EchoService";

  /** The nanoapp ID of the echo service to connect to. */
  constexpr static uint64_t kTestEchoNanoappId = 0x476f6f6754000012;

  /** The timeout for the test. */
  constexpr static chre::Nanoseconds kTestTimeout =
      chre::Nanoseconds(10 * chre::kOneSecondInNanoseconds);

  /** The phases of the test. */
  enum class TestPhase {
    kWaitForServiceReady,
    kOpenSession,
    kSendMessage,
    kCloseSession,
  };

  /**
   * Handle a CHRE event for the nanoapp -> nanoapp test path.
   *
   * @param eventType           the type of the event.
   * @param eventData           the data for the event.
   * @return                    true if the event was handled, false otherwise.
   */
  bool handleEventNanoappToNanoappTest(uint16_t eventType,
                                       const void *eventData);

  /** Runs the nanoapp-initiated part of the test. */
  void runNanoappToNanoappTest(TestPhase phase);

  /**
   * Sends the test status to the host using the provided writer.
   * @param writer The writer to use to send the test status.
   * @param success Whether the test passed.
   * @param errorMessage The error message if the test failed.
   */
  void sendTestStatus(EndpointEchoTestInitiatorService::ServerWriter<
                          chre_rpc_InitiatorReturnStatus> &writer,
                      bool success, const char *errorMessage);

  /**
   * Sends the test status to the host using the internal writer.
   * @param success Whether the test passed.
   * @param errorMessage The error message if the test failed.
   */
  void sendTestStatus(bool success, const char *errorMessage);

  /** Sends a test pass status to the host. */
  void passTest();

  /** Sends a test fail status to the host. */
  void failTest(const char *errorMessage);

  /** pw_rpc service used to process the RPCs. */
  EndpointEchoTestInitiatorService mEndpointEchoTestInitiatorService;

  /** RPC server. */
  chre::RpcServer mServer;

  /** The timer handle for the test. */
  uint32_t mTimerHandle = CHRE_TIMER_INVALID;

  /** The writer to use to send the test status. */
  chre::Optional<EndpointEchoTestInitiatorService::ServerWriter<
      chre_rpc_InitiatorReturnStatus>>
      mWriter;

  /** Whether the nanoapp-to-nanoapp test is in progress. */
  bool mTestInProgress = false;

  /** The current phase of the test. */
  TestPhase mPhase = TestPhase::kWaitForServiceReady;

  /** Whether the target service is discovered and ready. */
  bool mTargetServiceReady = false;

  /** Whether the target endpoint is discovered and ready. */
  bool mTargetEndpointReady = false;

  /** The hub ID of the discovered service. */
  uint64_t mTargetHubId = 0;

  /** The endpoint ID of the discovered service. */
  uint64_t mTargetEndpointId = 0;

  /** The session ID for the echo service. */
  uint16_t mSessionId = CHRE_MSG_SESSION_ID_INVALID;

  /** The message to send for the test. */
  uint8_t mMessageBuffer[10];
};

typedef chre::Singleton<EndpointEchoTestInitiatorManager>
    EndpointEchoTestInitiatorManagerSingleton;

#endif  // ENDPOINT_ECHO_TEST_INITIATOR_MANAGER_H_