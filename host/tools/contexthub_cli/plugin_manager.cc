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

#include "plugin_manager.h"

#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

#include "plugin_context.h"
#include "utils.h"

namespace android::chre::contexthub_cli {

namespace fs = std::filesystem;

void PluginManager::ensurePluginsLoaded() {
  if (getLoadedPlugins().empty()) {
    scanDirectory("/vendor/lib64/contexthub_cli_plugins");
  }
}

bool PluginManager::expandFileArgs(const std::vector<std::string> &args,
                                   std::vector<std::string> &expandedArgsOut) {
  for (const auto &arg : args) {
    if (!arg.empty() && arg[0] == '@') {
      std::string filePath = arg.substr(1);
      std::ifstream file(filePath);
      if (!file.is_open()) {
        std::cerr << "Failed to open file: " << filePath << std::endl;
        return false;
      }
      std::stringstream buffer;
      buffer << file.rdbuf();
      expandedArgsOut.push_back(buffer.str());
    } else {
      expandedArgsOut.push_back(arg);
    }
  }
  return true;
}

void PluginManager::listPlugins() {
  ensurePluginsLoaded();
  if (mPluginsByHandle.empty()) {
    std::cout << "No plugins loaded." << std::endl;
    return;
  }
  for (const auto &[handle, plugin] : mPluginsByHandle) {
    std::cout << "Plugin [" << handle << "] " << mPluginPaths[handle]
              << std::endl;
    std::cout << "  Endpoint ID: 0x" << std::hex
              << plugin->getPluginConfig()->endpointId << std::dec << std::endl;
    plugin->printHelp();
  }
}

bool PluginManager::runPlugin(
    const std::string &pluginHandle, const std::string &cmdName,
    const std::vector<std::string> &cmdArgs,
    std::shared_ptr<aidl::android::hardware::contexthub::IContextHub>
        contextHub,
    std::shared_ptr<ContextHubCallback> callback,
    std::shared_ptr<aidl::android::hardware::contexthub::IEndpointCallback>
        &endpointCallback,
    std::shared_ptr<aidl::android::hardware::contexthub::IEndpointCommunication>
        &communication) {
  ensurePluginsLoaded();

  std::cout << "Executing plugin handle: " << pluginHandle << std::endl;

  auto it = mPluginsByHandle.find(pluginHandle);
  if (it == mPluginsByHandle.end()) {
    std::cerr << "No plugin found for handle: " << pluginHandle << std::endl;
    return false;
  }
  IEndpointPlugin *plugin = it->second;
  uint64_t targetEndpointId = plugin->getPluginConfig()->endpointId;

  uint16_t hostEndpointId = kDefaultHostEndpointId;

  std::vector<std::string> finalArgs;
  if (!expandFileArgs(cmdArgs, finalArgs)) {
    std::cerr << "Failed to expand command args." << std::endl;
    return false;
  }

  Command cmd;
  cmd.name = cmdName.c_str();

  std::vector<const char *> argv;
  for (const auto &arg : finalArgs) {
    argv.push_back(arg.c_str());
  }
  cmd.argumentCount = argv.size();
  cmd.arguments = argv.empty() ? nullptr : argv.data();

  MessagingModel model = plugin->getPluginConfig()->messagingModel;

  auto concreteEndpointCallback =
      std::static_pointer_cast<EndpointCallback>(endpointCallback);

  const char *serviceDescriptor = plugin->getPluginConfig()->serviceDescriptor;
  uint64_t hubId = plugin->getPluginConfig()->hubId;

  PluginContext context(hostEndpointId, targetEndpointId, hubId, contextHub,
                        callback, concreteEndpointCallback, communication,
                        model, serviceDescriptor);

  if (!plugin->executeCommand(cmd, &context)) {
    std::cerr << "Failed to execute plugin handle: " << pluginHandle
              << std::endl;
    return false;
  }

  std::cout << "Finished executing plugin handle: " << pluginHandle
            << std::endl;
  return true;
}

PluginManager::~PluginManager() {
  for (void *handle : mHandles) {
    if (handle != nullptr) {
      dlclose(handle);
    }
  }
}

bool PluginManager::scanDirectory(const std::string &directoryPath) {
  if (!fs::exists(directoryPath) || !fs::is_directory(directoryPath)) {
    std::cerr << "Plugin directory does not exist or is not a directory: "
              << directoryPath << std::endl;
    return false;
  }

  for (const auto &entry : fs::directory_iterator(directoryPath)) {
    if (entry.is_regular_file() && entry.path().extension() == ".so") {
      loadPlugin(entry.path().string());
    }
  }

  return true;
}

bool PluginManager::loadPlugin(const std::string &filePath) {
  void *handle = dlopen(filePath.c_str(), RTLD_NOW);
  if (!handle) {
    std::cerr << "Failed to load plugin library '" << filePath
              << "': " << dlerror() << std::endl;
    return false;
  }

  // Get factory function
  auto getInstanceFunc = reinterpret_cast<getPluginInstanceFunc>(
      dlsym(handle, "getPluginInstance"));
  if (!getInstanceFunc) {
    std::cerr << "Failed to find symbol 'getPluginInstance' in " << filePath
              << ": " << dlerror() << std::endl;
    dlclose(handle);
    return false;
  }

  IEndpointPlugin *plugin = getInstanceFunc();
  if (!plugin) {
    std::cerr << "Failed to get plugin instance from " << filePath << std::endl;
    dlclose(handle);
    return false;
  }

  // Check version compatibility
  if (plugin->getPluginConfig()->pluginVersion >
      PLUGIN_INTERFACE_VERSION_CURRENT) {
    std::cerr << "Plugin version " << plugin->getPluginConfig()->pluginVersion
              << " is too new for this tool (Max supported: "
              << PLUGIN_INTERFACE_VERSION_CURRENT << "). "
              << "Please upgrade the host tool or use a compatible plugin."
              << std::endl;
    dlclose(handle);
    return false;
  }

  // Check messaging model support
  if (plugin->getPluginConfig()->messagingModel != MessagingModel::LEGACY &&
      plugin->getPluginConfig()->messagingModel != MessagingModel::SESSION) {
    std::cerr << "Plugin requires unsupported message API (Only LEGACY and "
                 "SESSION are supported)"
              << std::endl;
    dlclose(handle);
    return false;
  }

  uint64_t endpointId = plugin->getPluginConfig()->endpointId;
  mPlugins.insert({endpointId, plugin});
  mHandles.push_back(handle);

  fs::path p(filePath);
  std::string baseHandle = p.stem().string();

  std::string pluginHandle = baseHandle;
  uint32_t suffix = 2;
  while (mPluginsByHandle.find(pluginHandle) != mPluginsByHandle.end()) {
    pluginHandle = baseHandle + "_" + std::to_string(suffix++);
  }

  mPluginsByHandle[pluginHandle] = plugin;
  mPluginPaths[pluginHandle] = filePath;

  return true;
}

std::vector<IEndpointPlugin *> PluginManager::getPluginsByEndpointId(
    uint64_t endpointId) {
  std::vector<IEndpointPlugin *> plugins;
  auto range = mPlugins.equal_range(endpointId);
  for (auto it = range.first; it != range.second; ++it) {
    plugins.push_back(it->second);
  }
  return plugins;
}

std::vector<IEndpointPlugin *> PluginManager::getLoadedPlugins() const {
  std::vector<IEndpointPlugin *> plugins;
  for (const auto &[id, plugin] : mPlugins) {
    plugins.push_back(plugin);
  }
  return plugins;
}

}  // namespace android::chre::contexthub_cli
