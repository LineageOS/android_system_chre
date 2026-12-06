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

#include <chre.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "location/lbs/contexthub/test_suite/integration/chre_integration_lib.h"
#include "location/lbs/contexthub/test_suite/integration/data_feed/data_feed_base.h"
#include "location/lbs/contexthub/test_suite/integration/data_feed/safe_chre_structs.h"
#include "location/lbs/contexthub/test_suite/integration/verify/verification_data.h"

using lbs::contexthub::testing::kMillisToNano;
using lbs::contexthub::testing::kSecsToNano;
using lbs::contexthub::testing::verify::GetHostMessages;

namespace {

class GnssData : public lbs::contexthub::testing::DataFeedBase {
 public:
  GnssData() { skip_initial_message_from_host_ = true; }

  uint32_t GetCapabilitiesBle() override { return CHRE_BLE_CAPABILITIES_NONE; }

  uint32_t GetFilterCapabilitiesBle() override {
    return CHRE_BLE_FILTER_CAPABILITIES_NONE;
  }

  uint32_t GetCapabilitiesGnss() override {
    return CHRE_GNSS_CAPABILITIES_LOCATION;
  }

  uint32_t GetCapabilitiesWwan() override {
    return CHRE_WWAN_CAPABILITIES_NONE;
  }

  uint32_t GetCapabilitiesWifi() override {
    return CHRE_WIFI_CAPABILITIES_NONE;
  }

  const std::vector<chreSensorInfo> GetSensors() override { return {}; }

  SafeChreGnssLocationEvent* ReceivedGnssLocationEventRequestAtTime(
      uint64_t t_ns, uint32_t min_interval_ms,
      uint32_t /* min_time_to_next_fix_ms */) override {
    return EmptyChreGnssLocationEvent(t_ns + min_interval_ms * kMillisToNano);
  }
};

INTEGRATION_TEST(NanoappTest, GnssData, EmptyTestOne) {
  auto msgs = GetHostMessages();
  ASSERT_GT(msgs.size(), 1);                  // for the first message
  EXPECT_EQ(msgs[0].first, 5 * kSecsToNano);  // at 5-seconds?
  auto msg = msgs[0].second;
  EXPECT_EQ(msg.messageType, 5);                        // int
  EXPECT_EQ(*static_cast<const int*>(msg.message), 0);  // check the message
}

INTEGRATION_TEST(NanoappTest, GnssData, EmptyTestTwo) {
  auto msgs = GetHostMessages();
  ASSERT_GT(msgs.size(), 1);                   // for the 2nd message
  EXPECT_EQ(msgs[1].first, 15 * kSecsToNano);  // at 15-seconds?
  auto msg = msgs[1].second;
  EXPECT_EQ(msg.messageType, 5);                        // int
  EXPECT_EQ(*static_cast<const int*>(msg.message), 1);  // check the message
}

}  // namespace
