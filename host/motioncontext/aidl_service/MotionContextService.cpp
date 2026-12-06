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

#define LOG_TAG "MotionContextService"

#include "MotionContextService.h"
#include "ClientHandler.h"

#include <log/log.h>

using ::ndk::ScopedAStatus;

namespace aidl::android::hardware::motioncontext {

void MotionContextService::onClientDisconnected(void *context) {
  DeathCookie *cookie = static_cast<DeathCookie *>(context);
  if (cookie) {
    // Verify that the service is still alive before calling removeClient.
    if (std::shared_ptr<MotionContextService> sp = cookie->service.lock()) {
      sp->removeClient(cookie->clientId);
    }
  }
}

MotionContextService::MotionContextService(
    std::shared_ptr<MotionContextChreClient> chreClient)
    : mChreClient(std::move(chreClient)),
      mDeathRecipient(AIBinder_DeathRecipient_new(onClientDisconnected)) {
  AIBinder_DeathRecipient_setOnUnlinked(
      mDeathRecipient.get(), [](void *cookie) {
        delete static_cast<MotionContextService::DeathCookie *>(cookie);
      });

  if (mChreClient == nullptr) {
    ALOGE("chreClient is null in MotionContextService constructor!");
    return;
  }
  mChreClient->setCallbacks(
      {.onMotionEvent =
           [this](int32_t client_id, const MotionEvent &event) {
             this->onMotionEvent(client_id, event);
           },
       .onMotionContextError =
           [this](int32_t client_id, ErrorCode errorCode, int32_t cookie) {
             this->onMotionContextError(client_id, errorCode, cookie);
           }});
}

MotionContextService::~MotionContextService() {
  if (mChreClient != nullptr) {
    mChreClient->setCallbacks(
        {.onMotionEvent = nullptr, .onMotionContextError = nullptr});
  }

  {
    std::lock_guard<std::mutex> lock(mServiceMutex);
    mSessions.clear();  // ClientSession destructor handles unlinkToDeath
  }
}

ScopedAStatus MotionContextService::registerClient(
    const shared_ptr<IMotionContextCallback> &in_callback,
    shared_ptr<IMotionContextClient> *_aidl_return) {
  if (in_callback == nullptr) {
    return ScopedAStatus::fromExceptionCodeWithMessage(EX_ILLEGAL_ARGUMENT,
                                                       "Callback is null");
  }

  std::lock_guard<std::mutex> lock(mServiceMutex);

  AIBinder *newCallbackBinder = in_callback->asBinder().get();
  for (const auto &session : mSessions) {
    if (session->callback->asBinder().get() == newCallbackBinder) {
      ALOGW("Attempt to register duplicate callback");
      return ScopedAStatus::fromExceptionCodeWithMessage(
          EX_ILLEGAL_ARGUMENT, "Callback is already registered");
    }
  }

  int32_t clientId = mNextClientId++;
  shared_ptr<ClientHandler> client = ndk::SharedRefBase::make<ClientHandler>(
      ref<MotionContextService>(), clientId);

  DeathCookie *cookie = new DeathCookie{ref<MotionContextService>(), clientId};
  binder_status_t status = AIBinder_linkToDeath(in_callback->asBinder().get(),
                                                mDeathRecipient.get(), cookie);
  if (status != STATUS_OK) {
    ALOGE("Failed to link to death, status: %d", status);
    // Do not delete cookie here, onUnlinked callback will handle it.
    return ScopedAStatus::fromExceptionCodeWithMessage(
        EX_ILLEGAL_STATE, "Failed to link to client death");
  }

  mSessions.push_back(std::make_unique<ClientSession>(
      clientId, in_callback, cookie, mDeathRecipient.get()));

  *_aidl_return = client;
  return ScopedAStatus::ok();
}

void MotionContextService::removeClient(int32_t clientId) {
  std::lock_guard<std::mutex> lock(mServiceMutex);
  auto it =
      std::find_if(mSessions.begin(), mSessions.end(),
                   [clientId](const std::unique_ptr<ClientSession> &session) {
                     return session->id == clientId;
                   });
  if (it != mSessions.end()) {
    mSessions.erase(it);
  }
}

void MotionContextService::sendSubscriptionRequest(
    const std::vector<MotionSubscription> &in_subscriptions, int32_t client_id,
    int32_t in_cookie) {
  // TODO(b/530287881): Improve the decision making on when we connect to this
  // endpoint
  if (mChreClient != nullptr) {
    // TODO(b/535609238): Handle cases where startUnimocEndpoint fails.
    mChreClient->startUnimocEndpoint();
    mChreClient->sendSubscriptionRequest(in_subscriptions, client_id,
                                         in_cookie);
  } else {
    ALOGE("mChreClient is null in sendSubscriptionRequest!");
  }
}

void MotionContextService::ackEvent(int32_t sequenceNumber, int32_t client_id) {
  ALOGD("ackEvent received from client %d for sequenceNumber %d", client_id,
        sequenceNumber);
  // TODO(b/532211075): Add bookkeeping logic here (e.g. release wake lock)
}

void MotionContextService::onMotionEvent(int32_t client_id,
                                         const MotionEvent &event) {
  std::shared_ptr<IMotionContextCallback> callback;
  {
    std::lock_guard<std::mutex> lock(mServiceMutex);
    for (const auto &session : mSessions) {
      if (session->id == client_id) {
        callback = session->callback;
        break;
      }
    }
  }

  if (callback) {
    callback->onMotionEvent(event);
  }
}

void MotionContextService::onMotionContextError(int32_t client_id,
                                                ErrorCode errorCode,
                                                int32_t cookie) {
  std::shared_ptr<IMotionContextCallback> callback;
  {
    std::lock_guard<std::mutex> lock(mServiceMutex);
    for (const auto &session : mSessions) {
      if (session->id == client_id) {
        callback = session->callback;
        break;
      }
    }
  }

  if (callback) {
    callback->onMotionContextError(errorCode, cookie);
  }
}

}  // namespace aidl::android::hardware::motioncontext
