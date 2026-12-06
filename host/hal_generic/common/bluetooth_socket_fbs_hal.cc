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

#include "bluetooth_socket_fbs_hal.h"

#include <cstdint>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "chre/platform/shared/host_protocol_common.h"
#include "chre_host/generated/host_messages_generated.h"
#include "chre_host/host_protocol_host.h"
#include "chre_host/log.h"
#include "flatbuffers/flatbuffers.h"

namespace aidl::android::hardware::bluetooth::socket::impl {

namespace {

flatbuffers::Offset<void> buildSocketChannelInfo(
    flatbuffers::FlatBufferBuilder &builder, const SocketContext &context) {
  if ((context.channelInfo.getTag() == ChannelInfo::Tag::leCocChannelInfo)) {
    const auto &leCocChannelInfo =
        context.channelInfo.get<ChannelInfo::Tag::leCocChannelInfo>();
    return ::chre::fbs::CreateLeCocChannelInfo(
               builder, leCocChannelInfo.localCid, leCocChannelInfo.remoteCid,
               leCocChannelInfo.psm, leCocChannelInfo.localMtu,
               leCocChannelInfo.remoteMtu, leCocChannelInfo.localMps,
               leCocChannelInfo.remoteMps, leCocChannelInfo.initialRxCredits,
               leCocChannelInfo.initialTxCredits)
        .Union();
  }
  const auto &rfcommChannelInfo =
      context.channelInfo.get<ChannelInfo::Tag::rfcommChannelInfo>();
  return ::chre::fbs::CreateRfcommChannelInfo(
             builder, rfcommChannelInfo.localCid, rfcommChannelInfo.remoteCid,
             rfcommChannelInfo.localMtu, rfcommChannelInfo.remoteMtu,
             rfcommChannelInfo.initialRxCredits,
             rfcommChannelInfo.initialTxCredits, rfcommChannelInfo.dlci,
             rfcommChannelInfo.maxFrameSize, rfcommChannelInfo.muxInitiator)
      .Union();
}

}  // namespace

using ::android::base::ScopedLockAssertion;
using ::android::chre::getStringFromByteVector;
using ndk::ScopedAStatus;

ScopedAStatus BluetoothSocketFbsHal::registerCallback(
    const std::shared_ptr<IBluetoothSocketCallback> &callback) {
  mCallback = callback;
  return ScopedAStatus::ok();
}

ScopedAStatus BluetoothSocketFbsHal::getSocketCapabilities(
    SocketCapabilities *result) {
  LOGI("Received getSocketCapabilities request");
  auto deadline =
      std::chrono::steady_clock::now() + mTimeQuotaToGetSocketCapabilities;

  uint32_t initialUpdateCount;
  {
    std::lock_guard lock(mMutex);
    initialUpdateCount = mCapabilitiesUpdateCount;
  }

  while (std::chrono::steady_clock::now() < deadline) {
    {
      std::unique_lock<std::mutex> lock(mMutex);
      ScopedLockAssertion lockAssertion(mMutex);

      if (!waitForOffloadLink(lock, deadline)) {
        break;
      }

      if (mCapabilitiesUpdateCount != initialUpdateCount) {
        *result = mCapabilitiesCache.value();
        return ScopedAStatus::ok();
      }

      if (mCapabilitiesRequestInFlight) {
        if (waitForInFlightRequest(lock, deadline, initialUpdateCount)) {
          *result = mCapabilitiesCache.value();
          return ScopedAStatus::ok();
        }
        continue;
      }

      mCapabilitiesRequestInFlight = true;
    }

    if (sendRequestAndWait(deadline, initialUpdateCount)) {
      std::lock_guard lock(mMutex);
      *result = mCapabilitiesCache.value();
      return ScopedAStatus::ok();
    }
    LOGW("BT Socket capabilities request attempt timed out, retrying...");
  }

  return getCachedCapabilitiesOrError(result);
}

ScopedAStatus BluetoothSocketFbsHal::opened(const SocketContext &context) {
  LOGD("Host opened BT offload socket ID=%" PRIu64, context.socketId);
  if (!isOffloadLinkAvailable()) {
    LOGE("BT Socket Offload Link not available");
    return ScopedAStatus::fromServiceSpecificErrorWithMessage(
        static_cast<int32_t>(STATUS_UNKNOWN_ERROR),
        "BT offload link not available");
  }

  flatbuffers::FlatBufferBuilder builder(1028);
  auto socketName = ::chre::HostProtocolCommon::addStringAsByteVector(
      builder, context.name.c_str());

  chre::fbs::ChannelInfo channelInfoType =
      (context.channelInfo.getTag() == ChannelInfo::Tag::leCocChannelInfo)
          ? ::chre::fbs::ChannelInfo::LeCocChannelInfo
          : ::chre::fbs::ChannelInfo::RfcommChannelInfo;

  flatbuffers::Offset<void> channelInfo =
      buildSocketChannelInfo(builder, context);

  auto socketOpen = ::chre::fbs::CreateBtSocketOpen(
      builder, context.socketId, socketName, context.aclConnectionHandle,
      channelInfoType, channelInfo, context.endpointId.hubId,
      context.endpointId.id);

  ::chre::HostProtocolCommon::finalize(
      builder, ::chre::fbs::ChreMessage::BtSocketOpen, socketOpen.Union());

  if (!mOffloadLink->sendMessageToOffloadStack(builder.GetBufferPointer(),
                                               builder.GetSize())) {
    LOGE("Failed to send BT socket opened message");
    return ScopedAStatus::fromServiceSpecificErrorWithMessage(
        static_cast<int32_t>(STATUS_UNKNOWN_ERROR),
        "Failed to send BT socket message");
  }
  return ScopedAStatus::ok();
}

ScopedAStatus BluetoothSocketFbsHal::closed(int64_t socketId) {
  LOGD("Host closed BT offload socket ID=%" PRIu64, socketId);
  if (!isOffloadLinkAvailable()) {
    LOGE("BT Socket Offload Link not available");
    return ScopedAStatus::fromServiceSpecificErrorWithMessage(
        static_cast<int32_t>(STATUS_UNKNOWN_ERROR),
        "BT offload link not available");
  }

  flatbuffers::FlatBufferBuilder builder(64);
  auto socketCloseResponse =
      ::chre::fbs::CreateBtSocketCloseResponse(builder, socketId);
  ::chre::HostProtocolCommon::finalize(
      builder, ::chre::fbs::ChreMessage::BtSocketCloseResponse,
      socketCloseResponse.Union());

  if (!mOffloadLink->sendMessageToOffloadStack(builder.GetBufferPointer(),
                                               builder.GetSize())) {
    LOGE("Failed to send BT socket closed message");
    return ScopedAStatus::fromServiceSpecificErrorWithMessage(
        static_cast<int32_t>(STATUS_UNKNOWN_ERROR),
        "Failed to send BT socket message");
  }

  return ScopedAStatus::ok();
}

void BluetoothSocketFbsHal::onOffloadLinkDisconnected() {
  std::lock_guard lock(mMutex);
  mOffloadLinkAvailable = false;
}

void BluetoothSocketFbsHal::onOffloadLinkReconnected() {
  {
    std::lock_guard lock(mMutex);
    mOffloadLinkAvailable = true;
  }
  mOffloadLinkCondition.notify_all();
}

bool BluetoothSocketFbsHal::isOffloadLinkAvailable() {
  std::lock_guard lock(mMutex);
  return mOffloadLinkAvailable;
}

void BluetoothSocketFbsHal::handleMessageFromOffloadStack(const void *message,
                                                          size_t length) {
  if (!chre::HostProtocolCommon::verifyMessage(message, length)) {
    LOGE("Could not decode Bluetooth Socket message");
  } else {
    std::unique_ptr<chre::fbs::MessageContainerT> container =
        chre::fbs::UnPackMessageContainer(message);
    chre::fbs::ChreMessageUnion &msg = container->message;
    switch (container->message.type) {
      case chre::fbs::ChreMessage::BtSocketOpenResponse:
        handleBtSocketOpenResponse(*msg.AsBtSocketOpenResponse());
        break;

      case chre::fbs::ChreMessage::BtSocketClose:
        handleBtSocketClose(*msg.AsBtSocketClose());
        break;

      case chre::fbs::ChreMessage::BtSocketCapabilitiesResponse:
        handleBtSocketCapabilitiesResponse(
            *msg.AsBtSocketCapabilitiesResponse());
        break;

      default:
        LOGW("Got unexpected Bluetooth Socket message type %" PRIu8,
             static_cast<uint8_t>(msg.type));
        break;
    }
  }
}

void BluetoothSocketFbsHal::handleBtSocketOpenResponse(
    const ::chre::fbs::BtSocketOpenResponseT &response) {
  std::string reason = std::string(getStringFromByteVector(response.reason));
  LOGD("Got BT Socket open response, socket ID=%" PRIu64
       ", status=%d, reason=%s",
       response.socketId, response.status, reason.c_str());
  sendOpenedCompleteMessage(
      response.socketId,
      response.status == ::chre::fbs::BtSocketOpenStatus::SUCCESS
          ? Status::SUCCESS
          : Status::FAILURE,
      reason);
}

void BluetoothSocketFbsHal::handleBtSocketClose(
    const ::chre::fbs::BtSocketCloseT &message) {
  std::string reason = std::string(getStringFromByteVector(message.reason));
  LOGD("Got BT Socket close, socket ID=%" PRIu64 ", reason=%s",
       message.socketId, reason.c_str());
  if (mCallback == nullptr) {
    LOGE("Received socket close message with no registered callback");
    return;
  }
  mCallback->close(message.socketId, reason);
}

void BluetoothSocketFbsHal::handleBtSocketCapabilitiesResponse(
    const ::chre::fbs::BtSocketCapabilitiesResponseT &response) {
  LOGD("Got BT Socket capabilities response");
  std::lock_guard lock(mMutex);
  mCapabilitiesCache = {
      .leCocCapabilities =
          {
              .numberOfSupportedSockets =
                  response.leCocCapabilities->numberOfSupportedSockets,
              .mtu = response.leCocCapabilities->mtu,
          },
      .rfcommCapabilities =
          {
              .numberOfSupportedSockets =
                  response.rfcommCapabilities->numberOfSupportedSockets,
              .maxFrameSize = response.rfcommCapabilities->maxFrameSize,
          },
  };
  mCapabilitiesUpdateCount++;
  mCapabilitiesRequestInFlight = false;
  mCapabilitiesCondVar.notify_all();
}

bool BluetoothSocketFbsHal::sendSocketCapabilitiesRequest() {
  flatbuffers::FlatBufferBuilder builder(64);
  auto socketCapabilitiesRequest =
      ::chre::fbs::CreateBtSocketCapabilitiesRequest(builder);
  ::chre::HostProtocolCommon::finalize(
      builder, ::chre::fbs::ChreMessage::BtSocketCapabilitiesRequest,
      socketCapabilitiesRequest.Union());

  return mOffloadLink->sendMessageToOffloadStack(builder.GetBufferPointer(),
                                                 builder.GetSize());
}

void BluetoothSocketFbsHal::sendOpenedCompleteMessage(int64_t socketId,
                                                      Status status,
                                                      std::string reason) {
  if (mCallback == nullptr) {
    LOGE("Sending socket opened complete with no registered callback");
    return;
  }
  mCallback->openedComplete(socketId, status, reason);
}

bool BluetoothSocketFbsHal::waitForOffloadLink(
    std::unique_lock<std::mutex> &lock,
    std::chrono::time_point<std::chrono::steady_clock> deadline) {
  return mOffloadLinkCondition.wait_until(lock, deadline, [this] {
    ScopedLockAssertion cvLockAssertion(mMutex);
    return mOffloadLinkAvailable;
  });
}

bool BluetoothSocketFbsHal::waitForInFlightRequest(
    std::unique_lock<std::mutex> &lock,
    std::chrono::time_point<std::chrono::steady_clock> deadline,
    uint32_t initialUpdateCount) {
  mCapabilitiesCondVar.wait_until(lock, deadline, [this, initialUpdateCount] {
    ScopedLockAssertion cvLockAssertion(mMutex);
    return mCapabilitiesUpdateCount != initialUpdateCount ||
           !mCapabilitiesRequestInFlight;
  });

  return mCapabilitiesUpdateCount != initialUpdateCount;
}

bool BluetoothSocketFbsHal::sendRequestAndWait(
    std::chrono::time_point<std::chrono::steady_clock> deadline,
    uint32_t initialUpdateCount) {
  if (!sendSocketCapabilitiesRequest()) {
    LOGE("Failed to send BT socket capabilities request message");

    {
      std::lock_guard lock(mMutex);
      mCapabilitiesRequestInFlight = false;
    }
    mCapabilitiesCondVar.notify_all();

    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    return false;
  }

  {
    std::unique_lock<std::mutex> lock(mMutex);
    ScopedLockAssertion lockAssertion(mMutex);

    auto attemptDeadline = std::min(
        deadline, std::chrono::steady_clock::now() + mRetryAttemptTimeout);

    if (mCapabilitiesCondVar.wait_until(
            lock, attemptDeadline, [this, initialUpdateCount] {
              ScopedLockAssertion cvLockAssertion(mMutex);
              return mCapabilitiesUpdateCount != initialUpdateCount;
            })) {
      return true;
    }

    mCapabilitiesRequestInFlight = false;
  }

  mCapabilitiesCondVar.notify_all();
  return false;
}

ndk::ScopedAStatus BluetoothSocketFbsHal::getCachedCapabilitiesOrError(
    SocketCapabilities *result) {
  std::lock_guard lock(mMutex);
  if (mCapabilitiesCache.has_value()) {
    *result = mCapabilitiesCache.value();
    LOGW(
        "BT Socket capabilities request timed out after %lldms. Using "
        "cached value",
        static_cast<long long>(mTimeQuotaToGetSocketCapabilities.count()));
    return ScopedAStatus::ok();
  }

  LOGE("BT Socket capabilities request totally timed out after %lldms",
       static_cast<long long>(mTimeQuotaToGetSocketCapabilities.count()));
  return ScopedAStatus::fromServiceSpecificErrorWithMessage(
      static_cast<int32_t>(STATUS_UNKNOWN_ERROR),
      "BT socket capabilities request timed out");
}

}  // namespace aidl::android::hardware::bluetooth::socket::impl
