/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, Component
 * software distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "chre/platform/shared/nanoapp_dso_util.h"

#include <gtest/gtest.h>

#include "chre/version.h"

namespace chre {
namespace {

TEST(NanoappDsoUtilTest, ValidateAppInfoNormalCasePasses) {
  struct chreNslNanoappInfo appInfo = {};
  appInfo.magic = CHRE_NSL_NANOAPP_INFO_MAGIC;
  appInfo.structMinorVersion = CHRE_NSL_NANOAPP_INFO_STRUCT_MINOR_VERSION;
  appInfo.targetApiVersion = CHRE_API_VERSION;
  appInfo.appId = 0x1234567890123456;
  appInfo.appVersion = 1;
  appInfo.name = "TestApp";
  appInfo.vendor = "Google";

  // Matching expected appId passes validation.
  EXPECT_TRUE(validateAppInfo(0x1234567890123456, 1, CHRE_API_VERSION, &appInfo));
}

TEST(NanoappDsoUtilTest, ValidateAppInfoRejectsAppIdZero) {
  struct chreNslNanoappInfo appInfo = {};
  appInfo.magic = CHRE_NSL_NANOAPP_INFO_MAGIC;
  appInfo.structMinorVersion = CHRE_NSL_NANOAPP_INFO_STRUCT_MINOR_VERSION;
  appInfo.targetApiVersion = CHRE_API_VERSION;
  appInfo.appId = 0;  // Invalid internal app ID 0
  appInfo.appVersion = 1;
  appInfo.name = "TestApp";
  appInfo.vendor = "Google";

  // Internal appId == 0 fails validation.
  EXPECT_FALSE(validateAppInfo(0, 1, CHRE_API_VERSION, &appInfo));
}

TEST(NanoappDsoUtilTest, ValidateAppInfoRejectsMismatchedAppId) {
  struct chreNslNanoappInfo appInfo = {};
  appInfo.magic = CHRE_NSL_NANOAPP_INFO_MAGIC;
  appInfo.structMinorVersion = CHRE_NSL_NANOAPP_INFO_STRUCT_MINOR_VERSION;
  appInfo.targetApiVersion = CHRE_API_VERSION;
  appInfo.appId = 0x1234567890123456;
  appInfo.appVersion = 1;
  appInfo.name = "TestApp";
  appInfo.vendor = "Google";

  EXPECT_FALSE(validateAppInfo(0x9999999999999999, 1, CHRE_API_VERSION, &appInfo));
}

}  // namespace
}  // namespace chre
