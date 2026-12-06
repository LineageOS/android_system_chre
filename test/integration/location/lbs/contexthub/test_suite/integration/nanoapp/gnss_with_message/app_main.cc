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

/* Nanoapp gnss_with_message queries the gnss sensor data to find the device's
 * initial position. It will then monitor the location data until the device is
 * at a distance n meters away from the original location (assume all data is
 * 100% accurate), at which point the nanoapp will send a message to the plafrom
 * informing it of success. It also sends a message once the user is at a
 * location more than n/2 meteres away from the original location.
 *
 * n is set to 1km as a default value, however this nanoapp can receive a
 * ChangeTriggerDistanceMessage message that will then modify this number. As
 * long as this message is received before this nanoapp reports success, the
 * message will be honored. If a new trigger distance is set and we have already
 * crossed that threshold, a success message will be sent immediately. Everytime
 * a ChangeTriggerDistanceMessage is received, the nanaoapp will be eligible to
 * send a new "halfway point" message".
 *
 * The success message is DistanceThresholdCrossedMessage.
 *
 * Example:
 * - no host message is sent. n = 1000.
 * - at a particular t0, we are now 500m away from the initial location. halfway
 *   message is sent.
 * - before reaching 1000m, we received a message to change n to 2000.
 * - upon reaching 2000 a halfway message is sent.
 * - we receive a new message setting n back to 1000, so two messages are
 *   immediately sent, the halfway message and the full distance message. The
 *   nanoapp stops querying for positional data.
 */

#include <chre.h>
#include <math.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <utility>

#include "chre/util/nanoapp/log.h"
#include "location/lbs/contexthub/test_suite/integration/nanoapp/gnss_with_message/common_vars.h"

#define LOG_TAG "[GnssWithMessage]"

#ifdef SIMULATION_LOAD_STATIC
namespace chre {
namespace {
#endif  // SIMULATION_LOAD_STATIC

const int kCookieNb = 433;
int trigger_distance = 1000;
bool initial_loc_read = false;
bool half_distance_sent = false;
bool nanoapp_finished = false;
double last_distance = -1;
std::pair<double, double> initial_pos;

double GetDist(std::pair<double, double> p1, std::pair<double, double> p2) {
  return sqrt((p1.second - p2.second) * (p1.second - p2.second) +
              (p1.first - p2.first) * (p1.first - p2.first));
}

bool nanoappStart() {
  LOGD("Nanoapp successfully started.");
  // reset global variables.
  initial_loc_read = false;
  half_distance_sent = false;
  nanoapp_finished = false;
  last_distance = -1;
  trigger_distance = 1000;
  initial_pos = {0.0, 0.0};

  // location twice a second.
  chreGnssLocationSessionStartAsync(
      /*minIntervalMs=*/500, /*minTimeToNextFixMs=*/0,
      /*cookie=*/static_cast<const void*>(&kCookieNb));

  return true;
}

void nanoappEnd() { LOGD("NanoappEnd triggered."); }

void ReportSuccessIfAny() {
  if (nanoapp_finished) return;
  if (last_distance >= trigger_distance / 2.0 && !half_distance_sent) {
    half_distance_sent = true;
    auto crossed_message = new DistanceThresholdCrossedMessage{
        .full_or_half = kHalfWayPoint,
        .time_crossed = chreGetTime(),
    };
    chreSendMessageToHostEndpoint(
        crossed_message, sizeof(*crossed_message),
        kDistanceThresholdCrossedMessage, CHRE_HOST_ENDPOINT_BROADCAST,
        [](void* msg, size_t) {
          delete static_cast<DistanceThresholdCrossedMessage*>(msg);
        });
  }
  if (last_distance >= trigger_distance) {
    chreGnssLocationSessionStopAsync(static_cast<const void*>(&kCookieNb));
    auto crossed_message = new DistanceThresholdCrossedMessage{
        .full_or_half = kFullWayPoint,
        .time_crossed = chreGetTime(),
    };
    nanoapp_finished = true;
    chreSendMessageToHostEndpoint(
        crossed_message, sizeof(*crossed_message),
        kDistanceThresholdCrossedMessage, CHRE_HOST_ENDPOINT_BROADCAST,
        [](void* msg, size_t) {
          delete static_cast<DistanceThresholdCrossedMessage*>(msg);
        });
  }
}

void nanoappHandleEvent(uint32_t /*sender_instance_id*/, uint16_t event_type,
                        const void* event_data) {
  if (event_type == CHRE_EVENT_MESSAGE_FROM_HOST) {
    auto event = static_cast<const chreMessageFromHostData*>(event_data);

    if (event->messageType == kChangeTriggerDistanceMessageType) {
      auto data =
          static_cast<const ChangeTriggerDistanceMessage*>(event->message);
      trigger_distance = data->new_distance_in_m;
      half_distance_sent = false;
      ReportSuccessIfAny();
    }

  } else if (event_type == CHRE_EVENT_GNSS_LOCATION) {
    auto event = static_cast<const chreGnssLocationEvent*>(event_data);
    if (!initial_loc_read) {
      initial_pos = LatLngToXY(event->latitude_deg_e7, event->longitude_deg_e7);
      initial_loc_read = true;

    } else {
      last_distance = GetDist(initial_pos, LatLngToXY(event->latitude_deg_e7,
                                                      event->longitude_deg_e7));
    }
    ReportSuccessIfAny();
  }
}

#ifdef SIMULATION_LOAD_STATIC
}  // anonymous namespace
}  // namespace chre
#include "chre/platform/static_nanoapp_init.h"

CHRE_STATIC_NANOAPP_INIT(GnssWithMessage, 0x12345600000, 0x00000001,
                         chre::NanoappPermissions::CHRE_PERMS_GNSS)

#endif  // SIMULATION_LOAD_STATIC
