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

#pragma once

#include <cstddef>
#include <cstdint>

/**
 * @file plugin_interface.h
 * @brief Defines the interface for vendor plugins in contexthub_cli.
 */

namespace android::chre::contexthub_cli {

constexpr uint32_t PLUGIN_INTERFACE_VERSION_1 = 1;
constexpr uint32_t PLUGIN_INTERFACE_VERSION_CURRENT =
    PLUGIN_INTERFACE_VERSION_1;

constexpr uint64_t HUB_ID_ANY = 0;

/**
 * @brief Defines the default messaging model to use for the plugin.
 *
 * - LEGACY: The traditional connectionless message API
 * (chre_api/include/chre_api/chre/event.h).
 * - SESSION: The new session-based message API
 * (chre_api/include/chre_api/chre/msg.h).
 *
 * @since v1
 */
enum class MessagingModel : uint8_t { LEGACY = 0, SESSION = 1 };

/**
 * @brief Represents a message exchanged between the plugin and the endpoint.
 *
 * @since v1
 */
struct PluginMessage {
  /** @brief The application-specific message type. */
  uint32_t messageType;
  /** @brief The size of the message body in bytes. */
  size_t messageBodySize;
  /**
   * @brief The raw binary payload of the message.
   *
   * WARNING: For inbound messages, this pointer references internal memory
   * managed by the host. It is strictly valid only until the next call to
   * IPluginContext::receiveMessage() or until executeCommand() returns.
   * Plugins must deep-copy this data if they need to retain it.
   */
  const uint8_t *messageBody;
};

/**
 * @brief Configuration for the plugin.
 *
 * @since v1
 */
struct PluginConfig {
  /** @brief The version of the plugin interface implementation. */
  uint32_t pluginVersion;
  /** @brief The Endpoint ID (e.g., Nanoapp ID for nanoapp endpoints). */
  uint64_t endpointId;
  /** @brief The default messaging model to use for this plugin. */
  MessagingModel messagingModel;
  /**
   * @brief Optional service descriptor to scope the session (can be nullptr).
   *
   * This field is exclusively applicable when messagingModel is set to
   * MessagingModel::SESSION. For LEGACY mode, this field is ignored.
   */
  const char *serviceDescriptor;
  /**
   * @brief The Hub ID.
   *
   * This field is only applicable when messagingModel is set to
   * MessagingModel::SESSION.
   *
   * Set to HUB_ID_ANY to use any hub. The tool will use the first
   * matched endpoint through IContextHub::getEndpoints().
   */
  uint64_t hubId;
};

/**
 * @brief Command name and arguments for execution.
 *
 * @since v1
 */
struct Command {
  /** @brief The name of the command to execute. */
  const char *name;
  /** @brief The number of arguments. */
  int argumentCount;
  /** @brief The arguments for the command. */
  const char **arguments;
};

/**
 * @brief Interface provided by the host tool to the plugin.
 */
class IPluginContext {
 public:
  virtual ~IPluginContext() = default;

  /**
   * @brief Sends a message to the endpoint.
   *
   * @param message The message to send.
   * @return true if the message was successfully sent.
   * @since v1
   */
  virtual bool sendMessage(const PluginMessage &message) = 0;

  /**
   * @brief Waits for and receives a message from the endpoint.
   *
   * Note: The pointer in `PluginMessage.messageBody` is only valid until
   * the next call to `receiveMessage()` or until `executeCommand()` returns.
   *
   * @param message Out parameter to store the received message.
   * @param timeoutMs The maximum time to wait in milliseconds.
   * @return true if a message was received.
   * @since v1
   */
  virtual bool receiveMessage(PluginMessage &message, uint32_t timeoutMs) = 0;
};

/**
 * @brief The main interface that vendor plugins must implement.
 */
class IEndpointPlugin {
 public:
  virtual ~IEndpointPlugin() = default;

  /**
   * @brief Returns the configuration for this plugin.
   *
   * The returned pointer must remain valid for the lifetime of the plugin.
   * The host tool will check the `pluginVersion` field before accessing
   * other fields to ensure ABI compatibility.
   *
   * @return A pointer to the static PluginConfig instance.
   * @since v1
   */
  virtual const PluginConfig *getPluginConfig() const = 0;

  /**
   * @brief Prints help information for the commands supported by this plugin.
   *
   * The preferred way to output this information is by writing directly to
   * standard output (e.g., using `std::cout`). The host tool does not capture
   * returned strings; it relies on the plugin to self-render its documentation
   * to the console.
   *
   * This should print out information about the supported command names and
   * their expected arguments, and provide examples of usage for different
   * argument styles:
   *
   * Examples:
   *   1. Simple positional arguments:
   *      my_command <arg1> <arg2>
   *   2. JSON payload (passed as single argument):
   *      my_command <json_payload>
   *   3. File content (using @ convention to load file content as an argument):
   *      my_command @<file_path>
   *
   * Note: The host tool automatically handles file content substitution for
   * arguments utilizing the '@' prefix convention. Conversely, the plugin
   * implementation is responsible for decoding and validating any structured
   * payloads, such as JSON strings, passed within the argument list.
   *
   * @since v1
   */
  virtual void printHelp() const = 0;

  /**
   * @brief Executes a command.
   *
   * This is called by the host tool when the user issues a command.
   * The plugin should return true on success and false if the command failed.
   *
   * Note on Routing: If multiple plugins are loaded for the same Endpoint ID,
   * the host tool uses a Chain of Responsibility pattern. The command is
   * dispatched to plugins in load order. The first plugin to return `true`
   * halts the routing. Therefore, developers should ensure command names are
   * uniquely namespaced (e.g. `rpc_ping` vs `stream_ping`) to avoid collisions.
   *
   * Note: If this method returns false, the host tool's behavior depends on its
   * execution mode:
   * - In direct mode (single command), the tool will exit with a non-zero
   * status.
   * - In interactive mode, the tool will print an error but will remain
   *   active to accept further commands.
   *
   * @param command The command name and arguments to execute.
   * @param context Interface to send and receive messages during execution.
   * @return true on success, false on failure.
   * @since v1
   */
  virtual bool executeCommand(const Command &command,
                              IPluginContext *context) = 0;
};

// Factory function type that plugins must export
typedef IEndpointPlugin *(*getPluginInstanceFunc)();

/**
 * @brief The factory function that every vendor plugin must export.
 *
 * The host tool uses `dlsym` to look up this symbol by name to instantiate
 * the plugin. Implementations must return a pointer to a valid static
 * instance of `IEndpointPlugin`.
 *
 * @return Pointer to the instantiated plugin instance.
 * @since v1
 */
extern "C" IEndpointPlugin *getPluginInstance();

}  // namespace android::chre::contexthub_cli
