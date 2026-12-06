/*
 * Copyright (C) 2024 The Android Open Source Project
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

#include "gtest/gtest.h"

#include "chre/util/fixed_string_builder.h"

using ::chre::FixedStringBuilder;
using ::chre::hex;

TEST(FixedStringBuilder, BasicAppend) {
  FixedStringBuilder<32> builder;
  EXPECT_TRUE(builder.empty());
  EXPECT_EQ(builder.size(), 0u);
  EXPECT_TRUE(builder.ok());

  builder.append("Hello");
  EXPECT_STREQ(builder.c_str(), "Hello");
  EXPECT_EQ(builder.size(), 5u);
  EXPECT_TRUE(builder.ok());

  builder.append(" World");
  EXPECT_STREQ(builder.c_str(), "Hello World");
  EXPECT_EQ(builder.size(), 11u);
  EXPECT_TRUE(builder.ok());
}

TEST(FixedStringBuilder, StringConstructor) {
  FixedStringBuilder<32> builder("Hello");
  EXPECT_FALSE(builder.empty());
  EXPECT_STREQ(builder.c_str(), "Hello");
  EXPECT_EQ(builder.size(), 5u);
  EXPECT_TRUE(builder.ok());
}

TEST(FixedStringBuilder, AppendInt) {
  FixedStringBuilder<64> builder;
  builder.append("Value: ")
      .appendInt(42)
      .append(", Negative: ")
      .appendInt(-999);
  EXPECT_STREQ(builder.c_str(), "Value: 42, Negative: -999");
  EXPECT_TRUE(builder.ok());
}

TEST(FixedStringBuilder, IntLimits) {
  FixedStringBuilder<64> builder;
  builder.appendInt(INT64_MIN);
  EXPECT_STREQ(builder.c_str(), "-9223372036854775808");
  EXPECT_TRUE(builder.ok());

  builder.clear();
  builder.appendInt(UINT64_MAX);
  EXPECT_STREQ(builder.c_str(), "18446744073709551615");
  EXPECT_TRUE(builder.ok());
}

TEST(FixedStringBuilder, AppendHex) {
  FixedStringBuilder<64> builder;
  builder.appendHex(0u);
  EXPECT_STREQ(builder.c_str(), "0");

  builder.clear();
  builder.appendHex(0xabcdefu);
  EXPECT_STREQ(builder.c_str(), "abcdef");

  builder.clear();
  builder.appendHex(0xabcdefu, /*uppercase=*/true);
  EXPECT_STREQ(builder.c_str(), "ABCDEF");

  builder.clear();
  builder.appendHex(UINT64_MAX);
  EXPECT_STREQ(builder.c_str(), "ffffffffffffffff");
}

TEST(FixedStringBuilder, StreamOperator) {
  enum MyEnum { FOO = 10, BAR = 20 };
  FixedStringBuilder<64> builder;
  builder << "Status: " << 200 << " Enum: " << BAR;
  EXPECT_STREQ(builder.c_str(), "Status: 200 Enum: 20");
  EXPECT_TRUE(builder.ok());

  builder.clear();
  builder << "Cookie: 0x" << hex(0xc001cafeu) << " Upper: 0x"
          << hex(0xcafeu, /*uppercase=*/true);
  EXPECT_STREQ(builder.c_str(), "Cookie: 0xc001cafe Upper: 0xCAFE");
  EXPECT_TRUE(builder.ok());
}

TEST(FixedStringBuilder, OverflowHandling) {
  FixedStringBuilder<6> builder;
  builder.append("Hello");
  EXPECT_STREQ(builder.c_str(), "Hello");
  EXPECT_TRUE(builder.ok());

  builder.append("!");
  EXPECT_STREQ(builder.c_str(), "Hello");
  EXPECT_FALSE(builder.ok());
}

TEST(FixedStringBuilder, IntOverflowHandling) {
  FixedStringBuilder<5> builder;
  builder.appendInt(12345);
  EXPECT_FALSE(builder.ok());
}

TEST(FixedStringBuilder, HexOverflowHandling) {
  FixedStringBuilder<5> builder;
  builder.appendHex(0x12345u);
  EXPECT_FALSE(builder.ok());
}
