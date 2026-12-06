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

#include <cinttypes>
#include <cstdint>

#include "chre/core/ble_l2cap_coc_socket_data.h"
#include "chre/pal/ble.h"
#include "chre/platform/mutex.h"
#include "chre/platform/platform_bt_socket_resources.h"
#include "chre/platform/platform_bt_socket_types.h"
#include "chre/platform/shared/platform_pal.h"
#include "chre/util/array_queue.h"
#include "chre/util/unique_ptr.h"
#include "conn_bt.h"

namespace chre {

/**
 * AOC-specific implementation of a BT socket.
 */
class PlatformBtSocketBase : public PlatformPal {
 public:
  PlatformBtSocketBase(const BleL2capCocSocketData &socketData,
                       PlatformBtSocketResources &platformBtSocketResources);
  virtual ~PlatformBtSocketBase();

  /**
   * Callback to be invoked on Rx SDUs.
   */
  void handleRxSocketPacket(uint64_t socketId, const uint8_t *data,
    uint16_t length);
  void handleL2capSocketEvent(uint64_t socketId, uint16_t event);

 protected:
  uint64_t mId;
  SocketType mSocketType;
  bool mIsInitialized = false;
  BleL2capCocSocketData mSocketData;
  conn_ble_socket_callbacks mCallbacks;

  static void OnRxSocketPacketReceived(void *context, uint64_t socketId,
  const uint8_t *data, uint16_t length);
  static void OnL2capSocketEventReceived(void *context, uint64_t socketId,
  uint16_t event);
};

}  // namespace chre
