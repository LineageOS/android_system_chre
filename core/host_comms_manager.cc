/*
 * Copyright (C) 2017 The Android Open Source Project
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

#include "chre/core/host_comms_manager.h"

#include <cinttypes>
#include <cstdint>
#include <type_traits>
#include <utility>

#include "chre/core/event_loop_manager.h"
#include "chre/platform/assert.h"
#include "chre/platform/context.h"
#include "chre/platform/host_link.h"
#include "chre/platform/log.h"
#include "chre/util/duplicate_message_detector.h"
#include "chre/util/lock_guard.h"
#include "chre/util/macros.h"
#include "chre/util/nested_data_ptr.h"
#include "chre/util/optional.h"
#include "chre/util/system/system_callback_type.h"
#include "chre_api/chre.h"

namespace chre {

namespace {

/**
 * Checks if the message can be send from the nanoapp to the host.
 *
 * @see sendMessageToHostFromNanoapp for a description of the parameters.
 *
 * @return Whether the message can be send to the host.
 */
bool shouldAcceptMessageToHostFromNanoapp(Nanoapp *nanoapp, void *messageData,
                                          size_t messageSize,
                                          uint16_t hostEndpoint,
                                          uint32_t messagePermissions,
                                          bool isReliable) {
  bool success = false;
  if (messageSize > 0 && messageData == nullptr) {
    LOGW("Rejecting malformed message (null data but non-zero size)");
  } else if (messageSize > chreGetMessageToHostMaxSize()) {
    LOGW("Rejecting message of size %zu bytes (max %" PRIu32 ")", messageSize,
         chreGetMessageToHostMaxSize());
  } else if (hostEndpoint == kHostEndpointUnspecified) {
    LOGW("Rejecting message to invalid host endpoint");
  } else if (isReliable && hostEndpoint == kHostEndpointBroadcast) {
    LOGW("Rejecting reliable message to broadcast endpoint");
  } else if (!BITMASK_HAS_VALUE(nanoapp->getAppPermissions(),
                                messagePermissions)) {
    LOGE("Message perms %" PRIx32 " not subset of napp perms %" PRIx32,
         messagePermissions, nanoapp->getAppPermissions());
  } else {
    success = true;
  }

  return success;
}

}  // namespace

HostCommsManager::HostCommsManager()
#ifdef CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
    : mDuplicateMessageDetector(kReliableMessageDuplicateDetectorTimeout),
      mTransactionManager(
          *this, EventLoopManagerSingleton::get()->getTimerPool(),
          kReliableMessageRetryWaitTime, kReliableMessageMaxAttempts)
#endif  // CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
{
}

// TODO(b/346345637): rename this to align it with the message delivery status
// terminology used elsewhere, and make it return void
bool HostCommsManager::completeTransaction(
    [[maybe_unused]] uint32_t transactionId,
    [[maybe_unused]] uint8_t errorCode) {
#ifdef CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
  auto callback = [](uint16_t /*type*/, void *data, void *extraData)
                      CHRE_REQUIRES(getMultiThreadingApiMutex()) {
                        uint32_t txnId = NestedDataPtr<uint32_t>(data);
                        uint8_t err = NestedDataPtr<uint8_t>(extraData);
                        EventLoopManagerSingleton::get()
                            ->getHostCommsManager()
                            .handleMessageDeliveryStatusSync(txnId, err);
                      };
  uint32_t messageSequenceNumber = transactionId;
  MessageToHost *message = findMessageToHostBySeq(messageSequenceNumber);
  if (message == nullptr) {
    LOGE("Message not found for transaction ID %" PRIu32, transactionId);
    return false;
  }
  EventLoop *eventLoop =
      EventLoopManagerSingleton::get()->getEventLoopByAppId(message->appId);
  if (eventLoop == nullptr) {
    LOGE("Couldn't complete transaction %" PRIu32
         ": event loop not found for app ID 0x%016" PRIx64,
         messageSequenceNumber, message->appId);
    return false;
  }
  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::ReliableMessageEvent,
      NestedDataPtr<uint32_t>(transactionId), callback,
      NestedDataPtr<uint8_t>(errorCode), eventLoop);
  return true;
#else
  return false;
#endif  // CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
}

void HostCommsManager::removeAllTransactionsFromNanoapp(
    [[maybe_unused]] const Nanoapp &nanoapp) {
#ifdef CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
  struct FindContext {
    HostCommsManager &manager;
    const Nanoapp &nanoapp;
  };

  // Cancel any pending outbound reliable messages. We leverage find() here as
  // a forEach() method by always returning false.
  auto transactionRemover = [](HostMessage *msg, void *data) {
    FindContext *ctx = static_cast<FindContext *>(data);

    if (msg->isReliable && !msg->fromHost &&
        msg->appId == ctx->nanoapp.getAppId()) {
#if CHRE_MULTI_THREADING_ENABLED
      LockGuard<Mutex> lock(ctx->manager.mTransactionManagerMutex);
#endif  // CHRE_MULTI_THREADING_ENABLED
      if (!ctx->manager.mTransactionManager.remove(
              msg->messageSequenceNumber)) {
        LOGE("Couldn't find transaction %" PRIu32 " at flush",
             msg->messageSequenceNumber);
      }
    }

    return false;
  };

  FindContext context{*this, nanoapp};
  mMessagePool.find(transactionRemover, &context);
#endif  // CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
}

void HostCommsManager::freeAllReliableMessagesFromNanoapp(
    [[maybe_unused]] Nanoapp &nanoapp) {
#ifdef CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
  auto reliableMessageFromNanoappMatcher = [](HostMessage *msg, void *data) {
    auto *napp = static_cast<const Nanoapp *>(data);
    return (msg->isReliable && !msg->fromHost &&
            msg->appId == napp->getAppId());
  };
  MessageToHost *message;
  while ((message = mMessagePool.find(reliableMessageFromNanoappMatcher,
                                      &nanoapp)) != nullptr) {
    // We don't post message delivery status to the nanoapp, since it's being
    // unloaded and we don't actually know the final message delivery status –
    // simply free the memory
    onMessageToHostCompleteInternal(message);
  }
#endif  // CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
}

void HostCommsManager::flushNanoappMessages(Nanoapp &nanoapp) {
  // First we remove all of the outgoing reliable message transactions from the
  // transaction manager, which triggers sending any pending reliable messages
  removeAllTransactionsFromNanoapp(nanoapp);

  // This ensures that HostLink does not reference message memory (owned the
  // nanoapp) anymore, i.e. onMessageToHostComplete() is called, which lets us
  // free memory for any pending reliable messages
  HostLink::flushMessagesSentByNanoapp(nanoapp.getAppId());

  GlobalApiLockGuard lock;
  freeAllReliableMessagesFromNanoapp(nanoapp);
}

// TODO(b/346345637): rename this to better reflect its true meaning, which is
// that HostLink doesn't reference the memory anymore
void HostCommsManager::onMessageToHostComplete(const MessageToHost *message) {
  // We do not call onMessageToHostCompleteInternal for reliable messages
  // until the completion callback is called.
  if (message != nullptr && !message->isReliable) {
    GlobalApiLockGuard lock;
    onMessageToHostCompleteInternal(message);
  }
}

void HostCommsManager::resetBlameForNanoappHostWakeup() {
  EventLoopManagerSingleton::get()
      ->getWakeupStatsManager()
      .resetBlameForHostWakeup();
}

bool HostCommsManager::sendMessageToHostFromNanoapp(
    Nanoapp *nanoapp, void *messageData, size_t messageSize,
    uint32_t messageType, uint16_t hostEndpoint, uint32_t messagePermissions,
    chreMessageFreeFunction *freeCallback, bool isReliable,
    const void *cookie) {
  if (!shouldAcceptMessageToHostFromNanoapp(nanoapp, messageData, messageSize,
                                            hostEndpoint, messagePermissions,
                                            isReliable)) {
    return false;
  }

  MessageToHost *msgToHost = nullptr;
  {
    HostMessage outboundMsgToHost{
        .toHostData = {
            .messageType = messageType,
            .appPermissions = nanoapp->getAppPermissions(),
            .messagePermissions = messagePermissions,
            .nanoappFreeFunction = freeCallback,
            .hostEndpoint = hostEndpoint,
            .wokeHost = false,
        },
        .fromHost = false,
        .isReliable = isReliable,
        .messageSequenceNumber = 0,
        .cookie = cookie,
        .appId = nanoapp->getAppId(),
        .message = {},
    };
    outboundMsgToHost.message.wrap(static_cast<uint8_t *>(messageData),
                                   messageSize);

    msgToHost = mMessagePool.allocate(std::move(outboundMsgToHost));
  }
  if (msgToHost == nullptr) {
    LOG_OOM();
    return false;
  }

  bool success = false;
  if (isReliable) {
#ifdef CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
#if CHRE_MULTI_THREADING_ENABLED
    LockGuard<Mutex> lock(mTransactionManagerMutex);
#endif  // CHRE_MULTI_THREADING_ENABLED
    success = mTransactionManager.add(nanoapp->getInstanceId(),
                                      getCurrentEventLoop(),
                                      &msgToHost->messageSequenceNumber);
#endif  // CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
  } else {
    success = doSendMessageToHostFromNanoapp(nanoapp, msgToHost);
  }

  if (!success) {
    mMessagePool.deallocate(msgToHost);
  }
  return success;
}

void HostCommsManager::sendMessageToNanoappFromHost(
    uint64_t appId, uint32_t messageType, uint16_t hostEndpoint,
    const void *messageData, size_t messageSize, bool isReliable,
    uint32_t messageSequenceNumber) {
  std::pair<chreError, MessageFromHost *> output =
      validateAndCraftMessageFromHostToNanoapp(
          appId, messageType, hostEndpoint, messageData, messageSize,
          isReliable, messageSequenceNumber);
  chreError error = output.first;
  MessageFromHost *craftedMessage = output.second;

  if (error == CHRE_ERROR_NONE) {
    auto callback = [](uint16_t /*type*/, void *data, void * /* extraData */)
                        CHRE_REQUIRES(getMultiThreadingApiMutex()) {
                          MessageFromHost *msg =
                              static_cast<MessageFromHost *>(data);
                          EventLoopManagerSingleton::get()
                              ->getHostCommsManager()
                              .deliverNanoappMessageFromHost(msg);
                        };
    EventLoop *eventLoop =
        EventLoopManagerSingleton::get()->getEventLoopByAppId(appId);
    if (eventLoop == nullptr) {
      LOGE("App ID 0x%016" PRIx64 " not found on any event loop", appId);
      error = CHRE_ERROR_DESTINATION_NOT_FOUND;
    } else if (!EventLoopManagerSingleton::get()->deferCallback(
                   SystemCallbackType::DeferredMessageToNanoappFromHost,
                   craftedMessage, callback, /* extraData= */ nullptr,
                   eventLoop)) {
      LOGE("Failed to defer callback to send message to nanoapp from host");
      error = CHRE_ERROR_BUSY;
    }
  }

  if (error != CHRE_ERROR_NONE) {
#ifdef CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
    if (isReliable) {
      sendMessageDeliveryStatus(messageSequenceNumber, error);
    }
#endif  // CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED

    if (craftedMessage != nullptr) {
      mMessagePool.deallocate(craftedMessage);
    }
  }
}

MessageFromHost *HostCommsManager::craftNanoappMessageFromHost(
    uint64_t appId, uint16_t hostEndpoint, uint32_t messageType,
    const void *messageData, uint32_t messageSize, bool isReliable,
    uint32_t messageSequenceNumber) {
  MessageFromHost *msgFromHost = nullptr;
  {
    HostMessage inboundMsgFromHost{
        .fromHostData = {
            .messageType = messageType,
            .messageSize = messageSize,
            .message = nullptr,
            .hostEndpoint = hostEndpoint,
        },
        .fromHost = true,
        .isReliable = isReliable,
        .messageSequenceNumber = messageSequenceNumber,
        .cookie = nullptr,
        .appId = appId,
        .message = {},
    };

    if (!inboundMsgFromHost.message.copy_array(
            static_cast<const uint8_t *>(messageData), messageSize)) {
      LOGE("Couldn't allocate %" PRIu32
           " bytes for message data from host (endpoint 0x%" PRIx16
           " type %" PRIu32 ")",
           messageSize, hostEndpoint, messageType);
      return nullptr;
    }
    inboundMsgFromHost.fromHostData.message = inboundMsgFromHost.message.data();

    msgFromHost = mMessagePool.allocate(std::move(inboundMsgFromHost));
  }

  if (msgFromHost == nullptr) {
    LOG_OOM();
  }

  return msgFromHost;
}

/**
 * Checks if the message can be send to the nanoapp from the host. Crafts
 * the message to the nanoapp.
 *
 * @see sendMessageToNanoappFromHost for a description of the parameters.
 *
 * @return the error code and the crafted message
 */
std::pair<chreError, MessageFromHost *>
HostCommsManager::validateAndCraftMessageFromHostToNanoapp(
    uint64_t appId, uint32_t messageType, uint16_t hostEndpoint,
    const void *messageData, size_t messageSize, bool isReliable,
    uint32_t messageSequenceNumber) {
  chreError error = CHRE_ERROR_NONE;
  MessageFromHost *craftedMessage = nullptr;

  if (hostEndpoint == kHostEndpointBroadcast) {
    LOGE("Received invalid message from host from broadcast endpoint");
    error = CHRE_ERROR_INVALID_ARGUMENT;
  } else if (messageSize > UINT32_MAX) {
    // The current CHRE API uses uint32_t to represent the message size in
    // struct chreMessageFromHostData. We don't expect to ever need to exceed
    // this, but the check ensures we're on the up and up.
    LOGE("Rejecting message of size %zu (too big)", messageSize);
    error = CHRE_ERROR_INVALID_ARGUMENT;
  } else {
    craftedMessage = craftNanoappMessageFromHost(
        appId, hostEndpoint, messageType, messageData,
        static_cast<uint32_t>(messageSize), isReliable, messageSequenceNumber);
    if (craftedMessage == nullptr) {
      LOGE("Out of memory - rejecting message to app ID 0x%016" PRIx64
           "(size %zu)",
           appId, messageSize);
      error = CHRE_ERROR_NO_MEMORY;
    }
  }
  return std::make_pair(error, craftedMessage);
}

void HostCommsManager::deliverNanoappMessageFromHost(
    MessageFromHost *craftedMessage) {
  CHRE_ASSERT_LOG(craftedMessage != nullptr,
                  "Cannot deliver NULL pointer nanoapp message from host");

  Optional<chreError> error;
  uint16_t targetInstanceId;

  EventLoop *eventLoop = getCurrentEventLoop();
  CHRE_ASSERT(eventLoop != nullptr);
  bool foundNanoapp = eventLoop->findNanoappInstanceIdByAppId(
      craftedMessage->appId, &targetInstanceId);
  bool shouldDeliverMessage = !craftedMessage->isReliable ||
                              shouldSendReliableMessageToNanoapp(
                                  craftedMessage->messageSequenceNumber,
                                  craftedMessage->fromHostData.hostEndpoint);
  if (!foundNanoapp) {
    error = CHRE_ERROR_DESTINATION_NOT_FOUND;
  } else if (shouldDeliverMessage) {
    eventLoop->distributeEventSync(CHRE_EVENT_MESSAGE_FROM_HOST,
                                   &craftedMessage->fromHostData,
                                   targetInstanceId);
    error = CHRE_ERROR_NONE;
  }

  if (craftedMessage->isReliable && error.has_value()) {
    handleDuplicateAndSendMessageDeliveryStatus(
        craftedMessage->messageSequenceNumber,
        craftedMessage->fromHostData.hostEndpoint, error.value());
  }
  mMessagePool.deallocate(craftedMessage);

#ifdef CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
  mDuplicateMessageDetector.removeOldEntries();
#endif  // CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
}

bool HostCommsManager::doSendMessageToHostFromNanoapp(
    Nanoapp *nanoapp, MessageToHost *msgToHost) {
  CHRE_ASSERT(nanoapp != nullptr);

  bool wokeHost = EventLoopManagerSingleton::get()
                      ->getWakeupStatsManager()
                      .willWakeupHost();
  msgToHost->toHostData.wokeHost = wokeHost;

  {
    // Temporarily unlock the global API mutex while calling into HostLink,
    // because it may call back into HostCommsManager.
    GlobalApiUnlockGuard lock;
    if (!HostLink::sendMessage(msgToHost)) {
      return false;
    }
  }

  if (wokeHost) {
    EventLoopManagerSingleton::get()->getWakeupStatsManager().blameWakeup(
        nanoapp, WakeupReason::NANOAPP_MESSAGE);
  }
  nanoapp->blameHostMessageSent();
  return true;
}

MessageToHost *HostCommsManager::findMessageToHostBySeq(
    uint32_t messageSequenceNumber) {
  return mMessagePool.find(
      [](HostMessage *inputMessage, void *data) {
        NestedDataPtr<uint32_t> targetMessageSequenceNumber(data);
        return inputMessage->isReliable && !inputMessage->fromHost &&
               inputMessage->messageSequenceNumber ==
                   targetMessageSequenceNumber;
      },
      NestedDataPtr<uint32_t>(messageSequenceNumber));
}

void HostCommsManager::freeMessageToHost(MessageToHost *msgToHost) {
  EventLoop *eventLoop = getCurrentEventLoop();
  CHRE_ASSERT(eventLoop != nullptr);
  if (msgToHost->toHostData.nanoappFreeFunction != nullptr) {
    GlobalApiUnlockGuard lock;
    eventLoop->invokeMessageFreeCbByAppId(
        msgToHost->appId, msgToHost->toHostData.nanoappFreeFunction,
        msgToHost->message.data(), msgToHost->message.size());
  }
#ifdef CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
  if (msgToHost->isReliable) {
#if CHRE_MULTI_THREADING_ENABLED
    LockGuard<Mutex> lock(mTransactionManagerMutex);
#endif  // CHRE_MULTI_THREADING_ENABLED
    mTransactionManager.remove(msgToHost->messageSequenceNumber);
  }
#endif  // CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
  mMessagePool.deallocate(msgToHost);
}

void HostCommsManager::onTransactionAttempt(uint32_t messageSequenceNumber,
                                            uint16_t nanoappInstanceId) {
  EventLoop *eventLoop = getCurrentEventLoop();
  CHRE_ASSERT(eventLoop != nullptr);
  MessageToHost *message = findMessageToHostBySeq(messageSequenceNumber);
  Nanoapp *nanoapp = eventLoop->findNanoappByInstanceId(nanoappInstanceId);
  if (message == nullptr || nanoapp == nullptr) {
    LOGE("Attempted to send reliable message %" PRIu32 " from nanoapp %" PRIu16
         " but couldn't find:%s%s",
         messageSequenceNumber, nanoappInstanceId,
         (message == nullptr) ? " msg" : "",
         (nanoapp == nullptr) ? " napp" : "");
  } else {
    bool success = doSendMessageToHostFromNanoapp(nanoapp, message);
    LOGD("Attempted to send reliable message %" PRIu32 " from nanoapp %" PRIu16
         " with success: %s",
         messageSequenceNumber, nanoappInstanceId, success ? "true" : "false");
  }
}

void HostCommsManager::onTransactionFailure(uint32_t messageSequenceNumber,
                                            uint16_t nanoappInstanceId) {
  LOGE("Reliable message %" PRIu32 " from nanoapp %" PRIu16 " timed out",
       messageSequenceNumber, nanoappInstanceId);
  handleMessageDeliveryStatusSync(messageSequenceNumber, CHRE_ERROR_TIMEOUT);
}

void HostCommsManager::handleDuplicateAndSendMessageDeliveryStatus(
    [[maybe_unused]] uint32_t messageSequenceNumber,
    [[maybe_unused]] uint16_t hostEndpoint, [[maybe_unused]] chreError error) {
#ifdef CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
  bool success = mDuplicateMessageDetector.findAndSetError(
      messageSequenceNumber, hostEndpoint, error);
  if (!success) {
    LOGW(
        "Failed to set error for message with message sequence number: %" PRIu32
        " and host endpoint: 0x%" PRIx16,
        messageSequenceNumber, hostEndpoint);
  }
  sendMessageDeliveryStatus(messageSequenceNumber, error);
#endif  // CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
}

void HostCommsManager::handleMessageDeliveryStatusSync(
    uint32_t messageSequenceNumber, uint8_t errorCode)
    CHRE_REQUIRES(getMultiThreadingApiMutex()) {
  EventLoop *eventLoop = getCurrentEventLoop();
  CHRE_ASSERT(eventLoop != nullptr);
  uint16_t nanoappInstanceId;
  MessageToHost *message = findMessageToHostBySeq(messageSequenceNumber);
  if (message == nullptr) {
    LOGW("Got message delivery status for unexpected seq %" PRIu32,
         messageSequenceNumber);
  } else if (!eventLoop->findNanoappInstanceIdByAppId(message->appId,
                                                      &nanoappInstanceId)) {
    // Expected if we unloaded the nanoapp while a message was in flight
    LOGW("Got message delivery status seq %" PRIu32
         " but couldn't find nanoapp 0x%" PRIx64,
         messageSequenceNumber, message->appId);
  } else {
    chreAsyncResult asyncResult = {};
    asyncResult.success = errorCode == CHRE_ERROR_NONE;
    asyncResult.errorCode = errorCode;
    asyncResult.cookie = message->cookie;

    onMessageToHostCompleteInternal(message);
    eventLoop->distributeEventSync(CHRE_EVENT_RELIABLE_MSG_ASYNC_RESULT,
                                   &asyncResult, nanoappInstanceId);
  }
}

void HostCommsManager::onMessageToHostCompleteInternal(
    const MessageToHost *message) {
  // Removing const on message since we own the memory and will deallocate it;
  // the caller (HostLink) only gets a const pointer
  auto *msgToHost = const_cast<MessageToHost *>(message);

  // TODO(b/346345637): add an assertion that HostLink does not own the memory,
  // which is technically possible if a reliable message timed out before it
  // was released

  // If there's no free callback, we can free the message right away as the
  // message pool is thread-safe; otherwise, we need to do it from within the
  // EventLoop context.
  if (msgToHost->toHostData.nanoappFreeFunction == nullptr) {
    mMessagePool.deallocate(msgToHost);
  } else if (EventLoopManagerSingleton::get()->inEventLoopForNanoapp(
                 msgToHost->appId)) {
    // If we're already within the event loop context, it is safe to call the
    // free callback synchronously.
    freeMessageToHost(msgToHost);
  } else {
    auto freeMsgCallback =
        [](uint16_t /*type*/, void *data, void * /*extraData*/)
            CHRE_REQUIRES(getMultiThreadingApiMutex()) {
              // TODO(b/475537998): Optimize the global API mutex locking in
              // this code path.
              EventLoopManagerSingleton::get()
                  ->getHostCommsManager()
                  .freeMessageToHost(static_cast<MessageToHost *>(data));
            };

    if (!EventLoopManagerSingleton::get()->deferCallback(
            SystemCallbackType::MessageToHostComplete, msgToHost,
            freeMsgCallback, /* extraData= */ nullptr,
            EventLoopManagerSingleton::get()->getEventLoopByAppId(
                msgToHost->appId))) {
      freeMessageToHost(static_cast<MessageToHost *>(msgToHost));
    }
  }
}

bool HostCommsManager::shouldSendReliableMessageToNanoapp(
    [[maybe_unused]] uint32_t messageSequenceNumber,
    [[maybe_unused]] uint16_t hostEndpoint) {
#ifdef CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED
  bool isDuplicate;
  Optional<chreError> pastError = mDuplicateMessageDetector.findOrAdd(
      messageSequenceNumber, hostEndpoint, &isDuplicate);

  if (isDuplicate) {
    bool isTransientFailure =
        pastError.has_value() && (pastError.value() == CHRE_ERROR_BUSY ||
                                  pastError.value() == CHRE_ERROR_TRANSIENT);
    LOGW("Duplicate message with message sequence number: %" PRIu32
         " and host endpoint: 0x%" PRIx16 " was detected. %s",
         messageSequenceNumber, hostEndpoint,
         isTransientFailure ? "Retrying." : "Not sending message to nanoapp.");
    if (!isTransientFailure) {
      if (pastError.has_value()) {
        sendMessageDeliveryStatus(messageSequenceNumber, pastError.value());
      }
      return false;
    }
  }
#endif  // CHRE_RELIABLE_MESSAGE_SUPPORT_ENABLED

  return true;
}

}  // namespace chre
