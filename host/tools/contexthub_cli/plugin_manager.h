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

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <aidl/android/hardware/contexthub/IContextHub.h>
#include <aidl/android/hardware/contexthub/IEndpointCallback.h>
#include <aidl/android/hardware/contexthub/IEndpointCommunication.h>

#include "context_hub_callback.h"
#include "endpoint_callback.h"
#include "plugin_interface.h"

namespace android::chre::contexthub_cli {

class PluginManager {
 public:
  PluginManager() = default;
  ~PluginManager();
  /**
   * @brief Dispatches a command to the appropriate plugin(s).
   *
   * Uses a Chain of Responsibility pattern: if multiple plugins target the same
   * endpoint, they are evaluated in load order. Execution stops at the first
   * plugin that returns true.
   */
  bool runPlugin(
      const std::string &pluginHandle, const std::string &cmdName,
      const std::vector<std::string> &cmdArgs,
      std::shared_ptr<aidl::android::hardware::contexthub::IContextHub>
          contextHub,
      std::shared_ptr<ContextHubCallback> callback,
      std::shared_ptr<aidl::android::hardware::contexthub::IEndpointCallback>
          &endpointCallback,
      std::shared_ptr<
          aidl::android::hardware::contexthub::IEndpointCommunication>
          &communication);

  void listPlugins();
  void ensurePluginsLoaded();

 private:
  bool expandFileArgs(const std::vector<std::string> &args,
                      std::vector<std::string> &expandedArgsOut);

  bool scanDirectory(const std::string &directoryPath);
  bool loadPlugin(const std::string &filePath);
  std::vector<IEndpointPlugin *> getPluginsByEndpointId(uint64_t endpointId);
  std::vector<IEndpointPlugin *> getLoadedPlugins() const;

  // Multimap from Endpoint ID to loaded plugin instance.
  std::multimap<uint64_t, IEndpointPlugin *> mPlugins;

  // Map from fixed handle string (e.g. "nearby_plugin") to loaded plugin
  // instance.
  std::map<std::string, IEndpointPlugin *> mPluginsByHandle;

  // Map from fixed handle string to plugin file path.
  std::map<std::string, std::string> mPluginPaths;

  // Keep track of dlopen handles to close them on destruction.
  std::vector<void *> mHandles;
};

}  // namespace android::chre::contexthub_cli
