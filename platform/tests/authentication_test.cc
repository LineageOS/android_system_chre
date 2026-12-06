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

#include <gtest/gtest.h>
#include <algorithm>
#include <cstring>
#include <vector>

#include "chre/platform/shared/authentication.h"
#include "chre/platform/shared/boringssl/mldsa.h"
#include "mbedtls/sha256.h"

namespace chre {
extern const uint8_t kSignedBinary[4107];
}  // namespace chre

TEST(AuthenticationTest, SuccessCase) {
  void *realBinaryStart = nullptr;
  EXPECT_TRUE(chre::authenticateBinaryCommon(
      chre::kSignedBinary, sizeof(chre::kSignedBinary), &realBinaryStart));
  EXPECT_EQ(realBinaryStart, chre::kSignedBinary + 0x1000);
}

TEST(AuthenticationTest, TooShortBinary) {
  void *realBinaryStart = nullptr;
  EXPECT_FALSE(chre::authenticateBinaryCommon(chre::kSignedBinary, 0x1000,
                                              &realBinaryStart));
}

TEST(AuthenticationTest, MismatchedMagic) {
  std::vector<uint8_t> buffer(
      chre::kSignedBinary, chre::kSignedBinary + sizeof(chre::kSignedBinary));
  buffer[0x400] ^= 0xFF;  // Corrupt magic (first byte of magic)
  void *realBinaryStart = nullptr;
  EXPECT_FALSE(chre::authenticateBinaryCommon(buffer.data(), buffer.size(),
                                              &realBinaryStart));
}

TEST(AuthenticationTest, UnsupportedVersion) {
  std::vector<uint8_t> buffer(
      chre::kSignedBinary, chre::kSignedBinary + sizeof(chre::kSignedBinary));
  buffer[0x404] = 2;  // Corrupt version (expected 1)
  void *realBinaryStart = nullptr;
  EXPECT_FALSE(chre::authenticateBinaryCommon(buffer.data(), buffer.size(),
                                              &realBinaryStart));
}

TEST(AuthenticationTest, MismatchedLength) {
  void *realBinaryStart = nullptr;
  // Pass wrong size argument (expected sizeof(kSignedBinary))
  EXPECT_FALSE(chre::authenticateBinaryCommon(
      chre::kSignedBinary, sizeof(chre::kSignedBinary) - 1, &realBinaryStart));
}

TEST(AuthenticationTest, UntrustedPublicKey) {
  std::vector<uint8_t> buffer(
      chre::kSignedBinary, chre::kSignedBinary + sizeof(chre::kSignedBinary));
  buffer[0x200] ^= 0xFF;  // Corrupt public key in header
  void *realBinaryStart = nullptr;
  EXPECT_FALSE(chre::authenticateBinaryCommon(buffer.data(), buffer.size(),
                                              &realBinaryStart));
}

TEST(AuthenticationTest, IncorrectHash) {
  std::vector<uint8_t> buffer(
      chre::kSignedBinary, chre::kSignedBinary + sizeof(chre::kSignedBinary));
  buffer[0x1000] ^= 0xFF;  // Corrupt binary data (hash will mismatch)
  void *realBinaryStart = nullptr;
  EXPECT_FALSE(chre::authenticateBinaryCommon(buffer.data(), buffer.size(),
                                              &realBinaryStart));
}

TEST(AuthenticationTest, SignatureVerificationFails) {
  std::vector<uint8_t> buffer(
      chre::kSignedBinary, chre::kSignedBinary + sizeof(chre::kSignedBinary));

  // Modify binary data
  buffer[0x1000] ^= 0xFF;

  // Recalculate hash to bypass hash check
  uint8_t newHash[32];
  mbedtls_sha256(buffer.data() + 0x1000, buffer.size() - 0x1000, newHash, 0);
  memcpy(buffer.data() + 0x420, newHash,
         32);  // Update hash in headerInfo (binarySha256 is at offset 0x420)

  // Should fail at signature verification because header changed
  void *realBinaryStart = nullptr;
  EXPECT_FALSE(chre::authenticateBinaryCommon(buffer.data(), buffer.size(),
                                              &realBinaryStart));
}

namespace chre {
extern const uint8_t kSignedBinaryCose[4387];
}  // namespace chre

TEST(AuthenticationTest, CoseSuccessCase) {
  void *realBinaryStart = nullptr;
  EXPECT_TRUE(chre::authenticateBinaryCommon(chre::kSignedBinaryCose,
                                             sizeof(chre::kSignedBinaryCose),
                                             &realBinaryStart));
  // The headerSize is calculated as 16 + cborSize
  // The cbor is 3068 - 11 = 3057.
  // We can just verify it is not null.
  EXPECT_NE(realBinaryStart, nullptr);
}

TEST(AuthenticationTest, CoseTooShortBinary) {
  void *realBinaryStart = nullptr;
  EXPECT_FALSE(chre::authenticateBinaryCommon(chre::kSignedBinaryCose, 10,
                                              &realBinaryStart));
}

TEST(AuthenticationTest, CoseMismatchedMagic) {
  std::vector<uint8_t> buffer(
      chre::kSignedBinaryCose,
      chre::kSignedBinaryCose + sizeof(chre::kSignedBinaryCose));
  buffer[0] ^= 0xFF;  // Corrupt magic
  void *realBinaryStart = nullptr;
  EXPECT_FALSE(chre::authenticateBinaryCommon(buffer.data(), buffer.size(),
                                              &realBinaryStart));
}

TEST(AuthenticationTest, CoseUnsupportedVersion) {
  std::vector<uint8_t> buffer(
      chre::kSignedBinaryCose,
      chre::kSignedBinaryCose + sizeof(chre::kSignedBinaryCose));
  buffer[4] = 3;  // Corrupt version (expected 2)
  void *realBinaryStart = nullptr;
  EXPECT_FALSE(chre::authenticateBinaryCommon(buffer.data(), buffer.size(),
                                              &realBinaryStart));
}

TEST(AuthenticationTest, CoseIncorrectHash) {
  std::vector<uint8_t> buffer(
      chre::kSignedBinaryCose,
      chre::kSignedBinaryCose + sizeof(chre::kSignedBinaryCose));
  // Binary is at the end. Last 11 bytes are "Hello CHRE!"
  buffer[buffer.size() - 1] ^=
      0xFF;  // Corrupt binary data (hash will mismatch)
  void *realBinaryStart = nullptr;
  EXPECT_FALSE(chre::authenticateBinaryCommon(buffer.data(), buffer.size(),
                                              &realBinaryStart));
}

TEST(AuthenticationTest, CoseSignatureVerificationFails) {
  std::vector<uint8_t> buffer(
      chre::kSignedBinaryCose,
      chre::kSignedBinaryCose + sizeof(chre::kSignedBinaryCose));

  // Modify binary data
  buffer[buffer.size() - 1] ^= 0xFF;

  // Recalculate hash to bypass hash check
  uint8_t newHash[32];
  mbedtls_sha256(buffer.data() + buffer.size() - 11, 11, newHash, 0);

  // In our COSE CBOR payload, HeaderInfo hash is at a specific offset.
  // We generated it with struct HeaderInfo at the very start of the payload
  // byte string. The prefix is 16 bytes. The CBOR array headers take a few
  // bytes. Let's just find the original hash in the buffer and replace it. We
  // know the original binary data was "Hello CHRE!".
  uint8_t oldHash[32];
  mbedtls_sha256((const uint8_t *)"Hello CHRE!", 11, oldHash, 0);

  auto it = std::search(buffer.begin(), buffer.end(), oldHash, oldHash + 32);
  if (it != buffer.end()) {
    std::copy(newHash, newHash + 32, it);
  }

  // Should fail at signature verification because the signature was computed
  // over the old HeaderInfo payload.
  void *realBinaryStart = nullptr;
  EXPECT_FALSE(chre::authenticateBinaryCommon(buffer.data(), buffer.size(),
                                              &realBinaryStart));
}

namespace chre {
extern const uint8_t kSignedBinaryCoseEcdsa[780];
}

TEST(AuthenticationTest, CoseEcdsaSuccessCase) {
  void *realBinaryStart = nullptr;
  EXPECT_TRUE(chre::authenticateBinaryCommon(
      chre::kSignedBinaryCoseEcdsa, sizeof(chre::kSignedBinaryCoseEcdsa),
      &realBinaryStart));
  EXPECT_NE(realBinaryStart, nullptr);
}

extern "C" {
MldsaVerifyResult mldsa44_verify(const uint8_t * /* public_key */,
                                 const uint8_t * /* signature */,
                                 size_t /* signature_len */,
                                 const uint8_t *message, size_t message_len) {
  // Mock verification for host tests.
  // We check if the message is the expected HeaderInfo for the test asset.
  // In the failure test, the message (HeaderInfo) is modified to bypass the
  // hash check. Specifically, the binarySha256 field (at offset 32) is
  // modified. We verify it matches the SHA-256 of "Hello CHRE!".
  constexpr uint8_t kExpectedHash[32] = {
      0xa2, 0x2d, 0xa6, 0xfd, 0x14, 0x1e, 0x70, 0x04, 0xbd, 0xfb, 0x9e,
      0xdc, 0x1a, 0xa0, 0xe1, 0xfc, 0x8e, 0xc6, 0xba, 0xe4, 0xf4, 0x60,
      0x01, 0x7e, 0x75, 0x36, 0xcc, 0x66, 0x4a, 0x6e, 0xed, 0x2c};
  if (message_len >= 64 && std::memcmp(message + 32, kExpectedHash, 32) == 0) {
    return kMldsaVerifySuccess;
  }
  return kMldsaVerifyFailed;
}
}
