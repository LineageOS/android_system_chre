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

#include "location/lbs/contexthub/test_suite/integration/nanoapp/gnss_with_message/common_vars.h"

#include <math.h>

#include <utility>

// works as an approximation over a short area only.
// x = r λ cos(φ0) and y = r φ, where r is the radius of the earth and φ0
// latitude close to the center, taken as London.
std::pair<double, double> LatLngToXY(double lat, double lng) {
  double x = cos(kLondonLat) * kEarthRaidusMeters * lng / 1.0e7;
  double y = kEarthRaidusMeters * lat / 1.0e7;
  return std::make_pair(x, y);
}

std::pair<double, double> XYToLatLng(double x, double y) {
  double lat = 1.0e7 * y / kEarthRaidusMeters;
  double lng = 1.0e7 * x / (kEarthRaidusMeters * cos(kLondonLat));
  return std::make_pair(lat, lng);
}
