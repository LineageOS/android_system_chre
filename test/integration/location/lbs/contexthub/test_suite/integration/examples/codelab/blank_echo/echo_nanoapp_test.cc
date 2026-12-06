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

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "chre_api/chre.h"
#include "location/lbs/contexthub/test_suite/integration/chre_integration_lib.h"
#include "location/lbs/contexthub/test_suite/integration/data_feed/data_feed_base.h"
#include "location/lbs/contexthub/test_suite/integration/verify/verification_data.h"

using lbs::contexthub::testing::verify::GetHostMessages;

namespace {

const int kMessageType = 73;
const int kMessageValue = 42;
const int kMessageTime = 123;

class ScenarioOne : public lbs::contexthub::testing::DataFeedBase {
 public:
  explicit ScenarioOne();

  uint32_t GetCapabilitiesBle() override { return CHRE_BLE_CAPABILITIES_NONE; }

  uint32_t GetFilterCapabilitiesBle() override {
    return CHRE_BLE_FILTER_CAPABILITIES_NONE;
  }

  uint32_t GetCapabilitiesGnss() override {
    return CHRE_GNSS_CAPABILITIES_NONE;
  }

  uint32_t GetCapabilitiesWwan() override {
    return CHRE_WWAN_CAPABILITIES_NONE;
  }

  uint32_t GetCapabilitiesWifi() override {
    return CHRE_WIFI_CAPABILITIES_NONE;
  }

  const std::vector<chreSensorInfo> GetSensors() override { return {}; }
};

ScenarioOne::ScenarioOne() {
  // SafeChreMessageFromHostData host_msg;
  // host_msg.appId = TODO; // appId should be read from the BUILD files
  // host_msg.messageType = TODO; // messageType is usually taken from a proto.
  // in our case, it's simply kMessageType.
  // host_msg.messageSize = TODO; // this is sizeof(messageType). we're sending
  // an int in this case.

  // when creating the message, start by creating a pointer to the data we want.
  // sadly, due to low level restrictions, pointers *must* be created using
  // malloc.

  // TODO: malloc a new int* and set its value to kMsesageValue. // NOLINT

  // messages_to_chre_ is a map from messageTime to SafeChreMessageFromHostData.
  // TODO: Add the host_msg about at t = kMessageTime. // NOLINT

  // Note: You do not have to worry about cleaning up msg's memory, or the fact
  // that host_msg is a local variable etc. All of these are handled behind the
  // scene, as long as malloc is used.
}

INTEGRATION_TEST(NanoappTest, ScenarioOne, ScenarioOneTest) {
  // all received host messages can be retrieved by calling GetHostMessages().
  // it returns a vector of pairs, with the first element of the pair being
  // the time the message is received, and the second being a
  // SafeChreMessageToHostData object.

  auto msgs = GetHostMessages();

  ASSERT_GT(msgs.size(), 0);
  EXPECT_EQ(msgs[0].first, kMessageTime);
  auto msg = msgs[0].second;
  ASSERT_EQ(msg.messageSize, sizeof(int));
  EXPECT_EQ(msg.messageType, kMessageType);
  auto msg_val = static_cast<const int*>(msg.message);
  EXPECT_EQ(*msg_val, kMessageValue);
}

}  // namespace
