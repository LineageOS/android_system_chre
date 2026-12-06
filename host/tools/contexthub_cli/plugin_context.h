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

#include <aidl/android/hardware/contexthub/IContextHub.h>
#include <memory>
#include <optional>
#include <vector>
#include "context_hub_callback.h"
#include "endpoint_callback.h"
#include "plugin_interface.h"

namespace android::chre::contexthub_cli {

/**
 * @brief Concrete implementation of the IPluginContext interface.
 *
 * This class serves as the stateful bridge and orchestrator between dynamically
 * loaded vendor plugins and the Context Hub HAL. It abstracts the routing logic
 * for both legacy connectionless messaging and the newer session-based API.
 */
class PluginContext : public IPluginContext {
 public:
  PluginContext(
      uint16_t hostEndpointId, uint64_t targetEndpointId, uint64_t targetHubId,
      std::shared_ptr<aidl::android::hardware::contexthub::IContextHub>
          contextHub,
      std::shared_ptr<ContextHubCallback> callback,
      std::shared_ptr<EndpointCallback> endpointCallback,
      std::shared_ptr<
          aidl::android::hardware::contexthub::IEndpointCommunication>
          communication,
      MessagingModel messagingModel, const char *serviceDescriptor);

  bool sendMessage(const PluginMessage &message) override;
  bool receiveMessage(PluginMessage &message, uint32_t timeoutMs) override;

 private:
  bool sendSessionMessage(const PluginMessage &message);
  bool sendLegacyMessage(const PluginMessage &message);
  bool receiveSessionMessage(PluginMessage &message, uint32_t timeoutMs);
  bool receiveLegacyMessage(PluginMessage &message, uint32_t timeoutMs);
  std::optional<int64_t> getRemoteHubId();

  uint16_t mHostEndpointId;
  uint64_t mTargetEndpointId;
  uint64_t mTargetHubId;
  std::shared_ptr<aidl::android::hardware::contexthub::IContextHub> mContextHub;
  std::shared_ptr<ContextHubCallback> mCallback;
  std::shared_ptr<EndpointCallback> mEndpointCallback;
  std::shared_ptr<aidl::android::hardware::contexthub::IEndpointCommunication>
      mCommunication;
  std::vector<uint8_t> mLastReceivedMessageBody;
  MessagingModel mMessagingModel;
  const char *mServiceDescriptor;
};

}  // namespace android::chre::contexthub_cli
