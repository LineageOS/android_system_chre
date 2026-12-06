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
#include <cstdlib>
#include <utility>
#include <vector>

#include "chre_api/chre.h"
#include "location/lbs/contexthub/test_suite/integration/chre_integration_lib.h"
#include "location/lbs/contexthub/test_suite/integration/data_feed/data_feed_base.h"
#include "location/lbs/contexthub/test_suite/integration/data_feed/safe_chre_structs.h"
#include "location/lbs/contexthub/test_suite/integration/nanoapp/gnss_with_message/common_vars.h"
#include "location/lbs/contexthub/test_suite/integration/platform/simulator.h"
#include "location/lbs/contexthub/test_suite/integration/verify/verification_data.h"

using lbs::contexthub::testing::kMillisToNano;
using lbs::contexthub::testing::kSecsToNano;
using lbs::contexthub::testing::verify::GetHostMessages;

namespace {

class ScenarioX : public lbs::contexthub::testing::DataFeedBase {
 public:
  explicit ScenarioX(uint64_t speed) {
    skip_initial_message_from_host_ = true;
    // assume we're only moving along the x-axis
    velocity_m_per_second_ = std::make_pair(speed, 0);
    prev_loc_ = LatLngToXY(kLondonLat, kLondonLong);
  }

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

  // return initial_loc + v*t
  SafeChreGnssLocationEvent* ReceivedGnssLocationEventRequestAtTime(
      uint64_t t_ns, uint32_t min_interval_ms,
      uint32_t /* min_time_to_next_fix_ms */) override {
    // respond twice as fast as expected.
    uint64_t next_measure_t = t_ns + min_interval_ms * kMillisToNano / 2;
    prev_loc_.first += velocity_m_per_second_.first *
                       (next_measure_t - prev_time_) / kSecsToNano;
    prev_loc_.second += velocity_m_per_second_.second *
                        (next_measure_t - prev_time_) / kSecsToNano;
    prev_time_ = next_measure_t;

    auto lat_lng_pos = XYToLatLng(prev_loc_.first, prev_loc_.second);
    auto loc = EmptyChreGnssLocationEvent(next_measure_t);
    loc->latitude_deg_e7 = lat_lng_pos.first;
    loc->longitude_deg_e7 = lat_lng_pos.second;
    return loc;
  }

 protected:
  std::pair<double, double> prev_loc_;
  uint64_t prev_time_ = 0;
  std::pair<double, double> velocity_m_per_second_;
};

class ScenarioOne : public ScenarioX {
 public:
  ScenarioOne() : ScenarioX(50) {}
};

class ScenarioTwo : public ScenarioX {
 public:
  ScenarioTwo() : ScenarioX(200) {}
};

// check that the message is of the expected type, reported time = message time,
// the time value is within (lower, upper), and the message of the correct
// type.
void AssertMessageRange(std::pair<uint64_t, chreMessageToHostData> entry,
                        uint64_t lower, uint64_t upper, FullOrHalf type) {
  EXPECT_EQ(entry.second.messageType, kDistanceThresholdCrossedMessage);
  auto msg =
      static_cast<const DistanceThresholdCrossedMessage*>(entry.second.message);
  EXPECT_EQ(msg->time_crossed, entry.first);
  EXPECT_EQ(msg->full_or_half, type);
  EXPECT_LT(entry.first, upper);
  EXPECT_GT(entry.first, lower);
}

INTEGRATION_TEST(NanoappTest, ScenarioOne, ScenarioOneTest) {
  auto msgs = GetHostMessages();
  ASSERT_EQ(msgs.size(), 2);  // one for half, one for full.
  // at a speed of 50m/s we need 10 seconds for the half point and 20 for full.
  AssertMessageRange(msgs[0], 9 * kSecsToNano, 11 * kSecsToNano, kHalfWayPoint);
  AssertMessageRange(msgs[1], 19 * kSecsToNano, 21 * kSecsToNano,
                     kFullWayPoint);
}

INTEGRATION_TEST(NanoappTest, ScenarioTwo, ScenarioTwoTest) {
  auto msgs = GetHostMessages();
  ASSERT_EQ(msgs.size(), 2);  // one for half, one for full.
  // at a speed of 200m/s we need 2.5 seconds for the half point and 5 for full.
  AssertMessageRange(msgs[0], 2 * kSecsToNano, 3.1 * kSecsToNano,
                     kHalfWayPoint);
  AssertMessageRange(msgs[1], 4 * kSecsToNano, 6 * kSecsToNano, kFullWayPoint);
}

// starts at 50m/s. Upon getting the halfway message, doubles speed and triples
// threshold distance. Upon getting halfway again, reverts to the initial value
// of threshold of 1km, promoting an immediate termination.
class DoubleSpeedThenFallBack : public ScenarioX {
 public:
  DoubleSpeedThenFallBack() : ScenarioX(50) {}

  void ReceivedMessageFromNanoapp(
      uint64_t t_ns, const SafeChreMessageToHostData& message) override {
    if (message.messageType == kDistanceThresholdCrossedMessage) {
      auto msg =
          static_cast<const DistanceThresholdCrossedMessage*>(message.message);

      if (msg->full_or_half == kHalfWayPoint) {
        if (!doubled_) {
          doubled_ = true;
          velocity_m_per_second_.first *= 2;
          velocity_m_per_second_.second *= 2;
          SendNewThreshold(t_ns, 3000);

        } else if (doubled_ && !finalized_) {
          finalized_ = true;
          SendNewThreshold(t_ns, 1000);
        }

      } else {
        // sending a message after termination should be ignored by the nanoapp.
        SendNewThreshold(t_ns + 1, 1000);
      }
    }
  }

 private:
  bool doubled_ = false;
  bool finalized_ = false;
  void SendNewThreshold(uint64_t t_ns, int distance) {
    ChangeTriggerDistanceMessage* msg =
        static_cast<ChangeTriggerDistanceMessage*>(
            malloc(sizeof(ChangeTriggerDistanceMessage)));
    msg->new_distance_in_m = distance;

    SafeChreMessageFromHostData safe_msg;
    safe_msg.appId = 0x12345600000;
    safe_msg.messageType = kChangeTriggerDistanceMessageType;
    safe_msg.messageSize = sizeof(ChangeTriggerDistanceMessage);
    safe_msg.message = static_cast<void*>(msg);
    safe_msg.hostEndpoint = 1234;
    messages_to_chre_[t_ns] = safe_msg;
  }
};

INTEGRATION_TEST(NanoappTest, DoubleSpeedThenFallBack, DoubleFallbackTest) {
  auto msgs = GetHostMessages();
  ASSERT_EQ(msgs.size(), 4);  // three halfs, one full.
  // at an initial speed of 50m/s, we expect the first message to arrive at
  // 10s. After that we double the requirement to n = 3km and the speed to
  // 100m/s We'll need an extra 10s to get to half again, at which point we
  // should get a message with the next two messages immediately.
  AssertMessageRange(msgs[0], 9 * kSecsToNano, 11 * kSecsToNano, kHalfWayPoint);
  AssertMessageRange(msgs[1], 19 * kSecsToNano, 21 * kSecsToNano,
                     kHalfWayPoint);
  AssertMessageRange(msgs[2], 19 * kSecsToNano, 21 * kSecsToNano,
                     kHalfWayPoint);
  AssertMessageRange(msgs[3], 19 * kSecsToNano, 21 * kSecsToNano,
                     kFullWayPoint);
}

}  // namespace
