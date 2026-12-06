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

#include <atomic>

#include "chre/platform/linux/debug_dump_helper.h"
#include "chre/platform/linux/system_time.h"
#include "chre/util/dynamic_vector.h"
#include "chre/util/system/message_common_types.h"
#include "chre/util/system/message_hub_callback_v2.h"
#include "chre/util/system/message_router_mocks.h"
#include "chre_api/chre.h"
#include "data_flow/data_flow_allocator.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "inc/test_util.h"
#include "test_base.h"
#include "test_event.h"

#include <condition_variable>
#include <mutex>

namespace chre {
namespace {

using ::chre::message::DataFlowAlert;
using ::chre::message::DataFlowId;
using ::chre::message::DataFlowSinkRegistration;
using ::chre::message::DataFlowSinkUnregistration;
using ::chre::message::DataFlowStopped;
using ::chre::message::Endpoint;
using ::chre::message::EndpointId;
using ::chre::message::EndpointInfo;
using ::chre::message::EndpointType;
using ::chre::message::MessageHubId;
using ::chre::message::MessageHubInfo;
using ::chre::message::MessageRouter;
using ::chre::message::MessageRouterSingleton;
using ::chre::message::MockMessageHubCallbackV2;
using ::chre::message::Reason;
using ::chre::message::ServiceInfo;
using ::chre::message::Session;
using ::chre::message::SESSION_ID_INVALID;
using ::chre::message::SessionId;
using ::chre::platform_linux::overrideMonotonicTime;
using ::chre::platform_linux::SystemTimeOverride;
using ::testing::_;
using ::testing::Invoke;
using ::testing::Return;

constexpr uint64_t kTestHubId = 0x1234567812345678;
constexpr uint64_t kTestEndpointId = 0x8765432187654321;

constexpr int32_t kRegionId = 0;
constexpr size_t kRegionSize = 1024 * 1024;
std::byte gRegionBuffer[kRegionSize];
pw::span<std::byte> gRegionSpan(gRegionBuffer, gRegionBuffer + kRegionSize);

class MockHostCallback : public HostMessageHubManager::HostCallback {
 public:
  MOCK_METHOD(void, onReset, (), (override));
  MOCK_METHOD(void, onHubRegistered, (const MessageHubInfo &), (override));
  MOCK_METHOD(void, onHubUnregistered, (MessageHubId), (override));
  MOCK_METHOD(void, onEndpointRegistered, (MessageHubId, const EndpointInfo &),
              (override));
  MOCK_METHOD(void, onEndpointService,
              (MessageHubId, EndpointId, const ServiceInfo &), (override));
  MOCK_METHOD(void, onEndpointReady, (MessageHubId, EndpointId), (override));
  MOCK_METHOD(void, onEndpointUnregistered, (MessageHubId, EndpointId),
              (override));
  MOCK_METHOD(bool, onMessageReceived,
              (MessageHubId, SessionId, pw::UniquePtr<std::byte[]> &&, uint32_t,
               uint32_t),
              (override));
  MOCK_METHOD(bool, onMessageDeliveryStatus,
              (MessageHubId, SessionId, uint32_t, uint8_t), (override));
  MOCK_METHOD(void, onSessionOpenRequest, (const Session &), (override));
  MOCK_METHOD(void, onSessionOpened, (MessageHubId, SessionId), (override));
  MOCK_METHOD(void, onSessionClosed, (MessageHubId, SessionId, Reason),
              (override));

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
  MOCK_METHOD(void, onRegisterDataFlowSink, (DataFlowSinkRegistration &&),
              (override));
  MOCK_METHOD(void, onDataFlowSinkUnregistered,
              (const DataFlowSinkUnregistration &), (override));
  MOCK_METHOD(void, onDataFlowStopped, (const DataFlowStopped &), (override));
  MOCK_METHOD(void, onDataFlowAlert, (const DataFlowAlert &), (override));
#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED
};

//! Returns the allocator for the region.
pw::Allocator *getAllocator() {
  static ::android::contexthub::data_flow::DataFlowAllocator sAllocator(
      gRegionSpan);
  return &sAllocator;
}

CREATE_CHRE_TEST_EVENT(TEST_CREATE_FIXED_DATA_FLOW, 0);
CREATE_CHRE_TEST_EVENT(TEST_CREATE_FIXED_DATA_FLOW_2, 1);
CREATE_CHRE_TEST_EVENT(TEST_CREATE_DATA_FLOW_TO_HOST, 2);
CREATE_CHRE_TEST_EVENT(TEST_CREATE_VARIABLE_DATA_FLOW, 3);
CREATE_CHRE_TEST_EVENT(TEST_DESTROY_DATA_FLOW, 4);
CREATE_CHRE_TEST_EVENT(TEST_CREATE_WITH_NULL_NAME, 5);
CREATE_CHRE_TEST_EVENT(TEST_CREATE_WITH_UNGRANTED_PERMISSION, 6);
CREATE_CHRE_TEST_EVENT(TEST_DESTROY_INVALID_DATA_FLOW, 7);
CREATE_CHRE_TEST_EVENT(TEST_DESTROY_UNOWNED_DATA_FLOW, 8);
CREATE_CHRE_TEST_EVENT(TEST_CREATE_WITH_DUPLICATE_NAME, 9);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_ADD_SINK_NO_MESSAGE, 10);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_ADD_SINK_WITH_MESSAGE, 11);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_CONFIGURE_SINK, 12);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_RESERVE, 13);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_COMMIT, 14);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_PUSH, 15);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_GET_SIZE_EMPTY, 16);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_GET_CAPACITY_EMPTY, 17);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_GET_SIZE_ONE_ELEMENT, 18);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_GET_CAPACITY_ONE_ELEMENT, 19);
CREATE_CHRE_TEST_EVENT(TEST_SINK_ENABLE, 20);
CREATE_CHRE_TEST_EVENT(TEST_SINK_GET_STATE_OK, 21);
CREATE_CHRE_TEST_EVENT(TEST_SINK_POP, 22);
CREATE_CHRE_TEST_EVENT(TEST_SINK_PEEK_AND_RELEASE, 23);
CREATE_CHRE_TEST_EVENT(TEST_SINK_DISABLE, 24);
CREATE_CHRE_TEST_EVENT(TEST_REMOTE_SINK_UNREGISTERED, 25);
CREATE_CHRE_TEST_EVENT(TEST_CREATE_FIXED_DATA_FLOW_OPTIMIZED, 26);
CREATE_CHRE_TEST_EVENT(TEST_CREATE_VARIABLE_DATA_FLOW_OPTIMIZED, 27);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_ADD_SINK_PERIODIC, 28);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_CONFIGURE_SINK_PERIODIC_UPDATE, 29);
CREATE_CHRE_TEST_EVENT(TEST_SOURCE_CONFIGURE_SINK_NEVER, 30);
CREATE_CHRE_TEST_EVENT(TEST_FLUSH, 31);

class DataFlowTestApp : public TestNanoapp {
 public:
  DataFlowTestApp(uint32_t &dataFlowId, const TestNanoappInfo &info,
                  SessionId *sessionId = nullptr,
                  uint32_t *expectedDataFlowStoppedId = nullptr)
      : TestNanoapp(info),
        mDataFlowId(dataFlowId),
        mSessionId(sessionId),
        mExpectedDataFlowStoppedId(expectedDataFlowStoppedId),
        mExpectExactCapacity(false) {}

  void setTargetSink(uint64_t hubId, uint64_t endpointId) {
    mTargetHubId = hubId;
    mTargetEndpointId = endpointId;
  }

  void setExpectedSource(uint64_t hubId, uint64_t endpointId) {
    mExpectedSourceHubId = hubId;
    mExpectedSourceEndpointId = endpointId;
  }

  void setValidateSourceOnSinkEvents(bool validate) {
    mValidateSourceOnSinkEvents = validate;
  }

  void setAlertCount(std::atomic<uint32_t> *alertCount) {
    mAlertCount = alertCount;
  }

  void handleEvent(uint32_t, uint16_t eventType,
                   const void *eventData) override {
    switch (eventType) {
      case CHRE_EVENT_DATA_FLOW_CREATED: {
        auto *info = static_cast<const chreDataFlowCreatedInfo *>(eventData);
        EXPECT_EQ(info->status, CHRE_STATUS_OK);
        if (mExpectExactCapacity) {
          EXPECT_EQ(info->minCapacity, mExpectedMinCapacity);
        } else {
          EXPECT_GE(info->minCapacity, mExpectedMinCapacity);
        }
        EXPECT_EQ(info->sinkDomains, mExpectedSinkDomains);
        EXPECT_EQ(info->permissions, mExpectedPermissions);
        EXPECT_EQ(info->dataFlowId, mDataFlowId);
        triggerWait(CHRE_EVENT_DATA_FLOW_CREATED);
        break;
      }
      case CHRE_EVENT_DATA_FLOW_STOPPED: {
        auto *info = static_cast<const chreDataFlowStoppedInfo *>(eventData);
        if (mExpectedDataFlowStoppedId != nullptr) {
          EXPECT_EQ(info->dataFlowId, *mExpectedDataFlowStoppedId);
        }
        TestEventQueueSingleton::get()->pushEvent(CHRE_EVENT_DATA_FLOW_STOPPED);
        break;
      }
      case CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE: {
        auto *info =
            static_cast<const chreDataFlowSinkConfigureInfo *>(eventData);
        EXPECT_EQ(info->status, CHRE_STATUS_OK);
        EXPECT_EQ(info->dataFlowId, mDataFlowId);
        EXPECT_EQ(info->hubId, mTargetHubId);
        EXPECT_EQ(info->endpointId, mTargetEndpointId);
        triggerWait(CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);
        break;
      }
      case CHRE_EVENT_DATA_FLOW_SINK_CREATED: {
        auto *info = static_cast<const chreDataFlowSinkInfo *>(eventData);
        if (mValidateSourceOnSinkEvents) {
          EXPECT_EQ(info->hubId, mExpectedSourceHubId);
          EXPECT_EQ(info->endpointId, mExpectedSourceEndpointId);
        }
        mSinkHubId = info->hubId;
        mSinkDataFlowId = info->dataFlowId;
        TestEventQueueSingleton::get()->pushEvent(
            CHRE_EVENT_DATA_FLOW_SINK_CREATED);
        break;
      }
      case CHRE_EVENT_DATA_FLOW_SINK_STOPPED: {
        auto *info = static_cast<const chreDataFlowSinkInfo *>(eventData);
        if (mValidateSourceOnSinkEvents) {
          EXPECT_EQ(info->hubId, mExpectedSourceHubId);
          EXPECT_EQ(info->endpointId, mExpectedSourceEndpointId);
          EXPECT_EQ(info->dataFlowId, mDataFlowId);
          EXPECT_EQ(info->elementSize, 10);
          EXPECT_EQ(info->alignment, 4);
          EXPECT_EQ(info->messageFromEndpointData, nullptr);
        }
        TestEventQueueSingleton::get()->pushEvent(
            CHRE_EVENT_DATA_FLOW_SINK_STOPPED);
        break;
      }
      case CHRE_EVENT_DATA_FLOW_INVALIDATED: {
        auto *info = static_cast<const chreDataFlowInvalidated *>(eventData);
        EXPECT_EQ(info->dataFlowId, mDataFlowId);
        TestEventQueueSingleton::get()->pushEvent(
            CHRE_EVENT_DATA_FLOW_INVALIDATED);
        break;
      }
      case CHRE_EVENT_DATA_FLOW_ALERT: {
        auto *info = static_cast<const chreDataFlowNewDataAlert *>(eventData);
        if (mValidateSourceOnSinkEvents) {
          EXPECT_EQ(info->hubId, mExpectedSourceHubId);
        }
        if (mAlertCount != nullptr) {
          (*mAlertCount)++;
        }
        TestEventQueueSingleton::get()->pushEvent(CHRE_EVENT_DATA_FLOW_ALERT);
        break;
      }
      case CHRE_EVENT_TEST_EVENT: {
        auto *event = static_cast<const TestEvent *>(eventData);
        switch (event->type) {
          case TEST_CREATE_FIXED_DATA_FLOW: {
            mExpectedMinCapacity = 100;
            mExpectedSinkDomains = CHRE_DATA_FLOW_SINK_DOMAIN_LOCAL_NANOAPP;
            mExpectedPermissions = CHRE_MESSAGE_PERMISSION_NONE;

            uint32_t status = chreDataFlowCreateAsync(
                /*sinkDomains=*/mExpectedSinkDomains,
                /*minAverageWriteIntervalNs=*/1000,
                /*maxAverageWriteBandwidthBytesPerSecond=*/1000,
                mExpectedPermissions,
                /*elementSize=*/10, /*alignment=*/4, /*minElementCount=*/10,
                /*maxElementCount=*/10, "test_data_flow", &mDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            break;
          }
          case TEST_CREATE_FIXED_DATA_FLOW_OPTIMIZED: {
            mExpectedMinCapacity = 200;
            mExpectedSinkDomains = CHRE_DATA_FLOW_SINK_DOMAIN_LOCAL_NANOAPP;
            mExpectedPermissions = CHRE_MESSAGE_PERMISSION_NONE;
            mExpectExactCapacity = true;

            uint32_t status = chreDataFlowCreateAsync(
                /*sinkDomains=*/mExpectedSinkDomains,
                /*minAverageWriteIntervalNs=*/1000,
                /*maxAverageWriteBandwidthBytesPerSecond=*/1000,
                mExpectedPermissions,
                /*elementSize=*/10, /*alignment=*/4, /*minElementCount=*/10,
                /*maxElementCount=*/10, "test_data_flow_opt", &mDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            break;
          }
          case TEST_CREATE_VARIABLE_DATA_FLOW_OPTIMIZED: {
            mExpectedMinCapacity = 192;
            mExpectedSinkDomains = CHRE_DATA_FLOW_SINK_DOMAIN_LOCAL_NANOAPP;
            mExpectedPermissions = CHRE_MESSAGE_PERMISSION_NONE;
            mExpectExactCapacity = true;

            uint32_t status = chreDataFlowCreateAsync(
                /*sinkDomains=*/mExpectedSinkDomains,
                /*minAverageWriteIntervalNs=*/1000,
                /*maxAverageWriteBandwidthBytesPerSecond=*/1000,
                mExpectedPermissions,
                /*elementSize=*/CHRE_DATA_FLOW_ELEMENT_SIZE_VARIABLE,
                /*alignment=*/CHRE_DATA_FLOW_ELEMENT_ALIGNMENT_UNALIGNED,
                /*minElementCount=*/10,
                /*maxElementCount=*/100, "test_data_flow_var_opt",
                &mDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            break;
          }
          case TEST_CREATE_FIXED_DATA_FLOW_2: {
            mExpectedMinCapacity = 100;
            mExpectedSinkDomains = CHRE_DATA_FLOW_SINK_DOMAIN_LOCAL_NANOAPP;
            mExpectedPermissions = CHRE_MESSAGE_PERMISSION_NONE;

            uint32_t status = chreDataFlowCreateAsync(
                /*sinkDomains=*/mExpectedSinkDomains,
                /*minAverageWriteIntervalNs=*/1000,
                /*maxAverageWriteBandwidthBytesPerSecond=*/1000,
                mExpectedPermissions,
                /*elementSize=*/10, /*alignment=*/4, /*minElementCount=*/10,
                /*maxElementCount=*/10, "test_data_flow_2", &mDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            break;
          }
          case TEST_CREATE_DATA_FLOW_TO_HOST: {
            mExpectedMinCapacity = 100;
            mExpectedSinkDomains = CHRE_DATA_FLOW_SINK_DOMAIN_HOST_AVAILABLE;
            mExpectedPermissions = CHRE_MESSAGE_PERMISSION_NONE;

            uint32_t status = chreDataFlowCreateAsync(
                /*sinkDomains=*/mExpectedSinkDomains,
                /*minAverageWriteIntervalNs=*/1000,
                /*maxAverageWriteBandwidthBytesPerSecond=*/1000,
                mExpectedPermissions,
                /*elementSize=*/10, /*alignment=*/4, /*minElementCount=*/10,
                /*maxElementCount=*/10, "test_data_flow_to_host", &mDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            break;
          }
          case TEST_CREATE_VARIABLE_DATA_FLOW: {
            mExpectedMinCapacity = 10;
            mExpectedSinkDomains = CHRE_DATA_FLOW_SINK_DOMAIN_LOCAL_NANOAPP;
            mExpectedPermissions = CHRE_MESSAGE_PERMISSION_NONE;

            uint32_t status = chreDataFlowCreateAsync(
                /*sinkDomains=*/mExpectedSinkDomains,
                /*minAverageWriteIntervalNs=*/1000,
                /*maxAverageWriteBandwidthBytesPerSecond=*/1000,
                mExpectedPermissions,
                /*elementSize=*/CHRE_DATA_FLOW_ELEMENT_SIZE_VARIABLE,
                /*alignment=*/CHRE_DATA_FLOW_ELEMENT_ALIGNMENT_UNALIGNED,
                /*minElementCount=*/10,
                /*maxElementCount=*/100, "test_data_flow", &mDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            break;
          }
          case TEST_DESTROY_DATA_FLOW: {
            uint32_t status = chreDataFlowDestroy(mDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            triggerWait(TEST_DESTROY_DATA_FLOW);
            break;
          }
          case TEST_CREATE_WITH_NULL_NAME: {
            uint32_t status = chreDataFlowCreateAsync(
                /*sinkDomains=*/CHRE_DATA_FLOW_SINK_DOMAIN_LOCAL_NANOAPP,
                /*minAverageWriteIntervalNs=*/1000,
                /*maxAverageWriteBandwidthBytesPerSecond=*/1000,
                /*sinkPermissions=*/CHRE_MESSAGE_PERMISSION_NONE,
                /*elementSize=*/10, /*alignment=*/4, /*minElementCount=*/10,
                /*maxElementCount=*/10, /*name=*/nullptr, &mDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_INVALID_ARGUMENT);
            triggerWait(TEST_CREATE_WITH_NULL_NAME);
            break;
          }
          case TEST_CREATE_WITH_UNGRANTED_PERMISSION: {
            uint32_t status = chreDataFlowCreateAsync(
                /*sinkDomains=*/CHRE_DATA_FLOW_SINK_DOMAIN_LOCAL_NANOAPP,
                /*minAverageWriteIntervalNs=*/1000,
                /*maxAverageWriteBandwidthBytesPerSecond=*/1000,
                /*sinkPermissions=*/CHRE_MESSAGE_PERMISSION_AUDIO,
                /*elementSize=*/10, /*alignment=*/4, /*minElementCount=*/10,
                /*maxElementCount=*/10, "test_data_flow", &mDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_PERMISSION_DENIED);
            triggerWait(TEST_CREATE_WITH_UNGRANTED_PERMISSION);
            break;
          }
          case TEST_DESTROY_INVALID_DATA_FLOW: {
            uint32_t status = chreDataFlowDestroy(CHRE_DATA_FLOW_ID_INVALID);
            EXPECT_EQ(status, CHRE_STATUS_NOT_FOUND);
            triggerWait(TEST_DESTROY_INVALID_DATA_FLOW);
            break;
          }
          case TEST_DESTROY_UNOWNED_DATA_FLOW: {
            uint32_t status = chreDataFlowDestroy(mDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_PERMISSION_DENIED);
            triggerWait(TEST_DESTROY_UNOWNED_DATA_FLOW);
            break;
          }
          case TEST_CREATE_WITH_DUPLICATE_NAME: {
            uint32_t status = chreDataFlowCreateAsync(
                /*sinkDomains=*/CHRE_DATA_FLOW_SINK_DOMAIN_LOCAL_NANOAPP,
                /*minAverageWriteIntervalNs=*/1000,
                /*maxAverageWriteBandwidthBytesPerSecond=*/1000,
                /*sinkPermissions=*/CHRE_MESSAGE_PERMISSION_NONE,
                /*elementSize=*/10, /*alignment=*/4, /*minElementCount=*/10,
                /*maxElementCount=*/10, "test_data_flow", &mDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_ALREADY_EXISTS);
            triggerWait(TEST_CREATE_WITH_DUPLICATE_NAME);
            break;
          }
          case TEST_SOURCE_ADD_SINK_NO_MESSAGE: {
            chreDataFlowSinkPolicy policy = {};
            policy.overwritePolicy =
                CHRE_DATA_FLOW_SINK_OVERWRITE_POLICY_ALLOWED;
            policy.newDataAlertPolicy =
                CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_NEVER;

            uint32_t status = chreDataFlowSourceAddSinkAsync(
                /*hubId=*/mTargetHubId, /*endpointId=*/mTargetEndpointId,
                /*dataFlowId=*/mDataFlowId, &policy);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            break;
          }
          case TEST_SOURCE_ADD_SINK_PERIODIC: {
            chreDataFlowSinkPolicy policy = {};
            policy.overwritePolicy =
                CHRE_DATA_FLOW_SINK_OVERWRITE_POLICY_ALLOWED;
            policy.newDataAlertPolicy =
                CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_PERIODIC;
            policy.newDataAlertPolicyData.periodMs = 200;

            uint32_t status = chreDataFlowSourceAddSinkAsync(
                /*hubId=*/mTargetHubId, /*endpointId=*/mTargetEndpointId,
                /*dataFlowId=*/mDataFlowId, &policy);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            break;
          }
          case TEST_SOURCE_ADD_SINK_WITH_MESSAGE: {
            chreDataFlowSinkPolicy policy = {};
            policy.overwritePolicy =
                CHRE_DATA_FLOW_SINK_OVERWRITE_POLICY_ALLOWED;
            policy.newDataAlertPolicy =
                CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_NEVER;

            uint32_t *msgData =
                static_cast<uint32_t *>(chreHeapAlloc(4 * sizeof(uint32_t)));
            msgData[0] = 1;
            msgData[1] = 2;
            msgData[2] = 3;
            msgData[3] = 4;

            EXPECT_NE(mSessionId, nullptr);
            uint32_t status = chreDataFlowSourceAddSinkOverSessionAsync(
                /*hubId=*/mTargetHubId, /*endpointId=*/mTargetEndpointId,
                /*dataFlowId=*/mDataFlowId, &policy, msgData,
                /*messageSize=*/4 * sizeof(uint32_t), /*messageType=*/123,
                /*sessionId=*/*mSessionId, CHRE_MESSAGE_PERMISSION_NONE,
                [](void *message, size_t /*messageSize*/) {
                  chreHeapFree(message);
                });
            EXPECT_EQ(status, CHRE_STATUS_OK);
            break;
          }
          case TEST_SOURCE_CONFIGURE_SINK: {
            chreDataFlowSinkPolicy policy = {};
            policy.overwritePolicy =
                CHRE_DATA_FLOW_SINK_OVERWRITE_POLICY_ALLOWED;
            policy.newDataAlertPolicy =
                CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_PERIODIC;
            policy.newDataAlertPolicyData.periodMs = 1000;

            uint32_t status = chreDataFlowSourceConfigureSink(
                /*hubId=*/mTargetHubId, /*endpointId=*/mTargetEndpointId,
                /*dataFlowId=*/mDataFlowId, &policy);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            triggerWait(TEST_SOURCE_CONFIGURE_SINK);
            break;
          }
          case TEST_SOURCE_CONFIGURE_SINK_PERIODIC_UPDATE: {
            chreDataFlowSinkPolicy policy = {};
            policy.overwritePolicy =
                CHRE_DATA_FLOW_SINK_OVERWRITE_POLICY_ALLOWED;
            policy.newDataAlertPolicy =
                CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_PERIODIC;
            policy.newDataAlertPolicyData.periodMs = 500;

            uint32_t status = chreDataFlowSourceConfigureSink(
                /*hubId=*/mTargetHubId, /*endpointId=*/mTargetEndpointId,
                /*dataFlowId=*/mDataFlowId, &policy);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            triggerWait(TEST_SOURCE_CONFIGURE_SINK_PERIODIC_UPDATE);
            break;
          }
          case TEST_SOURCE_CONFIGURE_SINK_NEVER: {
            chreDataFlowSinkPolicy policy = {};
            policy.overwritePolicy =
                CHRE_DATA_FLOW_SINK_OVERWRITE_POLICY_ALLOWED;
            policy.newDataAlertPolicy =
                CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_NEVER;

            uint32_t status = chreDataFlowSourceConfigureSink(
                /*hubId=*/mTargetHubId, /*endpointId=*/mTargetEndpointId,
                /*dataFlowId=*/mDataFlowId, &policy);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            triggerWait(TEST_SOURCE_CONFIGURE_SINK_NEVER);
            break;
          }
          case TEST_FLUSH: {
            triggerWait(TEST_FLUSH);
            break;
          }
          case TEST_SOURCE_RESERVE: {
            void *data = nullptr;
            uint32_t reservedBytes = 0;
            uint32_t status = chreDataFlowSourceReserve(
                /*dataFlowId=*/mDataFlowId, /*numBytes=*/10, &data,
                &reservedBytes);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_NE(data, nullptr);
            EXPECT_EQ(reservedBytes, 10);
            if (data != nullptr && reservedBytes >= 10) {
              const char msg[] = "DEADBEEF\0";
              memcpy(data, msg, 10);
            }
            triggerWait(TEST_SOURCE_RESERVE);
            break;
          }
          case TEST_SOURCE_COMMIT: {
            uint32_t status = chreDataFlowSourceCommit(
                /*dataFlowId=*/mDataFlowId, /*numBytes=*/10);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            triggerWait(TEST_SOURCE_COMMIT);
            break;
          }
          case TEST_SOURCE_PUSH: {
            uint8_t data[10];
            memcpy(data, "DEADBEEF\0", 10);
            uint32_t numberOfBytesPushed = 0;
            uint32_t status = chreDataFlowSourcePush(
                /*dataFlowId=*/mDataFlowId, data, /*numBytes=*/sizeof(data),
                /*allOrNothing=*/true, &numberOfBytesPushed);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(numberOfBytesPushed, sizeof(data));
            triggerWait(TEST_SOURCE_PUSH);
            break;
          }
          case TEST_SOURCE_GET_SIZE_EMPTY: {
            uint32_t size = 0;
            uint32_t status = chreDataFlowSourceGetSize(
                /*dataFlowId=*/mDataFlowId, /*includeReserved=*/false, &size);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(size, 0);
            triggerWait(TEST_SOURCE_GET_SIZE_EMPTY);
            break;
          }
          case TEST_SOURCE_GET_CAPACITY_EMPTY: {
            uint32_t capacity = 0;
            uint32_t status = chreDataFlowSourceGetCapacity(
                /*dataFlowId=*/mDataFlowId, &capacity);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(capacity, 200);  // 20 elements max (optimized from 10)
            triggerWait(TEST_SOURCE_GET_CAPACITY_EMPTY);
            break;
          }
          case TEST_SOURCE_GET_SIZE_ONE_ELEMENT: {
            uint32_t size = 0;
            uint32_t status = chreDataFlowSourceGetSize(
                /*dataFlowId=*/mDataFlowId, /*includeReserved=*/false, &size);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(size, 10);  // 1 element pushed
            triggerWait(TEST_SOURCE_GET_SIZE_ONE_ELEMENT);
            break;
          }
          case TEST_SOURCE_GET_CAPACITY_ONE_ELEMENT: {
            uint32_t capacity = 0;
            uint32_t status = chreDataFlowSourceGetCapacity(
                /*dataFlowId=*/mDataFlowId, &capacity);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(capacity,
                      200);  // capacity shouldn't change (optimized from 100)
            triggerWait(TEST_SOURCE_GET_CAPACITY_ONE_ELEMENT);
            break;
          }
          case TEST_SINK_ENABLE: {
            uint32_t status =
                chreDataFlowSinkEnable(mSinkHubId, mSinkDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            triggerWait(TEST_SINK_ENABLE);
            break;
          }
          case TEST_SINK_GET_STATE_OK: {
            uint32_t status =
                chreDataFlowSinkGetState(mSinkHubId, mSinkDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            triggerWait(TEST_SINK_GET_STATE_OK);
            break;
          }
          case TEST_SINK_POP: {
            uint32_t offset = 0;
            uint32_t status =
                chreDataFlowSinkGetOffset(mSinkHubId, mSinkDataFlowId, &offset);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(offset, 10 * sizeof(uint32_t));

            uint32_t buffer[10];
            uint32_t numBytes = sizeof(buffer);
            status = chreDataFlowSinkPop(mSinkHubId, mSinkDataFlowId, buffer,
                                         &numBytes);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(numBytes, 10 * sizeof(uint32_t));
            for (auto i = 0; i < std::size(buffer); i++) {
              EXPECT_EQ(buffer[i], i);
            }

            status =
                chreDataFlowSinkGetOffset(mSinkHubId, mSinkDataFlowId, &offset);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(offset, 0);
            triggerWait(TEST_SINK_POP);
            break;
          }
          case TEST_SINK_PEEK_AND_RELEASE: {
            uint32_t offset = 0;
            uint32_t status =
                chreDataFlowSinkGetOffset(mSinkHubId, mSinkDataFlowId, &offset);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(offset, 10 * sizeof(uint32_t));

            const void *data;
            uint32_t numBytes = 0;
            status = chreDataFlowSinkPeek(
                mSinkHubId, mSinkDataFlowId,
                /*numRequestedBytes=*/10 * sizeof(uint32_t), &data, &numBytes);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(numBytes, 10 * sizeof(uint32_t));
            for (auto i = 0; i < 10; i++) {
              EXPECT_EQ(reinterpret_cast<const uint32_t *>(data)[i], i);
            }

            status =
                chreDataFlowSinkGetOffset(mSinkHubId, mSinkDataFlowId, &offset);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(offset, 10 * sizeof(uint32_t));

            status =
                chreDataFlowSinkRelease(mSinkHubId, mSinkDataFlowId,
                                        /*numBytes=*/10 * sizeof(uint32_t));
            EXPECT_EQ(status, CHRE_STATUS_OK);

            status =
                chreDataFlowSinkGetOffset(mSinkHubId, mSinkDataFlowId, &offset);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            EXPECT_EQ(offset, 0);
            triggerWait(TEST_SINK_PEEK_AND_RELEASE);
            break;
          }
          case TEST_SINK_DISABLE: {
            uint32_t status =
                chreDataFlowSinkDisable(mSinkHubId, mSinkDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_OK);
            status = chreDataFlowSinkGetState(mSinkHubId, mSinkDataFlowId);
            EXPECT_EQ(status, CHRE_STATUS_NOT_FOUND);
            triggerWait(TEST_SINK_DISABLE);
            break;
          }
        }
      }
    }
  }

 private:
  uint32_t &mDataFlowId;
  SessionId *mSessionId;
  uint32_t mExpectedMinCapacity = 0;
  uint32_t mExpectedSinkDomains = 0;
  uint32_t mExpectedPermissions = 0;

  uint64_t mSinkHubId = 0;
  uint32_t mSinkDataFlowId = 0;

  uint64_t mTargetHubId = kTestHubId;
  uint64_t mTargetEndpointId = kTestEndpointId;

  uint64_t mExpectedSourceHubId = kTestHubId;
  uint64_t mExpectedSourceEndpointId = kTestEndpointId;
  bool mValidateSourceOnSinkEvents = true;
  uint32_t *mExpectedDataFlowStoppedId = nullptr;
  bool mExpectExactCapacity = false;
  std::atomic<uint32_t> *mAlertCount = nullptr;
};

class DataFlowTestApp2 : public DataFlowTestApp {
 public:
  DataFlowTestApp2(uint32_t &dataFlowId, const TestNanoappInfo &info,
                   SessionId *sessionId = nullptr)
      : DataFlowTestApp(dataFlowId, info, sessionId) {}
};

class DataFlowTest : public SingleThreadTestBase {
 protected:
  void TearDown() override {
    mProducer.reset();
    mMessageHub.reset();
    mHubCallback = nullptr;
    if (EventLoopManagerSingleton::isInitialized()) {
      EventLoopManagerSingleton::get()
          ->getSharedDataRegionManager()
          .clearRegion();
    }
    SingleThreadTestBase::TearDown();
  }
  // Callback registered with HostMessageHubManager. Must outlive it.
  testing::NiceMock<MockHostCallback> mMockHostCallback;
  pw::IntrusivePtr<testing::NiceMock<MockMessageHubCallbackV2>> mHubCallback;

  std::optional<MessageRouter::MessageHub> mMessageHub;
  android::contexthub::data_flow::DataNotifier mDataNotifier;
  std::optional<android::contexthub::data_flow::UntypedProducer> mProducer;

  void setupNanoappSink(uint32_t dataFlowId, uint64_t &appId,
                        uint32_t *expectedDataFlowStoppedId = nullptr) {
    TestNanoappInfo info = {.name = "SinkTest", .id = 0x5678};
    auto app = MakeUnique<DataFlowTestApp>(dataFlowId, info, nullptr,
                                           expectedDataFlowStoppedId);
    app->setExpectedSource(kTestHubId, kTestEndpointId);
    appId = loadNanoapp(std::move(app));
    ASSERT_NE(getNanoappByAppId(appId), nullptr);

    // 1. Create a MessageHub for the host.
    if (mHubCallback == nullptr) {
      mHubCallback =
          pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();
    }
    std::optional<EndpointInfo> endpointInfo = EndpointInfo(
        kTestEndpointId, "test_endpoint", 1, EndpointType::HOST_NATIVE, 0);
    EXPECT_CALL(*mHubCallback, getEndpointInfo(kTestEndpointId))
        .WillRepeatedly(Return(endpointInfo));

    mMessageHub = MessageRouterSingleton::get()->registerMessageHubV2(
        {.id = kTestHubId,
         .name = "HOST_HUB",
         .sharedDataCapabilities = {.dataFlowsSupported = true}},
        mHubCallback);
    ASSERT_TRUE(mMessageHub.has_value());

    // 2. Create a producer.
    android::contexthub::data_flow::RemoteNotifyArgs notifyArgs{
        .fn =
            [this, dataFlowId](
                const android::contexthub::data_flow::RemoteEndpointId
                    &sinkId,
                bool waking) {
              Endpoint receiverEndpoint(sinkId.aidlId.hubId,
                                        sinkId.aidlId.endpointId);
              if (mMessageHub.has_value()) {
                mMessageHub->reportDataFlowAlert(
                    {.dataFlowId = {.hubId = kTestHubId,
                                    .id = dataFlowId},
                     .receiverEndpoints =
                         pw::span<Endpoint>(&receiverEndpoint, 1),
                     .waking = waking});
              }
            },
        .id = {.aidlId = {.hubId = kTestHubId,
                          .endpointId = static_cast<int64_t>(kTestEndpointId)}},
    };
    android::contexthub::data_flow::Region region;
    region.base = reinterpret_cast<uintptr_t>(gRegionBuffer);
    region.size = kRegionSize;
    EventLoopManagerSingleton::get()->getSharedDataRegionManager().setRegion(
        region);

    android::contexthub::data_flow::AllocatorRegion allocatorRegion;
    allocatorRegion.base = region.base;
    allocatorRegion.size = region.size;
    allocatorRegion.allocator = getAllocator();

    auto producerResult =
        android::contexthub::data_flow::UntypedProducer::createRemote(
            allocatorRegion, /*blockCapacity=*/32, /*elementSize=*/4,
            /*elementAlignment=*/4, /*maxBlockCount=*/4, /*minBlockCount=*/1,
            mDataNotifier, std::move(notifyArgs), /*memoryAccess=*/nullptr);
    ASSERT_TRUE(producerResult.ok());
    mProducer = std::move(producerResult.value());

    android::contexthub::data_flow::RemoteEndpointId remoteEndpointId = {
        .aidlId = {.hubId = ChreMessageHubManager::kChreMessageHubId,
                   .endpointId = static_cast<int64_t>(appId)}};
    android::contexthub::data_flow::ConsumerPolicyBuilder consumerPolicyBuilder;
    consumerPolicyBuilder.setNeverNotify();
    consumerPolicyBuilder.setOverwritable();
    auto consumerOffsetResult = mProducer->getConsumerManager().addConsumer(
        remoteEndpointId, consumerPolicyBuilder);
    ASSERT_TRUE(consumerOffsetResult.ok());

    // 3. Register the sink.
    DataFlowSinkRegistration registration;
    registration.dataFlowId = {.hubId = kTestHubId, .id = dataFlowId};
    registration.sourceId = Endpoint(kTestHubId, kTestEndpointId);
    registration.sinkId =
        Endpoint(ChreMessageHubManager::kChreMessageHubId, appId);
    registration.primaryRegionId = kRegionId;
    registration.metadataOffset = mProducer->getQueueOffset();
    registration.sinkMetadataRegionId = -1;
    registration.sinkMetadataOffset = consumerOffsetResult.value();
    mMessageHub->registerDataFlowSink(std::move(registration));

    // 4. Wait for the nanoapp to receive the sink created event.
    waitForEvent(CHRE_EVENT_DATA_FLOW_SINK_CREATED);

    // 5. Enable the sink.
    sendEventToNanoappAndWait(appId, TEST_SINK_ENABLE, TEST_SINK_ENABLE);

    // 6. Check that the sink is in a good state.
    sendEventToNanoappAndWait(appId, TEST_SINK_GET_STATE_OK,
                              TEST_SINK_GET_STATE_OK);
  }

  uint64_t loadAppAndCreateDataFlow(uint32_t &dataFlowId, const char *name,
                                    uint64_t id, uint16_t createEvent,
                                    uint64_t targetHubId = 0,
                                    uint64_t targetEndpointId = 0) {
    TestNanoappInfo info = {.name = name, .id = id};
    auto app = MakeUnique<DataFlowTestApp>(dataFlowId, info);
    if (targetHubId != 0 || targetEndpointId != 0) {
      app->setTargetSink(targetHubId, targetEndpointId);
    }
    uint64_t appId = loadNanoapp(std::move(app));
    EXPECT_NE(getNanoappByAppId(appId), nullptr);
    sendEventToNanoappAndWait(appId, createEvent, CHRE_EVENT_DATA_FLOW_CREATED);
    EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);
    return appId;
  }

  void setupMockMessageHub(const std::vector<EndpointInfo> &endpoints) {
    mHubCallback =
        pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();
    for (const auto &endpoint : endpoints) {
      EXPECT_CALL(*mHubCallback, getEndpointInfo(endpoint.id))
          .WillRepeatedly(Return(endpoint));
    }
    mMessageHub = MessageRouterSingleton::get()->registerMessageHubV2(
        {.id = kTestHubId,
         .name = "HOST_HUB",
         .sharedDataCapabilities = {.dataFlowsSupported = true}},
        mHubCallback);
    EXPECT_TRUE(mMessageHub.has_value());
  }
};

TEST_F(DataFlowTest, CreateAndDestroyFixedSizeDataFlow) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_DESTROY_DATA_FLOW,
                            TEST_DESTROY_DATA_FLOW);
}

TEST_F(DataFlowTest, CreateFixedSizeDataFlowOptimized) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTestOpt", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW_OPTIMIZED,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_DESTROY_DATA_FLOW,
                            TEST_DESTROY_DATA_FLOW);
}

TEST_F(DataFlowTest, CreateAndDestroyVariableSizeDataFlow) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_CREATE_VARIABLE_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_DESTROY_DATA_FLOW,
                            TEST_DESTROY_DATA_FLOW);
}

TEST_F(DataFlowTest, CreateVariableSizeDataFlowOptimized) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTestVarOpt", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_CREATE_VARIABLE_DATA_FLOW_OPTIMIZED,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_DESTROY_DATA_FLOW,
                            TEST_DESTROY_DATA_FLOW);
}

TEST_F(DataFlowTest, CreateWithNullNameReturnsInvalidArgument) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_CREATE_WITH_NULL_NAME,
                            TEST_CREATE_WITH_NULL_NAME);
}

TEST_F(DataFlowTest, CreateWithUngrantedPermissionReturnsPermissionDenied) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_CREATE_WITH_UNGRANTED_PERMISSION,
                            TEST_CREATE_WITH_UNGRANTED_PERMISSION);
}

TEST_F(DataFlowTest, DestroyInvalidDataFlowReturnsNotFound) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_DESTROY_INVALID_DATA_FLOW,
                            TEST_DESTROY_INVALID_DATA_FLOW);
}

TEST_F(DataFlowTest, DestroyUnownedDataFlowReturnsPermissionDenied) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info1 = {.name = "DataFlowTest1", .id = 0x1234};
  uint64_t appId1 = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info1));
  ASSERT_NE(getNanoappByAppId(appId1), nullptr);

  TestNanoappInfo info2 = {.name = "DataFlowTest2", .id = 0x1235};
  uint64_t appId2 =
      loadNanoapp(MakeUnique<DataFlowTestApp2>(dataFlowId, info2));
  ASSERT_NE(getNanoappByAppId(appId2), nullptr);

  sendEventToNanoappAndWait(appId1, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId2, TEST_DESTROY_UNOWNED_DATA_FLOW,
                            TEST_DESTROY_UNOWNED_DATA_FLOW);
}

TEST_F(DataFlowTest, EnsureRegionIsDeallocatedAfterDataFlowDestroyed) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  PlatformSharedDataRegionManagerBase *manager =
      reinterpret_cast<PlatformSharedDataRegionManagerBase *>(
          &EventLoopManagerSingleton::get()->getSharedDataRegionManager());
  manager->resetNumCallsToDeallocateRegion();

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_DESTROY_DATA_FLOW,
                            TEST_DESTROY_DATA_FLOW);
  EXPECT_EQ(manager->getNumCallsToDeallocateRegion(), 1);
  manager->resetNumCallsToDeallocateRegion();
}

TEST_F(DataFlowTest, RegionIsDeallocatedWhenAllDataFlowsAreDestroyed) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  PlatformSharedDataRegionManagerBase *manager =
      reinterpret_cast<PlatformSharedDataRegionManagerBase *>(
          &EventLoopManagerSingleton::get()->getSharedDataRegionManager());
  manager->resetNumCallsToDeallocateRegion();

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);
  uint32_t dataFlowId1 = dataFlowId;

  // Create a second data flow which will share the same region as the first on
  // the linux platform.
  dataFlowId = CHRE_DATA_FLOW_ID_INVALID;
  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW_2,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);
  uint32_t dataFlowId2 = dataFlowId;

  // Destroy the first data flow, but not the second. The region should not be
  // deallocated since it is still in use by the second data flow.
  dataFlowId = dataFlowId1;
  sendEventToNanoappAndWait(appId, TEST_DESTROY_DATA_FLOW,
                            TEST_DESTROY_DATA_FLOW);
  EXPECT_EQ(manager->getNumCallsToDeallocateRegion(), 0);

  // Now that the second data flow is destroyed, the region should be
  // deallocated.
  dataFlowId = dataFlowId2;
  sendEventToNanoappAndWait(appId, TEST_DESTROY_DATA_FLOW,
                            TEST_DESTROY_DATA_FLOW);
  EXPECT_EQ(manager->getNumCallsToDeallocateRegion(), 1);
  manager->resetNumCallsToDeallocateRegion();
}

TEST_F(DataFlowTest, SinkMetadataRegionRefCount) {
  uint32_t dataFlowId1 = CHRE_DATA_FLOW_ID_INVALID;
  uint32_t dataFlowId2 = CHRE_DATA_FLOW_ID_INVALID;

  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setSinkOnHubRequiresSeparateMetadataRegion(true);
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setUseNewRegionEachTime(true);
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .resetNumCallsToAllocateRegion();
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .resetNumCallsToDeallocateRegion();

  // Load Sink Nanoapp S (local endpoint).
  uint32_t currentExpectedId = CHRE_DATA_FLOW_ID_INVALID;
  uint32_t dummyDataFlowId = CHRE_DATA_FLOW_ID_INVALID;
  TestNanoappInfo infoS = {.name = "SinkS", .id = 0x1236};
  auto appS = MakeUnique<DataFlowTestApp>(dummyDataFlowId, infoS, nullptr,
                                          &currentExpectedId);
  // Sink nanoapp receives multiple SINK_CREATED events; don't validate source
  // in handleEvent to avoid expectation failures.
  appS->setValidateSourceOnSinkEvents(false);
  uint64_t appIdS = loadNanoapp(std::move(appS));
  ASSERT_NE(getNanoappByAppId(appIdS), nullptr);

  // Load Source Nanoapp A and setup target sink S.
  TestNanoappInfo infoA = {.name = "SourceA", .id = 0x1234};
  auto appA = MakeUnique<DataFlowTestApp>(dataFlowId1, infoA);
  appA->setTargetSink(ChreMessageHubManager::kChreMessageHubId, appIdS);
  uint64_t appIdA = loadNanoapp(std::move(appA));
  ASSERT_NE(getNanoappByAppId(appIdA), nullptr);

  // Load Source Nanoapp B and setup target sink S.
  TestNanoappInfo infoB = {.name = "SourceB", .id = 0x1235};
  auto appB = MakeUnique<DataFlowTestApp>(dataFlowId2, infoB);
  appB->setTargetSink(ChreMessageHubManager::kChreMessageHubId, appIdS);
  uint64_t appIdB = loadNanoapp(std::move(appB));
  ASSERT_NE(getNanoappByAppId(appIdB), nullptr);

  // Source A creates DataFlow A.
  sendEventToNanoappAndWait(appIdA, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId1, CHRE_DATA_FLOW_ID_INVALID);

  // Source B creates DataFlow B.
  sendEventToNanoappAndWait(appIdB, TEST_CREATE_FIXED_DATA_FLOW_2,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId2, CHRE_DATA_FLOW_ID_INVALID);

  // Source A adds Sink S to DataFlow A.
  sendEventToNanoappAndWait(appIdA, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);
  waitForEvent(CHRE_EVENT_DATA_FLOW_SINK_CREATED);
  sendEventToNanoappAndWait(appIdS, TEST_SINK_ENABLE, TEST_SINK_ENABLE);

  // Source B adds Sink S to DataFlow B.
  sendEventToNanoappAndWait(appIdB, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);
  waitForEvent(CHRE_EVENT_DATA_FLOW_SINK_CREATED);
  sendEventToNanoappAndWait(appIdS, TEST_SINK_ENABLE, TEST_SINK_ENABLE);

  // Source A destroys DataFlow A.
  // The sink nanoapp should receive a CHRE_EVENT_DATA_FLOW_STOPPED event.
  currentExpectedId = dataFlowId1;
  sendEventToNanoappAndWait(appIdA, TEST_DESTROY_DATA_FLOW,
                            TEST_DESTROY_DATA_FLOW);
  waitForEvent(CHRE_EVENT_DATA_FLOW_STOPPED);

  // Source B destroys DataFlow B.
  // The sink nanoapp should receive a CHRE_EVENT_DATA_FLOW_STOPPED event.
  currentExpectedId = dataFlowId2;
  sendEventToNanoappAndWait(appIdB, TEST_DESTROY_DATA_FLOW,
                            TEST_DESTROY_DATA_FLOW);
  waitForEvent(CHRE_EVENT_DATA_FLOW_STOPPED);

  // We should deallocate the same number of regions as we allocated.
  EXPECT_EQ(EventLoopManagerSingleton::get()
                ->getSharedDataRegionManager()
                .getNumCallsToAllocateRegion(),
            EventLoopManagerSingleton::get()
                ->getSharedDataRegionManager()
                .getNumCallsToDeallocateRegion());

  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setSinkOnHubRequiresSeparateMetadataRegion(false);
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setUseNewRegionEachTime(false);
}

TEST_F(DataFlowTest, CreateWithDuplicateNameReturnsAlreadyExists) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_CREATE_WITH_DUPLICATE_NAME,
                            TEST_CREATE_WITH_DUPLICATE_NAME);
}

TEST_F(DataFlowTest, SourceAddSinkNoMessage) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  // Register the hub.
  auto callback =
      pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();
  std::optional<EndpointInfo> endpointInfo = EndpointInfo(
      kTestEndpointId, "test_endpoint", 1, EndpointType::HOST_NATIVE, 0);
  EXPECT_CALL(*callback, getEndpointInfo(kTestEndpointId))
      .WillRepeatedly(Return(endpointInfo));
  EXPECT_CALL(*callback, onRegisterDataFlowSink(_))
      .WillOnce(
          Invoke([&dataFlowId, appId](DataFlowSinkRegistration &&registration) {
            EXPECT_FALSE(registration.sessionMessage.has_value());
            EXPECT_EQ(registration.dataFlowId.id, dataFlowId);
            EXPECT_EQ(registration.sourceId.endpointId, appId);
            EXPECT_EQ(registration.sinkId.messageHubId, kTestHubId);
            EXPECT_EQ(registration.sinkId.endpointId, kTestEndpointId);
            EXPECT_NE(registration.primaryRegionId, -1);
            EXPECT_EQ(registration.sinkMetadataRegionId, -1);
          }));

  MessageHubInfo messageHubInfo = {
      .id = kTestHubId,
      .name = "TEST_HUB",
      .sharedDataCapabilities = {.dataFlowsSupported = true}};
  std::optional<message::MessageRouter::MessageHub> messageHub =
      message::MessageRouterSingleton::get()->registerMessageHubV2(
          messageHubInfo, callback);
  ASSERT_TRUE(messageHub.has_value());

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);
}

TEST_F(DataFlowTest, SourceAddHostSinkNoMessage) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setUseNewRegionEachTime(true);
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setSinkOnHubRequiresSeparateMetadataRegion(true);

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  // Register the host hub and endpoint.
  HostMessageHubManager &hostMessageHubManager =
      EventLoopManagerSingleton::get()->getHostMessageHubManager();
  hostMessageHubManager.onHostTransportReady(mMockHostCallback);
  MessageHubInfo messageHubInfo = {
      .id = kTestHubId,
      .name = "TEST_HUB",
      .sharedDataCapabilities = {.dataFlowsSupported = true}};
  hostMessageHubManager.registerHub(messageHubInfo);
  EndpointInfo endpointInfo(kTestEndpointId, "test_endpoint", 1,
                            EndpointType::HOST_NATIVE, 0);
  DynamicVector<ServiceInfo> services;
  hostMessageHubManager.registerEndpoint(messageHubInfo.id, endpointInfo,
                                         std::move(services));

  // Clear the deallocate region count so we can verify it later.
  auto &regionManager =
      EventLoopManagerSingleton::get()->getSharedDataRegionManager();
  regionManager.resetNumCallsToDeallocateRegion();

  // Create the data flow.
  sendEventToNanoappAndWait(appId, TEST_CREATE_DATA_FLOW_TO_HOST,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  // Add the sink to the data flow.
  EXPECT_CALL(mMockHostCallback, onRegisterDataFlowSink(_))
      .WillOnce(
          Invoke([&dataFlowId, appId](DataFlowSinkRegistration &&registration) {
            EXPECT_FALSE(registration.sessionMessage.has_value());
            EXPECT_EQ(registration.dataFlowId.id, dataFlowId);
            EXPECT_EQ(registration.sourceId.endpointId, appId);
            EXPECT_EQ(registration.sinkId.messageHubId, kTestHubId);
            EXPECT_EQ(registration.sinkId.endpointId, kTestEndpointId);
            EXPECT_NE(registration.primaryRegionId, -1);
            EXPECT_NE(registration.sinkMetadataRegionId, -1);
          }));
  sendEventToNanoappAndWait(appId, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);

  // Send an event indicating that the sink has been removed.
  DataFlowSinkUnregistration unregister{
      .dataFlowId = {.hubId = ChreMessageHubManager::kChreMessageHubId,
                     .id = dataFlowId},
      .endpoint = Endpoint(kTestHubId, kTestEndpointId)};
  hostMessageHubManager.unregisterDataFlowSink(unregister);
  waitForEvent(CHRE_EVENT_DATA_FLOW_SINK_STOPPED);

  // Verify that the sink metadata region was deallocated.
  EXPECT_EQ(regionManager.getNumCallsToDeallocateRegion(), 1);

  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setSinkOnHubRequiresSeparateMetadataRegion(false);
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setUseNewRegionEachTime(false);
}

TEST_F(DataFlowTest, SourceAddSinkWithMessage) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;
  SessionId sessionId = SESSION_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId =
      loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info, &sessionId));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  auto callback =
      pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();
  std::optional<EndpointInfo> endpointInfo = EndpointInfo(
      kTestEndpointId, "test_endpoint", 1, EndpointType::HOST_NATIVE, 0);
  EXPECT_CALL(*callback, getEndpointInfo(kTestEndpointId))
      .WillRepeatedly(Return(endpointInfo));
  EXPECT_CALL(*callback, forEachEndpoint(_))
      .WillRepeatedly(
          Invoke([&endpointInfo](
                     const pw::Function<bool(const EndpointInfo &)> &function) {
            function(*endpointInfo);
          }));
  EXPECT_CALL(*callback, onRegisterDataFlowSink(_))
      .WillOnce(
          Invoke([&dataFlowId, appId](DataFlowSinkRegistration &&registration) {
            EXPECT_TRUE(registration.sessionMessage.has_value());
            EXPECT_EQ(registration.dataFlowId.id, dataFlowId);
            EXPECT_EQ(registration.sourceId.endpointId, appId);
            EXPECT_EQ(registration.sinkId.messageHubId, kTestHubId);
            EXPECT_EQ(registration.sinkId.endpointId, kTestEndpointId);

            const auto &msg = registration.sessionMessage.value();
            EXPECT_EQ(msg.messageType, 123);
            const uint32_t *data =
                reinterpret_cast<const uint32_t *>(msg.data.get());
            EXPECT_EQ(data[0], 1);
            EXPECT_EQ(data[1], 2);
            EXPECT_EQ(data[2], 3);
            EXPECT_EQ(data[3], 4);
          }));

  MessageHubInfo messageHubInfo = {
      .id = kTestHubId,
      .name = "TEST_HUB",
      .sharedDataCapabilities = {.dataFlowsSupported = true}};
  std::optional<MessageRouter::MessageHub> messageHub =
      MessageRouterSingleton::get()->registerMessageHubV2(messageHubInfo,
                                                          callback);
  ASSERT_TRUE(messageHub.has_value());

  // TODO: We may not need this
  EXPECT_CALL(*callback, onSessionOpenRequest(_))
      .WillRepeatedly(Invoke([&messageHub](const Session &session) {
        if (messageHub.has_value()) {
          messageHub->onSessionOpenComplete(session.sessionId);
        }
      }));

  std::mutex sessionMutex;
  std::condition_variable sessionCondVar;
  bool sessionOpened = false;

  EXPECT_CALL(*callback, onSessionOpened(_))
      .WillRepeatedly(Invoke([&sessionMutex, &sessionCondVar,
                              &sessionOpened](const Session & /*session*/) {
        std::lock_guard<std::mutex> lock(sessionMutex);
        sessionOpened = true;
        sessionCondVar.notify_one();
      }));

  sessionId = messageHub->openSession(kTestEndpointId, CHRE_PLATFORM_ID, appId);
  EXPECT_NE(sessionId, SESSION_ID_INVALID);

  {
    std::unique_lock<std::mutex> lock(sessionMutex);
    sessionCondVar.wait(lock, [&sessionOpened]() { return sessionOpened; });
  }

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_SOURCE_ADD_SINK_WITH_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);
}

TEST_F(DataFlowTest, SourceConfigureSink) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  auto callback =
      pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();
  std::optional<EndpointInfo> endpointInfo = EndpointInfo(
      kTestEndpointId, "test_endpoint", 1, EndpointType::HOST_NATIVE, 0);
  EXPECT_CALL(*callback, getEndpointInfo(kTestEndpointId))
      .WillRepeatedly(Return(endpointInfo));
  EXPECT_CALL(*callback, onRegisterDataFlowSink(_)).Times(1);

  MessageHubInfo messageHubInfo = {
      .id = kTestHubId,
      .name = "TEST_HUB",
      .sharedDataCapabilities = {.dataFlowsSupported = true}};
  std::optional<MessageRouter::MessageHub> messageHub =
      MessageRouterSingleton::get()->registerMessageHubV2(messageHubInfo,
                                                          callback);
  ASSERT_TRUE(messageHub.has_value());

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);

  sendEventToNanoappAndWait(appId, TEST_SOURCE_CONFIGURE_SINK,
                            TEST_SOURCE_CONFIGURE_SINK);
}

TEST_F(DataFlowTest, SourcePeriodicNotificationPolicy) {
  Nanoseconds currentTime = Milliseconds(1000);
  SystemTimeOverride timeOverride(currentTime);

  uint32_t dataFlowId1 = CHRE_DATA_FLOW_ID_INVALID;
  uint32_t dummyDataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  std::atomic<uint32_t> alertCount{0};

  // 1. Load Sink Nanoapp S.
  TestNanoappInfo infoS = {.name = "SinkS", .id = 0x1236};
  auto appS = MakeUnique<DataFlowTestApp>(dummyDataFlowId, infoS);
  appS->setValidateSourceOnSinkEvents(false);
  appS->setAlertCount(&alertCount);
  uint64_t appIdS = loadNanoapp(std::move(appS));
  ASSERT_NE(getNanoappByAppId(appIdS), nullptr);

  // 2. Load Source Nanoapp A and set target sink to S.
  TestNanoappInfo infoA = {.name = "SourceA", .id = 0x1234};
  auto appA = MakeUnique<DataFlowTestApp>(dataFlowId1, infoA);
  appA->setTargetSink(ChreMessageHubManager::kChreMessageHubId, appIdS);
  appA->setValidateSourceOnSinkEvents(false);
  appA->setAlertCount(&alertCount);
  uint64_t appIdA = loadNanoapp(std::move(appA));
  ASSERT_NE(getNanoappByAppId(appIdA), nullptr);

  // 3. Source A creates data flow.
  sendEventToNanoappAndWait(appIdA, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId1, CHRE_DATA_FLOW_ID_INVALID);

  // 4. Source A adds Sink S with periodic policy (200 ms).
  sendEventToNanoappAndWait(appIdA, TEST_SOURCE_ADD_SINK_PERIODIC,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);
  waitForEvent(CHRE_EVENT_DATA_FLOW_SINK_CREATED);
  sendEventToNanoappAndWait(appIdS, TEST_SINK_ENABLE, TEST_SINK_ENABLE);

  // 5. Push data so there are writes since last notify.
  sendEventToNanoappAndWait(appIdA, TEST_SOURCE_PUSH, TEST_SOURCE_PUSH);

  // Advance time by 200 ms to trigger initial periodic notification.
  currentTime = currentTime + Milliseconds(200);
  overrideMonotonicTime(currentTime);
  waitForEvent(CHRE_EVENT_DATA_FLOW_ALERT);
  EXPECT_EQ(alertCount.load(), 1);

  // 6. Update sink policy to a new period (500 ms).
  sendEventToNanoappAndWait(
      appIdA, TEST_SOURCE_CONFIGURE_SINK_PERIODIC_UPDATE,
      TEST_SOURCE_CONFIGURE_SINK_PERIODIC_UPDATE);

  // Push new data.
  sendEventToNanoappAndWait(appIdA, TEST_SOURCE_PUSH, TEST_SOURCE_PUSH);

  // Advance time by 200 ms and check that no alert is triggered yet.
  currentTime = currentTime + Milliseconds(200);
  overrideMonotonicTime(currentTime);
  sendEventToNanoappAndWait(appIdA, TEST_FLUSH, TEST_FLUSH);
  EXPECT_EQ(alertCount.load(), 1);

  // Advance time by remaining 300 ms (total 500 ms) to trigger updated
  // periodic notification.
  currentTime = currentTime + Milliseconds(300);
  overrideMonotonicTime(currentTime);
  waitForEvent(CHRE_EVENT_DATA_FLOW_ALERT);
  EXPECT_EQ(alertCount.load(), 2);

  // 7. Final step: update sink to NEVER notify policy and verify no
  // notifications are received.
  sendEventToNanoappAndWait(appIdA, TEST_SOURCE_CONFIGURE_SINK_NEVER,
                            TEST_SOURCE_CONFIGURE_SINK_NEVER);

  // Push data.
  sendEventToNanoappAndWait(appIdA, TEST_SOURCE_PUSH, TEST_SOURCE_PUSH);

  // Advance time by 1000 ms.
  currentTime = currentTime + Milliseconds(1000);
  overrideMonotonicTime(currentTime);

  sendEventToNanoappAndWait(appIdA, TEST_FLUSH, TEST_FLUSH);
  EXPECT_EQ(alertCount.load(), 2);
}

TEST_F(DataFlowTest, SourceReserveAndCommit) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  std::optional<android::contexthub::data_flow::UntypedConsumer> testConsumer;
  int32_t testRegionId = -1;

  auto callback =
      pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();
  std::optional<EndpointInfo> endpointInfo = EndpointInfo(
      kTestEndpointId, "test_endpoint", 1, EndpointType::HOST_NATIVE, 0);
  EXPECT_CALL(*callback, getEndpointInfo(kTestEndpointId))
      .WillRepeatedly(Return(endpointInfo));
  EXPECT_CALL(*callback, onRegisterDataFlowSink(_))
      .WillOnce(Invoke([&testConsumer, &testRegionId](
                           DataFlowSinkRegistration &&registration) {
        testRegionId = registration.primaryRegionId;
        auto maybeRegion =
            EventLoopManagerSingleton::get()
                ->getSharedDataRegionManager()
                .incrementRegionRefCount(registration.primaryRegionId);
        ASSERT_TRUE(maybeRegion.ok());
        android::contexthub::data_flow::RemoteNotifyArgs notifyArgs{
            .fn =
                [](const android::contexthub::data_flow::RemoteEndpointId &,
                   bool /*waking*/) {},
            .id = {},
        };
        LOGE("Creating consumer: %" PRIuPTR ": %" PRIu32,
             maybeRegion->first.base, maybeRegion->first.size);
        LOGE("Metadata offset: %" PRIu32 ", sink metadata offset: %" PRIu32,
             registration.metadataOffset, registration.sinkMetadataOffset);
        auto maybeConsumer =
            android::contexthub::data_flow::UntypedConsumer::createRemote(
                maybeRegion->first, std::nullopt, registration.metadataOffset,
                registration.sinkMetadataOffset, std::move(notifyArgs),
                maybeRegion->second);
        ASSERT_TRUE(maybeConsumer.ok());
        testConsumer.emplace(std::move(maybeConsumer.value()));
      }));

  MessageHubInfo messageHubInfo = {
      .id = kTestHubId,
      .name = "TEST_HUB",
      .sharedDataCapabilities = {.dataFlowsSupported = true}};
  std::optional<MessageRouter::MessageHub> messageHub =
      MessageRouterSingleton::get()->registerMessageHubV2(messageHubInfo,
                                                          callback);
  ASSERT_TRUE(messageHub.has_value());

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);
  ASSERT_TRUE(testConsumer.has_value());

  sendEventToNanoappAndWait(appId, TEST_SOURCE_RESERVE, TEST_SOURCE_RESERVE);

  sendEventToNanoappAndWait(appId, TEST_SOURCE_COMMIT, TEST_SOURCE_COMMIT);

  std::byte pullBuffer[10] = {std::byte{0}};
  auto pullResult = testConsumer->pop(pw::span<std::byte>(pullBuffer));
  ASSERT_TRUE(pullResult.ok());
  EXPECT_STREQ(reinterpret_cast<const char *>(pullBuffer), "DEADBEEF");

  EXPECT_TRUE(EventLoopManagerSingleton::get()
                  ->getSharedDataRegionManager()
                  .decrementRegionRefCount(testRegionId)
                  .ok());
}

TEST_F(DataFlowTest, SourcePush) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  std::optional<android::contexthub::data_flow::UntypedConsumer> testConsumer;
  int32_t testRegionId = -1;

  auto callback =
      pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();
  std::optional<EndpointInfo> endpointInfo = EndpointInfo(
      kTestEndpointId, "test_endpoint", 1, EndpointType::HOST_NATIVE, 0);
  EXPECT_CALL(*callback, getEndpointInfo(kTestEndpointId))
      .WillRepeatedly(Return(endpointInfo));
  EXPECT_CALL(*callback, onRegisterDataFlowSink(_))
      .WillOnce(Invoke([&testConsumer, &testRegionId](
                           DataFlowSinkRegistration &&registration) {
        testRegionId = registration.primaryRegionId;
        auto maybeRegion =
            EventLoopManagerSingleton::get()
                ->getSharedDataRegionManager()
                .incrementRegionRefCount(registration.primaryRegionId);
        ASSERT_TRUE(maybeRegion.ok());
        android::contexthub::data_flow::RemoteNotifyArgs notifyArgs{
            .fn =
                [](const android::contexthub::data_flow::RemoteEndpointId &,
                   bool /*waking*/) {},
            .id = {},
        };
        auto maybeConsumer =
            android::contexthub::data_flow::UntypedConsumer::createRemote(
                maybeRegion->first, std::nullopt, registration.metadataOffset,
                registration.sinkMetadataOffset, std::move(notifyArgs),
                maybeRegion->second);
        ASSERT_TRUE(maybeConsumer.ok());
        testConsumer.emplace(std::move(maybeConsumer.value()));
      }));

  MessageHubInfo messageHubInfo = {
      .id = kTestHubId,
      .name = "TEST_HUB",
      .sharedDataCapabilities = {.dataFlowsSupported = true}};
  std::optional<MessageRouter::MessageHub> messageHub =
      MessageRouterSingleton::get()->registerMessageHubV2(messageHubInfo,
                                                          callback);
  ASSERT_TRUE(messageHub.has_value());

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);
  ASSERT_TRUE(testConsumer.has_value());

  sendEventToNanoappAndWait(appId, TEST_SOURCE_PUSH, TEST_SOURCE_PUSH);

  std::byte pullBuffer[10] = {std::byte{0}};
  auto pullResult = testConsumer->pop(pw::span<std::byte>(pullBuffer));
  ASSERT_TRUE(pullResult.ok());
  EXPECT_STREQ(reinterpret_cast<const char *>(pullBuffer), "DEADBEEF");

  EXPECT_TRUE(EventLoopManagerSingleton::get()
                  ->getSharedDataRegionManager()
                  .decrementRegionRefCount(testRegionId)
                  .ok());
}

TEST_F(DataFlowTest, SourceGetSizeAndCapacity) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  auto callback =
      pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();
  std::optional<EndpointInfo> endpointInfo = EndpointInfo(
      kTestEndpointId, "test_endpoint", 1, EndpointType::HOST_NATIVE, 0);
  EXPECT_CALL(*callback, getEndpointInfo(kTestEndpointId))
      .WillRepeatedly(Return(endpointInfo));

  MessageHubInfo messageHubInfo = {
      .id = kTestHubId,
      .name = "TEST_HUB",
      .sharedDataCapabilities = {.dataFlowsSupported = true}};
  std::optional<MessageRouter::MessageHub> messageHub =
      MessageRouterSingleton::get()->registerMessageHubV2(messageHubInfo,
                                                          callback);
  ASSERT_TRUE(messageHub.has_value());

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  sendEventToNanoappAndWait(appId, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);

  sendEventToNanoappAndWait(appId, TEST_SOURCE_GET_SIZE_EMPTY,
                            TEST_SOURCE_GET_SIZE_EMPTY);
  sendEventToNanoappAndWait(appId, TEST_SOURCE_GET_CAPACITY_EMPTY,
                            TEST_SOURCE_GET_CAPACITY_EMPTY);

  sendEventToNanoappAndWait(appId, TEST_SOURCE_PUSH, TEST_SOURCE_PUSH);

  sendEventToNanoappAndWait(appId, TEST_SOURCE_GET_SIZE_ONE_ELEMENT,
                            TEST_SOURCE_GET_SIZE_ONE_ELEMENT);
  sendEventToNanoappAndWait(appId, TEST_SOURCE_GET_CAPACITY_ONE_ELEMENT,
                            TEST_SOURCE_GET_CAPACITY_ONE_ELEMENT);
}

TEST_F(DataFlowTest, SinkDisable) {
  uint32_t dataFlowId = 123;
  uint64_t appId = 0;
  setupNanoappSink(dataFlowId, appId);

  sendEventToNanoappAndWait(appId, TEST_SINK_DISABLE, TEST_SINK_DISABLE);
}

TEST_F(DataFlowTest, SinkPop) {
  uint32_t dataFlowId = 123;
  uint64_t appId = 0;
  setupNanoappSink(dataFlowId, appId);

  // Push data as the producer.
  std::vector<uint32_t> data;
  for (int i = 0; i < 10; i++) {
    data.push_back(i);
  }
  ASSERT_TRUE(mProducer
                  ->push(pw::span<const std::byte>(
                             reinterpret_cast<const std::byte *>(data.data()),
                             data.size() * sizeof(uint32_t)),
                         /*allOrNothing=*/true)
                  .ok());

  sendEventToNanoappAndWait(appId, TEST_SINK_POP, TEST_SINK_POP);

  EventLoopManagerSingleton::get()->getSharedDataRegionManager().clearRegion();
}

TEST_F(DataFlowTest, SinkPeekAndRelease) {
  uint32_t dataFlowId = 123;
  uint64_t appId = 0;
  setupNanoappSink(dataFlowId, appId);

  // Push data as the producer.
  std::vector<uint32_t> data;
  for (int i = 0; i < 10; i++) {
    data.push_back(i);
  }
  ASSERT_TRUE(mProducer
                  ->push(pw::span<const std::byte>(
                             reinterpret_cast<const std::byte *>(data.data()),
                             data.size() * sizeof(uint32_t)),
                         /*allOrNothing=*/true)
                  .ok());

  sendEventToNanoappAndWait(appId, TEST_SINK_PEEK_AND_RELEASE,
                            TEST_SINK_PEEK_AND_RELEASE);

  EventLoopManagerSingleton::get()->getSharedDataRegionManager().clearRegion();
}

TEST_F(DataFlowTest, NanoappUnloadCleansUpDataFlows) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataSourceTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  // 1. Nanoapp creates a data flow.
  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  // 2. Register the host hub and mock the callback.
  mHubCallback =
      pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();
  std::optional<EndpointInfo> endpointInfo = EndpointInfo(
      kTestEndpointId, "test_endpoint", 1, EndpointType::HOST_NATIVE, 0);
  EXPECT_CALL(*mHubCallback, getEndpointInfo(kTestEndpointId))
      .WillRepeatedly(Return(endpointInfo));

  std::mutex mutex;
  std::condition_variable cv;
  bool sinkRegistered = false;
  bool stoppedReceived = false;

  EXPECT_CALL(*mHubCallback, onRegisterDataFlowSink(_))
      .WillOnce(Invoke([&](DataFlowSinkRegistration &&) {
        std::lock_guard<std::mutex> lock(mutex);
        sinkRegistered = true;
        cv.notify_all();
      }));

  EXPECT_CALL(*mHubCallback, onDataFlowStopped(_))
      .WillOnce(Invoke([&](const DataFlowStopped &stopped) {
        EXPECT_EQ(stopped.dataFlowId.id, dataFlowId);
        std::lock_guard<std::mutex> lock(mutex);
        stoppedReceived = true;
        cv.notify_all();
      }));

  MessageHubInfo messageHubInfo = {
      .id = kTestHubId,
      .name = "TEST_HUB",
      .sharedDataCapabilities = {.dataFlowsSupported = true}};
  mMessageHub = MessageRouterSingleton::get()->registerMessageHubV2(
      messageHubInfo, mHubCallback);
  ASSERT_TRUE(mMessageHub.has_value());

  // 3. Nanoapp adds the host endpoint as a sink for its data flow.
  sendEventToNanoappAndWait(appId, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);

  // Ensure the sink registration was received by the host.
  {
    std::unique_lock<std::mutex> lock(mutex);
    cv.wait(lock, [&] { return sinkRegistered; });
    ASSERT_TRUE(sinkRegistered);
  }

  // 4. Unload the nanoapp.
  unloadNanoapp(appId);

  // 5. Verify that the host received onDataFlowStopped.
  {
    std::unique_lock<std::mutex> lock(mutex);
    cv.wait(lock, [&] { return stoppedReceived; });
    EXPECT_TRUE(stoppedReceived);
  }
}

TEST_F(DataFlowTest, NanoappUnloadCleansUpSinks) {
  uint32_t hostDataFlowId = 0xabcd;
  uint64_t appId;

  mHubCallback =
      pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();

  std::mutex mutex;
  std::condition_variable cv;
  bool unregisteredReceived = false;

  EXPECT_CALL(*mHubCallback, onDataFlowSinkUnregistered(_))
      .WillOnce(Invoke([&](const DataFlowSinkUnregistration &unreg) {
        EXPECT_EQ(unreg.dataFlowId.id, hostDataFlowId);
        EXPECT_EQ(unreg.endpoint.messageHubId,
                  ChreMessageHubManager::kChreMessageHubId);
        EXPECT_EQ(unreg.endpoint.endpointId, appId);
        std::lock_guard<std::mutex> lock(mutex);
        unregisteredReceived = true;
        cv.notify_all();
      }));

  setupNanoappSink(hostDataFlowId, appId);

  unloadNanoapp(appId);

  {
    std::unique_lock<std::mutex> lock(mutex);
    cv.wait(lock, [&] { return unregisteredReceived; });
    EXPECT_TRUE(unregisteredReceived);
  }
}

TEST_F(DataFlowTest, PrimaryRegionInvalidated) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setUseNewRegionEachTime(true);

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  // Invalidate the primary region (ID 1).
  int32_t lastAllocatedRegionId = EventLoopManagerSingleton::get()
                                      ->getSharedDataRegionManager()
                                      .getLastAllocatedRegionId();
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .invalidateRegion(lastAllocatedRegionId);

  waitForEvent(CHRE_EVENT_DATA_FLOW_INVALIDATED);

  // Clean up.
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setUseNewRegionEachTime(false);
}

TEST_F(DataFlowTest, SinkMetadataRegionInvalidated) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setUseNewRegionEachTime(true);
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setSinkOnHubRequiresSeparateMetadataRegion(true);

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  // Set up mock message hub for the sink.
  auto hubCallback =
      pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();
  std::optional<EndpointInfo> endpointInfo = EndpointInfo(
      kTestEndpointId, "test_endpoint", 1, EndpointType::HOST_NATIVE, 0);
  EXPECT_CALL(*hubCallback, getEndpointInfo(kTestEndpointId))
      .WillRepeatedly(Return(endpointInfo));

  auto messageHub = MessageRouterSingleton::get()->registerMessageHubV2(
      {.id = kTestHubId,
       .name = "HOST_HUB",
       .sharedDataCapabilities = {.dataFlowsSupported = true}},
      hubCallback);
  ASSERT_TRUE(messageHub.has_value());

  // Add sink. This should allocate a region for metadata.
  sendEventToNanoappAndWait(appId, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);

  // Invalidate the sink metadata region.
  int32_t lastAllocatedRegionId = EventLoopManagerSingleton::get()
                                      ->getSharedDataRegionManager()
                                      .getLastAllocatedRegionId();
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .invalidateRegion(lastAllocatedRegionId);

  waitForEvent(CHRE_EVENT_DATA_FLOW_SINK_STOPPED);

  // Clean up.
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setUseNewRegionEachTime(false);
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setSinkOnHubRequiresSeparateMetadataRegion(false);
}

TEST_F(DataFlowTest, MultipleDataFlowsSharedRegionInvalidated) {
  uint32_t dataFlowId1 = CHRE_DATA_FLOW_ID_INVALID;
  uint32_t dataFlowId2 = CHRE_DATA_FLOW_ID_INVALID;
  uint32_t dataFlowId3 = CHRE_DATA_FLOW_ID_INVALID;

  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setUseNewRegionEachTime(false);

  loadAppAndCreateDataFlow(dataFlowId1, "DataFlowTest1", 0x1234,
                           TEST_CREATE_FIXED_DATA_FLOW);
  loadAppAndCreateDataFlow(dataFlowId2, "DataFlowTest2", 0x1235,
                           TEST_CREATE_FIXED_DATA_FLOW_2);
  loadAppAndCreateDataFlow(dataFlowId3, "DataFlowTest3", 0x1236,
                           TEST_CREATE_DATA_FLOW_TO_HOST);

  int32_t regionId = EventLoopManagerSingleton::get()
                         ->getSharedDataRegionManager()
                         .getLastAllocatedRegionId();

  // Invalidate the shared region.
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .invalidateRegion(regionId);

  // Wait for all three data flows to be invalidated.
  waitForEvent(CHRE_EVENT_DATA_FLOW_INVALIDATED);
  waitForEvent(CHRE_EVENT_DATA_FLOW_INVALIDATED);
  waitForEvent(CHRE_EVENT_DATA_FLOW_INVALIDATED);
}

TEST_F(DataFlowTest, MultipleDataFlowsSinkMetadataRegionInvalidated) {
  uint32_t dataFlowId1 = CHRE_DATA_FLOW_ID_INVALID;
  uint32_t dataFlowId2 = CHRE_DATA_FLOW_ID_INVALID;

  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setUseNewRegionEachTime(true);
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setSinkOnHubRequiresSeparateMetadataRegion(true);

  uint64_t appId1 = loadAppAndCreateDataFlow(
      dataFlowId1, "DataFlowTest1", 0x1234, TEST_CREATE_FIXED_DATA_FLOW,
      kTestHubId, kTestEndpointId);
  uint64_t appId2 = loadAppAndCreateDataFlow(
      dataFlowId2, "DataFlowTest2", 0x1235, TEST_CREATE_FIXED_DATA_FLOW_2,
      kTestHubId, kTestEndpointId + 1);

  // Set up mock message hub for the sinks.
  std::vector<EndpointInfo> endpoints = {
      EndpointInfo(kTestEndpointId, "test_endpoint1", 1,
                   EndpointType::HOST_NATIVE, 0),
      EndpointInfo(kTestEndpointId + 1, "test_endpoint2", 1,
                   EndpointType::HOST_NATIVE, 0)};
  setupMockMessageHub(endpoints);

  // Add sinks
  sendEventToNanoappAndWait(appId1, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);
  int32_t sink1RegionId = EventLoopManagerSingleton::get()
                              ->getSharedDataRegionManager()
                              .getLastAllocatedRegionId();

  sendEventToNanoappAndWait(appId2, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);
  int32_t sink2RegionId = EventLoopManagerSingleton::get()
                              ->getSharedDataRegionManager()
                              .getLastAllocatedRegionId();

  EXPECT_NE(sink1RegionId, sink2RegionId);

  // Invalidate the first sink's metadata region.
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .invalidateRegion(sink1RegionId);

  // Wait for the first sink to be stopped.
  waitForEvent(CHRE_EVENT_DATA_FLOW_SINK_STOPPED);

  // The second sink should still be active. We can test this by checking its
  // capacity.
  sendEventToNanoappAndWait(appId2, TEST_SOURCE_GET_CAPACITY_EMPTY,
                            TEST_SOURCE_GET_CAPACITY_EMPTY);

  // Clean up.
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setUseNewRegionEachTime(false);
  EventLoopManagerSingleton::get()
      ->getSharedDataRegionManager()
      .setSinkOnHubRequiresSeparateMetadataRegion(false);
}

// TODO(b/457453613): Test two data flows with same name fails.
// TODO(b/457453613): Test destroy sends the appropriate events to registered
// sinks - nanoapp or not.
// TODO(b/457453613): Test adding a nanoapp sink with and without a message.
// TODO(b/457453613): Test reserve/commit/push/size/capacity with a variable
// data flow.
// TODO(b/457453613): Test invalid message data when creating a sink.
// TODO(b/457453613): Test nanoapp -> nanoapp data flows.

class StoppingNanoappDataFlowTestApp : public TestNanoapp {
 public:
  inline static std::atomic<uint32_t> sFreeCallbackCount{0};

  explicit StoppingNanoappDataFlowTestApp(TestNanoappInfo info = {})
      : TestNanoapp(info) {}

  void end() override {
    sFreeCallbackCount = 0;
    uint32_t dataFlowId = 0;
    uint32_t createResult = chreDataFlowCreateAsync(
        0, 1000, 1000, 0, 4, 4, 1, 10, "test", &dataFlowId);
    EXPECT_EQ(createResult, CHRE_STATUS_FAILED_PRECONDITION);

    uint32_t reserveResult = chreDataFlowSourceReserve(1, 4, nullptr, nullptr);
    EXPECT_EQ(reserveResult, CHRE_STATUS_FAILED_PRECONDITION);

    static uint8_t buffer[10];
    uint32_t addSinkResult = chreDataFlowSourceAddSinkOverSessionAsync(
        1, 1, 1, nullptr, buffer, sizeof(buffer), 1, 0, 0,
        [](void *, size_t) { sFreeCallbackCount++; });
    EXPECT_EQ(addSinkResult, CHRE_STATUS_FAILED_PRECONDITION);
    EXPECT_EQ(sFreeCallbackCount.load(), 1);
  }
};

TEST_F(DataFlowTest, StoppingNanoappRejectsDataFlowOperations) {
  uint64_t appId = loadNanoapp(MakeUnique<StoppingNanoappDataFlowTestApp>(
      TestNanoappInfo{.name = "STOPPING_DF_TEST", .id = 0x99aa}));
  unloadNanoapp(appId);
  EXPECT_EQ(StoppingNanoappDataFlowTestApp::sFreeCallbackCount.load(), 1);
}

TEST_F(DataFlowTest, DebugDumpDetailed) {
  uint32_t dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  TestNanoappInfo info = {.name = "DataFlowTest", .id = 0x1234};
  uint64_t appId = loadNanoapp(MakeUnique<DataFlowTestApp>(dataFlowId, info));
  ASSERT_NE(getNanoappByAppId(appId), nullptr);

  // Register the hub.
  auto callback =
      pw::MakeRefCounted<testing::NiceMock<MockMessageHubCallbackV2>>();
  std::optional<EndpointInfo> endpointInfo = EndpointInfo(
      kTestEndpointId, "test_endpoint", 1, EndpointType::HOST_NATIVE, 0);
  EXPECT_CALL(*callback, getEndpointInfo(kTestEndpointId))
      .WillRepeatedly(Return(endpointInfo));
  EXPECT_CALL(*callback, onRegisterDataFlowSink(_))
      .WillRepeatedly(
          Invoke([&dataFlowId](DataFlowSinkRegistration &&registration) {
            EXPECT_EQ(registration.dataFlowId.id, dataFlowId);
          }));

  MessageHubInfo messageHubInfo = {
      .id = kTestHubId,
      .name = "TEST_HUB",
      .sharedDataCapabilities = {.dataFlowsSupported = true}};
  std::optional<message::MessageRouter::MessageHub> messageHub =
      message::MessageRouterSingleton::get()->registerMessageHubV2(
          messageHubInfo, callback);
  ASSERT_TRUE(messageHub.has_value());

  // 1. Create a fixed-size data flow.
  sendEventToNanoappAndWait(appId, TEST_CREATE_FIXED_DATA_FLOW,
                            CHRE_EVENT_DATA_FLOW_CREATED);
  EXPECT_NE(dataFlowId, CHRE_DATA_FLOW_ID_INVALID);

  // 2. Add a sink.
  sendEventToNanoappAndWait(appId, TEST_SOURCE_ADD_SINK_NO_MESSAGE,
                            CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE);

  // 3. Push some data to allocate blocks.
  sendEventToNanoappAndWait(appId, TEST_SOURCE_PUSH, TEST_SOURCE_PUSH);

  // 4. Trigger debug dump and verify detailed output.
  clearDebugDumpString();
  EventLoopManagerSingleton::get()->getDebugDumpManager().trigger();
  std::string debugDump = getDebugDumpStringBlocking(/* timeoutMs= */ 1000);

  EXPECT_NE(debugDump.find("--- CHRE-Sourced Data Flows ---"),
            std::string::npos)
      << "Debug dump was: \n"
      << debugDump;

  // Verify basic flow info
  EXPECT_NE(debugDump.find("Flow ID: " + std::to_string(dataFlowId)),
            std::string::npos);
  EXPECT_NE(debugDump.find("Region ID:"), std::string::npos);
  EXPECT_NE(debugDump.find("test_data_flow"), std::string::npos);

  // Verify queue info (Central Metadata)
  EXPECT_NE(debugDump.find("Central Metadata (Queue)"), std::string::npos);
  EXPECT_NE(debugDump.find("Element Config (Fixed): size=10, alignment=4"),
            std::string::npos);

  // Verify producer info (Source Metadata)
  EXPECT_NE(debugDump.find("Source Metadata (ProducerDesc):"),
            std::string::npos);
  EXPECT_NE(debugDump.find("Write Index: 1"), std::string::npos);
  EXPECT_NE(debugDump.find("Pending Write: 0"), std::string::npos);

  // Verify block list
  EXPECT_NE(debugDump.find("Block List:"), std::string::npos);
  EXPECT_NE(debugDump.find("Block 0: offset="), std::string::npos);
  EXPECT_NE(debugDump.find("Shadow: baseIndex="), std::string::npos);
  EXPECT_NE(debugDump.find("Shared: baseIndex="), std::string::npos);
  EXPECT_NE(debugDump.find("Total blocks: 1"), std::string::npos);

  // Verify sinks
  EXPECT_NE(debugDump.find("Registered Sinks:"), std::string::npos);
  EXPECT_NE(debugDump.find(
                "Sink 0: hub=0x1234567812345678, endpoint=0x8765432187654321"),
            std::string::npos);
  EXPECT_NE(debugDump.find("Policy: notification=Never, overwrite=Allowed"),
            std::string::npos);

  // Clean up
  sendEventToNanoappAndWait(appId, TEST_DESTROY_DATA_FLOW,
                            TEST_DESTROY_DATA_FLOW);
}

}  // namespace
}  // namespace chre
