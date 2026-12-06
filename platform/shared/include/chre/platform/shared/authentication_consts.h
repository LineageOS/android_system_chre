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

#ifndef CHRE_PLATFORM_SHARED_AUTHENTICATION_CONSTS_H_
#define CHRE_PLATFORM_SHARED_AUTHENTICATION_CONSTS_H_

#include <cstddef>
#include <cstdint>

namespace chre {

// All the size below are in bytes
constexpr uint32_t kEcdsaP256SigSize = 64;
constexpr uint32_t kEcdsaP256PublicKeySize = 64;
constexpr uint32_t kHeaderSize = 0x1000;
constexpr uint32_t kSha256HashSize = 32;
constexpr uint32_t kMldsa44PublicKeySize = 1312;
constexpr uint32_t kMldsa44SignatureSize = 2420;

// ASCII of "CHRE"
constexpr uint32_t kChreMagicNumber = 0x45524843;

extern const uint8_t kGooglePublicKey[kEcdsaP256PublicKeySize];

extern const uint8_t *const kTrustedProductionPublicKeys[];
extern const size_t kNumTrustedProductionPublicKeys;

extern const uint8_t *const kTrustedProductionMlDsa44PublicKeys[];
extern const size_t kNumTrustedProductionMlDsa44PublicKeys;

#ifdef CHRE_TEST_SIGNED_NAPP_ENABLED
extern const uint8_t kGoogleTestPublicKey[kEcdsaP256PublicKeySize];
extern const uint8_t kGoogleTestMlDsa44PublicKey[kMldsa44PublicKeySize];
#endif

}  // namespace chre

#endif  // CHRE_PLATFORM_SHARED_AUTHENTICATION_CONSTS_H_
