/*
 * Copyright (C) 2025 The Android Open Source Project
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

#include "command_handlers.h"
#include "context_hub_callback.h"
#include "endpoint_callback.h"
#include "nanoapp_helper.h"
#include "plugin_context.h"
#include "plugin_manager.h"
#include "utils.h"

#include <aidl/android/hardware/contexthub/BnContextHubCallback.h>
#include <aidl/android/hardware/contexthub/IContextHub.h>
#include <aidl/android/hardware/contexthub/NanoappBinary.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <cstdlib>
#include <future>
#include <stdexcept>
#include <string>
#include <vector>

#include "chre_host/file_stream.h"
#include "chre_host/hal_client.h"
#include "chre_host/log.h"
#include "chre_host/napp_header.h"

namespace android::chre::contexthub_cli {

using chre::HalClient;
using chre::NanoAppBinaryHeader;
using chre::readFileContents;

using aidl::android::hardware::contexthub::AsyncEventType;
using aidl::android::hardware::contexthub::BnContextHubCallback;
using aidl::android::hardware::contexthub::ContextHubInfo;
using aidl::android::hardware::contexthub::ContextHubMessage;
using aidl::android::hardware::contexthub::HostEndpointInfo;
using aidl::android::hardware::contexthub::IContextHub;
using aidl::android::hardware::contexthub::MessageDeliveryStatus;
using aidl::android::hardware::contexthub::NanoappBinary;
using aidl::android::hardware::contexthub::NanoappInfo;
using aidl::android::hardware::contexthub::NanSessionRequest;
using aidl::android::hardware::contexthub::Setting;
using internal::ToString;
using ndk::ScopedAStatus;

std::shared_ptr<IContextHub> gContextHub = nullptr;
std::shared_ptr<ContextHubCallback> gCallback = nullptr;

// Session based messaging related variables.
std::shared_ptr<IEndpointCallback> gEndpointCallback = nullptr;
std::shared_ptr<IEndpointCommunication> gCommunication = nullptr;
std::unique_ptr<HalClient> gHalClient = nullptr;

PluginManager gPluginManager;

// 34a3a27e-9b83-4098-b564-e83b0c28d4bb
constexpr std::array<uint8_t, 16> kUuid = {0x34, 0xa3, 0xa2, 0x7e, 0x9b, 0x83,
                                           0x40, 0x98, 0xb5, 0x64, 0xe8, 0x3b,
                                           0x0c, 0x28, 0xd4, 0xbb};

/** Initializes gContextHub and register gCallback. */
std::shared_ptr<IContextHub> getContextHub() {
  if (gContextHub == nullptr) {
    const auto aidlServiceName =
        std::string() + IContextHub::descriptor + "/default";
    ndk::SpAIBinder binder(
        AServiceManager_waitForService(aidlServiceName.c_str()));
    if (binder.get() == nullptr) {
      throwError("Could not find Context Hub HAL");
    }
    gContextHub = IContextHub::fromBinder(binder);
  }

  if (gCallback == nullptr) {
    gCallback = ContextHubCallback::make<ContextHubCallback>(kUuid);
    if (!gContextHub->registerCallback(kContextHubId, gCallback).isOk()) {
      throwError("Failed to register the callback");
    }
  }

  return gContextHub;
}

void registerHostCallback() {
  if (gCallback != nullptr) {
    gCallback.reset();
  }
  getContextHub();
}

void verifyStatus(const std::string &operation, const ScopedAStatus &status) {
  if (!status.isOk()) {
    gCallback->resetPromise();
    throwError(operation + " fails with abnormal status " +
               ToString(status.getMessage()) + " error code " +
               ToString(status.getServiceSpecificError()));
  }
}

void verifyStatusAndSignal(const std::string &operation,
                           const ScopedAStatus &status,
                           const std::future<void> &future_signal) {
  verifyStatus(operation, status);
  std::future_status future_status =
      future_signal.wait_for(kTimeOutThresholdInSec);
  if (future_status != std::future_status::ready) {
    gCallback->resetPromise();
    throwError(operation + " doesn't finish within " +
               ToString(kTimeOutThresholdInSec.count()) + " seconds");
  }
}

void getAllHubs() {
  std::vector<HubInfo> hubs{};
  if (const auto status = getContextHub()->getHubs(&hubs); !status.isOk()) {
    std::cerr << "Failed to get hubs: " << status.getMessage() << std::endl;
    return;
  }
  if (hubs.empty()) {
    std::cerr << "No hubs found" << std::endl;
    return;
  }
  for (const auto &[hubId, hubDetails, sharedDataCapabilities] : hubs) {
    std::cout << "Hub id: 0x" << std::hex << hubId << " "
              << hubDetails.toString();
    if (sharedDataCapabilities) {
      std::cout << "; supports data flows: "
                << sharedDataCapabilities->dataFlowsSupported;
    }
    std::cout << std::endl;
  }
}

void getAllEndpoints() {
  std::vector<EndpointInfo> endpoints{};
  if (const auto status = getContextHub()->getEndpoints(&endpoints);
      !status.isOk()) {
    std::cerr << "Failed to get endpoints: " << status.getMessage()
              << std::endl;
    return;
  }
  EndpointHelper::printEndpoints(endpoints);
}

void getAllContextHubs() {
  std::vector<ContextHubInfo> hubs{};
  getContextHub()->getContextHubs(&hubs);
  if (hubs.empty()) {
    std::cerr << "Failed to get any context hub." << std::endl;
    return;
  }
  for (const auto &hub : hubs) {
    std::cout << "Context Hub " << hub.id << ": " << std::endl
              << "  Name: " << hub.name << std::endl
              << "  Vendor: " << hub.vendor << std::endl
              << "  Max support message length (bytes): "
              << hub.maxSupportedMessageLengthBytes << std::endl
              << "  Version: " << static_cast<uint32_t>(hub.chreApiMajorVersion)
              << "." << static_cast<uint32_t>(hub.chreApiMinorVersion)
              << std::endl
              << "  Chre platform id: 0x" << std::hex << hub.chrePlatformId
              << std::endl;
  }
}

void loadNanoapp(std::string &pathAndName) {
  std::unique_ptr<NanoAppBinaryHeader> header =
      NanoappHelper::findHeaderAndNormalizePath(pathAndName);
  std::vector<uint8_t> soBuffer{};
  if (!readFileContents(pathAndName.c_str(), soBuffer)) {
    throwError("Failed to open the content of " + pathAndName);
  }

  NanoappBinary binary;
  binary.nanoappId = static_cast<int64_t>(header->appId);
  if (NanoappHelper::isNappFile(pathAndName)) {
    if (soBuffer.size() < sizeof(NanoAppBinaryHeader)) {
      throwError("File " + pathAndName + " is too small to be a .napp file");
    }
    // Skip the header in the buffer
    binary.customBinary = std::vector<uint8_t>(
        soBuffer.begin() + sizeof(NanoAppBinaryHeader), soBuffer.end());
  } else {
    binary.customBinary = soBuffer;
  }
  binary.flags = static_cast<int32_t>(header->flags);
  binary.targetChreApiMajorVersion =
      static_cast<int8_t>(header->targetChreApiMajorVersion);
  binary.targetChreApiMinorVersion =
      static_cast<int8_t>(header->targetChreApiMinorVersion);
  binary.nanoappVersion = static_cast<int32_t>(header->appVersion);

  auto status =
      getContextHub()->loadNanoapp(kContextHubId, binary, kLoadTransactionId);
  verifyStatusAndSignal(/* operation= */ "loading nanoapp " + pathAndName,
                        status, gCallback->promise.get_future());
}

void unloadNanoapp(std::string &appIdOrName) {
  auto appId = NanoappHelper::getNanoappIdFrom(appIdOrName);
  auto status = getContextHub()->unloadNanoapp(kContextHubId, appId,
                                               kUnloadTransactionId);
  verifyStatusAndSignal(/* operation= */ "unloading nanoapp " + appIdOrName,
                        status, gCallback->promise.get_future());
}

void queryNanoapps() {
  auto status = getContextHub()->queryNanoapps(kContextHubId);
  verifyStatusAndSignal(/* operation= */ "querying nanoapps", status,
                        gCallback->promise.get_future());
}

HostEndpointInfo createHostEndpointInfo(const std::string &hexEndpointId) {
  char16_t hostEndpointId = verifyAndConvertEndpointHexId(hexEndpointId);
  return {
      .hostEndpointId = hostEndpointId,
      .type = HostEndpointInfo::Type::NATIVE,
      .packageName = "contexthub_cli",
      .attributionTag{},
  };
}

void onEndpointConnected(const std::string &hexEndpointId) {
  HostEndpointInfo info = createHostEndpointInfo(hexEndpointId);
  // connect the endpoint to HAL
  verifyStatus(/* operation= */ "connect endpoint",
               getContextHub()->onHostEndpointConnected(info));
  std::cout << "Endpoint 0x" << std::hex
            << static_cast<uint16_t>(info.hostEndpointId) << " is connected"
            << std::endl;
}

void onEndpointDisconnected(const std::string &hexEndpointId) {
  uint16_t hostEndpointId = verifyAndConvertEndpointHexId(hexEndpointId);
  // disconnect the endpoint from HAL
  verifyStatus(/* operation= */ "disconnect endpoint",
               getContextHub()->onHostEndpointDisconnected(hostEndpointId));
  gCallback->markEndpointDisconnected(hostEndpointId);
  std::cout << "Endpoint 0x" << std::hex << hostEndpointId << " is disconnected"
            << std::endl;
}

ContextHubMessage createContextHubMessage(const std::string &hexHostEndpointId,
                                          std::string &appIdOrName,
                                          const std::string &hexPayload) {
  if (!isValidHexNumber(hexPayload)) {
    throwError("Invalid hex payload.");
  }
  int64_t appId = NanoappHelper::getNanoappIdFrom(appIdOrName);
  char16_t hostEndpointId = verifyAndConvertEndpointHexId(hexHostEndpointId);
  ContextHubMessage contextHubMessage = {
      .nanoappId = appId,
      .hostEndPoint = hostEndpointId,
      .messageBody = {},
      .permissions = {},
  };
  // populate the payload
  for (int i = 2; i < hexPayload.size(); i += 2) {
    contextHubMessage.messageBody.push_back(
        std::stoi(hexPayload.substr(i, 2), /* idx= */ nullptr, /* base= */ 16));
  }
  return contextHubMessage;
}

/** Sends a hexPayload from hexHostEndpointId to appIdOrName. */
void sendMessageToNanoapp(const std::string &hexHostEndpointId,
                          std::string &appIdOrName,
                          const std::string &hexPayload) {
  ContextHubMessage contextHubMessage =
      createContextHubMessage(hexHostEndpointId, appIdOrName, hexPayload);
  auto status =
      getContextHub()->sendMessageToHub(kContextHubId, contextHubMessage);
  verifyStatusAndSignal(/* operation= */ "sending a message to " + appIdOrName,
                        status, gCallback->promise.get_future());
}

void changeSetting(const std::string &setting, bool enabled) {
  int settingType = std::stoi(setting);
  if (settingType < 1 || settingType > 7) {
    throwError("setting type must be within [1, 7].");
  }
  ScopedAStatus status = getContextHub()->onSettingChanged(
      static_cast<Setting>(settingType), enabled);
  std::cout << "onSettingChanged is called to "
            << (enabled ? "enable" : "disable") << " setting type "
            << settingType << std::endl;
  verifyStatus("change setting", status);
}

void enableTestModeOnContextHub() {
  auto status = getContextHub()->setTestMode(/* in_enable= */ true);
  verifyStatus(/* operation= */ "enabling test mode", status);
  std::cout << "Test mode is enabled" << std::endl;
}

void disableTestModeOnContextHub() {
  auto status = getContextHub()->setTestMode(/* in_enable= */ false);
  verifyStatus(/* operation= */ "disabling test mode", status);
  std::cout << "Test mode is disabled" << std::endl;
}

void getAllPreloadedNanoappIds() {
  std::vector<int64_t> appIds{};
  verifyStatus("get preloaded nanoapp ids",
               getContextHub()->getPreloadedNanoappIds(kContextHubId, &appIds));
  for (const auto &appId : appIds) {
    std::cout << "0x" << std::hex << appId << std::endl;
  }
}

void executeHalClientCommand(HalClient *halClient,
                             const std::vector<std::string> &cmdLine) {
  if (auto func = CommandHelper::parseCommand(cmdLine, kHalClientCommands)) {
    try {
      func(halClient, cmdLine);
    } catch (std::system_error &e) {
      std::cerr << e.what() << std::endl;
    }
  } else {
    CommandHelper::printUsage(kHalClientCommands);
  }
}

/**
 * Initializes the global HAL client and callback pointers.
 *
 * Note on Lifecycle: Because this CLI tool runs exactly one command (or
 * enters an infinite interactive loop) per execution, this initialization
 * effectively happens only once per process lifetime. It intentionally
 * ignores subsequent calls to guarantee the active connection and any
 * custom UUID remain perfectly stable throughout the process.
 */
void ensureHalClientInitialized(
    const std::optional<std::string> &uuidStr = std::nullopt) {
  if (gCallback == nullptr) {
    gCallback = ContextHubCallback::make<ContextHubCallback>(
        uuidStr.has_value() ? parseUuid(*uuidStr) : kUuid);
  }
  if (gHalClient == nullptr) {
    gHalClient = HalClient::create(gCallback);
    if (gHalClient == nullptr || !gHalClient->connect()) {
      LOGE("Failed to init the connection to HAL.");
      exit(1);
    }
  }
}

void connectToHal(const std::optional<std::string> &uuidStr) {
  ensureHalClientInitialized(uuidStr);

  while (true) {
    auto cmdLine = CommandHelper::getCommandLine();
    if (cmdLine.empty()) {
      continue;
    }

    // Flush stale messages from previous commands before executing
    if (gCallback != nullptr) {
      gCallback->flushMessages();
    }
    if (gEndpointCallback != nullptr) {
      auto callbackImpl =
          std::static_pointer_cast<EndpointCallback>(gEndpointCallback);
      callbackImpl->flushMessages();
    }

    executeHalClientCommand(gHalClient.get(), cmdLine);
  }
}

void halClientConnectEndpoint(HalClient *halClient,
                              const std::string &hexEndpointId) {
  HostEndpointInfo info = createHostEndpointInfo(hexEndpointId);
  verifyStatus(/* operation= */ "connect endpoint",
               halClient->connectEndpoint(info));
}

void halClientDisconnectEndpoint(HalClient *halClient,
                                 const std::string &hexEndpointId) {
  uint16_t hostEndpointId = verifyAndConvertEndpointHexId(hexEndpointId);
  verifyStatus(/* operation= */ "disconnect endpoint",
               halClient->disconnectEndpoint(hostEndpointId));

  if (gEndpointCallback != nullptr) {
    auto callbackImpl =
        std::static_pointer_cast<EndpointCallback>(gEndpointCallback);
    callbackImpl->unmarkEndpointRegistered(hostEndpointId);
  }
}

void halClientGetEndpoints(HalClient *halClient) {
  std::vector<EndpointInfo> endpoints{};
  verifyStatus(/* operation= */ "get session-based endpoints",
               halClient->getEndpoints(&endpoints));
  EndpointHelper::printEndpoints(endpoints);
}

void halClientGetHubs(HalClient *halClient) {
  std::vector<HubInfo> hubs{};
  verifyStatus(/*operation= */ "Get session-based hubs",
               halClient->getHubs(&hubs));
  if (hubs.empty()) {
    std::cerr << "No hubs found" << std::endl;
    return;
  }
  for (const auto &[hubId, hubDetails, sharedDataCapabilities] : hubs) {
    std::cout << "Hub id: 0x" << std::hex << hubId << " "
              << hubDetails.toString();
    if (sharedDataCapabilities) {
      std::cout << "; supports data flows: "
                << sharedDataCapabilities->dataFlowsSupported;
    }
    std::cout << std::endl;
  }
}

void halClientQuery(HalClient *halClient) {
  verifyStatusAndSignal(/* operation= */ "querying nanoapps",
                        halClient->queryNanoapps(),
                        gCallback->promise.get_future());
}

void halClientSendMessage(HalClient *halClient,
                          const std::vector<std::string> &cmdLine) {
  std::string appIdOrName = cmdLine[2];
  ContextHubMessage message = createContextHubMessage(
      /* hexHostEndpointId= */ cmdLine[1], appIdOrName,
      /* hexPayload= */ cmdLine[3]);
  verifyStatusAndSignal(
      /* operation= */ "sending a message to " + cmdLine[2],
      halClient->sendMessage(message), gCallback->promise.get_future());
}

void halClientRegisterHub(HalClient *halClient) {
  gEndpointCallback = EndpointCallback::make<EndpointCallback>();
  verifyStatus(/* operation= */ "register an endpoint hub",
               halClient->registerEndpointHub(gEndpointCallback, kHubInfo,
                                              &gCommunication));
}

std::vector<std::string> CommandHelper::getCommandLine() {
  std::string input;
  std::cout << "> ";
  std::getline(std::cin, input);
  input.push_back('\n');
  std::vector<std::string> result{};
  for (int begin = 0, end = 0; end < input.size();) {
    if (isspace(input[begin])) {
      end = begin = begin + 1;
      continue;
    }
    if (!isspace(input[end])) {
      end += 1;
      continue;
    }
    result.push_back(input.substr(begin, end - begin));
    begin = end;
  }
  return result;
}

void listPlugins() {
  gPluginManager.listPlugins();
}

void runPlugin(const std::string &pluginHandle, const std::string &cmdName,
               const std::vector<std::string> &cmdArgs, bool isInteractive) {
  ensureHalClientInitialized();
  if (gCommunication == nullptr) {
    std::cout << "Auto-registering endpoint hub..." << std::endl;
    halClientRegisterHub(gHalClient.get());
  }
  bool success =
      gPluginManager.runPlugin(pluginHandle, cmdName, cmdArgs, getContextHub(),
                               gCallback, gEndpointCallback, gCommunication);

  if (!success && !isInteractive) {
    exit(1);
  }
}

}  // namespace android::chre::contexthub_cli
