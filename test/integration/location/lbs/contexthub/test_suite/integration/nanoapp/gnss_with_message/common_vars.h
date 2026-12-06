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

#ifndef LOCATION_LBS_CONTEXTHUB_TEST_SUITE_INTEGRATION_NANOAPP_GNSS_WITH_MESSAGE_COMMON_VARS_H_
#define LOCATION_LBS_CONTEXTHUB_TEST_SUITE_INTEGRATION_NANOAPP_GNSS_WITH_MESSAGE_COMMON_VARS_H_

#include <cstdint>
#include <utility>

const int kChangeTriggerDistanceMessageType = 143;
const int kDistanceThresholdCrossedMessage = 123;
const double kEarthRaidusMeters = 6378100.0;
const double kLondonLat = 51.509865;
const double kLondonLong = -0.118092;

struct ChangeTriggerDistanceMessage {
  int new_distance_in_m;
};

enum FullOrHalf {
  kHalfWayPoint,
  kFullWayPoint,
};

struct DistanceThresholdCrossedMessage {
  FullOrHalf full_or_half;  // true for full, false for half
  uint64_t time_crossed;
};

std::pair<double, double> LatLngToXY(double lat, double lng);
std::pair<double, double> XYToLatLng(double x, double y);

#endif  // LOCATION_LBS_CONTEXTHUB_TEST_SUITE_INTEGRATION_NANOAPP_GNSS_WITH_MESSAGE_COMMON_VARS_H_
