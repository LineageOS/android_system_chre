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

#include <android-base/parseint.h>

namespace android::chre::contexthub_cli::cli_world {

using namespace ::chre::cli_world;

/**
 * @brief A host plugin that triggers and monitors a data stream from the
 * nanoapp.
 *
 * Uses the session-based messaging model to request a simulated sensor stream
 * for a specified duration and continuously logs the incoming samples.
 */
class CliWorldPluginStream : public IEndpointPlugin {
 public:
  CliWorldPluginStream() = default;
  ~CliWorldPluginStream() override = default;

  const PluginConfig *getPluginConfig() const override {
    static const PluginConfig config = {
        .pluginVersion = PLUGIN_INTERFACE_VERSION_CURRENT,
        .endpointId = 0x0123456789000017,
        .messagingModel = MessagingModel::SESSION,
        .serviceDescriptor = nullptr};
    return &config;
  }

  void printHelp() const override {
    std::cout << "Supported commands:\n"
              << "  stream_data <duration_ms>\n"
              << "    Stream simulated sensor data.\n";
  }

  bool executeCommand(const Command &command,
                      IPluginContext *context) override {
    if (std::strcmp(command.name, "stream_data") == 0) {
      if (command.argumentCount < 1) {
        std::cerr << "stream_data requires a duration argument." << std::endl;
        return false;
      }
      return executeStreamData(command.arguments[0], context);
    }
    return false;
  }

 private:
  bool executeStreamData(const char *durationStr, IPluginContext *context) {
    std::cout << "durationStr: '" << durationStr << "'" << std::endl;
    uint32_t duration = 0;
    if (!android::base::ParseUint(durationStr, &duration)) {
      std::cerr << "Failed to parse duration." << std::endl;
      return false;
    }

    chre_cli_world_StreamingStartRequest request =
        chre_cli_world_StreamingStartRequest_init_default;
    request.duration_ms = duration;

    size_t size;
    if (!pb_get_encoded_size(&size, chre_cli_world_StreamingStartRequest_fields,
                             &request)) {
      std::cerr << "Failed to get StreamingStartRequest size." << std::endl;
      return false;
    }

    uint8_t *buffer = static_cast<uint8_t *>(malloc(size));
    if (buffer == nullptr) {
      std::cerr << "Failed to allocate memory for StreamingStartRequest."
                << std::endl;
      return false;
    }

    pb_ostream_t stream = pb_ostream_from_buffer(buffer, size);
    if (!pb_encode(&stream, chre_cli_world_StreamingStartRequest_fields,
                   &request)) {
      std::cerr << "Failed to encode StreamingStartRequest." << std::endl;
      free(buffer);
      return false;
    }

    PluginMessage msg = {.messageType = chre_cli_world_Command_STREAMING_START,
                         .messageBody = buffer,
                         .messageBodySize = size};

    if (!context->sendMessage(msg)) {
      std::cerr << "Failed to send STREAMING message." << std::endl;
      free(buffer);
      return false;
    }

    free(buffer);

    std::cout << "Started streaming for " << duration << " ms..." << std::endl;

    // Listen for messages until STREAMING_COMPLETE or timeout
    while (true) {
      PluginMessage resp;
      if (!context->receiveMessage(resp, 10000)) {  // 10s timeout
        std::cerr << "Timed out waiting for stream data." << std::endl;
        return false;
      }

      if (resp.messageType == chre_cli_world_Command_STREAMING) {
        chre_cli_world_StreamingData data =
            chre_cli_world_StreamingData_init_default;
        pb_istream_t stream = pb_istream_from_buffer(
            static_cast<const pb_byte_t *>(resp.messageBody),
            resp.messageBodySize);
        if (!pb_decode(&stream, chre_cli_world_StreamingData_fields, &data)) {
          std::cerr << "Failed to decode StreamingData." << std::endl;
        } else {
          std::cout << "Received sample: " << data.count << std::endl;
        }
      } else if (resp.messageType ==
                 chre_cli_world_Command_STREAMING_COMPLETE) {
        std::cout << "Streaming completed successfully." << std::endl;
        break;
      } else {
        std::cout << "Unexpected message type: " << resp.messageType
                  << std::endl;
      }
    }

    return true;
  }
};

extern "C" IEndpointPlugin *getPluginInstance() {
  static CliWorldPluginStream plugin;
  return &plugin;
}

}  // namespace android::chre::contexthub_cli::cli_world
