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

#include "chre/platform/shared/cbor_parser.h"

namespace chre {

bool parseCborHeader(const uint8_t *buf, const uint8_t *end, uint8_t *outType,
                     uint64_t *outValue, size_t *outHeaderSize) {
  if (buf >= end) return false;
  uint8_t initialByte = *buf;
  uint8_t majorType = initialByte >> 5;
  uint8_t additionalInfo = initialByte & 0x1f;

  size_t headerSize = 1;
  uint64_t value = 0;

  if (additionalInfo < 24) {
    value = additionalInfo;
  } else if (additionalInfo == 24) {
    if (buf + 1 >= end) return false;
    value = buf[1];
    headerSize = 2;
  } else if (additionalInfo == 25) {
    if (buf + 2 >= end) return false;
    value = (static_cast<uint64_t>(buf[1]) << 8) | buf[2];
    headerSize = 3;
  } else if (additionalInfo == 26) {
    if (buf + 4 >= end) return false;
    value = (static_cast<uint64_t>(buf[1]) << 24) |
            (static_cast<uint64_t>(buf[2]) << 16) |
            (static_cast<uint64_t>(buf[3]) << 8) | buf[4];
    headerSize = 5;
  } else if (additionalInfo == 27) {
    if (buf + 8 >= end) return false;
    value = (static_cast<uint64_t>(buf[1]) << 56) |
            (static_cast<uint64_t>(buf[2]) << 48) |
            (static_cast<uint64_t>(buf[3]) << 40) |
            (static_cast<uint64_t>(buf[4]) << 32) |
            (static_cast<uint64_t>(buf[5]) << 24) |
            (static_cast<uint64_t>(buf[6]) << 16) |
            (static_cast<uint64_t>(buf[7]) << 8) | buf[8];
    headerSize = 9;
  } else {
    return false;  // Indefinite length or reserved (not supported)
  }

  *outType = majorType;
  *outValue = value;
  *outHeaderSize = headerSize;
  return true;
}

bool skipCborItemInternal(const uint8_t **p_ptr, const uint8_t *end,
                          size_t maxDepth) {
  if (maxDepth == 0) {
    return false;
  }
  const uint8_t *p = *p_ptr;
  uint8_t type;
  uint64_t val;
  size_t hSize;
  if (!parseCborHeader(p, end, &type, &val, &hSize)) return false;
  p += hSize;

  if (type == 0 || type == 1) {
    // Integer (already skipped header)
  } else if (type == 2 || type == 3) {
    // Byte string or text string of length 'val'
    if (val > static_cast<size_t>(end - p)) return false;
    p += val;
  } else if (type == 4) {
    // Array of 'val' elements
    for (uint64_t i = 0; i < val; ++i) {
      if (!skipCborItemInternal(&p, end, maxDepth - 1)) return false;
    }
  } else if (type == 5) {
    // Map of 'val' key-value pairs (so 2 * val elements)
    for (uint64_t i = 0; i < 2 * val; ++i) {
      if (!skipCborItemInternal(&p, end, maxDepth - 1)) return false;
    }
  } else if (type == 6) {
    // Tag, followed by 1 tagged item
    if (!skipCborItemInternal(&p, end, maxDepth - 1)) return false;
  } else if (type == 7) {
    // Simple/Float (already skipped header)
  }
  *p_ptr = p;
  return true;
}

bool skipCborItem(const uint8_t **p_ptr, const uint8_t *end) {
  constexpr size_t kMaxCborSkipDepth = 8;
  return skipCborItemInternal(p_ptr, end, kMaxCborSkipDepth);
}

bool parseCborInt32(const uint8_t **p_ptr, const uint8_t *end,
                    int32_t *outValue) {
  uint8_t type;
  uint64_t val;
  size_t hSize;
  if (!parseCborHeader(*p_ptr, end, &type, &val, &hSize)) {
    return false;
  }

  if (type == 0) {  // Positive integer
    if (val > INT32_MAX) return false;
    *outValue = static_cast<int32_t>(val);
  } else if (type == 1) {  // Negative integer
    if (val > static_cast<uint64_t>(-(INT32_MIN + 1))) return false;
    *outValue = -static_cast<int32_t>(val + 1);
  } else {
    return false;  // Not an integer
  }

  *p_ptr += hSize;
  return true;
}

}  // namespace chre
