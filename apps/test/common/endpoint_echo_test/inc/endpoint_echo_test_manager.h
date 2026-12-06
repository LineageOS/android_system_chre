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

#ifndef ENDPOINT_ECHO_TEST_MANAGER_H_
#define ENDPOINT_ECHO_TEST_MANAGER_H_

#include <cinttypes>
#include <cstdint>

#include "chre/util/nanoapp/assert.h"
#include "chre/util/nanoapp/data_flow_manager.h"
#include "chre/util/nanoapp/data_flow_sink.h"
#include "chre/util/nanoapp/data_flow_source.h"
#include "chre/util/optional.h"
#include "chre/util/pigweed/rpc_server.h"
#include "chre/util/random.h"
#include "chre/util/singleton.h"
#include "chre/util/time.h"
#include "chre/util/unique_ptr.h"
#include "chre_api/chre.h"
#include "endpoint_echo_test.rpc.pb.h"

class EndpointEchoTestService final
    : public chre::rpc::pw_rpc::nanopb::EndpointEchoTestService::Service<
          EndpointEchoTestService> {
 public:
  void RunNanoappToHostTest(const google_protobuf_Empty &request,
                            ServerWriter<chre_rpc_ReturnStatus> &writer);

  void RunNanoappGetEndpointInfoTest(
      const chre_rpc_HostEndpointInfo &request,
      ServerWriter<chre_rpc_ReturnStatus> &writer);

  void RunHostToNanoappPerformanceTest(
      const chre_rpc_PerformanceTestConfig &request,
      ServerWriter<chre_rpc_PerformanceTestResult> &writer);

  void RunNanoappToHostPerformanceTest(
      const chre_rpc_PerformanceTestConfig &request,
      ServerWriter<chre_rpc_PerformanceTestResult> &writer);
};

/**
 * Handles requests for the Endpoint Echo Test nanoapp.
 */
class EndpointEchoTestManager : public chre::DataFlowGeneralCallback {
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
   * Sets the permission for the next server message.
   *
   * @params permission Bitmasked CHRE_MESSAGE_PERMISSION_.
   */
  void setPermissionForNextMessage(uint32_t permission);

  /**
   * Starts the nanoapp-initiated part of the test. If hostEndpointInfo
   * is provided, starts the sequence to verify endpoint info; otherwise,
   * starts the sequence to test endpoint echo.
   * @param writer            The writer to use to send the test status.
   * @param hostEndpointInfo  The expected host endpoint info.
   */
  void startTest(
      EndpointEchoTestService::ServerWriter<chre_rpc_ReturnStatus> &&writer,
      chre::Optional<chre_rpc_HostEndpointInfo> hostEndpointInfo =
          chre::Optional<chre_rpc_HostEndpointInfo>());

  /**
   * Starts the performance test stream.
   */
  void startPerformanceTest(
      const chre_rpc_PerformanceTestConfig &config,
      EndpointEchoTestService::ServerWriter<chre_rpc_PerformanceTestResult>
          &&writer);

  /**
   * Starts the nanoapp-to-host performance test stream.
   */
  void startNanoappToHostPerformanceTest(
      const chre_rpc_PerformanceTestConfig &config,
      EndpointEchoTestService::ServerWriter<chre_rpc_PerformanceTestResult>
          &&writer);

 private:
  /** The service descriptor for the echo service. */
  constexpr static char kTestEchoServiceDescriptor[] =
      "android.hardware.contexthub.test.EchoService";

  /** The echo test service used for endpoint messaging. */
  constexpr static chreMsgServiceInfo kTestEchoService = {
      .majorVersion = 1,
      .minorVersion = 0,
      .serviceDescriptor = kTestEchoServiceDescriptor,
      .serviceFormat = chreMsgEndpointServiceFormat::
          CHRE_MSG_ENDPOINT_SERVICE_FORMAT_CUSTOM};

  /** The timeout for the test. */
  constexpr static chre::Nanoseconds kTestTimeout =
      chre::Nanoseconds(5 * chre::kOneSecondInNanoseconds);

  /** The seed for the random number generator. */
  constexpr static uint32_t kRandomSeed = 0xDEADBEEF;

  /** The maximum queue capacity in bytes for performance tests. */
  constexpr static uint32_t kMaxQueueCapacityBytes = 100000;

  /** The maximum number of elements to push in a single batch before yielding.
   */
  constexpr static uint32_t kMaxBatchPushCount = 1000;

  /** Custom event to re-trigger pushing performance elements on the event loop.
   */
  constexpr static uint16_t kPushPerformanceElementsEvent =
      CHRE_EVENT_FIRST_USER_VALUE + 1;

  /** The phases of the test. */
  enum class TestPhase {
    kWaitForService,
    kOpenSession,
    kSendMessage,
    kCloseSession,
  };

  /**
   * Handle a CHRE event for the nanoapp -> host -> nanoapp test path.
   *
   * @param senderInstanceId    the instand ID that sent the event.
   * @param eventType           the type of the event.
   * @param eventData           the data for the event.
   * @return                    true if the event was handled, false otherwise.
   */
  bool handleEventNanoappToHostTest(uint32_t senderInstanceId,
                                    uint16_t eventType, const void *eventData);

  /**
   * Handle a CHRE event for the host -> nanoapp -> host test path.
   *
   * @param senderInstanceId    the instand ID that sent the event.
   * @param eventType           the type of the event.
   * @param eventData           the data for the event.
   * @return                    true if the event was handled, false otherwise.
   */
  bool handleEventHostToNanoappTest(uint32_t senderInstanceId,
                                    uint16_t eventType, const void *eventData);

  /**
   * Callback invoked on a CHRE_EVENT_DATA_FLOW_SINK_CREATED event.
   *
   * @param info The info associated with the sink creation.
   */
  void onDataFlowSinkRegistered(const chreDataFlowSinkInfo &info) override;

  /**
   * Initializes the variable size data flow.
   * @param info The info associated with the sink creation.
   */
  bool initVariableSizeDataFlow(const chreDataFlowSinkInfo &info);

  /**
   * Initializes the fixed size data flow.
   * @param info The info associated with the sink creation.
   */
  bool initFixedSizeDataFlow(const chreDataFlowSinkInfo &info);

  /**
   * Handles the data alert for the variable size data flow.
   */
  void handleVariableSizeDataAlert();

  /**
   * Handles the data alert for the fixed size data flow.
   */
  void handleFixedSizeDataAlert();

  /**
   * Handles the data alert for the variable size data flow during performance
   * test.
   */
  void handleVariableSizePerformanceDataAlert();

  /**
   * Handles the data alert for the fixed size data flow during performance
   * test.
   */
  void handleFixedSizePerformanceDataAlert();

  /**
   * Handles overall performance test data alerts.
   */
  void handlePerformanceDataAlert(const chre::DataFlowSinkBase &sink);

  /**
   * Closes and resets all data flow sinks and sources.
   *
   * This should be called when both the source and sink sides of the data flow
   * have signaled that they are stopped to ensure resources are properly
   * released.
   */
  void closeDataFlows();

  /** Runs the nanoapp-initiated part of the test. */
  void runNanoappToHostTest(TestPhase phase);

  /** Sends the performance test status to the host. */
  void sendPerformanceTestStatus(bool success, uint64_t elapsedNs = 0);

  /** Sends the nanoapp-to-host performance test status to the host. */
  void sendNanoappToHostPerformanceTestStatus(bool success);

  /** Resets the nanoapp-to-host performance test sources and buffers. */
  void resetNanoappToHostPerformanceSources();

  /** Pushes nanoapp-to-host performance test elements. */
  void pushNanoappToHostPerformanceElements();
  void pushNanoappToHostPerformanceElementsRemaining();

  /**
   * Sends the test status to the host using the provided writer.
   * @param writer The writer to use to send the test status.
   * @param success Whether the test passed.
   * @param errorMessage The error message if the test failed.
   */
  void sendTestStatus(
      EndpointEchoTestService::ServerWriter<chre_rpc_ReturnStatus> &writer,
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

  /**
   * Validates the endpoint info against the expected values in the request.
   * @param info The session info containing the hub ID and endpoint ID.
   */
  void validateEndpointInfo(const chreMsgSessionInfo *info);

  /**
   * Concrete implementation of the callback interface for data flow sources.
   */
  class EndpointEchoDataFlowSourceCallback
      : public chre::DataFlowSourceCallback {
   public:
    explicit EndpointEchoDataFlowSourceCallback(
        EndpointEchoTestManager &manager)
        : mManager(manager) {}

    void onSourceCreated(const chre::DataFlowSourceBase &source,
                         pw::Status status) override;

    void onSinkConfigured(const chre::DataFlowSourceBase &source,
                          uint64_t sinkHubId, uint64_t sinkEndpointId,
                          pw::Status status) override;

    void onSinkStopped(const chre::DataFlowSourceBase &source,
                       uint64_t sinkHubId, uint64_t sinkEndpointId) override;

    void onDataAlert(const chre::DataFlowSourceBase &source) override;

   private:
    EndpointEchoTestManager &mManager;
  };

  /**
   * Concrete implementation of the callback interface for data flow sinks.
   */
  class EndpointEchoDataFlowSinkCallback : public chre::DataFlowSinkCallback {
   public:
    explicit EndpointEchoDataFlowSinkCallback(EndpointEchoTestManager &manager)
        : mManager(manager) {}

    void onDataAlert(const chre::DataFlowSinkBase &sink) override;

    void onSourceStopped(const chre::DataFlowSinkBase &sink) override;

   private:
    EndpointEchoTestManager &mManager;
  };

  EndpointEchoDataFlowSourceCallback mSourceCallback{*this};
  EndpointEchoDataFlowSinkCallback mSinkCallback{*this};

  /** pw_rpc service used to process the RPCs. */
  EndpointEchoTestService mEndpointEchoTestService;

  /** RPC server. */
  chre::RpcServer mServer;

  /** The open session for the echo service. */
  chre::Optional<chreMsgSessionInfo> mOpenSession;

  /** The timer handle for the test. */
  uint32_t mTimerHandle = CHRE_TIMER_INVALID;

  /** The writer to use to send the test status. */
  chre::Optional<EndpointEchoTestService::ServerWriter<chre_rpc_ReturnStatus>>
      mWriter;

  /** Whether the nanoapp-initiated part of the test is in progress. */
  bool mNanoappToHostTestInProgress = false;

  /** The session ID for the echo service. */
  uint16_t mSessionId = CHRE_MSG_SESSION_ID_INVALID;

  /** The rpc request received for endpoint info verification. */
  chre::Optional<chre_rpc_HostEndpointInfo> mHostEndpointInfo;

  /** The message to send for the test. */
  uint8_t mMessageBuffer[10];

  /** Performance testing members. */
  bool mPerformanceTestInProgress = false;
  uint64_t mHostEndpointId = 0;
  uint32_t mExpectedElements = 0;
  uint32_t mElementsReceivedCount = 0;
  uint64_t mStartTimestampNs = 0;
  bool mIsFixedSizeDataFlow = false;
  uint32_t mMinElementSize = 0;
  uint32_t mMaxElementSize = 0;
  chre::UniquePtr<uint8_t[]> mPerformanceDataBuffer;
  chre::Optional<
      EndpointEchoTestService::ServerWriter<chre_rpc_PerformanceTestResult>>
      mPerformanceTestWriter;

  bool mPushedAllElements = false;
  uint32_t mElementsPushedCount = 0;
  chre::SimpleRandom mPerformanceGenerator;

  /** Data Flow members for echoing. */
  uint64_t mMessageDataFlowEndpointId = 0;
  uint32_t mPerformanceDataFlowElementSize = 0;

  chre::Optional<chre::DataFlowSink<uint8_t>> mDataFlowSink;
  chre::Optional<chre::VariableDataFlowSink> mVariableDataFlowSink;
  chre::Optional<chre::DataFlowSource<uint8_t>> mDataFlowSource;
  chre::Optional<chre::VariableDataFlowSource> mVariableDataFlowSource;

  bool mMessageDataFlowStopped = false;
  bool mEchoDataFlowSinkStopped = false;
  bool mIsRemoteSinkConfigured = false;
};

typedef chre::Singleton<EndpointEchoTestManager>
    EndpointEchoTestManagerSingleton;

#endif  // ENDPOINT_ECHO_TEST_MANAGER_H_
