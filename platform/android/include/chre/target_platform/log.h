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

#ifndef CHRE_PLATFORM_ANDROID_LOG_H_
#define CHRE_PLATFORM_ANDROID_LOG_H_

#include "chre/platform/android/platform_log.h"
#include "chre_api/chre/re.h"

#define LOGE(fmt, ...) \
  ::chre::PlatformLog::log(CHRE_LOG_ERROR, fmt, ##__VA_ARGS__)
#define LOGW(fmt, ...) \
  ::chre::PlatformLog::log(CHRE_LOG_WARN, fmt, ##__VA_ARGS__)
#define LOGI(fmt, ...) \
  ::chre::PlatformLog::log(CHRE_LOG_INFO, fmt, ##__VA_ARGS__)
#define LOGD(fmt, ...) \
  ::chre::PlatformLog::log(CHRE_LOG_DEBUG, fmt, ##__VA_ARGS__)

#endif  // CHRE_PLATFORM_ANDROID_LOG_H_
