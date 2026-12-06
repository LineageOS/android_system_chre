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

#include <aidl/android/hardware/contexthub/BnEndpointCallback.h>
#include <aidl/android/hardware/contexthub/DataFlowId.h>
#include <aidl/android/hardware/contexthub/DataFlowSinkRegistrationParams.h>
#include <aidl/android/hardware/contexthub/EndpointId.h>
#include <aidl/android/hardware/contexthub/EndpointInfo.h>
#include <aidl/android/hardware/contexthub/Message.h>
#include <aidl/android/hardware/contexthub/MessageDeliveryStatus.h>
#include <aidl/android/hardware/contexthub/Reason.h>
#include <optional>
#include <string>
#include <vector>

namespace aidl::android::hardware::motioncontext {

using ::aidl::android::hardware::contexthub::BnEndpointCallback;
using ::aidl::android::hardware::contexthub::DataFlowId;
using ::aidl::android::hardware::contexthub::DataFlowSinkRegistrationParams;
using ::aidl::android::hardware::contexthub::EndpointId;
using ::aidl::android::hardware::contexthub::EndpointInfo;
using ::aidl::android::hardware::contexthub::Message;
using ::aidl::android::hardware::contexthub::MessageDeliveryStatus;
using ::aidl::android::hardware::contexthub::Reason;
using ::ndk::ScopedAStatus;

class MotionContextChreClientImpl;

/**
 * @class ContextHubEndpointCallback
 * @brief Handles endpoint-specific callbacks from the Context Hub HAL.
 *
 * Usage:
 * Implements the BnEndpointCallback interface. This class is registered by
 * MotionContextChreClientImpl to handle nanoapp endpoint session lifecycle events and
 * incoming payloads (e.g., motion events). It effectively serves as a thin
 * forwarding layer that immediately delegates back to MotionContextChreClientImpl for active
 * session processing.
 *
 * Lifetime:
 * Has the same lifetime as the underlying HalClient connection in
 * MotionContextChreClientImpl (which ties to the daemon lifecycle). It accesses the
 * MotionContextChreClientImpl singleton instance to prevent cyclic shared_ptr references.
 *
 * Thread-safety:
 * Thread-safe. Callbacks originating from the CHRE HAL service are invoked concurrently via the
 * binder thread pool. Implementations directly forward calls into the thread-safe
 * MotionContextChreClientImpl singleton.
 */
class ContextHubEndpointCallback : public BnEndpointCallback {
 public:
  ContextHubEndpointCallback(MotionContextChreClientImpl &chreClientImpl)
      : mChreClientImpl(chreClientImpl) {};

  ScopedAStatus onEndpointStarted(
      const std::vector<EndpointInfo> &endpointInfos) override;
  ScopedAStatus onEndpointStopped(const std::vector<EndpointId> &endpointIds,
                                  Reason reason) override;
  ScopedAStatus onMessageReceived(int32_t sessionId,
                                  const Message &message) override;
  ScopedAStatus onMessageDeliveryStatusReceived(
      int32_t sessionId, const MessageDeliveryStatus &msgStatus) override;
  ScopedAStatus onEndpointSessionOpenRequest(
      int32_t sessionId, const EndpointId &destination,
      const EndpointId &initiator,
      const std::optional<std::string> &serviceDescriptor) override;
  ScopedAStatus onCloseEndpointSession(int32_t sessionId,
                                       Reason reason) override;
  ScopedAStatus onEndpointSessionOpenComplete(int32_t sessionId) override;
  ScopedAStatus onDataFlowHostSinkRegistered(
      const DataFlowSinkRegistrationParams &params) override;
  ScopedAStatus onDataFlowOffloadEndpointUnregistered(
      const DataFlowId &dataFlowId, const EndpointId &endpointId,
      const std::vector<EndpointId> &destinationIds) override;

 private:
  MotionContextChreClientImpl &mChreClientImpl;
};

}  // namespace aidl::android::hardware::motioncontext
