/*
 * Copyright (C) 2024 The Android Open Source Project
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

#include <cinttypes>

#include "chre_cross_validator_wwan_manager.h"

#include "chre_api/chre.h"

#ifdef CHRE_NANOAPP_INTERNAL
namespace chre {
namespace {
#endif  // CHRE_NANOAPP_INTERNAL

void nanoappHandleEvent(uint32_t senderInstanceId, uint16_t eventType,
                        const void *eventData) {
  if (eventType == CHRE_EVENT_MESSAGE_FROM_HOST) {
    auto *hostData = static_cast<const chreMessageFromHostData *>(eventData);
    if (hostData->messageType ==
        chre_cross_validation_wwan_MessageType_CHRE_CROSS_VALIDATION_TEARDOWN) {
      chre::cross_validator_wwan::ManagerSingleton::deinit();
      chre::cross_validator_wwan::ManagerSingleton::init();
      return;
    }
  }

  chre::cross_validator_wwan::ManagerSingleton::get()->handleEvent(
      senderInstanceId, eventType, eventData);
}

bool nanoappStart(void) {
  chre::cross_validator_wwan::ManagerSingleton::init();
  return true;
}

void nanoappEnd(void) {
  chre::cross_validator_wwan::ManagerSingleton::deinit();
}

#ifdef CHRE_NANOAPP_INTERNAL
}  // anonymous namespace
}  // namespace chre

#include "chre/platform/static_nanoapp_init.h"
#include "chre/util/nanoapp/app_id.h"
#include "chre/util/system/napp_permissions.h"

CHRE_STATIC_NANOAPP_INIT(ChreCrossValidatorWwan, 0x476f6f6754000011, 0x00000001,
                         chre::NanoappPermissions::CHRE_PERMS_WWAN);
#endif  // CHRE_NANOAPP_INTERNAL
