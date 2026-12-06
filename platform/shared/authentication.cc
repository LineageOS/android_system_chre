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

#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "chre/platform/log.h"
#include "chre/platform/shared/authentication.h"
#include "chre/platform/shared/authentication_consts.h"
#include "chre/util/macros.h"

#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"

#include "chre/platform/shared/boringssl/mldsa.h"
#include "chre/platform/shared/cbor_parser.h"

namespace chre {
namespace {

/**
 * A data structure encapsulating metadata necessary for nanoapp binary
 * signature verification.
 *
 * Note that the structure field names that start with 'reserved' are currently
 * unused.
 */
struct HeaderInfo {
  /**
   * A magic number indicating the start of the header info, ASCII decodes to
   * 'CHRE'.
   */
  uint32_t magic;

  uint32_t headerVersion;

  // TODO(b/260099197): We should have a hardware backed rollback info check.
  uint32_t reservedRollbackInfo;

  /** The size in bytes of the actual nanoapp binary. */
  uint32_t binaryLength;

  /** The flag indicating the public key size. */
  uint64_t flags[2];

  /** The SHA-256 hash of the actual nanoapp binary. */
  uint8_t binarySha256[kSha256HashSize];

  uint8_t reservedChipId[32];

  uint8_t reservedAuthConfig[256];

  uint8_t reservedImageConfig[256];
};

/**
 * A header containing information relevant to nanoapp signature authentication
 * that is tacked onto every signed nanoapp.
 */
struct ImageHeader {
  /** The zero-padded signature of the nanoapp binary. */
  uint8_t signature[512];

  /** The zero-padded public key for the key pair used to sign the hash, which
   * we use to verify whether we trust the signer or not. */
  uint8_t publicKey[512];

  /** @see struct HeaderInfo. */
  HeaderInfo headerInfo;
};

/**
 * Fixed prefix for COSE signature header.
 * Every COSE signed nanoapp binary starts with this prefix.
 */
struct CoseHeaderPrefix {
  /** Magic number used to verify the file format is a CHRE nanoapp (typically
   * matches kChreMagicNumber). */
  uint32_t magic;

  /** Header version number, should be 2 for COSE. */
  uint32_t headerVersion;

  /** The total size of the signature header, including this prefix and the
   * subsequent CBOR payload. */
  uint32_t headerSize;

  /** The size of the CBOR-encoded payload (COSE_Sign structure) immediately
   * following this prefix. */
  uint32_t cborPayloadSize;
};

class Authenticator {
 public:
  Authenticator() {
    mbedtls_ecp_group_init(&mGroup);
    mbedtls_ecp_point_init(&mQ);
    mbedtls_mpi_init(&mR);
    mbedtls_mpi_init(&mS);
  }

  ~Authenticator() {
    mbedtls_mpi_free(&mS);
    mbedtls_mpi_free(&mR);
    mbedtls_ecp_point_free(&mQ);
    mbedtls_ecp_group_free(&mGroup);
  }

  bool loadEcpGroup() {
    int result = mbedtls_ecp_group_load(&mGroup, MBEDTLS_ECP_DP_SECP256R1);
    if (result != 0) {
      LOGE("Failed to load ecp group. Error code: %d", result);
      return false;
    }
    return true;
  }

  bool loadPublicKey(const uint8_t *publicKey) {
    // 0x04 prefix is required by mbedtls
    constexpr uint8_t kPublicKeyPrefix = 0x04;
    uint8_t buffer[kEcdsaP256PublicKeySize + 1] = {kPublicKeyPrefix};
    memcpy(buffer + 1, publicKey, kEcdsaP256PublicKeySize);
    int result =
        mbedtls_ecp_point_read_binary(&mGroup, &mQ, buffer, ARRAY_SIZE(buffer));
    if (result != 0) {
      LOGE("Failed to load the public key. Error code: %d", result);
      return false;
    }
    return true;
  }

  bool loadSignatureBytes(const uint8_t *sigBytes, size_t sigLen) {
    if (sigLen != kEcdsaP256SigSize) {
      return false;
    }
    constexpr uint32_t kRSigSize = kEcdsaP256SigSize / 2;
    constexpr uint32_t kSSigSize = kEcdsaP256SigSize / 2;
    int result = mbedtls_mpi_read_binary(&mR, sigBytes, kRSigSize);
    if (result != 0) {
      LOGE("Failed to read r signature. Error code: %d", result);
      return false;
    }
    result = mbedtls_mpi_read_binary(&mS, sigBytes + kRSigSize, kSSigSize);
    if (result != 0) {
      LOGE("Failed to read s signature. Error code: %d", result);
      return false;
    }
    return true;
  }

  bool authenticatePayload(const uint8_t *payload, size_t payloadLen) {
    unsigned char digest[kSha256HashSize] = {};
    mbedtls_sha256(payload, payloadLen, digest, /* is224= */ 0);
    int result = mbedtls_ecdsa_verify(&mGroup, digest, ARRAY_SIZE(digest), &mQ,
                                      &mR, &mS);
    if (result != 0) {
      LOGE("Signature verification failed. Error code: %d", result);
      return false;
    }
    return true;
  }

 private:
  mbedtls_ecp_group mGroup;
  mbedtls_ecp_point mQ;
  mbedtls_mpi mR;
  mbedtls_mpi mS;
};

/** Retrieves the public key length based on the flag. */
uint32_t getPublicKeyLength(const uint64_t *flag) {
  constexpr int kPkSizeMaskPosition = 9;
  constexpr uint64_t kPkSizeMask = 0x3;
  uint8_t keySizeFlag = ((*flag) >> kPkSizeMaskPosition) & kPkSizeMask;
  switch (keySizeFlag) {
    case 0:
      return 64;
    case 1:
      return 96;
    case 2:
      return 132;
    default:
      LOGE("Unsupported flags in nanoapp header!");
      return 0;
  }
}

/** Checks if the hash provided in the header is derived from the image. */
bool hasCorrectHash(const void *head, size_t headerSize, size_t realImageSize,
                    const uint8_t *hashProvided) {
  const auto image = static_cast<const uint8_t *>(head) + headerSize;
  uint8_t hashCalculated[kSha256HashSize] = {};
  mbedtls_sha256(image, realImageSize, hashCalculated, /* is224= */ 0);
  return memcmp(hashCalculated, hashProvided, kSha256HashSize) == 0;
}

/** Checks if the public key in the header matches the production public key. */
bool isValidTrustedEcdsaPublicKey(const uint8_t *publicKey,
                                  size_t publicKeyLength) {
  if (publicKeyLength != kEcdsaP256PublicKeySize) {
    LOGE("Public key length %zu is unexpected.", publicKeyLength);
    return false;
  }
  for (size_t i = 0; i < kNumTrustedProductionPublicKeys; i++) {
    const uint8_t *trustedKey = kTrustedProductionPublicKeys[i];
    if (memcmp(trustedKey, publicKey, kEcdsaP256PublicKeySize) == 0) {
      return true;
    }
  }
#ifdef CHRE_TEST_SIGNED_NAPP_ENABLED
  if (memcmp(kGoogleTestPublicKey, publicKey, kEcdsaP256PublicKeySize) == 0) {
    LOGW(
        "Test public key is matched. Please make sure this is a dev device, or "
        "the device is exposed to security risks");
    return true;
  }
#endif
  return false;
}

/** Checks if the ML-DSA-44 public key in the header matches the production
 * public key. */
bool isValidTrustedMlDsa44PublicKey(const uint8_t *publicKey,
                                    size_t publicKeyLength) {
  if (publicKeyLength != kMldsa44PublicKeySize) {
    LOGE("ML-DSA-44 Public key length %zu is unexpected.", publicKeyLength);
    return false;
  }
  for (size_t i = 0; i < kNumTrustedProductionMlDsa44PublicKeys; i++) {
    const uint8_t *trustedKey = kTrustedProductionMlDsa44PublicKeys[i];
    if (memcmp(trustedKey, publicKey, kMldsa44PublicKeySize) == 0) {
      return true;
    }
  }
#ifdef CHRE_TEST_SIGNED_NAPP_ENABLED
  if (memcmp(kGoogleTestMlDsa44PublicKey, publicKey, kMldsa44PublicKeySize) ==
      0) {
    LOGW(
        "Test ML-DSA-44 public key is matched. Please make sure this is a dev "
        "device, or "
        "the device is exposed to security risks");
    return true;
  }
#endif
  return false;
}

bool verifyMlDsa44Signature(const uint8_t *sigValBytes, size_t sigValLen,
                            const uint8_t *payloadBytes, size_t payloadLen,
                            const uint8_t *headerPubKey,
                            size_t headerPubKeyLen) {
  if (sigValLen != kMldsa44SignatureSize) {
    LOGE("ML-DSA-44 signature has invalid size: %zu", sigValLen);
    return false;
  }

  if (headerPubKey == nullptr) {
    LOGE("ML-DSA-44 signature header does not contain a public key");
    return false;
  }

  if (!isValidTrustedMlDsa44PublicKey(headerPubKey, headerPubKeyLen)) {
    LOGE("ML-DSA-44 header public key is not trusted");
    return false;
  }

  if (mldsa44_verify(headerPubKey, sigValBytes, sigValLen, payloadBytes,
                     payloadLen) != 0) {
    LOGE("ML-DSA-44 signature verification failed for provided trusted key");
    return false;
  }

  return true;
}

bool verifyEcdsaSignature(const uint8_t *sigValBytes, size_t sigValLen,
                          const uint8_t *payloadBytes, size_t payloadLen,
                          const uint8_t *headerPubKey, size_t headerPubKeyLen) {
  if (headerPubKey == nullptr) {
    LOGE("ECDSA signature header does not contain a public key");
    return false;
  }

  if (!isValidTrustedEcdsaPublicKey(headerPubKey, headerPubKeyLen)) {
    LOGE("ECDSA header public key is not trusted");
    return false;
  }

  Authenticator authenticator;
  if (!authenticator.loadEcpGroup() ||
      !authenticator.loadSignatureBytes(sigValBytes, sigValLen)) {
    return false;
  }

  if (!authenticator.loadPublicKey(headerPubKey) ||
      !authenticator.authenticatePayload(payloadBytes, payloadLen)) {
    LOGE("ECDSA signature verification failed for provided trusted key");
    return false;
  }

  return true;
}

/**
 * Parses and validates the COSE header prefix, determining the start and end
 * of the CBOR payload.
 */
bool parseAndValidateCoseHeaderPrefix(const void *binary, size_t appBinaryLen,
                                      size_t *outHeaderSize,
                                      const uint8_t **outCborStart,
                                      const uint8_t **outCborEnd) {
  if (appBinaryLen < sizeof(CoseHeaderPrefix)) {
    return false;
  }
  const auto *prefix = static_cast<const CoseHeaderPrefix *>(binary);
  size_t headerSize = prefix->headerSize;
  *outHeaderSize = headerSize;

  if (appBinaryLen <= headerSize) {
    LOGE("Binary size %zu too short for header %zu", appBinaryLen, headerSize);
    return false;
  }

  if (headerSize < sizeof(CoseHeaderPrefix)) {
    LOGE("Header size %zu is smaller than CoseHeaderPrefix size %zu",
         headerSize, sizeof(CoseHeaderPrefix));
    return false;
  }

  // Use subtraction to prevent integer overflow if cborPayloadSize is very
  // large.
  if (prefix->cborPayloadSize > headerSize - sizeof(CoseHeaderPrefix)) {
    LOGE("CBOR payload size %" PRIu32 " exceeds header size %zu",
         prefix->cborPayloadSize, headerSize);
    return false;
  }

  *outCborStart =
      static_cast<const uint8_t *>(binary) + sizeof(CoseHeaderPrefix);
  *outCborEnd = *outCborStart + prefix->cborPayloadSize;
  return true;
}

/**
 * Parses and validates the COSE_Sign payload (Element 2), which contains
 * the HeaderInfo.
 *
 * COSE_Sign = [
 *   protected: bstr,
 *   unprocessed: map,
 *   payload: bstr,          <-- Parses this (HeaderInfo)
 *   signatures: [ + COSE_Signature ]
 * ]
 */
bool parseAndValidateCosePayload(const uint8_t **p, const uint8_t *end,
                                 const void *binary, size_t headerSize,
                                 size_t appBinaryLen,
                                 const uint8_t **outPayloadBytes,
                                 size_t *outPayloadLen) {
  uint8_t type;
  uint64_t val;
  size_t hSize;

  if (!parseCborHeader(*p, end, &type, &val, &hSize) || type != 2) {
    LOGE("Missing payload byte string");
    return false;
  }
  if (val > static_cast<size_t>(end - (*p + hSize))) {
    LOGE("Payload length %" PRIu64 " exceeds remaining buffer", val);
    return false;
  }
  *outPayloadBytes = *p + hSize;
  *outPayloadLen = val;
  *p += hSize + val;

  if (*outPayloadLen != sizeof(HeaderInfo)) {
    LOGE("Payload size %zu does not match HeaderInfo %zu", *outPayloadLen,
         sizeof(HeaderInfo));
    return false;
  }

  uint32_t magic;
  uint32_t headerVersion;
  uint32_t binaryLength;

  memcpy(&magic, *outPayloadBytes + offsetof(HeaderInfo, magic), sizeof(magic));
  memcpy(&headerVersion, *outPayloadBytes + offsetof(HeaderInfo, headerVersion),
         sizeof(headerVersion));
  memcpy(&binaryLength, *outPayloadBytes + offsetof(HeaderInfo, binaryLength),
         sizeof(binaryLength));

  if (magic != kChreMagicNumber || headerVersion != 2) {
    LOGE("Invalid magic/version in HeaderInfo");
    return false;
  }

  // Use subtraction to prevent integer overflow if binaryLength is very large.
  if (binaryLength != appBinaryLen - headerSize) {
    LOGE("Binary size mismatch: expected %zu, actual %zu",
         static_cast<size_t>(binaryLength) + headerSize, appBinaryLen);
    return false;
  }

  const uint8_t *binarySha256 =
      *outPayloadBytes + offsetof(HeaderInfo, binarySha256);
  if (!hasCorrectHash(binary, headerSize, binaryLength, binarySha256)) {
    LOGE("Hash of payload is incorrect");
    return false;
  }

  return true;
}

struct CoseSignatureRaw {
  int32_t algoId;
  const uint8_t *headerPubKey;
  size_t headerPubKeyLen;
  const uint8_t *sigValBytes;
  size_t sigValLen;
};

/**
 * Parses a single COSE_Signature structure.
 *
 * COSE_Signature = [
 *   protected : bstr,
 *   unprotected : map,      <-- Parses this for alg and kid
 *   signature : bstr        <-- Parses this for signature value
 * ]
 */
bool parseCoseSignature(const uint8_t **p, const uint8_t *end,
                        CoseSignatureRaw *outSignature) {
  uint8_t type;
  uint64_t val;
  size_t hSize;

  // Each signature is an array of 3 elements:
  // [protected, unprotected, signature_value]
  if (!parseCborHeader(*p, end, &type, &val, &hSize) || type != 4 || val != 3) {
    return false;
  }
  *p += hSize;

  // Signature Element 0: protected (Byte String)
  // We expect this to be empty or ignored since alg is in unprotected header.
  if (!parseCborHeader(*p, end, &type, &val, &hSize) || type != 2) {
    return false;
  }
  if (val > static_cast<size_t>(end - (*p + hSize))) {
    LOGE("OOB reading protected header");
    return false;
  }
  *p += hSize + val;

  // Signature Element 1: unprotected (Map)
  if (!parseCborHeader(*p, end, &type, &val, &hSize) || type != 5) {
    return false;
  }
  *p += hSize;
  uint64_t numPairs = val;

  outSignature->headerPubKey = nullptr;
  outSignature->headerPubKeyLen = 0;
  outSignature->algoId = 0;
  bool foundAlgoId = false;

  for (uint64_t j = 0; j < numPairs; ++j) {
    if (!parseCborHeader(*p, end, &type, &val, &hSize)) {
      return false;
    }

    if (type == 0 && val == 1) {  // COSE Header Parameter: alg (1)
      *p += hSize;                // skip key header
      if (!parseCborInt32(p, end, &outSignature->algoId)) {
        return false;
      }
      foundAlgoId = true;
    } else if (type == 0 && val == 4) {  // COSE Header Parameter: kid (4)
      *p += hSize;                       // skip key header
      if (!parseCborHeader(*p, end, &type, &val, &hSize) || type != 2) {
        return false;
      }
      if (val > static_cast<size_t>(end - (*p + hSize))) {
        LOGE("OOB reading kid");
        return false;
      }
      outSignature->headerPubKey = *p + hSize;
      outSignature->headerPubKeyLen = val;
      *p += hSize + val;
    } else {
      // Skip key
      if (!skipCborItem(p, end)) {
        return false;
      }
      // Skip value
      if (!skipCborItem(p, end)) {
        return false;
      }
    }
  }

  if (!foundAlgoId) {
    LOGE("Missing algorithm ID in unprotected header");
    return false;
  }

  // Signature Element 2: signature_value (Byte String)
  if (!parseCborHeader(*p, end, &type, &val, &hSize) || type != 2) {
    return false;
  }
  if (val > static_cast<size_t>(end - (*p + hSize))) {
    LOGE("OOB reading signature value");
    return false;
  }
  outSignature->sigValBytes = *p + hSize;
  outSignature->sigValLen = val;
  *p += hSize + val;

  return true;
}

/**
 * Parses the signatures array and verifies them against the payload.
 *
 * COSE_Sign Element 3: signatures (Array of COSE_Signature)
 */
bool verifyCoseSignatures(const uint8_t **p, const uint8_t *end,
                          const uint8_t *payloadBytes, size_t payloadLen) {
  uint8_t type;
  uint64_t val;
  size_t hSize;

  if (!parseCborHeader(*p, end, &type, &val, &hSize) || type != 4) {
    LOGE("Missing signatures array");
    return false;
  }
  size_t numSignatures = val;
  *p += hSize;

  bool foundSupported = false;

  // Iterate through signatures array to find supported signatures
  for (size_t i = 0; i < numSignatures; ++i) {
    CoseSignatureRaw sig;
    if (!parseCoseSignature(p, end, &sig)) {
      return false;
    }

    switch (sig.algoId) {
      case -48: {  // ML-DSA-44 (-48)
        foundSupported = true;
        if (!verifyMlDsa44Signature(sig.sigValBytes, sig.sigValLen,
                                    payloadBytes, payloadLen, sig.headerPubKey,
                                    sig.headerPubKeyLen)) {
          return false;
        }
        break;
      }
      case -7: {  // ECDSA P-256 (-7)
        foundSupported = true;
        if (!verifyEcdsaSignature(sig.sigValBytes, sig.sigValLen, payloadBytes,
                                  payloadLen, sig.headerPubKey,
                                  sig.headerPubKeyLen)) {
          return false;
        }
        break;
      }
      default: {
        LOGW("Skipping unsupported signature algorithm (algoId: %d)",
             sig.algoId);
        break;
      }
    }
  }

  if (!foundSupported) {
    LOGE("No supported signature found");
    return false;
  }

  return true;
}

/**
 * Verifies a COSE binary.
 *
 * The binary is expected to start with a CoseHeaderPrefix, followed by a
 * CBOR-encoded COSE_Sign structure.
 *
 * COSE_Sign = [
 *   protected: bstr,
 *   unprotected: map,
 *   payload: bstr,          <-- Contains HeaderInfo
 *   signatures: [ + COSE_Signature ]
 * ]
 */
bool verifyBinaryCose(const void *binary, size_t appBinaryLen,
                      size_t *outHeaderSize) {
  const uint8_t *cborStart = nullptr;
  const uint8_t *end = nullptr;
  if (!parseAndValidateCoseHeaderPrefix(binary, appBinaryLen, outHeaderSize,
                                        &cborStart, &end)) {
    return false;
  }

  const uint8_t *p = cborStart;
  uint8_t type;
  uint64_t val;
  size_t hSize;

  // 1. Decode root COSE_Sign array (4 elements)
  if (!parseCborHeader(p, end, &type, &val, &hSize) || type != 4 || val != 4) {
    LOGE("Root is not an array of 4 elements");
    return false;
  }
  p += hSize;

  // 2. Skip Element 0: protected
  if (!skipCborItem(&p, end)) {
    return false;
  }

  // 3. Skip Element 1: unprotected
  if (!skipCborItem(&p, end)) {
    return false;
  }

  // 4. Element 2: payload (Byte String containing HeaderInfo)
  const uint8_t *payloadBytes = nullptr;
  size_t payloadLen = 0;
  if (!parseAndValidateCosePayload(&p, end, binary, *outHeaderSize,
                                   appBinaryLen, &payloadBytes, &payloadLen)) {
    return false;
  }

  // 5. Element 3: signatures (Array)
  if (!verifyCoseSignatures(&p, end, payloadBytes, payloadLen)) {
    return false;
  }

  return true;
}

bool verifyBinaryLegacy(const void *binary, size_t appBinaryLen,
                        size_t *outHeaderSize) {
  if (appBinaryLen <= kHeaderSize) {
    LOGE("Binary size %zu is too short.", appBinaryLen);
    return false;
  }
  auto *header = static_cast<const ImageHeader *>(binary);
  const uint8_t *imageHash = header->headerInfo.binarySha256;
  const uint8_t *publicKey = header->publicKey;
  const uint32_t expectedAppBinaryLength =
      header->headerInfo.binaryLength + kHeaderSize;

  if (header->headerInfo.magic != kChreMagicNumber) {
    LOGE("Mismatched magic number.");
  } else if (header->headerInfo.headerVersion != 1) {
    LOGE("Header version %" PRIu32 " is unsupported.",
         header->headerInfo.headerVersion);
  } else if (expectedAppBinaryLength != appBinaryLen) {
    LOGE("Invalid binary length %zu. Expected %" PRIu32, appBinaryLen,
         expectedAppBinaryLength);
  } else if (!hasCorrectHash(binary, kHeaderSize,
                             header->headerInfo.binaryLength, imageHash)) {
    LOGE("Hash of the nanoapp image is incorrect.");
  } else if (!verifyEcdsaSignature(
                 header->signature, kEcdsaP256SigSize,
                 reinterpret_cast<const uint8_t *>(&header->publicKey),
                 kHeaderSize - 0x200, publicKey,
                 getPublicKeyLength(header->headerInfo.flags))) {
    LOGE("Failed to authenticate the image.");
  } else {
    *outHeaderSize = kHeaderSize;
    return true;
  }
  return false;
}

}  // anonymous namespace

bool authenticateBinaryCommon(const void *binary, size_t appBinaryLen,
                              void **realBinaryStart) {
  // Check if it is COSE first
  bool isCose = false;
  if (appBinaryLen >= sizeof(CoseHeaderPrefix)) {
    const auto *prefix = static_cast<const CoseHeaderPrefix *>(binary);
    if (prefix->magic == kChreMagicNumber && prefix->headerVersion == 2) {
      isCose = true;
    }
  }

  bool success = false;
  size_t headerSize = 0;

  if (isCose) {
    // COSE Verification path
    success = verifyBinaryCose(binary, appBinaryLen, &headerSize);
    if (success) {
      LOGI("COSE (Multi-Signature) Image is authenticated successfully!");
    } else {
      LOGE("Failed to authenticate COSE image");
    }
  } else {
    // Legacy Logic
    success = verifyBinaryLegacy(binary, appBinaryLen, &headerSize);
    if (success) {
      LOGI("Image is authenticated successfully!");
    }
  }

  if (success) {
    *realBinaryStart = reinterpret_cast<void *>(
        reinterpret_cast<uintptr_t>(binary) + headerSize);
  }

  return success;
}
}  // namespace chre
