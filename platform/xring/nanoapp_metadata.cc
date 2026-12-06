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

#include "chre/util/macros.h"

#ifndef NANOAPP_UNSTABLE_ID
#define NANOAPP_UNSTABLE_ID "nanoapp=unknown@unknown"
#endif

/**
 * Define the unstable ID (which contains the nanoapp name and build ID/version)
 * so it is embedded in the binary. Exporting this symbol ensures it is not
 * stripped by the linker.
 */
extern "C" DLL_EXPORT const char _chreNanoappUnstableId[]
    __attribute__((aligned(8))) = NANOAPP_UNSTABLE_ID;
