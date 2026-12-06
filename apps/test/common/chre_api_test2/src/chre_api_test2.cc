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

#ifdef CHRE_NANOAPP_INTERNAL

#include <cinttypes>

#include "chre_api/chre.h"
#include "chre_api_test_manager.h"

namespace chre {
namespace {

void nanoappHandleEvent(uint32_t senderInstanceId, uint16_t eventType,
                        const void *eventData) {
  ChreApiTest2ManagerSingleton::get()->handleEvent(senderInstanceId, eventType,
                                                   eventData);
}
bool nanoappStart(void) {
  ChreApiTest2ManagerSingleton::init();
  return ChreApiTest2ManagerSingleton::get()->start();
}

void nanoappEnd(void) {
  ChreApiTest2ManagerSingleton::get()->end();
  ChreApiTest2ManagerSingleton::deinit();
}

}  // anonymous namespace
}  // namespace chre

#include "chre/platform/static_nanoapp_init.h"
#include "chre/util/nanoapp/app_id.h"
#include "chre/util/system/napp_permissions.h"

CHRE_STATIC_NANOAPP_INIT(ChreApiTest2, 0x476f6f675400000e, 0x00010000,
                         chre::NanoappPermissions::CHRE_PERMS_ALL);

#endif  // CHRE_NANOAPP_INTERNAL
