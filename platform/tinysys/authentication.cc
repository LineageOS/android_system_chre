/*
 * Copyright (C) 2022 The Android Open Source Project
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

#include "chre/platform/shared/authentication.h"

#include "cpufreq_vote.h"

namespace chre {
namespace {

// A data structure needed for SCP chip frequency change
DECLARE_OPPDEV_CPLUSPLUS(gChreScpFreqVote);

}  // anonymous namespace

bool authenticateBinary(const void *binary, size_t appBinaryLen,
                        void **realBinaryStart) {
  scp_vote_opp(&gChreScpFreqVote, CLK_OPP2);
  bool result = authenticateBinaryCommon(binary, appBinaryLen, realBinaryStart);
  scp_unvote_opp(&gChreScpFreqVote, CLK_OPP2);
  return result;
}

}  // namespace chre
