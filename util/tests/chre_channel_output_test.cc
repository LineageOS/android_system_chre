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

#include "chre/util/pigweed/chre_channel_output.h"

#include <array>
#include <cstddef>
#include <cstdint>

#include "chre/util/pigweed/permission.h"
#include "chre/util/pigweed/rpc_common.h"
#include "pw_rpc/channel.h"
#include "pw_rpc/internal/packet.h"
#include "pw_span/span.h"
#include "pw_status/status.h"

#include "gtest/gtest.h"

namespace chre {
namespace {

TEST(ChreChannelOutputTest, ServerHostChannelOutputExtractsChannelId) {
  RpcPermission permission;
  ChreServerHostChannelOutput output(permission);

  // Construct a Pigweed RPC Packet with channel ID 0x00010005 (Host endpoint 5)
  uint32_t channelId = (1 << 16) | 5;
  pw::rpc::internal::Packet packet(
      pw::rpc::internal::pwpb::PacketType::RESPONSE, channelId,
      /* service_id= */ 1,
      /* method_id= */ 1, /* call_id= */ 1, /* payload= */ {});

  std::array<std::byte, 128> buffer;
  pw::Result<pw::span<const std::byte>> encoded = packet.Encode(buffer);
  ASSERT_TRUE(encoded.ok());

  // pw::rpc::ExtractChannelId should succeed on encoded buffer
  pw::Result<uint32_t> extractedChannelId =
      pw::rpc::ExtractChannelId(encoded.value());
  ASSERT_TRUE(extractedChannelId.ok());
  EXPECT_EQ(extractedChannelId.value(), channelId);
  EXPECT_EQ(extractedChannelId.value() & kRpcClientIdMask, 5u);
}

TEST(ChreChannelOutputTest, ServerHostChannelOutputFailsOnInvalidBuffer) {
  RpcPermission permission;
  ChreServerHostChannelOutput output(permission);

  // Invalid corrupt buffer
  std::array<std::byte, 4> invalidBuffer = {std::byte{0xff}, std::byte{0xff},
                                            std::byte{0xff}, std::byte{0xff}};

  pw::Result<uint32_t> extractedChannelId =
      pw::rpc::ExtractChannelId(invalidBuffer);
  EXPECT_FALSE(extractedChannelId.ok());
}

TEST(ChreChannelOutputTest, ServerNanoappChannelOutputExtractsChannelId) {
  RpcPermission permission;
  ChreServerNanoappChannelOutput output(permission);

  // Construct a Pigweed RPC Packet with channel ID 10 (Nanoapp client 10)
  uint32_t channelId = 10;
  pw::rpc::internal::Packet packet(
      pw::rpc::internal::pwpb::PacketType::RESPONSE, channelId,
      /* service_id= */ 1,
      /* method_id= */ 1, /* call_id= */ 1, /* payload= */ {});

  std::array<std::byte, 128> buffer;
  pw::Result<pw::span<const std::byte>> encoded = packet.Encode(buffer);
  ASSERT_TRUE(encoded.ok());

  pw::Result<uint32_t> extractedChannelId =
      pw::rpc::ExtractChannelId(encoded.value());
  ASSERT_TRUE(extractedChannelId.ok());
  EXPECT_EQ(extractedChannelId.value(), channelId);
  EXPECT_EQ(extractedChannelId.value() & kRpcClientIdMask, 10u);
}

}  // namespace
}  // namespace chre
