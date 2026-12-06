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

#define OPENSSL_NO_ASM

#include <openssl/base.h>
#include <openssl/bytestring.h>
#include <openssl/mem.h>
#include <openssl/mldsa.h>

#include <cstring>
#include "chre/platform/memory.h"

#include "chre/platform/shared/boringssl/mldsa.h"

extern "C" {

// Stub for BCM random bytes (never called during pure verification)
void BCM_rand_bytes(uint8_t *out, size_t out_len) {
  (void)out;
  (void)out_len;
}

// Redirect BoringSSL internal allocations to CHRE memory manager
void *OPENSSL_malloc(size_t size) {
  return chre::memoryAlloc(size);
}

void OPENSSL_free(void *ptr) {
  chre::memoryFree(ptr);
}

// Constant-time memory comparison required by BoringSSL
int CRYPTO_memcmp(const void *a, const void *b, size_t len) {
  const uint8_t *ua = static_cast<const uint8_t *>(a);
  const uint8_t *ub = static_cast<const uint8_t *>(b);
  uint8_t res = 0;
  for (size_t i = 0; i < len; i++) {
    res |= ua[i] ^ ub[i];
  }
  return res != 0;
}

}  // extern "C"

// Include the Keccak and ML-DSA implementations directly from BoringSSL
#include "src/crypto/fipsmodule/keccak/internal.h"

// Disable Keccak vector extension to avoid clang compiler crash on RISC-V
#undef HAVE_KECCAK_X2

#include "src/crypto/fipsmodule/keccak/keccak.cc.inc"
#include "src/crypto/fipsmodule/mldsa/mldsa.cc.inc"

extern "C" {

MldsaVerifyResult mldsa44_verify(const uint8_t *public_key,
                                 const uint8_t *signature, size_t signature_len,
                                 const uint8_t *message, size_t message_len) {
  if (signature_len != MLDSA44_SIGNATURE_BYTES) {
    return kMldsaVerifySignatureLengthError;
  }

  CBS cbs;
  CBS_init(&cbs, public_key, MLDSA44_PUBLIC_KEY_BYTES);

  struct MLDSA44_public_key *pub = static_cast<struct MLDSA44_public_key *>(
      chre::memoryAlloc(sizeof(struct MLDSA44_public_key)));
  if (pub == nullptr) {
    return kMldsaVerifyAllocFailed;
  }

  if (!MLDSA44_parse_public_key(pub, &cbs)) {
    chre::memoryFree(pub);
    return kMldsaVerifyParseError;
  }

  // Pure ML-DSA verification has an empty context.
  MldsaVerifyResult ret = kMldsaVerifyFailed;
  if (MLDSA44_verify(pub, signature, signature_len, message, message_len,
                     nullptr, 0)) {
    ret = kMldsaVerifySuccess;  // Success
  }

  chre::memoryFree(pub);
  return ret;
}

}  // extern "C"
