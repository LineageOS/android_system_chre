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

#ifdef CHRE_BLE_SOCKET_SUPPORT_ENABLED

#include "chre/platform/platform_bt_socket.h"
#include "chre/target_platform/platform_bt_socket_base.h"

#include "chre/core/event_loop_manager.h"
#include "chre/platform/log.h"
#include "chre/platform/shared/memory.h"
#include "chre/platform/shared/pal_system_api.h"
#include "chre/platform/shared/platform_pal.h"
#include "chre/util/macros.h"
#include "chre/util/unique_ptr.h"
#include "chre_api/chre/ble.h"

namespace chre {

PlatformBtSocketBase::PlatformBtSocketBase(
    const BleL2capCocSocketData &socketData,
    PlatformBtSocketResources &platformBtSocketResources)
    : mId(socketData.socketId),
      mSocketType(SocketType::L2CAP_LE_COC),
      mSocketData(socketData) {
  if (socketData.rxConfig.mps == 0) {
    LOGE("[plt_bt_skt] rx mps cannot be 0");
    return;
  }

  conn_ble_l2cap_coc_socket_data socket_data = {
      .socket_id = socketData.socketId,
      .connection_handle = socketData.connectionHandle,
      .rx_config =
          {
              .cid = socketData.rxConfig.cid,
              .mtu = socketData.rxConfig.mtu,
              .mps = socketData.rxConfig.mps,
              .credits = socketData.rxConfig.credits,
          },
      .tx_config =
          {
              .cid = socketData.txConfig.cid,
              .mtu = socketData.txConfig.mtu,
              .mps = socketData.txConfig.mps,
              .credits = socketData.txConfig.credits,
          },
  };

  mCallbacks.context = this;
  mCallbacks.on_rx_socket_packet_received = OnRxSocketPacketReceived;
  mCallbacks.on_l2cap_socket_event_received = OnL2capSocketEventReceived;

  if (conn_ble_open_socket(&socket_data, &mCallbacks)) {
    LOGE("[plt_bt_skt] open socket %" PRIu64 " failed", mId);
    return;
  }
  mIsInitialized = true;
  LOGI("[plt_bt_skt] open socket %" PRIu64 " done", mId);
}

PlatformBtSocketBase::~PlatformBtSocketBase() {
  if (mIsInitialized) {
    if (conn_ble_close_socket(mSocketData.connectionHandle,
        mSocketData.txConfig.cid)) {
      LOGE("[plt_bt_skt] close socket %" PRIu64 " failed", mId);
    }
    mIsInitialized = false;
    LOGI("[plt_bt_skt] close socket %" PRIu64 " done", mId);
  }
}

PlatformBtSocket::~PlatformBtSocket() {}

void PlatformBtSocketBase::OnRxSocketPacketReceived(void *context,
    uint64_t socketId, const uint8_t *data, uint16_t length) {
  auto *self = static_cast<PlatformBtSocket *>(context);
  self->handleRxSocketPacket(socketId, data, length);
}

void PlatformBtSocketBase::handleRxSocketPacket(
    uint64_t socketId, const uint8_t *data, uint16_t length) {
  LOGI("[plt_bt_skt] received rx packet");
  BleSocketManager::handlePlatformSocketPacket(
      mId, data, length);
}

void PlatformBtSocketBase::OnL2capSocketEventReceived(void *context,
    uint64_t socketId, uint16_t event) {
  auto *self = static_cast<PlatformBtSocket *>(context);
  self->handleL2capSocketEvent(socketId, event);
}

void PlatformBtSocketBase::handleL2capSocketEvent(uint64_t socketId,
    uint16_t event) {
  SocketEvent platformEvent;
  switch (event) {
    case CONN_BLE_TX_SEND_AVAILABLE:
      platformEvent = SocketEvent::SEND_AVAILABLE;
      break;
    case CONN_BLE_RX_INVALID:
      LOGE("[plt_bt_skt] socket rx packet invalid, %" PRIu64
          " requesting closure", socketId);
      platformEvent = SocketEvent::SOCKET_CLOSURE_REQUEST;
      break;
    case CONN_BLE_RX_OUT_OF_MEMORY:
      LOGE("[plt_bt_skt] oom to receive rx packet, %" PRIu64
          " requesting closure", socketId);
      platformEvent = SocketEvent::SOCKET_CLOSURE_REQUEST;
      break;
    default:
      // Do not process event in CHRE
      LOGE("[plt_bt_skt] received unexpected socket event %" PRIu16, event);
      return;
  }

  BleSocketManager::handlePlatformSocketEvent(mId, platformEvent);
}

void PlatformBtSocket::freeReceivedSocketPacket() {
  conn_ble_free_received_socket_packet(mSocketData.connectionHandle,
      mSocketData.rxConfig.cid);
}

uint64_t PlatformBtSocket::getId() {
  return mId;
}

bool PlatformBtSocket::isInitialized() {
  return mIsInitialized;
}

int32_t PlatformBtSocket::sendSocketPacket(
    const void *data, uint16_t length,
    chreBleSocketPacketFreeFunction *freeCallback) {
  int32_t ret = CHRE_BLE_SOCKET_SEND_STATUS_FAILURE;

  ret = conn_ble_send_socket_packet(mSocketData.connectionHandle,
      mSocketData.txConfig.cid, data, length);

  if (ret == CONN_BLE_STATUS_SUCCESS) {
    ret = CHRE_BLE_SOCKET_SEND_STATUS_SUCCESS;
  } else if (ret == CONN_BLE_STATUS_QUEUE_FULL) {
    ret = CHRE_BLE_SOCKET_SEND_STATUS_QUEUE_FULL;
  } else {
    ret = CHRE_BLE_SOCKET_SEND_STATUS_FAILURE;
  }

  if (freeCallback != nullptr &&
      ret != CHRE_BLE_SOCKET_SEND_STATUS_QUEUE_FULL) {
    /* freeCallback WILL NOT be invoked if the return status is QUEUE FULL */
    BleSocketManager::freeSocketPacket(mAppId, const_cast<void *>(data),
                                       length, freeCallback);
  }
  return ret;
}

}  // namespace chre

#endif  // CHRE_BLE_SOCKET_SUPPORT_ENABLED
