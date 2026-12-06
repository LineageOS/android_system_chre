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

#include "cli_world_commands.pb.h"
#include "cli_world_common.h"
#include "pb_decode.h"
#include "pb_encode.h"
#include "plugin_interface.h"

#include <cstring>
#include <iostream>
#include <vector>

namespace android::chre::contexthub_cli::cli_world {

using namespace ::chre::cli_world;

/**
 * @brief A host plugin that executes a secure handshake with the nanoapp.
 *
 * Uses the legacy connectionless messaging model to send a challenge payload
 * and verify the XOR-obfuscated response.
 */
class CliWorldPluginPing : public IEndpointPlugin {
 public:
  CliWorldPluginPing() = default;
  ~CliWorldPluginPing() override = default;

  const PluginConfig *getPluginConfig() const override {
    static const PluginConfig config = {
        .pluginVersion = PLUGIN_INTERFACE_VERSION_CURRENT,
        .endpointId = 0x0123456789000017,
        .messagingModel = MessagingModel::LEGACY,
        .serviceDescriptor = nullptr};
    return &config;
  }

  void printHelp() const override {
    std::cout << "Supported commands:\n"
              << "  secure_ping\n"
              << "    Perform a multi-step handshake with the nanoapp.\n";
  }

  bool executeCommand(const Command &command,
                      IPluginContext *context) override {
    if (std::strcmp(command.name, "secure_ping") == 0) {
      return executeSecurePing(context);
    }
    return false;
  }

 private:
  bool executeSecurePing(IPluginContext *context) {
    // Send HANDSHAKE_CHALLENGE
    chre_cli_world_HandshakeChallenge challengeMsg =
        chre_cli_world_HandshakeChallenge_init_default;
    std::vector<uint8_t> challengeData = {1, 2, 3, 4};
    challengeMsg.challenge.size = challengeData.size();
    std::memcpy(challengeMsg.challenge.bytes, challengeData.data(),
                challengeData.size());

    size_t size;
    if (!pb_get_encoded_size(&size, chre_cli_world_HandshakeChallenge_fields,
                             &challengeMsg)) {
      std::cerr << "Failed to get HandshakeChallenge size." << std::endl;
      return false;
    }

    uint8_t *buffer = static_cast<uint8_t *>(malloc(size));
    if (buffer == nullptr) {
      std::cerr << "Failed to allocate memory for HandshakeChallenge."
                << std::endl;
      return false;
    }

    pb_ostream_t stream = pb_ostream_from_buffer(buffer, size);
    if (!pb_encode(&stream, chre_cli_world_HandshakeChallenge_fields,
                   &challengeMsg)) {
      std::cerr << "Failed to encode HandshakeChallenge." << std::endl;
      free(buffer);
      return false;
    }

    PluginMessage msg = {
        .messageType = chre_cli_world_Command_HANDSHAKE_CHALLENGE,
        .messageBody = buffer,
        .messageBodySize = size};

    if (!context->sendMessage(msg)) {
      std::cerr << "Failed to send HANDSHAKE_CHALLENGE." << std::endl;
      free(buffer);
      return false;
    }

    free(buffer);

    std::cout << "Sent handshake challenge. Waiting for response..."
              << std::endl;

    // Wait for HANDSHAKE_RESPONSE
    PluginMessage resp;
    while (true) {
      if (!context->receiveMessage(resp, 5000)) {  // 5s timeout
        std::cerr << "Timed out waiting for handshake response." << std::endl;
        return false;
      }
      if (resp.messageType == chre_cli_world_Command_HANDSHAKE_RESPONSE) {
        break;
      }
      std::cout << "Ignored unexpected message type: " << resp.messageType
                << std::endl;
    }

    std::cout << "Received handshake response." << std::endl;

    // Verify response
    chre_cli_world_HandshakeResponse response =
        chre_cli_world_HandshakeResponse_init_default;
    pb_istream_t inStream = pb_istream_from_buffer(
        static_cast<const pb_byte_t *>(resp.messageBody), resp.messageBodySize);
    if (!pb_decode(&inStream, chre_cli_world_HandshakeResponse_fields,
                   &response)) {
      std::cerr << "Failed to decode HandshakeResponse." << std::endl;
      return false;
    }

    if (response.response.size != challengeData.size()) {
      std::cerr << "Invalid response size." << std::endl;
      return false;
    }

    for (size_t i = 0; i < challengeData.size(); ++i) {
      if (response.response.bytes[i] != (challengeData[i] ^ kHandshakeKey)) {
        std::cerr << "Handshake verification failed." << std::endl;
        return false;
      }
    }

    std::cout << "Handshake verified successfully!" << std::endl;

    // Send HANDSHAKE_ACK
    PluginMessage ack = {.messageType = chre_cli_world_Command_HANDSHAKE_ACK,
                         .messageBodySize = 0,
                         .messageBody = nullptr};
    context->sendMessage(ack);

    return true;
  }
};

extern "C" IEndpointPlugin *getPluginInstance() {
  static CliWorldPluginPing plugin;
  return &plugin;
}

}  // namespace android::chre::contexthub_cli::cli_world
