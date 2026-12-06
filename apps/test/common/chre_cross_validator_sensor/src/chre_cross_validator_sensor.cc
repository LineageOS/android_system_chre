/*
 * Copyright (C) 2020 The Android Open Source Project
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

/**
 * The nanoapp that will request data from CHRE apis and send that data back to
 * the host so that it can be compared against host side data. The nanoapp will
 * request different chre apis (wifi, sensor, etc) depeding on the message type
 * given in start message.
 */

#include "chre_cross_validator_sensor_manager.h"

/* TODO(b/148481242): Send all errors to host as well as just logging them as
 * errors.
 *
 * TODO(b/146052784): Create a helper function to get string version of
 * sensorType for logging.
 */

#ifdef CHRE_NANOAPP_INTERNAL
namespace chre {
namespace {
#endif  // CHRE_NANOAPP_INTERNAL

void nanoappHandleEvent(uint32_t senderInstanceId, uint16_t eventType,
                        const void *eventData) {
  if (eventType == CHRE_EVENT_MESSAGE_FROM_HOST) {
    auto *hostData = static_cast<const chreMessageFromHostData *>(eventData);
    if (hostData->messageType ==
        chre_cross_validation_sensor_MessageType_CHRE_CROSS_VALIDATION_TEARDOWN) {
      chre::cross_validator_sensor::ManagerSingleton::deinit();
      chre::cross_validator_sensor::ManagerSingleton::init();
      return;
    }
  }

  // 2. Pass all other events (and non-teardown host messages) to the active
  // manager
  chre::cross_validator_sensor::ManagerSingleton::get()->handleEvent(
      senderInstanceId, eventType, eventData);
}

bool nanoappStart(void) {
  chre::cross_validator_sensor::ManagerSingleton::init();
  return true;
}

void nanoappEnd(void) {
  chre::cross_validator_sensor::ManagerSingleton::deinit();
}

#ifdef CHRE_NANOAPP_INTERNAL
}  // anonymous namespace
}  // namespace chre

#include "chre/platform/static_nanoapp_init.h"
#include "chre/util/nanoapp/app_id.h"
#include "chre/util/system/napp_permissions.h"

CHRE_STATIC_NANOAPP_INIT(ChreCrossValidatorSensor, 0x476f6f6754000002,
                         0x00000002, chre::NanoappPermissions::CHRE_PERMS_NONE);
#endif  // CHRE_NANOAPP_INTERNAL