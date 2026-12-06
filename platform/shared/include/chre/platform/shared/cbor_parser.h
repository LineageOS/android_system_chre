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

#ifndef CHRE_PLATFORM_SHARED_CBOR_PARSER_H_
#define CHRE_PLATFORM_SHARED_CBOR_PARSER_H_

#include <cstddef>
#include <cstdint>

namespace chre {

/**
 * Parses a CBOR item header.
 *
 * @param buf Pointer to the buffer containing the CBOR item.
 * @param end Pointer to the end of the buffer.
 * @param outType Output parameter for the CBOR major type.
 * @param outValue Output parameter for the CBOR value (or length).
 * @param outHeaderSize Output parameter for the size of the header in bytes.
 * @return true if parsing succeeded, false otherwise.
 */
bool parseCborHeader(const uint8_t *buf, const uint8_t *end, uint8_t *outType,
                     uint64_t *outValue, size_t *outHeaderSize);

/**
 * Skips a CBOR item at the current pointer, advancing it.
 *
 * @param p_ptr Pointer to the current CBOR buffer pointer.
 * @param end Pointer to the end of the buffer.
 * @return true if skip succeeded, false otherwise.
 */
bool skipCborItem(const uint8_t **p_ptr, const uint8_t *end);

/**
 * Parses a CBOR integer (positive or negative) into an int32_t.
 * Advances the pointer if successful.
 */
bool parseCborInt32(const uint8_t **p_ptr, const uint8_t *end,
                    int32_t *outValue);

}  // namespace chre

#endif  // CHRE_PLATFORM_SHARED_CBOR_PARSER_H_
