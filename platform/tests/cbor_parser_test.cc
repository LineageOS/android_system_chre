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
#include <vector>

#include "chre/platform/shared/cbor_parser.h"

namespace chre {
namespace {

TEST(CborParserTest, ParseCborHeaderSmallInt) {
  // Major type 0 (unsigned integer), value 15
  uint8_t buf[] = {0x0f};
  uint8_t type;
  uint64_t val;
  size_t hSize;

  EXPECT_TRUE(parseCborHeader(buf, buf + sizeof(buf), &type, &val, &hSize));
  EXPECT_EQ(type, 0);
  EXPECT_EQ(val, 15);
  EXPECT_EQ(hSize, 1);
}

TEST(CborParserTest, ParseCborHeaderUnsigned1Byte) {
  // Major type 0, additional info 24, value 100 (0x64)
  uint8_t buf[] = {0x18, 0x64};
  uint8_t type;
  uint64_t val;
  size_t hSize;

  EXPECT_TRUE(parseCborHeader(buf, buf + sizeof(buf), &type, &val, &hSize));
  EXPECT_EQ(type, 0);
  EXPECT_EQ(val, 100);
  EXPECT_EQ(hSize, 2);
}

TEST(CborParserTest, ParseCborHeaderUnsigned2Bytes) {
  // Major type 0, additional info 25, value 1000 (0x03e8)
  uint8_t buf[] = {0x19, 0x03, 0xe8};
  uint8_t type;
  uint64_t val;
  size_t hSize;

  EXPECT_TRUE(parseCborHeader(buf, buf + sizeof(buf), &type, &val, &hSize));
  EXPECT_EQ(type, 0);
  EXPECT_EQ(val, 1000);
  EXPECT_EQ(hSize, 3);
}

TEST(CborParserTest, ParseCborHeaderUnsigned4Bytes) {
  // Major type 0, additional info 26, value 1000000 (0x0f4240)
  uint8_t buf[] = {0x1a, 0x00, 0x0f, 0x42, 0x40};
  uint8_t type;
  uint64_t val;
  size_t hSize;

  EXPECT_TRUE(parseCborHeader(buf, buf + sizeof(buf), &type, &val, &hSize));
  EXPECT_EQ(type, 0);
  EXPECT_EQ(val, 1000000);
  EXPECT_EQ(hSize, 5);
}

TEST(CborParserTest, ParseCborHeaderUnsigned8Bytes) {
  // Major type 0, additional info 27, value 10000000000 (0x02540be400)
  uint8_t buf[] = {0x1b, 0x00, 0x00, 0x00, 0x02, 0x54, 0x0b, 0xe4, 0x00};
  uint8_t type;
  uint64_t val;
  size_t hSize;

  EXPECT_TRUE(parseCborHeader(buf, buf + sizeof(buf), &type, &val, &hSize));
  EXPECT_EQ(type, 0);
  EXPECT_EQ(val, 10000000000ULL);
  EXPECT_EQ(hSize, 9);
}

TEST(CborParserTest, ParseCborHeaderOob) {
  uint8_t buf[] = {0x19, 0x03};  // Needs 3 bytes, only 2 provided
  uint8_t type;
  uint64_t val;
  size_t hSize;

  EXPECT_FALSE(parseCborHeader(buf, buf + sizeof(buf), &type, &val, &hSize));
}

TEST(CborParserTest, ParseCborHeaderNegativeInt) {
  // Major type 1 (negative integer), value -1 (encoded as major type 1,
  // additional info 0)
  uint8_t buf[] = {0x20};
  uint8_t type;
  uint64_t val;
  size_t hSize;

  EXPECT_TRUE(parseCborHeader(buf, buf + sizeof(buf), &type, &val, &hSize));
  EXPECT_EQ(type, 1);
  EXPECT_EQ(val, 0);
  EXPECT_EQ(hSize, 1);
}

TEST(CborParserTest, ParseCborInt32Positive) {
  // Encoding of 500 (0x19, 0x01, 0xf4)
  uint8_t buf[] = {0x19, 0x01, 0xf4};
  const uint8_t *p = buf;
  int32_t val;

  EXPECT_TRUE(parseCborInt32(&p, buf + sizeof(buf), &val));
  EXPECT_EQ(val, 500);
  EXPECT_EQ(p, buf + 3);
}

TEST(CborParserTest, ParseCborInt32Negative) {
  // Encoding of -500 (value = 499, hex 0x01f3) -> 0x39, 0x01, 0xf3
  uint8_t buf[] = {0x39, 0x01, 0xf3};
  const uint8_t *p = buf;
  int32_t val;

  EXPECT_TRUE(parseCborInt32(&p, buf + sizeof(buf), &val));
  EXPECT_EQ(val, -500);
  EXPECT_EQ(p, buf + 3);
}

TEST(CborParserTest, ParseCborInt32OutOfBounds) {
  // Unsigned 4294967295 (0x1a, 0xff, 0xff, 0xff, 0xff) -> Out of range for
  // int32_t
  uint8_t buf[] = {0x1a, 0xff, 0xff, 0xff, 0xff};
  const uint8_t *p = buf;
  int32_t val;

  EXPECT_FALSE(parseCborInt32(&p, buf + sizeof(buf), &val));
}

TEST(CborParserTest, SkipCborItemPrimitive) {
  // 0x18, 0x64 (unsigned integer 100)
  uint8_t buf[] = {0x18, 0x64};
  const uint8_t *p = buf;

  EXPECT_TRUE(skipCborItem(&p, buf + sizeof(buf)));
  EXPECT_EQ(p, buf + 2);
}

TEST(CborParserTest, SkipCborItemByteString) {
  // 0x45 (Byte string length 5) + 5 bytes data
  uint8_t buf[] = {0x45, 'H', 'e', 'l', 'l', 'o'};
  const uint8_t *p = buf;

  EXPECT_TRUE(skipCborItem(&p, buf + sizeof(buf)));
  EXPECT_EQ(p, buf + 6);
}

TEST(CborParserTest, SkipCborItemArray) {
  // 0x82 (Array of 2 elements): [1, 2] (0x01, 0x02)
  uint8_t buf[] = {0x82, 0x01, 0x02};
  const uint8_t *p = buf;

  EXPECT_TRUE(skipCborItem(&p, buf + sizeof(buf)));
  EXPECT_EQ(p, buf + 3);
}

TEST(CborParserTest, SkipCborItemMap) {
  // 0xa1 (Map of 1 pair): {1: -2} (0x01, 0x21)
  uint8_t buf[] = {0xa1, 0x01, 0x21};
  const uint8_t *p = buf;

  EXPECT_TRUE(skipCborItem(&p, buf + sizeof(buf)));
  EXPECT_EQ(p, buf + 3);
}

TEST(CborParserTest, SkipCborItemNestedArray) {
  // [1, [2, 3]] -> 0x82, 0x01, 0x82, 0x02, 0x03
  uint8_t buf[] = {0x82, 0x01, 0x82, 0x02, 0x03};
  const uint8_t *p = buf;

  EXPECT_TRUE(skipCborItem(&p, buf + sizeof(buf)));
  EXPECT_EQ(p, buf + 5);
}

TEST(CborParserTest, SkipCborItemNestedArrayOob) {
  // [1, [2, 3 (missing)]] -> 0x82, 0x01, 0x82, 0x02 (truncated)
  uint8_t buf[] = {0x82, 0x01, 0x82, 0x02};
  const uint8_t *p = buf;

  EXPECT_FALSE(skipCborItem(&p, buf + sizeof(buf)));
}

}  // namespace
}  // namespace chre
