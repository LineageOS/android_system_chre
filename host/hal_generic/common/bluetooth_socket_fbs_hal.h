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

#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <mutex>
#include <optional>
#include <string>

#include <android-base/thread_annotations.h>
#include "aidl/android/hardware/bluetooth/socket/BnBluetoothSocket.h"
#include "bluetooth_socket_offload_link.h"
#include "bluetooth_socket_offload_link_callback.h"
#include "chre_host/generated/host_messages_generated.h"

namespace aidl::android::hardware::bluetooth::socket::impl {

/**
 * Implementation of the BT Socket HAL using flatbuffer encoding and decoding
 * for offload messages.
 */
class BluetoothSocketFbsHal : public BnBluetoothSocket,
                              public BluetoothSocketOffloadLinkCallback {
 public:
  BluetoothSocketFbsHal(
      std::shared_ptr<BluetoothSocketOffloadLink> offloadLink,
      std::chrono::milliseconds timeQuotaToGetSocketCapabilities =
          std::chrono::seconds(10),
      std::chrono::milliseconds retryAttemptTimeout =
          std::chrono::milliseconds(2500))
      : mTimeQuotaToGetSocketCapabilities(timeQuotaToGetSocketCapabilities),
        mRetryAttemptTimeout(retryAttemptTimeout),
        mOffloadLink(offloadLink) {
    mOffloadLink->setBluetoothSocketCallback(this);
  }

  // Functions implementing IBluetoothSocket.
  ndk::ScopedAStatus registerCallback(
      const std::shared_ptr<IBluetoothSocketCallback> &callback) override;
  ndk::ScopedAStatus getSocketCapabilities(SocketCapabilities *result) override;
  ndk::ScopedAStatus opened(const SocketContext &context) override;
  ndk::ScopedAStatus closed(int64_t socketId) override;

  // Functions implementing BluetoothSocketOffloadLinkCallback.
  void onOffloadLinkDisconnected() override;
  void onOffloadLinkReconnected() override;
  void handleMessageFromOffloadStack(const void *message,
                                     size_t length) override;

  /**
   * Returns true if the offload link is available.
   */
  bool isOffloadLinkAvailable();

 protected:
  // The total timeout for getting socket capabilities.
  const std::chrono::milliseconds mTimeQuotaToGetSocketCapabilities;

  // The timeout for a single attempt to retrieve socket capabilities.
  const std::chrono::milliseconds mRetryAttemptTimeout;

 private:
  std::shared_ptr<BluetoothSocketOffloadLink> mOffloadLink;

  std::shared_ptr<IBluetoothSocketCallback> mCallback{};

  // A flag indicating if the offload link is ready for operations.
  // Outside the constructor, this boolean flag should only be written by
  // onOffloadLinkDisconnected and onOffloadLinkReconnected, the order of which
  // should be guaranteed by the BT Socket offload link's disconnection handler.
  bool mOffloadLinkAvailable GUARDED_BY(mMutex) = true;

  // A condition variable that is notified when the offload link is reconnected.
  std::condition_variable mOffloadLinkCondition;

  // A cache for the socket capabilities.
  std::optional<SocketCapabilities> mCapabilitiesCache GUARDED_BY(mMutex) =
      std::nullopt;

  // A counter that increments every time the cache is updated.
  uint32_t mCapabilitiesUpdateCount GUARDED_BY(mMutex) = 0;

  // A condition variable that is notified when the capabilities are updated.
  std::condition_variable mCapabilitiesCondVar;

  // A flag indicating if a socket capabilities request is currently in flight.
  bool mCapabilitiesRequestInFlight GUARDED_BY(mMutex) = false;

  // A mutex to guard the mCapabilitiesRequestInFlight, mCapabilitiesCache, and
  // mOffloadLinkAvailable.
  std::mutex mMutex;

  void sendOpenedCompleteMessage(int64_t socketId, Status status,
                                 std::string reason);

  void handleBtSocketOpenResponse(
      const ::chre::fbs::BtSocketOpenResponseT &response);

  void handleBtSocketClose(const ::chre::fbs::BtSocketCloseT &message);

  void handleBtSocketCapabilitiesResponse(
      const ::chre::fbs::BtSocketCapabilitiesResponseT &response);

  /**
   * Builds and sends a socket capabilities request to the offload stack.
   *
   * @return true if the message was successfully sent.
   */
  bool sendSocketCapabilitiesRequest();

  /**
   * Waits for the offload link to become available or until the deadline is
   * reached.
   *
   * @param lock The unique_lock protecting mMutex.
   * @param deadline The time point when the wait should time out.
   * @return true if the offload link is available, false if the deadline was
   *         reached.
   */
  bool waitForOffloadLink(
      std::unique_lock<std::mutex> &lock,
      std::chrono::time_point<std::chrono::steady_clock> deadline)
      REQUIRES(mMutex);

  /**
   * Waits for a concurrent in-flight request to complete or until the deadline
   * is reached.
   *
   * @param lock The unique_lock protecting mMutex.
   * @param deadline The time point when the wait should time out.
   * @param initialUpdateCount The value of mCapabilitiesUpdateCount before the
   *        request was initiated.
   * @return true if the capabilities were updated, false otherwise.
   */
  bool waitForInFlightRequest(
      std::unique_lock<std::mutex> &lock,
      std::chrono::time_point<std::chrono::steady_clock> deadline,
      uint32_t initialUpdateCount) REQUIRES(mMutex);

  /**
   * Sends a capabilities request and waits for a response or timeout.
   *
   * @param deadline The absolute deadline for the entire operation.
   * @param initialUpdateCount The value of mCapabilitiesUpdateCount before the
   *        request was initiated.
   * @return true if the capabilities were updated during this attempt, false
   *         otherwise.
   */
  bool sendRequestAndWait(
      std::chrono::time_point<std::chrono::steady_clock> deadline,
      uint32_t initialUpdateCount);

  /**
   * Returns the cached capabilities if available, or a timeout error otherwise.
   *
   * @param result The output parameter to store the capabilities.
   * @return ScopedAStatus::ok() if cached value was used, or a service error.
   */
  ndk::ScopedAStatus getCachedCapabilitiesOrError(SocketCapabilities *result);
};

}  // namespace aidl::android::hardware::bluetooth::socket::impl
