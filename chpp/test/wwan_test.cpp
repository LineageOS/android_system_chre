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

#include <gtest/gtest.h>

#include "chre/pal/wwan.h"
#include "chre/platform/shared/pal_system_api.h"

#include <stddef.h>
#include <stdint.h>
#include <vector>

#include "app_test_base.h"
#include "chpp/clients/wwan.h"
#include "chpp/common/standard_uuids.h"
#include "chpp/common/wwan.h"
#include "chpp/common/wwan_types.h"

namespace chpp {
namespace {

struct TestCallbacks {
  static void cellInfoResult(struct chreWwanCellInfoResult *result) {
    lastResult = result;
    callbackCalled = true;
  }
  static struct chreWwanCellInfoResult *lastResult;
  static bool callbackCalled;

  static void reset() {
    lastResult = nullptr;
    callbackCalled = false;
  }
};

struct chreWwanCellInfoResult *TestCallbacks::lastResult = nullptr;
bool TestCallbacks::callbackCalled = false;

struct DummySystemApi {
  static void forceDramAccess() {}
};

class ChppWwanTest : public AppTestBase {
 protected:
  void SetUp() override {
    AppTestBase::SetUp();
    api = chppPalWwanGetApi(CHRE_PAL_WWAN_API_CURRENT_VERSION);
    ASSERT_NE(api, nullptr);

    callbacks = {
      .cellInfoResultCallback = TestCallbacks::cellInfoResult,
    };

    dummySystemApi.forceDramAccess = DummySystemApi::forceDramAccess;

    bool success = api->open(&dummySystemApi, &callbacks);
    ASSERT_TRUE(success);

    client = findWwanClient();
    ASSERT_NE(client, nullptr);
    endpointState = getChppWwanClientState();
    ASSERT_NE(endpointState, nullptr);

    TestCallbacks::reset();
  }

  void TearDown() override {
    if (api) {
      if (TestCallbacks::lastResult) {
        api->releaseCellInfoResult(TestCallbacks::lastResult);
      }
      api->close();
    }
    AppTestBase::TearDown();
  }

  const ChppClient* findWwanClient() {
    uint8_t uuid[] = CHPP_UUID_WWAN_STANDARD;
    for (uint8_t i = 0; i < mClientAppContext.registeredClientCount; i++) {
      if (memcmp(mClientAppContext.registeredClients[i]->descriptor.uuid, uuid, 16) == 0) {
        return mClientAppContext.registeredClients[i];
      }
    }
    return nullptr;
  }

  void fillAppHeader(ChppAppHeader *hdr, uint16_t command, uint8_t type) {
    hdr->command = command;
    hdr->type = type;
  }

  void setCapabilities(uint32_t capabilities) {
    endpointState->outReqStates[CHPP_WWAN_GET_CAPABILITIES].requestState =
        CHPP_REQUEST_STATE_REQUEST_SENT;
    endpointState->outReqStates[CHPP_WWAN_GET_CAPABILITIES].responseTimeNs = CHPP_TIME_MAX;

    ChppWwanGetCapabilitiesResponse capResp = {};
    fillAppHeader(&capResp.header, CHPP_WWAN_GET_CAPABILITIES, CHPP_MESSAGE_TYPE_SERVICE_RESPONSE);
    capResp.params.capabilities = capabilities;

    client->responseDispatchFunctionPtr(endpointState->context, (uint8_t *)&capResp,
                                        sizeof(capResp));
  }

  void prepareCellInfoRequest() {
    endpointState->outReqStates[CHPP_WWAN_GET_CELLINFO_ASYNC].requestState =
        CHPP_REQUEST_STATE_REQUEST_SENT;
    endpointState->outReqStates[CHPP_WWAN_GET_CELLINFO_ASYNC].responseTimeNs = CHPP_TIME_MAX;
  }

  static constexpr size_t kLegacyHeaderSize = sizeof(ChppWwanCellInfoResult) - sizeof(ChppOffset);
  static constexpr size_t kNewHeaderSize = sizeof(ChppWwanCellInfoResult);
  static constexpr size_t kCellDataSize = sizeof(ChppWwanCellInfo);
  static constexpr size_t kExtCellDataSize = sizeof(ChppWwanExtCellInfo);

  const struct chrePalWwanApi *api = nullptr;
  chrePalWwanCallbacks callbacks;
  struct chrePalSystemApi dummySystemApi = {};
  const ChppClient *client = nullptr;
  struct ChppEndpointState *endpointState = nullptr;
};

TEST_F(ChppWwanTest, BackwardsCompatibility_LegacyPayload) {
  setCapabilities(CHPP_WWAN_DEFAULT_CAPABILITIES);

  // Now send legacy payload
  size_t legacyTotalSize = sizeof(ChppAppHeader) + kLegacyHeaderSize + kCellDataSize;
  std::vector<uint8_t> legacyBuf(legacyTotalSize, 0);
  fillAppHeader((ChppAppHeader *)legacyBuf.data(), CHPP_WWAN_GET_CELLINFO_ASYNC,
                CHPP_MESSAGE_TYPE_SERVICE_RESPONSE);

  ChppWwanCellInfoResult *legacyRes =
      (ChppWwanCellInfoResult *)(legacyBuf.data() + sizeof(ChppAppHeader));
  legacyRes->cellInfoCount = 1;
  legacyRes->cells.offset = (uint16_t)kLegacyHeaderSize;
  legacyRes->cells.length = (uint16_t)kCellDataSize;

  // Fill some dummy data in cells
  ChppWwanCellInfo *cellData = (ChppWwanCellInfo *)(legacyBuf.data() + sizeof(ChppAppHeader) +
                                                   kLegacyHeaderSize);
  cellData->timeStamp = 1000000000000ULL; // Large enough
  cellData->cellInfoType = CHRE_WWAN_CELL_INFO_TYPE_LTE;

  prepareCellInfoRequest();

  client->responseDispatchFunctionPtr(endpointState->context, legacyBuf.data(), legacyBuf.size());

  ASSERT_TRUE(TestCallbacks::callbackCalled);
  ASSERT_NE(TestCallbacks::lastResult, nullptr);
  EXPECT_EQ(TestCallbacks::lastResult->errorCode, CHRE_ERROR_NONE);
  EXPECT_EQ(TestCallbacks::lastResult->cellInfoCount, 1);
  ASSERT_NE(TestCallbacks::lastResult->cells, nullptr);
  EXPECT_NE(TestCallbacks::lastResult->cells[0].timeStamp, 0u); // It will be modified by timesync
  EXPECT_EQ(TestCallbacks::lastResult->cells[0].cellInfoType, CHRE_WWAN_CELL_INFO_TYPE_LTE);
  EXPECT_EQ(TestCallbacks::lastResult->extCellInfo, nullptr);
}

TEST_F(ChppWwanTest, BackwardsCompatibility_LegacyPayloadZeroCells) {
  setCapabilities(CHPP_WWAN_DEFAULT_CAPABILITIES);

  // Send legacy payload with 0 cells
  size_t legacyTotalSize = sizeof(ChppAppHeader) + kLegacyHeaderSize;
  std::vector<uint8_t> legacyBuf(legacyTotalSize, 0);
  fillAppHeader((ChppAppHeader *)legacyBuf.data(), CHPP_WWAN_GET_CELLINFO_ASYNC,
                CHPP_MESSAGE_TYPE_SERVICE_RESPONSE);

  ChppWwanCellInfoResult *legacyRes =
      (ChppWwanCellInfoResult *)(legacyBuf.data() + sizeof(ChppAppHeader));
  legacyRes->cellInfoCount = 0;
  legacyRes->cells.offset = 0;
  legacyRes->cells.length = 0;

  prepareCellInfoRequest();

  client->responseDispatchFunctionPtr(endpointState->context, legacyBuf.data(), legacyBuf.size());

  ASSERT_TRUE(TestCallbacks::callbackCalled);
  ASSERT_NE(TestCallbacks::lastResult, nullptr);
  EXPECT_EQ(TestCallbacks::lastResult->errorCode, CHRE_ERROR_NONE);
  EXPECT_EQ(TestCallbacks::lastResult->cellInfoCount, 0);
  EXPECT_EQ(TestCallbacks::lastResult->cells, nullptr);
  EXPECT_EQ(TestCallbacks::lastResult->extCellInfo, nullptr);
}

TEST_F(ChppWwanTest, BackwardsCompatibility_InvalidLegacyPayloadWhenCapabilitySet) {
  setCapabilities(CHPP_WWAN_DEFAULT_CAPABILITIES | CHRE_WWAN_GET_NR_TIMING_ADVANCE);

  // Send legacy payload
  size_t legacyTotalSize = sizeof(ChppAppHeader) + kLegacyHeaderSize + kCellDataSize;
  std::vector<uint8_t> legacyBuf(legacyTotalSize, 0);
  fillAppHeader((ChppAppHeader *)legacyBuf.data(), CHPP_WWAN_GET_CELLINFO_ASYNC,
                CHPP_MESSAGE_TYPE_SERVICE_RESPONSE);

  ChppWwanCellInfoResult *legacyRes =
      (ChppWwanCellInfoResult *)(legacyBuf.data() + sizeof(ChppAppHeader));
  legacyRes->cellInfoCount = 1;
  legacyRes->cells.offset = (uint16_t)kLegacyHeaderSize;
  legacyRes->cells.length = (uint16_t)kCellDataSize;

  // Fill some dummy data in cells (to avoid crash if logic is wrong)
  ChppWwanCellInfo *cellData = (ChppWwanCellInfo *)(legacyBuf.data() + sizeof(ChppAppHeader) +
                                                   kLegacyHeaderSize);
  cellData->timeStamp = 1000000000000ULL; // Large enough
  cellData->cellInfoType = CHRE_WWAN_CELL_INFO_TYPE_LTE;

  prepareCellInfoRequest();

  client->responseDispatchFunctionPtr(endpointState->context, legacyBuf.data(), legacyBuf.size());

  ASSERT_TRUE(TestCallbacks::callbackCalled);
  ASSERT_NE(TestCallbacks::lastResult, nullptr);
  EXPECT_EQ(TestCallbacks::lastResult->errorCode, CHRE_ERROR); // Should fail validation
  EXPECT_EQ(TestCallbacks::lastResult->cellInfoCount, 0);
}

TEST_F(ChppWwanTest, BackwardsCompatibility_NewPayloadWhenCapabilitySet) {
  setCapabilities(CHPP_WWAN_DEFAULT_CAPABILITIES | CHRE_WWAN_GET_NR_TIMING_ADVANCE);

  // Send new payload
  size_t newTotalSize = sizeof(ChppAppHeader) + kNewHeaderSize + kCellDataSize + kExtCellDataSize;
  std::vector<uint8_t> newBuf(newTotalSize, 0);
  fillAppHeader((ChppAppHeader *)newBuf.data(), CHPP_WWAN_GET_CELLINFO_ASYNC,
                CHPP_MESSAGE_TYPE_SERVICE_RESPONSE);

  ChppWwanCellInfoResult *newRes =
      (ChppWwanCellInfoResult *)(newBuf.data() + sizeof(ChppAppHeader));
  newRes->cellInfoCount = 1;
  newRes->cells.offset = (uint16_t)kNewHeaderSize;
  newRes->cells.length = (uint16_t)kCellDataSize;
  newRes->extCellInfo.offset = (uint16_t)(kNewHeaderSize + kCellDataSize);
  newRes->extCellInfo.length = (uint16_t)kExtCellDataSize;

  // Fill some dummy data in cells
  ChppWwanCellInfo *cellData =
      (ChppWwanCellInfo *)(newBuf.data() + sizeof(ChppAppHeader) + kNewHeaderSize);
  cellData->timeStamp = 1000000000000ULL; // Large enough
  cellData->cellInfoType = CHRE_WWAN_CELL_INFO_TYPE_NR;

  // Fill some dummy data in extCells
  ChppWwanExtCellInfo *extCellData = (ChppWwanExtCellInfo *)(newBuf.data() + sizeof(ChppAppHeader) +
                                                          kNewHeaderSize + kCellDataSize);
  extCellData->extCellInfo.nr.timingAdvanceMicros = 42;

  prepareCellInfoRequest();

  client->responseDispatchFunctionPtr(endpointState->context, newBuf.data(), newBuf.size());

  ASSERT_TRUE(TestCallbacks::callbackCalled);
  ASSERT_NE(TestCallbacks::lastResult, nullptr);
  EXPECT_EQ(TestCallbacks::lastResult->errorCode, CHRE_ERROR_NONE);
  EXPECT_EQ(TestCallbacks::lastResult->cellInfoCount, 1);
  ASSERT_NE(TestCallbacks::lastResult->cells, nullptr);
  EXPECT_NE(TestCallbacks::lastResult->cells[0].timeStamp, 0u);
  EXPECT_EQ(TestCallbacks::lastResult->cells[0].cellInfoType, CHRE_WWAN_CELL_INFO_TYPE_NR);
  ASSERT_NE(TestCallbacks::lastResult->extCellInfo, nullptr);
  EXPECT_EQ(TestCallbacks::lastResult->extCellInfo[0].extCellInfo.nr.timingAdvanceMicros, 42);
}

TEST_F(ChppWwanTest, BackwardsCompatibility_NewPayloadWhenCapabilityNotSet) {
  setCapabilities(CHPP_WWAN_DEFAULT_CAPABILITIES);

  // Send new payload
  size_t newTotalSize = sizeof(ChppAppHeader) + kNewHeaderSize + kCellDataSize;
  std::vector<uint8_t> newBuf(newTotalSize, 0);
  fillAppHeader((ChppAppHeader *)newBuf.data(), CHPP_WWAN_GET_CELLINFO_ASYNC,
                CHPP_MESSAGE_TYPE_SERVICE_RESPONSE);

  ChppWwanCellInfoResult *newRes =
      (ChppWwanCellInfoResult *)(newBuf.data() + sizeof(ChppAppHeader));
  newRes->cellInfoCount = 1;
  newRes->cells.offset = (uint16_t)kNewHeaderSize;
  newRes->cells.length = (uint16_t)kCellDataSize;

  // Fill some dummy data in cells
  ChppWwanCellInfo *cellData =
      (ChppWwanCellInfo *)(newBuf.data() + sizeof(ChppAppHeader) + kNewHeaderSize);
  cellData->timeStamp = 1000000000000ULL; // Large enough
  cellData->cellInfoType = CHRE_WWAN_CELL_INFO_TYPE_LTE;

  prepareCellInfoRequest();

  client->responseDispatchFunctionPtr(endpointState->context, newBuf.data(), newBuf.size());

  ASSERT_TRUE(TestCallbacks::callbackCalled);
  ASSERT_NE(TestCallbacks::lastResult, nullptr);
  EXPECT_EQ(TestCallbacks::lastResult->errorCode, CHRE_ERROR_NONE); // Should succeed
  EXPECT_EQ(TestCallbacks::lastResult->cellInfoCount, 1);
  ASSERT_NE(TestCallbacks::lastResult->cells, nullptr);
  EXPECT_EQ(TestCallbacks::lastResult->cells[0].cellInfoType, CHRE_WWAN_CELL_INFO_TYPE_LTE);
}

TEST_F(ChppWwanTest, BackwardsCompatibility_ShortResponse) {
  setCapabilities(CHPP_WWAN_DEFAULT_CAPABILITIES);

  // Send a very short payload (e.g. 1 byte after header)
  size_t shortTotalSize = sizeof(ChppAppHeader) + 1;
  std::vector<uint8_t> shortBuf(shortTotalSize, 0);
  fillAppHeader((ChppAppHeader *)shortBuf.data(), CHPP_WWAN_GET_CELLINFO_ASYNC,
                CHPP_MESSAGE_TYPE_SERVICE_RESPONSE);

  prepareCellInfoRequest();

  client->responseDispatchFunctionPtr(endpointState->context, shortBuf.data(), shortBuf.size());

  ASSERT_TRUE(TestCallbacks::callbackCalled);
  ASSERT_NE(TestCallbacks::lastResult, nullptr);
  EXPECT_EQ(TestCallbacks::lastResult->errorCode, CHRE_ERROR); // Should fail validation
  EXPECT_EQ(TestCallbacks::lastResult->cellInfoCount, 0);
}

}  // namespace
}  // namespace chpp
