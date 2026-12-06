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

#ifndef CHRE_UTIL_RANDOM_H_
#define CHRE_UTIL_RANDOM_H_

#include <cstdint>

namespace chre {

/**
 * A simple pseudo-random number generator based on the Minimum Standard (MINSTD)
 * Linear Congruential Generator (LCG).
 *
 * This class is header-only and does not depend on <random> or external libraries,
 * making it suitable for restricted environments like CHRE.
 */
class SimpleRandom {
 public:
  explicit SimpleRandom(uint32_t seed = kDefaultSeed)
      : mState((seed % kModulus == 0) ? kDefaultSeed : (seed % kModulus)) {}

  /**
   * Generates the next pseudo-random number.
   * @return A pseudo-random 32-bit integer in the range [1, 2147483646].
   */
  uint32_t operator()() {
    uint64_t nextState = (static_cast<uint64_t>(mState) * kMultiplier) % kModulus;
    mState = static_cast<uint32_t>(nextState);
    return mState;
  }

 private:
  static constexpr uint32_t kDefaultSeed = 1;
  static constexpr uint64_t kMultiplier = 48271;
  static constexpr uint64_t kModulus = 2147483647; // 2^31 - 1

  uint32_t mState;
};

}  // namespace chre

#endif  // CHRE_UTIL_RANDOM_H_
