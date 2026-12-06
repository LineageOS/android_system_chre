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

#include <cstddef>

#include "chre/core/nanoapp.h"
#include "chre/core/static_nanoapps.h"

#ifdef SIMULATION_LOAD_STATIC
namespace chre {

StaticNanoappInitFunction const kStaticNanoappList[] = {};

const size_t kStaticNanoappCount = ARRAY_SIZE(kStaticNanoappList);
}  // namespace chre
#endif  // SIMULATION_LOAD_STATIC
