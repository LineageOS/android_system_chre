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

#ifndef CHRE_PLATFORM_SHARED_BORINGSSL_MLDSA_H_
#define CHRE_PLATFORM_SHARED_BORINGSSL_MLDSA_H_

#include <cstddef>
#include <cstdint>

#define MLDSA44_PUBLIC_KEY_BYTES 1312
#define MLDSA44_SIGNATURE_BYTES 2420

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
  kMldsaVerifySuccess = 0,
  kMldsaVerifySignatureLengthError = -1,
  kMldsaVerifyParseError = -2,
  kMldsaVerifyFailed = -3,
  kMldsaVerifyAllocFailed = -4,
} MldsaVerifyResult;

/**
 * Verifies an ML-DSA-44 signature.
 *
 * @param public_key Pointer to the 1312-byte raw encoded public key.
 * @param signature Pointer to the 2420-byte raw encoded signature.
 * @param signature_len The length of the signature (must be 2420).
 * @param message Pointer to the message to verify.
 * @param message_len The length of the message.
 *
 * @return kMldsaVerifySuccess (0) on success, or a negative error code on
 * failure.
 */
MldsaVerifyResult mldsa44_verify(const uint8_t *public_key,
                                 const uint8_t *signature, size_t signature_len,
                                 const uint8_t *message, size_t message_len);

#ifdef __cplusplus
}
#endif

#endif  // CHRE_PLATFORM_SHARED_BORINGSSL_MLDSA_H_
