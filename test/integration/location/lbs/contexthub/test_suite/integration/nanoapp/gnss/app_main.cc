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
#include <unistd.h>

#include <cinttypes>
#include <cstddef>
#include <cstdint>

#include "chre/util/nanoapp/log.h"

#define LOG_TAG "[IntegrationDemo]"

int cookie_nb = 433;
int nb_of_events_received = 0;

bool nanoappStart(void) {
  LOGD("Nanoapp successfully started.");
  nb_of_events_received = 0;
  chreGnssLocationSessionStartAsync(/*minIntervalMs=*/1000,
                                    /*minTimeToNextFixMs=*/1000,
                                    /*cookie=*/static_cast<void*>(&cookie_nb));
  return true;
}

void nanoappEnd(void) { LOGD("NanoappEnd triggered."); }

void DeleteInt(void* msg, size_t /* messageSize */) {
  auto int_msg = static_cast<int*>(msg);
  delete int_msg;
}

void nanoappHandleEvent(uint32_t /* sender_instance_id */, uint16_t event_type,
                        const void* event_data) {
  if (event_type == CHRE_EVENT_GNSS_LOCATION) {
    nb_of_events_received++;
    auto event = static_cast<const chreGnssLocationEvent*>(event_data);
    LOGD("Received event at time=%" PRIu64 " with lat=%" PRId32
         " and long=%" PRId32,
         event->timestamp, event->latitude_deg_e7, event->longitude_deg_e7);

    if (nb_of_events_received == 5) {
      int* zero = new int(0);
      chreSendMessageToHostEndpoint(zero, sizeof(*zero), 5,
                                    CHRE_HOST_ENDPOINT_BROADCAST, DeleteInt);
      chreGnssLocationSessionStartAsync(
          /*minIntervalMs=*/2000, /*minTimeToNextFixMs=*/2000,
          /*cookie=*/static_cast<void*>(&cookie_nb));
    }

    if (nb_of_events_received == 10) {
      int* one = new int(1);
      chreSendMessageToHostEndpoint(one, sizeof(*one), 5,
                                    CHRE_HOST_ENDPOINT_BROADCAST, DeleteInt);
      chreGnssLocationSessionStopAsync(static_cast<void*>(&cookie_nb));
    }
  }
}

#ifdef SIMULATION_LOAD_STATIC
#include "chre/platform/static_nanoapp_init.h"

CHRE_STATIC_NANOAPP_INIT(GnssTest, 0x12345600000, 0x00000001,
                         chre::NanoappPermissions::CHRE_PERMS_GNSS)

#endif  // SIMULATION_LOAD_STATIC
