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

#include "test_base.h"

#include <array>
#include <vector>

#include "test_util.h"

#include "chre/core/ble_l2cap_coc_socket_data.h"
#include "chre/core/ble_socket_manager.h"
#include "chre/core/bt_socket_data.h"
#include "chre/core/event_loop_manager.h"
#include "chre/platform/linux/pal_ble.h"
#include "chre/util/macros.h"
#include "chre_api/chre.h"
#include "pw_bluetooth/emboss_util.h"
#include "pw_bluetooth/hci_common.emb.h"
#include "pw_bluetooth/hci_events.emb.h"
#include "pw_bluetooth/hci_h4.emb.h"
#include "pw_bluetooth/l2cap_frames.emb.h"
#include "pw_span/span.h"
#include "pw_status/status.h"
#include "pw_status/try.h"

namespace chre {

using ::testing::_;

namespace pbe = pw::bluetooth::emboss;

namespace {

CREATE_CHRE_TEST_EVENT(NO_OP_EVENT, 0);
CREATE_CHRE_TEST_EVENT(SOCKET_SEND, 1);
CREATE_CHRE_TEST_EVENT(SOCKET_SEND_FREE_CALLBACK, 2);
CREATE_CHRE_TEST_EVENT(SOCKET_RETRY_SEND, 3);

struct SocketSendData {
  void *data;
  uint16_t length;
  chreBleSocketPacketFreeFunction *freeCallback;
};

// Populate event header and return writer of the template parameter type.
template <typename EmbossT>
pw::Result<EmbossT> buildEvent(pw::bluetooth::proxy::H4PacketWithHci &h4Packet,
                               pbe::EventCode event_code) {
  size_t parameter_total_size =
      h4Packet.GetHciSpan().size() - pbe::EventHeader::IntrinsicSizeInBytes();
  h4Packet.SetH4Type(pbe::H4PacketType::EVENT);

  PW_TRY_ASSIGN(EmbossT view, pw::bluetooth::MakeEmbossWriter<EmbossT>(
                                  h4Packet.GetHciSpan()));

  view.header().event_code().Write(event_code);
  view.header().parameter_total_size().Write(parameter_total_size);

  return view;
}

// Populate command response event header and return writer of the template
// parameter type.
template <typename EmbossT>
pw::Result<EmbossT> buildCommandResponseSuccessEvent(
    pw::bluetooth::proxy::H4PacketWithHci &h4Packet,
    pbe::EventCode event_code) {
  PW_TRY_ASSIGN(EmbossT view, buildEvent<EmbossT>(h4Packet, event_code));

  view.status().Write(pbe::StatusCode::SUCCESS);

  return view;
}

template <typename TestBase>
class BleSocketTest : public TestBase {
 public:
  void SetUp() override {
    TestBase::SetUp();
    resetSocketVariables();

    this->sendLeConnectionCompleteSubevent(this->mSocketData.connectionHandle);
    this->sendConnectionCompleteEvent(this->mRfcommSocketData.connectionHandle);
  }

  // Send an LE connection complete event to the ProxyHost indicating the
  // provided handle has connected.
  pw::Status sendLeConnectionCompleteSubevent(uint16_t handle) {
    std::array<uint8_t,
               pbe::LEConnectionCompleteSubevent::IntrinsicSizeInBytes()>
        hciArray{};
    pw::bluetooth::proxy::H4PacketWithHci h4Packet{pbe::H4PacketType::EVENT,
                                                   hciArray};
    PW_TRY_ASSIGN(
        pbe::LEConnectionCompleteSubeventWriter view,
        pw::bluetooth::MakeEmbossWriter<
            pbe::LEConnectionCompleteSubeventWriter>(h4Packet.GetHciSpan()));
    view.le_meta_event().header().event_code().Write(
        pbe::EventCode::LE_META_EVENT);
    view.le_meta_event().subevent_code_enum().Write(
        pbe::LeSubEventCode::CONNECTION_COMPLETE);
    view.status().Write(pbe::StatusCode::SUCCESS);
    view.connection_handle().Write(handle);
    view.connection_interval().Write(0x0006);
    view.supervision_timeout().Write(0x000A);

    EXPECT_TRUE(view.Ok());

    this->mProxyHost.value().HandleH4HciFromController(
        {h4Packet.GetH4Type(), h4Packet.GetHciSpan()});

    return pw::OkStatus();
  }

  // Send a connection complete event to the ProxyHost indicating the
  // provided handle has connected.
  pw::Status sendConnectionCompleteEvent(uint16_t handle) {
    std::array<uint8_t, pbe::ConnectionCompleteEvent::IntrinsicSizeInBytes()>
        hciArray{};
    pw::bluetooth::proxy::H4PacketWithHci h4Packet{pbe::H4PacketType::EVENT,
                                                   hciArray};
    PW_TRY_ASSIGN(pbe::ConnectionCompleteEventWriter view,
                  buildEvent<pbe::ConnectionCompleteEventWriter>(
                      h4Packet, pbe::EventCode::CONNECTION_COMPLETE));
    view.status().Write(pbe::StatusCode::SUCCESS);
    view.connection_handle().Write(handle);
    view.link_type().Write(pbe::LinkType::ACL);

    EXPECT_TRUE(view.Ok());

    this->mProxyHost.value().HandleH4HciFromController(
        {h4Packet.GetH4Type(), h4Packet.GetHciSpan()});

    return pw::OkStatus();
  }

  // Send an LE_Read_Buffer_Size (V2) CommandComplete event to the ProxyHost
  // so it can request the reservation of a number of LE ACL send credits.
  pw::Status sendLeReadBufferResponseFromController(uint8_t numLeAclPackets) {
    using pbe::EventCode;
    using pbe::LEReadBufferSizeV2CommandCompleteEventWriter;

    std::array<uint8_t,
               LEReadBufferSizeV2CommandCompleteEventWriter::SizeInBytes()>
        hciArray{};
    hciArray.fill(0);
    pw::bluetooth::proxy::H4PacketWithHci h4Packet{pbe::H4PacketType::EVENT,
                                                   hciArray};

    PW_TRY_ASSIGN(LEReadBufferSizeV2CommandCompleteEventWriter view,
                  buildCommandResponseSuccessEvent<
                      LEReadBufferSizeV2CommandCompleteEventWriter>(
                      h4Packet, EventCode::COMMAND_COMPLETE));

    view.command_complete().command_opcode().Write(
        pbe::OpCode::LE_READ_BUFFER_SIZE_V2);
    view.total_num_le_acl_data_packets().Write(numLeAclPackets);
    view.le_acl_data_packet_length().Write(251);

    EXPECT_TRUE(view.Ok());

    this->mProxyHost.value().HandleH4HciFromController(
        {h4Packet.GetH4Type(), h4Packet.GetHciSpan()});
    return pw::OkStatus();
  }

  // Send a Read_Buffer_Size CommandComplete event to the ProxyHost so it can
  // request the reservation of a number of ACL send credits.
  pw::Status sendReadBufferResponseFromController(uint8_t numAclPackets) {
    using pbe::EventCode;
    using pbe::ReadBufferSizeCommandCompleteEventWriter;

    std::array<uint8_t, ReadBufferSizeCommandCompleteEventWriter::SizeInBytes()>
        hciArray{};
    hciArray.fill(0);
    pw::bluetooth::proxy::H4PacketWithHci h4Packet{pbe::H4PacketType::EVENT,
                                                   hciArray};
    PW_TRY_ASSIGN(ReadBufferSizeCommandCompleteEventWriter view,
                  buildCommandResponseSuccessEvent<
                      ReadBufferSizeCommandCompleteEventWriter>(
                      h4Packet, EventCode::COMMAND_COMPLETE));

    view.command_complete().command_opcode().Write(
        pbe::OpCode::READ_BUFFER_SIZE);
    view.total_num_acl_data_packets().Write(numAclPackets);
    view.total_num_synchronous_data_packets().Write(0);
    view.acl_data_packet_length().Write(1021);
    view.synchronous_data_packet_length().Write(255);

    EXPECT_TRUE(view.Ok());

    this->mProxyHost.value().HandleH4HciFromController(
        {h4Packet.GetH4Type(), h4Packet.GetHciSpan()});
    return pw::OkStatus();
  }

  // Send a Number_of_Completed_Packets event to ProxyHost so it will allow
  // sending more ACL packets
  pw::Status sendNumberOfCompletedPackets(uint16_t connectionHandle,
                                          uint16_t numCompletedPackets) {
    const uint16_t kNumConnections = 1;

    const size_t kH4PacketSize =
        pbe::NumberOfCompletedPacketsEvent::MinSizeInBytes() +
        kNumConnections *
            pbe::NumberOfCompletedPacketsEventData::IntrinsicSizeInBytes();
    std::array<uint8_t, kH4PacketSize> hciArray;
    hciArray.fill(0);
    pw::bluetooth::proxy::H4PacketWithHci h4Packet{pbe::H4PacketType::EVENT,
                                                   hciArray};

    PW_TRY_ASSIGN(pbe::NumberOfCompletedPacketsEventWriter view,
                  buildEvent<pbe::NumberOfCompletedPacketsEventWriter>(
                      h4Packet, pbe::EventCode::NUMBER_OF_COMPLETED_PACKETS));

    view.num_handles().Write(kNumConnections);
    view.nocp_data()[0].connection_handle().Write(connectionHandle);
    view.nocp_data()[0].num_completed_packets().Write(numCompletedPackets);

    EXPECT_TRUE(view.Ok());

    this->mProxyHost.value().HandleH4HciFromController(
        {h4Packet.GetH4Type(), h4Packet.GetHciSpan()});
    return pw::OkStatus();
  }

 protected:
  // Size of sdu_length field in first K-frames.
  static constexpr uint8_t kSduLengthFieldSize = 2;

  static constexpr uint8_t kFirstKFrameOverAclMinSize =
      pbe::AclDataFrameHeader::IntrinsicSizeInBytes() +
      pbe::FirstKFrame::MinSizeInBytes();

  static constexpr uint8_t kRxMps = 200;

  BleL2capCocSocketData mSocketData = {
      .socketId = 1,
      .endpointId = kDefaultTestNanoappId,
      .connectionHandle = 2,
      .rxConfig =
          L2capCocConfig{.cid = 3, .mtu = 400, .mps = kRxMps, .credits = 0},
      .txConfig =
          L2capCocConfig{.cid = 4, .mtu = 400, .mps = 200, .credits = 2}};

  BtRfcommChannelSocketData mRfcommSocketData = {
      .socketId = 1,
      .endpointId = kDefaultTestNanoappId,
      .connectionHandle = 1,
      .dlci = 3,
      .muxInitiator = 1,
      .rxConfig =
          RfcommChannelConfig{
              .cid = 3, .mtu = 400, .maxFrameSize = 127, .credits = 0},
      .txConfig = RfcommChannelConfig{
          .cid = 4, .mtu = 400, .maxFrameSize = 127, .credits = 2}};

  chreError mExpectedSocketConnectionError = CHRE_ERROR_NONE;

  uint8_t mDefaultMessage[6] = {0x1, 0x2, 0x3, 0x4, 0x5, 0x6};
  SocketSendData mDefaultSocketData = {.data = mDefaultMessage,
                                       .length = sizeof(mDefaultMessage),
                                       .freeCallback = nullptr};
};

class BleSocketTestNanoapp : public TestNanoapp {
 public:
  BleSocketTestNanoapp()
      : TestNanoapp(TestNanoappInfo{.perms = CHRE_PERMS_BLE}) {}

  bool start() override {
    chreUserSettingConfigureEvents(CHRE_USER_SETTING_BLE_AVAILABLE,
                                   true /* enable */);
    return true;
  }

  void end() override {
    chreUserSettingConfigureEvents(CHRE_USER_SETTING_BLE_AVAILABLE,
                                   false /* enable */);
  }

  void handleEvent(uint32_t, uint16_t eventType,
                   const void *eventData) override {
    switch (eventType) {
      case CHRE_EVENT_BLE_SOCKET_CONNECTION: {
        auto *event =
            static_cast<const struct chreBleSocketConnectionEvent *>(eventData);
        TestEventQueueSingleton::get()->pushEvent(
            CHRE_EVENT_BLE_SOCKET_CONNECTION, event->socketId);
        mSocketId = event->socketId;
        if (mShouldAccept) {
          LOGD("Accepted the socket connection request");
          chreBleSocketAccept(event->socketId);
        } else {
          LOGD("Rejected the socket connection request");
        }
        break;
      }

      case CHRE_EVENT_BLE_SOCKET_DISCONNECTION: {
        TestEventQueueSingleton::get()->pushEvent(
            CHRE_EVENT_BLE_SOCKET_DISCONNECTION);
        break;
      }

      case CHRE_EVENT_BLE_SOCKET_PACKET: {
        auto *event = static_cast<const chreBleSocketPacketEvent *>(eventData);
        mReceiveData.assign(event->data, event->data + event->length);
        TestEventQueueSingleton::get()->pushEvent(CHRE_EVENT_BLE_SOCKET_PACKET,
                                                  &mReceiveData);
        break;
      }

      case CHRE_EVENT_BLE_SOCKET_SEND_AVAILABLE: {
        TestEventQueueSingleton::get()->pushEvent(
            CHRE_EVENT_BLE_SOCKET_SEND_AVAILABLE);
        size_t retriedDataLen = 6;
        void *sendBuffer = chreHeapAlloc(retriedDataLen);
        CHRE_ASSERT(sendBuffer != nullptr);
        int32_t status = chreBleSocketSend(
            mSocketId, sendBuffer, retriedDataLen, [](void *data, uint16_t) {
              chreHeapFree(data);
              TestEventQueueSingleton::get()->pushEvent(
                  SOCKET_SEND_FREE_CALLBACK);
            });
        TestEventQueueSingleton::get()->pushEvent(SOCKET_RETRY_SEND, status);

        break;
      }

      case CHRE_EVENT_TEST_EVENT: {
        auto *event = static_cast<const TestEvent *>(eventData);
        switch (event->type) {
          case NO_OP_EVENT: {
            TestEventQueueSingleton::get()->pushEvent(NO_OP_EVENT);
            break;
          }

          case SOCKET_SEND: {
            auto data = static_cast<SocketSendData *>(event->data);
            void *sendBuffer = chreHeapAlloc(data->length);
            CHRE_ASSERT(sendBuffer != nullptr);
            memcpy(sendBuffer, data->data, data->length);

            int32_t status = chreBleSocketSend(
                mSocketId, sendBuffer, data->length, [](void *data, uint16_t) {
                  LOGW("In free Callback!!");
                  chreHeapFree(data);
                  TestEventQueueSingleton::get()->pushEvent(
                      SOCKET_SEND_FREE_CALLBACK);
                });
            TestEventQueueSingleton::get()->pushEvent(SOCKET_SEND, status);
            break;
          }
        }
        break;
      }
    }
  }

  void setShouldAccept(bool shouldAccept) {
    mShouldAccept = shouldAccept;
  }

  void setSocketId(uint64_t socketId) {
    mSocketId = socketId;
  }

 protected:
  uint64_t mSocketId = 0;
  bool mShouldAccept = true;
  std::vector<uint8_t> mReceiveData;
};

}  // namespace

// TODO(b/430128660): Add test for the multi-thread foreground case.
using TestTypes = ::testing::Types<SingleThreadTestBase, MultiThreadTestBase>;
class NameGenerator {
 public:
  template <typename T>
  static std::string GetName(int) {
    if constexpr (std::is_same_v<T, SingleThreadTestBase>)
      return "SingleThread";
    if constexpr (std::is_same_v<T, MultiThreadTestBase>) return "MultiThread";
  }
};
TYPED_TEST_SUITE(BleSocketTest, TestTypes, NameGenerator);

TYPED_TEST(BleSocketTest, BleSocketCapabilitesTest) {
  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketCapabilitiesRequestByHost();
  BtSocketCapabilities capabilities = getSocketCapabilities();
  EXPECT_EQ(capabilities.leCocNumberOfSupportedSockets,
            BleSocketManager::kMaxNumLeCocSockets);
  EXPECT_EQ(capabilities.leCocMtu, 2048);
  EXPECT_EQ(capabilities.rfcommNumberOfSupportedSockets,
            BleSocketManager::kMaxNumRfcommSockets);
  EXPECT_EQ(capabilities.rfcommMaxFrameSize, 1024);
}

TYPED_TEST(BleSocketTest, BleSocketAcceptConnectionTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendLeReadBufferResponseFromController(1);
  // Expect the L2capCoc to send the L2capFlowControlCreditInd after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  // Now we send a NO_OP_EVENT as a barrier.
  // Once NO_OP_EVENT is received it is guaranteed that the socket open response
  // in the queue prior to it has been processed so we now can check the result.
  sendEventToNanoapp(appId, NO_OP_EVENT);
  this->waitForEvent(NO_OP_EVENT);

  EXPECT_TRUE(getSocketOpenSuccess());
}

TYPED_TEST(BleSocketTest, BleSocketNanoappNotFoundTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendLeReadBufferResponseFromController(1);
  // Expect the L2capCoc to send the L2capFlowControlCreditInd after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  constexpr uint64_t kInvalidEndpointId = 1;
  this->mSocketData.endpointId = kInvalidEndpointId;
  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mSocketData);

  // This ensures that the socket open response has been sent.
  sendEventToNanoapp(appId, NO_OP_EVENT);
  this->waitForEvent(NO_OP_EVENT);

  EXPECT_FALSE(getSocketOpenSuccess());
  EXPECT_STREQ(getSocketOpenFailureReason(), "failed to find nanoapp");
}

TYPED_TEST(BleSocketTest, BleSocketDoNotAcceptConnectionTest) {
  auto app = MakeUnique<BleSocketTestNanoapp>();
  app->setShouldAccept(false);
  uint64_t appId = this->loadNanoapp(std::move(app));

  this->sendLeReadBufferResponseFromController(1);
  // Expect the L2capCoc to send the L2capFlowControlCreditInd after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  // Now we send a NO_OP_EVENT as a barrier.
  // Once NO_OP_EVENT is received it is guaranteed that the socket open response
  // in the queue prior to it has been processed so we now can check the result.
  sendEventToNanoapp(appId, NO_OP_EVENT);
  this->waitForEvent(NO_OP_EVENT);

  EXPECT_FALSE(getSocketOpenSuccess());
  EXPECT_STREQ(getSocketOpenFailureReason(), "nanoapp did not accept socket");
}

TYPED_TEST(BleSocketTest, BleSocketBasicSendTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendLeReadBufferResponseFromController(2);
  // Expect the L2capCoc to send the L2capFlowControlCreditInd after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  // Expect chreBleSocketSend to result in sending a packet to the BT Controller
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  sendEventToNanoapp(appId, SOCKET_SEND, this->mDefaultSocketData);
  int32_t status = 0;
  this->waitForEvent(SOCKET_SEND, &status);
  EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_SUCCESS);
  this->waitForEvent(SOCKET_SEND_FREE_CALLBACK);
}

TYPED_TEST(BleSocketTest, BleSocketSendNoSocketFoundTest) {
  auto app = MakeUnique<BleSocketTestNanoapp>();
  app->setSocketId(1);
  uint64_t appId = this->loadNanoapp(std::move(app));

  sendEventToNanoapp(appId, SOCKET_SEND, this->mDefaultSocketData);
  int32_t status = 0;
  this->waitForEvent(SOCKET_SEND, &status);
  EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_FAILURE);

  this->waitForEvent(SOCKET_SEND_FREE_CALLBACK);
}

TYPED_TEST(BleSocketTest, BleSocketSendQueueFullTest) {
  auto app = MakeUnique<BleSocketTestNanoapp>();
  uint64_t appId = this->loadNanoapp(std::move(app));

  this->sendLeReadBufferResponseFromController(1);
  // Expect the L2capCoc to send the L2capFlowControlCreditInd after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  int32_t status = 0;

  // TODO(b/430672746): 5 is the hard coded queue size of an L2CAP channel.
  // Revisit this number when https://pwbug.dev/349700888 has been addressed.
  for (size_t i = 0; i < 5; i++) {
    sendEventToNanoapp(appId, SOCKET_SEND, this->mDefaultSocketData);
    this->waitForEvent(SOCKET_SEND, &status);
    EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_SUCCESS);
  }
  // The 6th socket send request should result in the queue full status
  sendEventToNanoapp(appId, SOCKET_SEND, this->mDefaultSocketData);
  this->waitForEvent(SOCKET_SEND, &status);
  EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_QUEUE_FULL);

  // Send an NOCP event to the ProxyHost to restore its ACL credit. This results
  // in the L2capCoc sending the first queued packet to the BT Controller.
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);
  this->sendNumberOfCompletedPackets(this->mSocketData.connectionHandle,
                                     /* numCompletedPackets= */ 1);

  // First packet in queue is sent and its freeCallback is invoked.
  this->waitForEvent(SOCKET_SEND_FREE_CALLBACK);
  // Callback notifying CHRE that second callback is available
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_SEND_AVAILABLE);
  // Nanoapp successfully re-sends packet
  this->waitForEvent(SOCKET_RETRY_SEND, &status);
  EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_SUCCESS);
}

TYPED_TEST(BleSocketTest, BleSocketBasicReceiveTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());
  UNUSED_VAR(appId);

  this->sendLeReadBufferResponseFromController(1);
  // Expect the L2capCoc to send the L2capFlowControlCreditInd after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  std::array<uint8_t, 3> expectedPayload = {0xAB, 0xCD, 0xEF};

  std::array<uint8_t, BleSocketTest<TypeParam>::kFirstKFrameOverAclMinSize +
                          expectedPayload.size()>
      hciArray;
  hciArray.fill(0);
  pw::bluetooth::proxy::H4PacketWithHci h4Packet{pbe::H4PacketType::ACL_DATA,
                                                 hciArray};

  pw::Result<pbe::AclDataFrameWriter> acl =
      pw::bluetooth::MakeEmbossWriter<pbe::AclDataFrameWriter>(hciArray);
  acl->header().handle().Write(this->mSocketData.connectionHandle);
  acl->data_total_length().Write(pbe::FirstKFrame::MinSizeInBytes() +
                                 expectedPayload.size());

  pbe::FirstKFrameWriter kframe = pbe::MakeFirstKFrameView(
      acl->payload().BackingStorage().data(), acl->data_total_length().Read());
  kframe.pdu_length().Write(BleSocketTest<TypeParam>::kSduLengthFieldSize +
                            expectedPayload.size());
  kframe.channel_id().Write(this->mSocketData.rxConfig.cid);
  kframe.sdu_length().Write(expectedPayload.size());
  std::copy(
      expectedPayload.begin(), expectedPayload.end(),
      hciArray.begin() + BleSocketTest<TypeParam>::kFirstKFrameOverAclMinSize);

  this->mProxyHost->HandleH4HciFromController(std::move(h4Packet));

  std::vector<uint8_t> *receiveData;
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_PACKET, &receiveData);
  EXPECT_TRUE(std::equal(receiveData->begin(), receiveData->end(),
                         expectedPayload.begin(), expectedPayload.end()));
}

TYPED_TEST(BleSocketTest, BleSocketInvalidRxTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendLeReadBufferResponseFromController(1);
  // Expect the L2capCoc to send the L2capFlowControlCreditInd after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  // Specify PDU length larger than Rx config to trigger kRxInvalid event
  constexpr uint8_t kInvalidPduSize = BleSocketTest<TypeParam>::kRxMps + 1;

  std::array<uint8_t, BleSocketTest<TypeParam>::kFirstKFrameOverAclMinSize +
                          kInvalidPduSize>
      hciArray;
  hciArray.fill(0);
  pw::bluetooth::proxy::H4PacketWithHci h4Packet{pbe::H4PacketType::ACL_DATA,
                                                 hciArray};

  pw::Result<pbe::AclDataFrameWriter> acl =
      pw::bluetooth::MakeEmbossWriter<pbe::AclDataFrameWriter>(hciArray);
  acl->header().handle().Write(this->mSocketData.connectionHandle);
  acl->data_total_length().Write(pbe::FirstKFrame::MinSizeInBytes() +
                                 kInvalidPduSize);

  pbe::FirstKFrameWriter kframe = pbe::MakeFirstKFrameView(
      acl->payload().BackingStorage().data(), acl->data_total_length().Read());
  kframe.pdu_length().Write(BleSocketTest<TypeParam>::kSduLengthFieldSize +
                            kInvalidPduSize);
  kframe.channel_id().Write(this->mSocketData.rxConfig.cid);
  kframe.sdu_length().Write(kInvalidPduSize);

  this->mProxyHost->HandleH4HciFromController(std::move(h4Packet));

  sendEventToNanoapp(appId, SOCKET_SEND, this->mDefaultSocketData);
  int32_t status = 0;
  this->waitForEvent(SOCKET_SEND, &status);
  // Failure due to ProxyHost stopping channel
  EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_FAILURE);
  // Free callback is invoked asynchronously because MultiBuf has been created
  this->waitForEvent(SOCKET_SEND_FREE_CALLBACK);
  // CHRE notifies Host for this type of failure
  EXPECT_EQ(getSocketClosureCount(), 1);
}

TYPED_TEST(BleSocketTest, BleSocketBtResetTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendLeReadBufferResponseFromController(1);
  // Expect the L2capCoc to send the L2capFlowControlCreditInd after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  this->mProxyHost->Reset();
  sendEventToNanoapp(appId, SOCKET_SEND, this->mDefaultSocketData);
  int32_t status = 0;
  this->waitForEvent(SOCKET_SEND, &status);
  // Failure due to ProxyHost stopping channel
  EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_FAILURE);
  // Free callback is invoked asynchronously because MultiBuf has been created
  this->waitForEvent(SOCKET_SEND_FREE_CALLBACK);
  // Host not notified for this type of failure because it is notified by the
  // Android Bluetooth Stack
  EXPECT_EQ(getSocketClosureCount(), 0);
}

TYPED_TEST(BleSocketTest, BleSocketClosedAfterUnloadTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendLeReadBufferResponseFromController(1);
  // Expect the L2capCoc to send the L2capFlowControlCreditInd after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  this->unloadNanoapp(appId);
  EXPECT_EQ(getSocketClosureCount(), 1);
}

TYPED_TEST(BleSocketTest, BleSocketClosedAfterHostMessageTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());
  UNUSED_VAR(appId);

  this->sendLeReadBufferResponseFromController(1);
  // Expect the L2capCoc to send the L2capFlowControlCreditInd after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketClosedByHost(this->mSocketData.socketId);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_DISCONNECTION);
  // Host not notified because it triggered the closure
  EXPECT_EQ(getSocketClosureCount(), 0);
}

TYPED_TEST(BleSocketTest, RfcommSocketAcceptConnectionTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendReadBufferResponseFromController(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mRfcommSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  // Now we send a NO_OP_EVENT as a barrier.
  // Once NO_OP_EVENT is received it is guaranteed that the socket open response
  // in the queue prior to it has been processed so we now can check the result.
  sendEventToNanoapp(appId, NO_OP_EVENT);
  this->waitForEvent(NO_OP_EVENT);

  EXPECT_TRUE(getSocketOpenSuccess());
}

TYPED_TEST(BleSocketTest, RfcommSocketNanoappNotFoundTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendReadBufferResponseFromController(1);

  constexpr uint64_t kInvalidEndpointId = 1;
  this->mRfcommSocketData.endpointId = kInvalidEndpointId;
  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mRfcommSocketData);

  // This ensures that the socket open response has been sent.
  sendEventToNanoapp(appId, NO_OP_EVENT);
  this->waitForEvent(NO_OP_EVENT);

  EXPECT_FALSE(getSocketOpenSuccess());
  EXPECT_STREQ(getSocketOpenFailureReason(), "failed to find nanoapp");
}

TYPED_TEST(BleSocketTest, RfcommSocketDoNotAcceptConnectionTest) {
  auto app = MakeUnique<BleSocketTestNanoapp>();
  app->setShouldAccept(false);
  uint64_t appId = this->loadNanoapp(std::move(app));

  this->sendReadBufferResponseFromController(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mRfcommSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  // Now we send a NO_OP_EVENT as a barrier.
  // Once NO_OP_EVENT is received it is guaranteed that the socket open response
  // in the queue prior to it has been processed so we now can check the result.
  sendEventToNanoapp(appId, NO_OP_EVENT);
  this->waitForEvent(NO_OP_EVENT);

  EXPECT_FALSE(getSocketOpenSuccess());
  EXPECT_STREQ(getSocketOpenFailureReason(), "nanoapp did not accept socket");
}

TYPED_TEST(BleSocketTest, RfcommSocketBasicSendTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendReadBufferResponseFromController(1);
  // Expect the RfcommChannel to send the UIH frame with credits after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mRfcommSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  // Send an NOCP event to the ProxyHost to restore its ACL credit. This results
  // in the RFCOMM channel sending the first queued packet to the BT Controller.
  this->sendNumberOfCompletedPackets(this->mRfcommSocketData.connectionHandle,
                                     /* numCompletedPackets= */ 1);

  // Expect chreBleSocketSend to result in sending a packet to the BT Controller
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  SocketSendData data = {
      .data = this->mDefaultMessage,
      .length = 6,
      .freeCallback = [](void *, uint16_t) {
        TestEventQueueSingleton::get()->pushEvent(SOCKET_SEND_FREE_CALLBACK);
      }};
  sendEventToNanoapp(appId, SOCKET_SEND, data);
  int32_t status = 0;
  this->waitForEvent(SOCKET_SEND, &status);
  EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_SUCCESS);
  // Even though the multibuf is destroyed immediately in this case, the free
  // callback is handled on the event loop thread and will occur after the
  // SOCKET_SEND event
  this->waitForEvent(SOCKET_SEND_FREE_CALLBACK);
}

TYPED_TEST(BleSocketTest, RfcommSocketSendQueueFullTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendReadBufferResponseFromController(1);
  // Expect the RfcommChannel to send the UIH frame with credits after the socket
  // is opened
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mRfcommSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  // Send an NOCP event to the ProxyHost to restore its ACL credit. This results
  // in the RFCOMM channel sending the first queued packet to the BT Controller.
  this->sendNumberOfCompletedPackets(this->mRfcommSocketData.connectionHandle,
                                     /* numCompletedPackets= */ 1);

  SocketSendData data = {
      .data = this->mDefaultMessage,
      .length = 6,
      .freeCallback = [](void *, uint16_t) {
        TestEventQueueSingleton::get()->pushEvent(SOCKET_SEND_FREE_CALLBACK);
      }};
  int32_t status = 0;

  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);
  for (size_t i = 0; i < 12; i++) {
    sendEventToNanoapp(appId, SOCKET_SEND, data);
    this->waitForEvent(SOCKET_SEND, &status);
    EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_SUCCESS);
  }
  // The 6th socket send request should result in the queue full status
  sendEventToNanoapp(appId, SOCKET_SEND, data);
  this->waitForEvent(SOCKET_SEND, &status);
  EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_QUEUE_FULL);

  // Send an NOCP event to the ProxyHost to restore its ACL credit. This results
  // in the RFCOMM channel sending the first queued packet to the BT Controller.
  EXPECT_CALL(this->mMockBtOffload, sendToController(_)).Times(1);
  this->sendNumberOfCompletedPackets(this->mRfcommSocketData.connectionHandle,
                                     /* numCompletedPackets= */ 1);

  // First packet in queue is sent and its freeCallback is invoked.
  this->waitForEvent(SOCKET_SEND_FREE_CALLBACK);
}

TYPED_TEST(BleSocketTest, RfcommSocketBasicReceiveTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());
  UNUSED_VAR(appId);

  this->sendReadBufferResponseFromController(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mRfcommSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  std::array<uint8_t, 11> sendPayload = {0x07, 0x00, 0x03, 0x00, 0x0D, 0xEF,
                                         0x07, 0xAB, 0xCD, 0xEF, 0x35};
  std::array<uint8_t, 3> expectedPayload = {0xAB, 0xCD, 0xEF};

  std::array<uint8_t, pbe::AclDataFrameHeader::IntrinsicSizeInBytes() +
                          sendPayload.size()>
      hciArray;
  hciArray.fill(0);
  pw::bluetooth::proxy::H4PacketWithHci h4Packet{pbe::H4PacketType::ACL_DATA,
                                                 hciArray};

  pw::Result<pbe::AclDataFrameWriter> acl =
      pw::bluetooth::MakeEmbossWriter<pbe::AclDataFrameWriter>(hciArray);
  acl->header().handle().Write(this->mRfcommSocketData.connectionHandle);
  acl->data_total_length().Write(sendPayload.size());
  std::copy(sendPayload.begin(), sendPayload.end(),
            acl->payload().BackingStorage().data());

  this->mProxyHost->HandleH4HciFromController(std::move(h4Packet));

  std::vector<uint8_t> *receiveData;
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_PACKET, &receiveData);
  EXPECT_TRUE(std::equal(receiveData->begin(), receiveData->end(),
                         expectedPayload.begin(), expectedPayload.end()));
}

TYPED_TEST(BleSocketTest, RfcommSocketInvalidRxTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendReadBufferResponseFromController(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mRfcommSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  // Send an NOCP event to the ProxyHost to restore its ACL credit. This results
  // in the RFCOMM channel sending the first queued packet to the BT Controller.
  this->sendNumberOfCompletedPackets(this->mRfcommSocketData.connectionHandle,
                                     /* numCompletedPackets= */ 1);

  // Wrong FCS value to trigger invalid Rx event
  std::array<uint8_t, 11> sendPayload = {0x07, 0x00, 0x03, 0x00, 0x0D, 0xEF,
                                         0x07, 0xAB, 0xCD, 0xEF, 0x45};

  std::array<uint8_t, pbe::AclDataFrameHeader::IntrinsicSizeInBytes() +
                          sendPayload.size()>
      hciArray;
  hciArray.fill(0);
  pw::bluetooth::proxy::H4PacketWithHci h4Packet{pbe::H4PacketType::ACL_DATA,
                                                 hciArray};

  pw::Result<pbe::AclDataFrameWriter> acl =
      pw::bluetooth::MakeEmbossWriter<pbe::AclDataFrameWriter>(hciArray);
  acl->header().handle().Write(this->mRfcommSocketData.connectionHandle);
  acl->data_total_length().Write(sendPayload.size());
  std::copy(sendPayload.begin(), sendPayload.end(),
            acl->payload().BackingStorage().data());

  // Expect the packet to be sent to the host for handling since the FCS value
  // is invalid.
  bool sendToHostCalled = false;
  EXPECT_CALL(this->mMockBtOffload, sendToHost(_))
      .WillOnce([&sendToHostCalled](pw::bluetooth::proxy::H4PacketWithHci &&) {
        sendToHostCalled = true;
      });
  this->mProxyHost->HandleH4HciFromController(std::move(h4Packet));
  EXPECT_TRUE(sendToHostCalled);

  SocketSendData data = {
      .data = this->mDefaultMessage,
      .length = 6,
      .freeCallback = [](void *, uint16_t) {
        TestEventQueueSingleton::get()->pushEvent(SOCKET_SEND_FREE_CALLBACK);
      }};
  sendEventToNanoapp(appId, SOCKET_SEND, data);
  int32_t status = 0;
  this->waitForEvent(SOCKET_SEND, &status);
  // Should be successful since the invalid Rx event is handled by the host.
  // The RFCOMM socket should be kept open.
  EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_SUCCESS);
  // Free callback is invoked asynchronously because MultiBuf has been created
  this->waitForEvent(SOCKET_SEND_FREE_CALLBACK);
}

TYPED_TEST(BleSocketTest, RfcommSocketBtResetTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendReadBufferResponseFromController(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mRfcommSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  this->mProxyHost->Reset();

  SocketSendData data = {
      .data = this->mDefaultMessage,
      .length = 6,
      .freeCallback = [](void *, uint16_t) {
        TestEventQueueSingleton::get()->pushEvent(SOCKET_SEND_FREE_CALLBACK);
      }};
  sendEventToNanoapp(appId, SOCKET_SEND, data);
  int32_t status = 0;
  this->waitForEvent(SOCKET_SEND, &status);
  // Failure due to ProxyHost stopping channel
  EXPECT_EQ(status, CHRE_BLE_SOCKET_SEND_STATUS_FAILURE);
  // Free callback is invoked asynchronously because MultiBuf has been created
  this->waitForEvent(SOCKET_SEND_FREE_CALLBACK);
  // Host not notified for this type of failure because it is notified by the
  // Android Bluetooth Stack
  EXPECT_EQ(getSocketClosureCount(), 0);
}

TYPED_TEST(BleSocketTest, RfcommSocketClosedAfterUnloadTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());

  this->sendReadBufferResponseFromController(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mRfcommSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  this->unloadNanoapp(appId);
  EXPECT_EQ(getSocketClosureCount(), 1);
}

TYPED_TEST(BleSocketTest, RfcommSocketClosedAfterHostMessageTest) {
  uint64_t appId = this->loadNanoapp(MakeUnique<BleSocketTestNanoapp>());
  UNUSED_VAR(appId);

  this->sendReadBufferResponseFromController(1);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketOpenedByHost(this->mRfcommSocketData);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_CONNECTION);

  EventLoopManagerSingleton::get()
      ->getBleSocketManager()
      .handleSocketClosedByHost(this->mRfcommSocketData.socketId);
  this->waitForEvent(CHRE_EVENT_BLE_SOCKET_DISCONNECTION);
  // Host not notified because it triggered the closure
  EXPECT_EQ(getSocketClosureCount(), 0);
}
}  // namespace chre
