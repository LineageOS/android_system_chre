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

#include "message_hub_manager.h"

#include <inttypes.h>
#include <unistd.h>

#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <aidl/android/hardware/contexthub/BnContextHub.h>
#include <android-base/thread_annotations.h>
#include <android/binder_ibinder.h>

#include "chre_host/log.h"
#include "pw_result/result.h"
#include "pw_status/status.h"
#include "pw_status/try.h"

namespace android::hardware::contexthub::common::implementation {

using ::aidl::android::hardware::contexthub::Reason;

using HostHub = MessageHubManager::HostHub;

HostHub::HostHub(MessageHubManager &manager,
                 std::shared_ptr<IEndpointCallback> callback,
                 const HubInfo &info)
    : mManager(manager), kInfo(info) {
  if (manager.mDeathRecipient->isRemote(callback)) {
    auto *cookie = new DeathRecipientCookie{&mManager, kInfo.hubId};
    if (!manager.mDeathRecipient->linkCallback(callback, cookie).ok()) {
      LOGE("Failed to link callback for hub %" PRId64 " to death recipient",
           kInfo.hubId);
      delete cookie;
      return;
    }
    mCookie = cookie;
  } else {
    LOGI("Callback binder is local, skipping death recipient linking");
  }
  mCallback = SafeEndpointCallback(std::move(callback), manager);
}

pw::Status HostHub::addEndpoint(const EndpointInfo &info) {
  std::lock_guard lock(mManager.mLock);
  PW_TRY(checkValidLocked());
  if (info.id.hubId != kInfo.hubId) {
    LOGE("Hub 0x%" PRIx64 " registering endpoint for different hub 0x%" PRIx64,
         static_cast<uint64_t>(kInfo.hubId),
         static_cast<uint64_t>(info.id.hubId));
    return pw::Status::PermissionDenied();
  }
  int64_t id = info.id.id;
  for (const auto &[existId, existInfo] : mIdToEndpoint) {
    if (id == existId ||
        (info.name == existInfo.name && info.tag == existInfo.tag)) {
      auto tag = info.tag.value_or("");
      LOGE("Endpoint 0x%" PRIx64 " (%s [%s]) already exists in hub 0x%" PRIx64,
           static_cast<uint64_t>(id), info.name.c_str(), tag.c_str(),
           static_cast<uint64_t>(kInfo.hubId));
      return pw::Status::AlreadyExists();
    }
  }
  mIdToEndpoint.insert({id, info});
  return pw::OkStatus();
}

pw::Result<std::vector<uint16_t>> HostHub::removeEndpoint(
    const EndpointId &id) {
  std::lock_guard lock(mManager.mLock);
  PW_TRY(checkValidLocked());
  if (auto it = mIdToEndpoint.find(id.id); it != mIdToEndpoint.end()) {
    if (mManager.mDataFlowManager) {
      // Remove any data flow state associated with this endpoint.
      if (auto result = mManager.mDataFlowManager->pruneEndpoint(id);
          !result.ok()) {
        LOGW("Failed to prune endpoint (0x%" PRIx64 ", 0x%" PRIx64
             ") from data flows: %d",
             static_cast<uint64_t>(id.hubId), static_cast<uint64_t>(id.id),
             result.status().code());
      }
    }

    // Remove and return any sessions associated with this endpoint.
    std::vector<uint16_t> sessions;
    for (const auto &[sessionId, session] : mIdToSession) {
      if (session.mHostEndpoint == id) {
        sessions.push_back(sessionId);
      }
    }
    for (auto sessionId : sessions) {
      mIdToSession.erase(sessionId);
    }
    mIdToEndpoint.erase(it);
    return sessions;
  }
  LOGE("Hub 0x%" PRIx64 " tried to remove unknown endpoint 0x%" PRIx64,
       static_cast<uint64_t>(kInfo.hubId), static_cast<uint64_t>(id.id));
  return pw::Status::NotFound();
}

pw::Result<std::pair<uint16_t, uint16_t>> HostHub::reserveSessionIdRange(
    uint16_t size) {
  std::lock_guard lock(mManager.mLock);
  PW_TRY(checkValidLocked());
  if (!size || size > kSessionIdMaxRange) {
    LOGE("Hub %" PRId64 " tried to allocate %" PRIu16 " session IDs",
         kInfo.hubId, size);
    return pw::Status::InvalidArgument();
  }
  if (mManager.mNextSessionId < kHostSessionIdBase ||
      USHRT_MAX - mManager.mNextSessionId + 1 < size) {
    LOGW("Could not allocate %" PRIu16 " session IDs, IDs exhausted", size);
    return pw::Status::ResourceExhausted();
  }
  mSessionIdRanges.push_back(
      {mManager.mNextSessionId, mManager.mNextSessionId + size - 1});
  mManager.mNextSessionId += size;
  return mSessionIdRanges.back();
}

pw::Status HostHub::openSession(const EndpointId &hostEndpoint,
                                const EndpointId &embeddedEndpoint,
                                uint16_t sessionId,
                                std::optional<std::string> serviceDescriptor,
                                bool hostInitiated) {
  bool shouldCloseStale = false;
  {
    std::lock_guard lock(mManager.mLock);
    PW_TRY(checkValidLocked());

    // Lookup the endpoints.
    PW_TRY(endpointExistsLocked(
        hostEndpoint, hostInitiated ? std::nullopt : serviceDescriptor));
    PW_TRY(mManager.embeddedEndpointExistsLocked(
        embeddedEndpoint, hostInitiated ? serviceDescriptor : std::nullopt));

    // Validate the session id.
    if (hostInitiated) {
      if (!sessionIdInRangeLocked(sessionId)) {
        LOGE("Session ID %" PRIu16 " out of range for hub %" PRId64, sessionId,
             kInfo.hubId);
        return pw::Status::OutOfRange();
      }
    } else if (sessionId >= kHostSessionIdBase) {
      LOGE("Remote endpoint (%" PRId64 ", %" PRId64
           ") attempting to start "
           "session with invalid ID %" PRIu16,
           embeddedEndpoint.hubId, embeddedEndpoint.id, sessionId);
      return pw::Status::InvalidArgument();
    }

    // Prune a stale session with this id if present.
    if (auto it = mIdToSession.find(sessionId); it != mIdToSession.end()) {
      Session &session = it->second;
      // If the session is in a valid state, prune it if it was not host
      // initiated and is pending a final ack from message router.
      if (!hostInitiated && !session.mPendingDestination &&
          session.mPendingMessageRouter) {
        shouldCloseStale = true;
        LOGD("Pruned session %" PRIu16, sessionId);
      } else if (hostInitiated && session.mHostEndpoint == hostEndpoint) {
        LOGE("Hub %" PRId64 " trying to override its own session %" PRIu16,
             kInfo.hubId, sessionId);
        return pw::Status::InvalidArgument();
      } else {
        LOGE("(host? %" PRId32 ") trying to override session ID %" PRIu16
             ", hub %" PRId64,
             hostInitiated, sessionId, kInfo.hubId);
        return pw::Status::AlreadyExists();
      }
      mIdToSession.erase(it);
    }

    // Create and map the new session.
    mIdToSession.emplace(
        std::piecewise_construct, std::forward_as_tuple(sessionId),
        std::forward_as_tuple(hostEndpoint, embeddedEndpoint, hostInitiated));
  }

  if (shouldCloseStale) {
    mCallback->onCloseEndpointSession(sessionId, Reason::UNSPECIFIED);
  }
  // Pass a request from a embedded endpoint to the host endpoint.
  if (!hostInitiated) {
    mCallback->onEndpointSessionOpenRequest(sessionId, hostEndpoint,
                                            embeddedEndpoint,
                                            std::move(serviceDescriptor));
  }
  return pw::OkStatus();
}

pw::Status HostHub::closeSession(uint16_t id, std::optional<Reason> reason) {
  {
    std::lock_guard lock(mManager.mLock);
    PW_TRY(checkValidLocked());
    auto it = mIdToSession.find(id);
    if (it == mIdToSession.end()) {
      LOGE("Closing unopened session %" PRIu16, id);
      return pw::Status::NotFound();
    }
    mIdToSession.erase(it);
  }

  if (reason) {
    mCallback->onCloseEndpointSession(id, *reason);
  }
  return pw::OkStatus();
}

pw::Status HostHub::checkSessionOpen(uint16_t id) {
  std::lock_guard lock(mManager.mLock);
  PW_TRY(checkValidLocked());
  return checkSessionOpenLocked(id);
}

pw::Status HostHub::ackSession(uint16_t id, bool hostAcked) {
  bool shouldNotify = false;
  {
    std::lock_guard lock(mManager.mLock);
    PW_TRY(checkValidLocked());
    PW_TRY_ASSIGN(Session * session, getSessionLocked(id));
    bool isHostSession = id >= kHostSessionIdBase;
    if (session->mPendingDestination) {
      if (isHostSession == hostAcked) {
        LOGE("Session %" PRIu16 " must be acked by other side (host? %" PRId32
             ")",
             id, !hostAcked);
        return pw::Status::PermissionDenied();
      }
      session->mPendingDestination = false;
      // Notify the initiator that the session has been opened.
      if (isHostSession) {
        shouldNotify = true;
      }
    } else if (session->mPendingMessageRouter) {
      if (hostAcked) {
        LOGE("Message router must ack session %" PRIu16, id);
        return pw::Status::PermissionDenied();
      }
      session->mPendingMessageRouter = false;
    } else {
      LOGE("Received unexpected ack on session %" PRIu16 ", host: %" PRId32, id,
           hostAcked);
    }
  }

  if (shouldNotify) {
    mCallback->onEndpointSessionOpenComplete(id);
  }
  return pw::OkStatus();
}

pw::Result<EndpointId> HostHub::getSessionEmbeddedEndpoint(uint16_t sessionId) {
  std::lock_guard lock(mManager.mLock);
  PW_TRY_ASSIGN(auto *session, getSessionLocked(sessionId));
  return session->mEmbeddedEndpoint;
}

pw::Result<EndpointId> HostHub::getSessionHostEndpoint(uint16_t sessionId) {
  std::lock_guard lock(mManager.mLock);
  PW_TRY_ASSIGN(auto *session, getSessionLocked(sessionId));
  return session->mHostEndpoint;
}

pw::Status HostHub::handleMessage(uint16_t sessionId, const Message &message) {
  {
    std::lock_guard lock(mManager.mLock);
    PW_TRY(checkValidLocked());
    PW_TRY(checkSessionOpenLocked(sessionId));
  }
  mCallback->onMessageReceived(sessionId, message);
  return pw::OkStatus();
}

pw::Status HostHub::handleMessageDeliveryStatus(
    uint16_t sessionId, const MessageDeliveryStatus &status) {
  {
    std::lock_guard lock(mManager.mLock);
    PW_TRY(checkValidLocked());
    PW_TRY(checkSessionOpenLocked(sessionId));
  }
  mCallback->onMessageDeliveryStatusReceived(sessionId, status);
  return pw::OkStatus();
}

pw::Result<DataFlowId> HostHub::addDataFlow(const EndpointId &source,
                                            const DataFlowInfo &info) {
  PW_TRY(mManager.checkDataFlowManager());
  std::lock_guard lock(mManager.mLock);
  PW_TRY(checkValidLocked());
  PW_TRY(endpointExistsLocked(source, /*serviceDescriptor=*/{}));
  return mManager.mDataFlowManager->addHostSourceDataFlow(source, info);
}

pw::Result<DataFlowSinkRegistrationParams> HostHub::addSinkToDataFlow(
    const DataFlowSinkRegistrationParams &params,
    const std::shared_ptr<IEndpointCommunication::IRegisterOffloadSinkCallback>
        &callback) {
  PW_TRY(mManager.checkDataFlowManager());
  DataFlowSinkRegistrationParams completeParams{
      .context = {.id = params.context.id},
      .sourceId = params.sourceId,
      .sinkId = params.sinkId,
      .msg = params.msg,
      .sessionId = params.sessionId};
  {
    // Validate the request and add the data flow to state.
    std::lock_guard lock(mManager.mLock);
    PW_TRY(checkValidLocked());
    PW_TRY(endpointExistsLocked(params.sourceId, /*serviceDescriptor=*/{}));
    PW_TRY(mManager.embeddedEndpointExistsLocked(params.sinkId,
                                                 /*serviceDescriptor=*/{}));
    if (params.sessionId != IEndpointCommunication::SESSION_ID_INVALID) {
      PW_TRY(checkSessionOpenLocked(params.sessionId));
    }
    PW_TRY_ASSIGN(auto result,
                  mManager.mDataFlowManager->addOffloadSink(params));
    completeParams.context.info = std::move(result.first);
    completeParams.context.sinkMetadataRegion = std::move(result.second);
  }
  // Request the metadata offset from the client outside of locks.
  auto status =
      callback->addSinkInRegion(completeParams.context.sinkMetadataRegion,
                                &completeParams.context.metadataOffsetBytes);
  std::lock_guard lock(mManager.mLock);
  if (!status.isOk()) {
    LOGE("Failed to add sink in region: %s", status.getDescription().c_str());
    PW_TRY(mManager.mDataFlowManager->removeSink(params.context.id,
                                                 params.sinkId));
    return pw::Status::Internal();
  }
  PW_TRY(mManager.mDataFlowManager->updateOffloadSinkMetadataOffset(
      params.context.id, params.sinkId,
      static_cast<uint32_t>(completeParams.context.metadataOffsetBytes)));
  // Validate the request again and assemble the complete registration
  // parameters.
  PW_TRY(checkValidLocked());
  PW_TRY(endpointExistsLocked(params.sourceId, /*serviceDescriptor=*/{}));
  PW_TRY(mManager.embeddedEndpointExistsLocked(params.sinkId,
                                               /*serviceDescriptor=*/{}));
  if (params.sessionId != IEndpointCommunication::SESSION_ID_INVALID) {
    PW_TRY(checkSessionOpenLocked(params.sessionId));
  }
  return completeParams;
}

pw::Status HostHub::handleAddSink(DataFlowSinkRegistrationParams &params) {
  PW_TRY(mManager.checkDataFlowManager());
  std::lock_guard lock(mManager.mLock);
  PW_TRY(checkValidLocked());
  PW_TRY(endpointExistsLocked(params.sinkId, /*serviceDescriptor=*/{}));
  PW_TRY(mManager.embeddedEndpointExistsLocked(params.sourceId,
                                               /*serviceDescriptor=*/{}));
  if (params.sessionId != IEndpointCommunication::SESSION_ID_INVALID) {
    PW_TRY(checkSessionOpenLocked(params.sessionId));
  }
  if (!params.context.info || !params.context.sinkMetadataRegion) {
    LOGE(
        "Host sink registration params do not include data flow or sink "
        "metadata region data");
    return pw::Status::InvalidArgument();
  }
  PW_TRY_ASSIGN(
      params.context,
      mManager.mDataFlowManager->addHostSink(
          params.context.id, params.sourceId, params.sinkId,
          params.context.info->region.id, params.context.sinkMetadataRegion->id,
          params.context.info->metadataOffsetBytes,
          params.context.metadataOffsetBytes));
  mCallback->onDataFlowHostSinkRegistered(params);
  return pw::OkStatus();
}

pw::Result<std::vector<EndpointId>> HostHub::removeDataFlow(
    const DataFlowId &dataFlowId) {
  PW_TRY(mManager.checkDataFlowManager());
  std::lock_guard lock(mManager.mLock);
  PW_TRY(checkValidLocked());
  return mManager.mDataFlowManager->removeDataFlow(dataFlowId)
      .transform([](std::pair<EndpointId, std::vector<EndpointId>> &&result) {
        return std::move(result.second);
      });
}

pw::Result<EndpointId> HostHub::removeSink(const DataFlowId &dataFlowId,
                                           const EndpointId &endpoint) {
  PW_TRY(mManager.checkDataFlowManager());
  std::lock_guard lock(mManager.mLock);
  PW_TRY(checkValidLocked());
  PW_TRY(endpointExistsLocked(endpoint, /*serviceDescriptor=*/{}));
  return mManager.mDataFlowManager->removeSink(dataFlowId, endpoint);
}

pw::Status HostHub::unregister() {
  // If unlinkFromManager() fails, onClientDeath() was already called for this
  // and we do not need to unlink the death recipient.
  PW_TRY(unlinkFromManager());
  if (mCookie != nullptr) {
    if (!mManager.mDeathRecipient->unlinkCallback(mCallback.get_shared_ptr(), mCookie).ok()) {
      LOGW("Process hosting hub %" PRId64 " died simultaneously with unregister",
           kInfo.hubId);
    }
  }
  return pw::OkStatus();
}

std::vector<EndpointInfo> HostHub::getEndpoints() const {
  std::vector<EndpointInfo> endpoints;
  std::lock_guard lock(mManager.mLock);
  for (const auto &[id, endpoint] : mIdToEndpoint) {
    endpoints.push_back(endpoint);
  }
  return endpoints;
}

pw::Status HostHub::unlinkFromManager() {
  std::lock_guard lock(mManager.mLock);
  PW_TRY(checkValidLocked());  // returns early if already unlinked
  // TODO(b/378545373): Release the session id range.
  if (mManager.mDataFlowManager) {
    // Clear all data flows state for endpoints on this hub.
    for (const auto &[id, endpoint] : mIdToEndpoint) {
      if (auto result = mManager.mDataFlowManager->pruneEndpoint(endpoint.id);
          !result.ok()) {
        LOGW("Failed to prune data flow state endpoint (%" PRId64 ", %" PRId64
             ") with %d",
             endpoint.id.hubId, endpoint.id.id, result.status().code());
      }
    }
  }
  mManager.mIdToHostHub.erase(kInfo.hubId);
  mUnlinked = true;
  return pw::OkStatus();
}

pw::Status HostHub::checkValidLocked() {
  if (!mCallback) {
    ALOGE("APIs invoked on hub %" PRId64
          " which was not successfully registered.",
          kInfo.hubId);
    return pw::Status::FailedPrecondition();
  }
  if (mUnlinked) {
    ALOGW("Hub %" PRId64 " went down mid-operation", kInfo.hubId);
    return pw::Status::Aborted();
  }
  return pw::OkStatus();
}

pw::Status HostHub::endpointExistsLocked(
    const EndpointId &id, std::optional<std::string> serviceDescriptor) {
  if (id.hubId != kInfo.hubId) {
    LOGE("Rejecting lookup on unowned endpoint (%" PRId64 ", %" PRId64
         ") from hub %" PRId64,
         id.hubId, id.id, kInfo.hubId);
    return pw::Status::InvalidArgument();
  }
  if (auto it = mIdToEndpoint.find(id.id); it != mIdToEndpoint.end()) {
    if (!serviceDescriptor) {
      return pw::OkStatus();
    }
    for (const auto &service : it->second.services) {
      if (service.serviceDescriptor == *serviceDescriptor) {
        return pw::OkStatus();
      }
    }
    LOGW("Endpoint (%" PRId64 ", %" PRId64 ") doesn't have service %s",
         id.hubId, id.id, serviceDescriptor->c_str());
  }
  return pw::Status::NotFound();
}

bool HostHub::sessionIdInRangeLocked(uint16_t id) {
  for (auto range : mSessionIdRanges) {
    if (id >= range.first && id <= range.second) {
      return true;
    }
  }
  return false;
}

pw::Status HostHub::checkSessionOpenLocked(uint16_t id) {
  PW_TRY_ASSIGN(Session * session, getSessionLocked(id));
  if (!session->mPendingDestination && !session->mPendingMessageRouter) {
    return pw::OkStatus();
  }
  LOGE("Session %" PRIu16 " is pending", id);
  return pw::Status::FailedPrecondition();
}

pw::Result<HostHub::Session *> HostHub::getSessionLocked(uint16_t id) {
  auto sessionIt = mIdToSession.find(id);
  if (sessionIt == mIdToSession.end()) {
    LOGE("Did not find expected session %" PRIu16 " in hub %" PRId64, id,
         kInfo.hubId);
    return pw::Status::NotFound();
  }
  return &sessionIt->second;
}

pw::Result<std::shared_ptr<HostHub>> MessageHubManager::createHostHub(
    std::shared_ptr<IEndpointCallback> callback, const HubInfo &info, uid_t uid,
    pid_t pid) {
  if (info.hubId == kContextHubServiceHubId && uid != kSystemServerUid) {
    LOGE("(pid %" PRId32 ", uid %" PRId32
         ") attempting to impersonate ContextHubService",
         pid, uid);
    return pw::Status::PermissionDenied();
  }
  std::lock_guard lock(mLock);
  if (mIdToHostHub.count(info.hubId)) {
    return pw::Status::AlreadyExists();
  }
  std::shared_ptr<HostHub> hub(new HostHub(*this, std::move(callback), info));
  if (!hub->mCallback) {
    return pw::Status::Internal();
  }
  mIdToHostHub.insert({info.hubId, hub});
  LOGI("Registered host hub %" PRId64, info.hubId);
  return hub;
}

std::shared_ptr<HostHub> MessageHubManager::getHostHub(int64_t id) {
  std::lock_guard lock(mLock);
  if (auto it = mIdToHostHub.find(id); it != mIdToHostHub.end()) {
    return it->second;
  }
  return {};
}

void MessageHubManager::forEachHostHub(std::function<void(HostHub &hub)> fn) {
  std::list<std::shared_ptr<HostHub>> hubs;
  {
    std::lock_guard lock(mLock);
    for (auto &[id, hub] : mIdToHostHub) {
      hubs.push_back(hub);
    }
  }
  for (auto &hub : hubs) {
    fn(*hub);
  }
}

void MessageHubManager::initEmbeddedState() {
  std::lock_guard lock(mLock);
  mIdToEmbeddedHub.clear();
  mIdToEmbeddedHubReady = true;
}

void MessageHubManager::clearEmbeddedState() {
  std::vector<ClosedSessionsNotification> notifications;
  std::vector<EndpointId> endpoints;
  std::vector<DataFlowPruneNotification> pruneNotifications;

  {
    std::lock_guard lock(mLock);
    mIdToEmbeddedHubReady = false;

    // Clear embedded hub state, caching the list of now removed endpoints.
    for (const auto &[hubId, hub] : mIdToEmbeddedHub) {
      for (const auto &[endpointId, endpoint] : hub.idToEndpoint) {
        if (endpoint.second) {
          endpoints.push_back(endpoint.first.id);
        }
      }
    }
    mIdToEmbeddedHub.clear();

    // Update data flow state for the removed endpoints and send any relevant
    // notifications.
    for (const auto &endpoint : endpoints) {
      appendDataFlowPruneNotificationsLocked(endpoint, pruneNotifications);
    }

    // For each host hub, close all sessions and send all removed endpoints.
    for (const auto &[hubId, hub] : mIdToHostHub) {
      ::android::base::ScopedLockAssertion lockAssertion(hub->mManager.mLock);
      std::vector<uint16_t> closedSessions;
      for (const auto &[sessionId, session] : hub->mIdToSession) {
        closedSessions.push_back(sessionId);
      }
      for (auto session : closedSessions) {
        hub->mIdToSession.erase(session);
      }
      notifications.push_back({
          .callback = hub->mCallback,
          .closedSessions = std::move(closedSessions),
      });
    }
  }

  // Call callbacks with lock released
  sendDataFlowPruneNotifications(pruneNotifications);

  for (const auto &notification : notifications) {
    for (auto sessionId : notification.closedSessions) {
      notification.callback->onCloseEndpointSession(sessionId, Reason::HUB_RESET);
    }
    notification.callback->onEndpointStopped(endpoints, Reason::HUB_RESET);
  }
}

bool MessageHubManager::addEmbeddedHub(const HubInfo &hub) {
  std::lock_guard lock(mLock);
  if (!mIdToEmbeddedHubReady) {
    LOGW("Skipping embedded hub registration before initEmbeddedState()");
    return false;
  }
  if (mIdToEmbeddedHub.count(hub.hubId)) {
    return false;
  }
  mIdToEmbeddedHub[hub.hubId].info = hub;
  return true;
}

void MessageHubManager::removeEmbeddedHub(int64_t id) {
  std::vector<ClosedSessionsNotification> notifications;
  std::vector<EndpointId> endpoints;
  std::vector<DataFlowPruneNotification> pruneNotifications;

  {
    std::lock_guard lock(mLock);
    auto it = mIdToEmbeddedHub.find(id);
    if (it == mIdToEmbeddedHub.end()) {
      return;
    }
    for (const auto &[endpointId, info] : it->second.idToEndpoint) {
      if (info.second) {
        endpoints.push_back(info.first.id);
      }
    }
    mIdToEmbeddedHub.erase(it);

    // Update data flow state for the removed endpoints and send any relevant
    // notifications.
    for (const auto &endpoint : endpoints) {
      appendDataFlowPruneNotificationsLocked(endpoint, pruneNotifications);
    }

    // For each host hub, determine which sessions if any are now closed and send
    // notifications as appropriate. Also send the list of removed endpoints.
    for (auto &[hostHubId, hub] : mIdToHostHub) {
      ::android::base::ScopedLockAssertion lockAssertion(hub->mManager.mLock);
      std::vector<uint16_t> closedSessions;
      for (const auto &[sessionId, session] : hub->mIdToSession) {
        if (session.mEmbeddedEndpoint.hubId == id) {
          closedSessions.push_back(sessionId);
        }
      }
      for (auto session : closedSessions) {
        hub->mIdToSession.erase(session);
      }
      notifications.push_back({
          .callback = hub->mCallback,
          .closedSessions = std::move(closedSessions),
      });
    }
  }

  // Call callbacks with lock released
  sendDataFlowPruneNotifications(pruneNotifications);

  for (const auto &notification : notifications) {
    for (auto sessionId : notification.closedSessions) {
      notification.callback->onCloseEndpointSession(sessionId, Reason::HUB_RESET);
    }
    notification.callback->onEndpointStopped(endpoints, Reason::HUB_RESET);
  }
}

std::vector<HubInfo> MessageHubManager::getEmbeddedHubs() const {
  std::lock_guard lock(mLock);
  std::vector<HubInfo> hubs;
  for (const auto &[id, hub] : mIdToEmbeddedHub) {
    hubs.push_back(hub.info);
  }
  return hubs;
}

bool MessageHubManager::addEmbeddedEndpoint(const EndpointInfo &endpoint) {
  std::lock_guard lock(mLock);
  if (!mIdToEmbeddedHubReady) {
    LOGW("Skipping embedded endpoint registration before initEmbeddedState()");
    return false;
  }
  return addEmbeddedEndpointLocked(endpoint);
}

void MessageHubManager::addEmbeddedEndpointService(const EndpointId &endpoint,
                                                   const Service &service) {
  std::lock_guard lock(mLock);
  if (!mIdToEmbeddedHubReady) {
    LOGW("Skipping embedded endpoint registration before initEmbeddedState()");
    return;
  }
  auto statusOrEndpoint = lookupEmbeddedEndpointLocked(endpoint);
  if (!statusOrEndpoint.ok()) {
    return;
  }
  if ((*statusOrEndpoint)->second) {
    LOGE("Adding service to embedded endpoint after ready");
    return;
  }
  (*statusOrEndpoint)->first.services.push_back(service);
}

void MessageHubManager::setEmbeddedEndpointReady(const EndpointId &id) {
  std::vector<SafeEndpointCallback> callbacks;
  EndpointInfo endpointInfo;
  {
    std::lock_guard lock(mLock);
    if (!mIdToEmbeddedHubReady) {
      LOGW("Skipping embedded endpoint registration before initEmbeddedState()");
      return;
    }
    auto statusOrEndpoint = lookupEmbeddedEndpointLocked(id);
    if (!statusOrEndpoint.ok() || (*statusOrEndpoint)->second) {
      return;
    }
    (*statusOrEndpoint)->second = true;
    endpointInfo = (*statusOrEndpoint)->first;
    for (auto &[hostHubId, hub] : mIdToHostHub) {
      callbacks.push_back(hub->mCallback);
    }
  }

  for (const auto &callback : callbacks) {
    callback->onEndpointStarted({endpointInfo});
  }
}

std::vector<EndpointInfo> MessageHubManager::getEmbeddedEndpoints() const {
  std::lock_guard lock(mLock);
  std::vector<EndpointInfo> endpoints;
  for (const auto &[id, hub] : mIdToEmbeddedHub) {
    for (const auto &[endptId, endptInfo] : hub.idToEndpoint) {
      if (endptInfo.second) {
        endpoints.push_back(endptInfo.first);
      }
    }
  }
  return endpoints;
}

void MessageHubManager::removeEmbeddedEndpoint(const EndpointId &id) {
  std::vector<ClosedSessionsNotification> notifications;
  std::vector<DataFlowPruneNotification> pruneNotifications;

  {
    std::lock_guard lock(mLock);
    auto hubIt = mIdToEmbeddedHub.find(id.hubId);
    if (hubIt == mIdToEmbeddedHub.end()) {
      return;
    }
    if (!hubIt->second.idToEndpoint.erase(id.id)) {
      return;
    }

    // Update data flow state for the removed endpoint and send any relevant
    // notifications.
    appendDataFlowPruneNotificationsLocked(id, pruneNotifications);

    // For each host hub, determine which sessions if any are now closed and send
    // notifications as appropriate. Also send the removed endpoint notification.
    for (auto &[hostHubId, hub] : mIdToHostHub) {
      ::android::base::ScopedLockAssertion lockAssertion(hub->mManager.mLock);
      std::vector<uint16_t> closedSessions;
      for (const auto &[sessionId, session] : hub->mIdToSession) {
        if (session.mEmbeddedEndpoint == id) {
          closedSessions.push_back(sessionId);
        }
      }
      for (auto session : closedSessions) {
        hub->mIdToSession.erase(session);
      }
      notifications.push_back({
          .callback = hub->mCallback,
          .closedSessions = std::move(closedSessions),
      });
    }
  }

  // Call callbacks with lock released
  sendDataFlowPruneNotifications(pruneNotifications);

  for (const auto &notification : notifications) {
    for (auto sessionId : notification.closedSessions) {
      notification.callback->onCloseEndpointSession(sessionId,
                                                     Reason::ENDPOINT_GONE);
    }
    notification.callback->onEndpointStopped({id}, Reason::ENDPOINT_GONE);
  }
}

void MessageHubManager::removeEmbeddedSourceDataFlow(DataFlowId dataFlowId) {
  if (!checkDataFlowManager().ok()) {
    return;
  }
  struct Notification {
    SafeEndpointCallback callback;
    EndpointId source;
    std::vector<EndpointId> sinks;
  };
  std::vector<Notification> notifications;

  {
    std::lock_guard lock(mLock);
    auto hubIt = mIdToEmbeddedHub.find(dataFlowId.hubId);
    if (hubIt == mIdToEmbeddedHub.end()) {
      LOGW("Could not find embedded source data flow (0x%" PRIx64 ", %" PRId32
           ")",
           dataFlowId.hubId, dataFlowId.id);
      return;
    }
    auto result = mDataFlowManager->removeDataFlow(dataFlowId);
    if (!result.ok()) {
      LOGW("Could not remove embedded source data flow (0x%" PRIx64 ", %" PRId32
           ") with status %d",
           dataFlowId.hubId, dataFlowId.id, result.status().code());
      return;
    }
    auto [source, sinks] = std::move(result.value());
    auto hubIdToSinks = mapEndpointsByHostHubIdLocked(sinks);
    for (auto &[hubId, hubAndSinks] : hubIdToSinks) {
      auto &[hub, hubSinks] = hubAndSinks;
      notifications.push_back({
          .callback = hub->mCallback,
          .source = source,
          .sinks = std::move(hubSinks),
      });
    }
  }

  for (const auto &notification : notifications) {
    notification.callback->onDataFlowOffloadEndpointUnregistered(
        dataFlowId, notification.source, notification.sinks);
  }
}

void MessageHubManager::removeDataFlowEmbeddedSink(DataFlowId dataFlowId,
                                                   EndpointId sink) {
  if (!checkDataFlowManager().ok()) {
    return;
  }
  SafeEndpointCallback callback;
  std::vector<EndpointId> source;

  {
    std::lock_guard lock(mLock);
    auto hubIt = mIdToHostHub.find(dataFlowId.hubId);
    if (hubIt == mIdToHostHub.end()) {
      LOGW("Could not find hub containing data flow (0x%" PRIx64 ", %" PRId32
           ")",
           dataFlowId.hubId, dataFlowId.id);
      return;
    }
    auto result = mDataFlowManager->removeSink(dataFlowId, sink);
    if (!result.ok()) {
      LOGW("Could not remove sink (0x%" PRIx64 ", 0x%" PRIx64
           ") from data flow (0x%" PRIx64 ", %" PRId32 ") with status %d",
           sink.hubId, sink.id, dataFlowId.hubId, dataFlowId.id,
           result.status().code());
      return;
    }
    source = {*result};
    callback = hubIt->second->mCallback;
  }

  callback->onDataFlowOffloadEndpointUnregistered(dataFlowId, sink, source);
}

MessageHubManager::RealDeathRecipient::RealDeathRecipient() {
  mDeathRecipient = ndk::ScopedAIBinder_DeathRecipient(
      AIBinder_DeathRecipient_new(&MessageHubManager::onClientDeath));
  AIBinder_DeathRecipient_setOnUnlinked(
      mDeathRecipient.get(), /*onUnlinked= */ [](void *cookie) {
        LOGD("Callback is unlinked. Releasing the death recipient cookie.");
        delete static_cast<HostHub::DeathRecipientCookie *>(cookie);
      });
}

pw::Status MessageHubManager::RealDeathRecipient::linkCallback(
    const std::shared_ptr<IEndpointCallback> &callback,
    HostHub::DeathRecipientCookie *cookie) {
  return AIBinder_linkToDeath(callback->asBinder().get(), mDeathRecipient.get(),
                              cookie) == STATUS_OK
             ? pw::OkStatus()
             : pw::Status::Internal();
}

pw::Status MessageHubManager::RealDeathRecipient::unlinkCallback(
    const std::shared_ptr<IEndpointCallback> &callback,
    HostHub::DeathRecipientCookie *cookie) {
  return AIBinder_unlinkToDeath(callback->asBinder().get(),
                                mDeathRecipient.get(), cookie) == STATUS_OK
             ? pw::OkStatus()
             : pw::Status::NotFound();
}

bool MessageHubManager::RealDeathRecipient::isRemote(
    const std::shared_ptr<IEndpointCallback> &callback) {
  return AIBinder_isRemote(callback->asBinder().get());
}

void MessageHubManager::onClientDeath(void *cookie) {
  auto *cookieData = reinterpret_cast<HostHub::DeathRecipientCookie *>(cookie);
  LOGW("Process hosting hub %" PRId64 " died", cookieData->hubId);
  MessageHubManager *manager = cookieData->manager;
  std::shared_ptr<HostHub> hub = manager->getHostHub(cookieData->hubId);
  // NOTE: if IEndpointCommunication.unregister() was called simultaneously, hub
  // may be null or unlinkFromManager() may fail.
  if (hub) {
    manager->mHostHubDownCb([hubPtr = hub.get()]() -> pw::Result<int64_t> {
      PW_TRY(hubPtr->unlinkFromManager());
      return hubPtr->id();
    });
  }
}

bool MessageHubManager::addEmbeddedEndpointLocked(
    const EndpointInfo &endpoint) {
  auto &hubEntry = mIdToEmbeddedHub[endpoint.id.hubId];
  // TODO(b/425440067): Remove this hack once the race conditions in
  // hub/endpoint registration are addressed.
  if (hubEntry.info.hubId != endpoint.id.hubId) {
    LOGW("Creating placeholder hub for new embedded endpoint.");
    hubEntry.info.hubId = endpoint.id.hubId;
  }
  return hubEntry.idToEndpoint.insert({endpoint.id.id, {endpoint, false}})
      .second;
  // auto it = mIdToEmbeddedHub.find(endpoint.id.hubId);
  // if (it == mIdToEmbeddedHub.end()) {
  //   LOGW("Could not find hub %" PRId64 " for endpoint %" PRId64,
  //        endpoint.id.hubId, endpoint.id.id);
  //   return;
  // }
  // it->second.idToEndpoint.insert({endpoint.id.id, {endpoint, false}});
}

pw::Status MessageHubManager::embeddedEndpointExistsLocked(
    const EndpointId &id, std::optional<std::string> serviceDescriptor) {
  PW_TRY_ASSIGN(const auto *endpoint, lookupEmbeddedEndpointLocked(id));
  if (!endpoint->second) {
    LOGW("Accessing remote endpoint (%" PRId64 ", %" PRId64 ") before ready",
         id.hubId, id.id);
    return pw::Status::NotFound();
  }
  if (!serviceDescriptor) {
    return pw::OkStatus();
  }
  for (const auto &service : endpoint->first.services) {
    if (service.serviceDescriptor == *serviceDescriptor) {
      return pw::OkStatus();
    }
  }
  LOGW("Endpoint (%" PRId64 ", %" PRId64 ") doesn't have service %s", id.hubId,
       id.id, serviceDescriptor->c_str());
  return pw::Status::NotFound();
}

pw::Result<std::pair<EndpointInfo, bool> *>
MessageHubManager::lookupEmbeddedEndpointLocked(const EndpointId &id) {
  auto hubIt = mIdToEmbeddedHub.find(id.hubId);
  if (hubIt != mIdToEmbeddedHub.end()) {
    auto it = hubIt->second.idToEndpoint.find(id.id);
    if (it != hubIt->second.idToEndpoint.end()) {
      return &(it->second);
    }
  }
  LOGW("Could not find remote endpoint (%" PRId64 ", %" PRId64 ")", id.hubId,
       id.id);
  return pw::Status::NotFound();
}

void MessageHubManager::appendDataFlowPruneNotificationsLocked(
    const EndpointId &prunedEndpoint,
    std::vector<DataFlowPruneNotification> &notifications) {
  if (!mDataFlowManager) {
    return;
  }
  auto statusOrPruned = mDataFlowManager->pruneEndpoint(prunedEndpoint);
  if (statusOrPruned.ok()) {
    for (const auto &prunedDataFlowEntry : statusOrPruned.value()) {
      auto hubIdToEndpoints =
          mapEndpointsByHostHubIdLocked(prunedDataFlowEntry.endpoints);
      for (auto &[hubId, hubAndEndpoints] : hubIdToEndpoints) {
        auto &[hub, endpoints] = hubAndEndpoints;
        notifications.push_back({
            .callback = hub->mCallback,
            .dataFlowId = prunedDataFlowEntry.dataFlowId,
            .prunedEndpoint = prunedEndpoint,
            .endpointsToNotify = std::move(endpoints),
        });
      }
    }
  } else {
    LOGW("Could not prune data flows for endpoint (0x%" PRIx64 ", 0x%" PRIx64
         ") with status %d",
         prunedEndpoint.hubId, prunedEndpoint.id,
         statusOrPruned.status().code());
  }
}

void MessageHubManager::sendDataFlowPruneNotifications(
    const std::vector<DataFlowPruneNotification> &notifications) {
  for (const auto &notification : notifications) {
    notification.callback->onDataFlowOffloadEndpointUnregistered(
        notification.dataFlowId, notification.prunedEndpoint,
        notification.endpointsToNotify);
  }
}

std::unordered_map<int64_t, std::pair<HostHub *, std::vector<EndpointId>>>
MessageHubManager::mapEndpointsByHostHubIdLocked(
    const std::vector<EndpointId> &endpoints) {
  std::unordered_map<int64_t, std::pair<HostHub *, std::vector<EndpointId>>>
      hubIdToEndpoints;
  for (const auto &endpoint : endpoints) {
    if (auto it = hubIdToEndpoints.find(endpoint.hubId);
        it != hubIdToEndpoints.end()) {
      it->second.second.push_back(endpoint);
    } else {
      auto hubIt = mIdToHostHub.find(endpoint.hubId);
      if (hubIt == mIdToHostHub.end()) {
        LOG_ALWAYS_FATAL("Expected hub 0x%" PRIx64 " not found",
                         endpoint.hubId);
      }
      hubIdToEndpoints[endpoint.hubId] = std::make_pair(
          hubIt->second.get(), std::vector<EndpointId>{endpoint});
    }
  }
  return hubIdToEndpoints;
}

pw::Status MessageHubManager::checkDataFlowManager() const {
  if (!mDataFlowManager) {
    LOGE("DataFlowManager was not initialized");
    return pw::Status::FailedPrecondition();
  }
  return pw::OkStatus();
}

}  // namespace android::hardware::contexthub::common::implementation
