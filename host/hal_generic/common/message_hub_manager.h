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

#include <unistd.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include <aidl/android/hardware/contexthub/IContextHub.h>
#include <android-base/thread_annotations.h>

#include "aidl/android/hardware/contexthub/DataFlowSinkRegistrationParams.h"
#include "data_flow_manager.h"
#include "pw_result/result.h"
#include "pw_status/status.h"

namespace android::hardware::contexthub::common::implementation {

using ::aidl::android::hardware::contexthub::DataFlowId;
using ::aidl::android::hardware::contexthub::DataFlowInfo;
using ::aidl::android::hardware::contexthub::DataFlowSinkRegistrationParams;
using ::aidl::android::hardware::contexthub::EndpointId;
using ::aidl::android::hardware::contexthub::EndpointInfo;
using ::aidl::android::hardware::contexthub::HubInfo;
using ::aidl::android::hardware::contexthub::IEndpointCallback;
using ::aidl::android::hardware::contexthub::IEndpointCommunication;
using ::aidl::android::hardware::contexthub::Message;
using ::aidl::android::hardware::contexthub::MessageDeliveryStatus;
using ::aidl::android::hardware::contexthub::Reason;
using ::aidl::android::hardware::contexthub::Service;

/**
 * Stores host and embedded MessageHub objects and maintains global mappings.
 */
class MessageHubManager {
 public:
  // A wrapper for std::shared_ptr<IEndpointCallback> that uses Clang Thread Safety
  // Analysis to ensure that callback methods are not invoked while holding mLock.
  class SafeEndpointCallback {
   public:
    SafeEndpointCallback(std::shared_ptr<IEndpointCallback> callback,
                         MessageHubManager &manager)
        : mCallback(std::move(callback)), mManager(&manager) {}

    SafeEndpointCallback() : mCallback(nullptr), mManager(nullptr) {}

    bool isNull() const { return mCallback == nullptr; }
    explicit operator bool() const { return mCallback != nullptr; }

    IEndpointCallback* operator->() const EXCLUDES(mManager->mLock) {
      return mCallback.get();
    }
    IEndpointCallback* get() const EXCLUDES(mManager->mLock) {
      return mCallback.get();
    }

    std::shared_ptr<IEndpointCallback> get_shared_ptr() const
        EXCLUDES(mManager->mLock) {
      return mCallback;
    }

   private:
    std::shared_ptr<IEndpointCallback> mCallback;
    MessageHubManager *mManager;
  };

  /**
   * Represents a host-side MessageHub. Clients of the IContextHub (V4+)
   * interface each get a HostHub instance.
   */
  class HostHub {
   public:
    ~HostHub() = default;

    /**
     * Adds an endpoint to this message hub
     *
     * @param info Description of the endpoint
     * @return pw::OkStatus() on success
     */
    pw::Status addEndpoint(const EndpointInfo &info) EXCLUDES(mManager.mLock);

    /**
     * Removes an endpoint from this message hub
     *
     * @param info Id of endpoint to remove
     * @return List of sessions to prune on success
     */
    pw::Result<std::vector<uint16_t>> removeEndpoint(const EndpointId &info)
        EXCLUDES(mManager.mLock);

    /**
     * Reserves a session id range to be used by this message hub
     *
     * @param size The size of this range, max 1024
     * @return A pair of the smallest and largest id in the range on success
     */
    pw::Result<std::pair<uint16_t, uint16_t>> reserveSessionIdRange(
        uint16_t size) EXCLUDES(mManager.mLock);

    /**
     * Opens a session between the given endpoints with given session id
     *
     * The session is pending until updated by the destination endpoint.
     *
     * @param hostEndpoint The id of an endpoint hosted by this hub
     * @param embeddedEndpoint The id of the embedded endpoint
     * @param sessionId The id to be used for this session. Must be in the range
     * allocated to this hub
     * @param serviceDescriptor Optional service for the session
     * @param hostInitiated true if the request came from a host endpoint
     * @return pw::OkStatus() on success.
     */
    pw::Status openSession(const EndpointId &hostEndpoint,
                           const EndpointId &embeddedEndpoint,
                           uint16_t sessionId,
                           std::optional<std::string> serviceDescriptor,
                           bool hostInitiated) EXCLUDES(mManager.mLock);

    /**
     * Acks a pending session.
     *
     * @param id Session id
     * @param hostAcked true if a host endpoint is acking the session
     * @return pw::OkStatus() on success
     */
    pw::Status ackSession(uint16_t id, bool hostAcked) EXCLUDES(mManager.mLock);

    /**
     * Checks that a session is open.
     *
     * @param id Session id
     * @return pw::OkStatus() on success
     */
    pw::Status checkSessionOpen(uint16_t id) EXCLUDES(mManager.mLock);

    /**
     * Removes the given session and any local and global mappings
     *
     * @param id The session id
     * @param reason If present, reason for closing to be passed to the host
     * endpoint
     * @return pw::OkStatus() on success
     */
    pw::Status closeSession(uint16_t id, std::optional<Reason> reason = {})
        EXCLUDES(mManager.mLock);

    /**
     * Forwards a message to an endpoint on this hub.
     *
     * @param id The session in which the message was sent
     * @param message The message
     * @return pw::OkStatus() on success
     */
    pw::Status handleMessage(uint16_t sessionId, const Message &message)
        EXCLUDES(mManager.mLock);

    /**
     * Forwards a message delivery status to an endpoint on this hub.
     *
     * @param id The session in which the message was sent
     * @param status The message delivery status
     * @return pw::OkStatus() on success
     */
    pw::Status handleMessageDeliveryStatus(uint16_t sessionId,
                                           const MessageDeliveryStatus &status)
        EXCLUDES(mManager.mLock);

    /**
     * Adds a data flow whose source is an endpoint on this hub to this hub.
     *
     * @param source The source endpoint.
     * @param info The data flow info.
     * @return The data flow id on success.
     */
    pw::Result<DataFlowId> addDataFlow(const EndpointId &source,
                                       const DataFlowInfo &info)
        EXCLUDES(mManager.mLock);

    /**
     * Adds an embedded endpoint as a sink on a data flow added to this hub.
     *
     * If a session id is provided in the registration parameters, verifies that
     * the session is open between the two endpoints.
     *
     * @param params The parameters for sink registration.
     * @return A copy of the DataFlowSinkRegistrationParams with all of the
     * fields populated except for any file descriptors.
     */
    pw::Result<DataFlowSinkRegistrationParams> addSinkToDataFlow(
        const DataFlowSinkRegistrationParams &params,
        const std::shared_ptr<
            IEndpointCommunication::IRegisterOffloadSinkCallback> &callback)
        EXCLUDES(mManager.mLock);

    /**
     * Handles a request to add an endpoint on this hub as a sink on a data flow
     * with an embedded source endpoint.
     *
     * If a session id is provided in the registration params, verifies that the
     * session is open between the two endpoints.
     *
     * @param params The parameters for sink registration.
     * @return pw::OkStatus() on success.
     */
    pw::Status handleAddSink(DataFlowSinkRegistrationParams &params)
        EXCLUDES(mManager.mLock);

    /**
     * Removes a data flow added to this hub.
     *
     * @param dataFlowId The data flow id.
     * @return The list of endpoints to notify on success.
     */
    pw::Result<std::vector<EndpointId>> removeDataFlow(
        const DataFlowId &dataFlowId) EXCLUDES(mManager.mLock);

    /**
     * Removes an endpoint on this hub from an embedded source data flow.
     *
     * @param dataFlowId The data flow id.
     * @param endpoint The endpoint to remove from the data flow.
     * @return The embedded source endpoint to notify.
     */
    pw::Result<EndpointId> removeSink(const DataFlowId &dataFlowId,
                                      const EndpointId &endpoint)
        EXCLUDES(mManager.mLock);

    /**
     * Unregisters this HostHub.
     *
     * @return pw::OkStatus() if the host hub was successfully initialized and
     * not yet unregistered.
     */
    pw::Status unregister() EXCLUDES(mManager.mLock);

    /**
     * Returns the list of endpoints registered on this hub.
     */
    std::vector<EndpointInfo> getEndpoints() const;

    /**
     * Returns the Message Hub info
     */
    const HubInfo &info() const {
      return kInfo;
    }

    /**
     * Returns the registered id of this message hub.
     */
    int64_t id() const {
      return kInfo.hubId;
    }

    /**
     * Gets the embedded endpoint ID of the input session..
     *
     * @param sessionId The session ID to query.
     * @return The embedded endpoint ID of this session.
     */
    pw::Result<EndpointId> getSessionEmbeddedEndpoint(uint16_t sessionId);

    /**
     * Gets the host endpoint ID of the input session.
     *
     * @param sessionId The session ID to query.
     * @return The host endpoint ID of this session.
     */
    pw::Result<EndpointId> getSessionHostEndpoint(uint16_t sessionId);

   private:
    friend class MessageHubManager;
    friend class MessageHubManagerTest;

    // Reresents a session between a host and embedded endpoint.
    //
    // A Session is created on an openSession() request (triggered either by a
    // local or remote endpoint) with mPendingDestination unset via a call to
    // ackSession*() from the destination endpoint. For Sessions started by
    // embedded endpoints, an additional ackSession*() must be received from the
    // CHRE MessageRouter after passing it the ack from the destination host
    // endpoint. This unsets mPendingMessageRouter. A session is only open for
    // messages once both mPendingDestination and mPendingMessageRouter are
    // unset.
    struct Session {
      EndpointId mHostEndpoint;
      EndpointId mEmbeddedEndpoint;
      bool mPendingDestination = true;
      bool mPendingMessageRouter;

      Session(const EndpointId &hostEndpoint,
              const EndpointId &embeddedEndpoint, bool hostInitiated)
          : mHostEndpoint(hostEndpoint),
            mEmbeddedEndpoint(embeddedEndpoint),
            mPendingMessageRouter(!hostInitiated) {}
    };

    // Cookie associated with each registered client callback.
    struct DeathRecipientCookie {
      MessageHubManager *manager;
      int64_t hubId;
    };

    static constexpr uint16_t kSessionIdMaxRange = 1024;

    static constexpr int64_t kHubIdInvalid = 0;

    HostHub(MessageHubManager &manager,
            std::shared_ptr<IEndpointCallback> callback, const HubInfo &info);

    // Unlinks this hub from the manager, destroying internal references.
    // Propagates the unlinking to CHRE. If already unlinked, returns early with
    // error.
    pw::Status unlinkFromManager() EXCLUDES(mManager.mLock);

    // Returns pw::OkStatus() if the hub is in a valid state.
    pw::Status checkValidLocked() REQUIRES(mManager.mLock);

    // Returns pw::OkStatus() if the given endpoint (with service if given)
    // exists on this hub.
    pw::Status endpointExistsLocked(
        const EndpointId &id, std::optional<std::string> serviceDescriptor)
        REQUIRES(mManager.mLock);

    // Returns pw::OkStatus() if the session id is in range for this hub.
    bool sessionIdInRangeLocked(uint16_t id) REQUIRES(mManager.mLock);

    // Returns pw::OkStatus() if the session is open.
    pw::Status checkSessionOpenLocked(uint16_t id) REQUIRES(mManager.mLock);

    // Returns a pointer to the session with given id.
    pw::Result<Session *> getSessionLocked(uint16_t id)
        REQUIRES(mManager.mLock);

    MessageHubManager &mManager;
    SafeEndpointCallback mCallback;  // Callback to client.
    DeathRecipientCookie *mCookie = nullptr;  // Death cookie associated with mCallback.
    const HubInfo kInfo;            // Details of this hub.

    // Used to lookup a host endpoint.
    std::unordered_map<int64_t, EndpointInfo> mIdToEndpoint
        GUARDED_BY(mManager.mLock);

    // Used to lookup state for sessions including an endpoint on this hub.
    std::unordered_map<uint16_t, Session> mIdToSession
        GUARDED_BY(mManager.mLock);

    // Session id ranges allocated to this HostHub. The ranges are stored as a
    // pair of the lowest and highest id in the range.
    std::vector<std::pair<uint16_t, uint16_t>> mSessionIdRanges
        GUARDED_BY(mManager.mLock);

    // Set in unlinkFromManager().
    bool mUnlinked GUARDED_BY(mManager.mLock) = false;
  };

  /**
   * Callback registered to pass up the id of a host hub which disconnected.
   * This callback is invoked with no locks held and given a function argument
   * that calls back into MessageHubManager. This allows ContextHubV4Impl to do
   * any higher level synchronization before invoking the argument.
   *
   * @param unlinkFn Function to unlink the host hub from the manager and return
   * its id.
   */
  using HostHubDownCb =
      std::function<void(std::function<pw::Result<int64_t>()> unlinkFn)>;

  // The base session id for sessions initiated from host endpoints.
  static constexpr uint16_t kHostSessionIdBase = 0x8000;

  explicit MessageHubManager(
      const std::shared_ptr<DataFlowManager> &dataFlowManager, HostHubDownCb cb)
      : mDataFlowManager(dataFlowManager),
        mHostHubDownCb(std::move(cb)),
        mDeathRecipient(std::make_unique<RealDeathRecipient>()) {}
  ~MessageHubManager() = default;

  /**
   * Registers a new client, creating a HostHub instance for it
   *
   * @param callback Interface for communicating with the client
   * @param info Details of the hub being registered
   * @param uid The UID of the client
   * @param pid The PID of the client
   * @return On success, shared_ptr to the HostHub instance
   */
  pw::Result<std::shared_ptr<HostHub>> createHostHub(
      std::shared_ptr<IEndpointCallback> callback, const HubInfo &info,
      uid_t uid, pid_t pid) EXCLUDES(mLock);

  /**
   * Retrieves a HostHub instance given its id
   *
   * @param id The HostHub id
   * @return shared_ptr to the HostHub instance, nullptr if not found
   */
  std::shared_ptr<HostHub> getHostHub(int64_t id) EXCLUDES(mLock);

  /**
   * Apply the given function to each host hub.
   *
   * @param fn The function to apply.
   */
  void forEachHostHub(std::function<void(HostHub &hub)> fn) EXCLUDES(mLock);

  /**
   * Wipes and marks the embedded state cache ready.
   *
   * This should only be called once during startup as it invalidates session
   * state (i.e. existing sessions will be pruned).
   */
  void initEmbeddedState() EXCLUDES(mLock);

  /**
   * Clears cache of embedded state and closes all sessions.
   *
   * Called on CHRE disconnection. Invalidates the cache. initEmbeddedState()
   * must be called again before sessions can be established.
   */
  void clearEmbeddedState() EXCLUDES(mLock);

  /**
   * Adds the given hub to the cache
   *
   * @param hub The hub to add
   * @return true iff the hub was newly cached
   */
  bool addEmbeddedHub(const HubInfo &hub) EXCLUDES(mLock);

  /**
   * Removes the hub with given id from the cache
   *
   * @param id The id of the hub to remove
   */
  void removeEmbeddedHub(int64_t id) EXCLUDES(mLock);

  /**
   * Returns the cached list of embedded message hubs
   *
   * @return HubInfo for every embedded message hub
   */
  std::vector<HubInfo> getEmbeddedHubs() const EXCLUDES(mLock);

  /**
   * Adds an embedded endpoint to the cache
   *
   * @param endpoint The endpoint to add
   * @return true iff the endpoint was newly cached
   */
  bool addEmbeddedEndpoint(const EndpointInfo &endpoint);

  /**
   * Adds a service to an embedded endpoint in the cache
   *
   * Ignored if the endpoint is already marked ready
   *
   * @param endpoint the new endpoint being updated
   * @param service the service being added
   */
  void addEmbeddedEndpointService(const EndpointId &endpoint,
                                  const Service &service);

  /**
   * Sets the ready flag on an embedded endpoint
   *
   * @param id The id of the endpoint to remove
   */
  void setEmbeddedEndpointReady(const EndpointId &endpoint);

  /**
   * Removes an embedded endpoint from the cache
   *
   * @param id The id of the endpoint to remove
   */
  void removeEmbeddedEndpoint(const EndpointId &endpoint);

  /**
   * Returns a list of embedded endpoints
   *
   * @return EndpointInfo for every embedded endpoint
   */
  std::vector<EndpointInfo> getEmbeddedEndpoints() const EXCLUDES(mLock);

  /**
   * Removes state for an embedded source data flow.
   *
   * Notifies any host-side sinks on the data flow.
   *
   * @param dataFlowId The data flow id
   */
  void removeEmbeddedSourceDataFlow(DataFlowId dataFlowId) EXCLUDES(mLock);

  /**
   * Removes state for an embedded sink on a host source data flow.
   *
   * Notifies the source endpoint of the data flow.
   *
   * @param dataFlowId The data flow id
   * @param sink The sink endpoint to remove
   */
  void removeDataFlowEmbeddedSink(DataFlowId dataFlowId, EndpointId sink)
      EXCLUDES(mLock);

 private:
  friend class MessageHubManagerTest;

  // Callback invoked when a client goes down.
  using UnlinkToDeathFn = std::function<bool(
      const std::shared_ptr<IEndpointCallback> &callback, void *cookie)>;

  // Base class for a Binder DeathRecipient wrapper so that this functionality
  // can be mocked in unit tests.
  class DeathRecipient {
   public:
    virtual ~DeathRecipient() = default;

    virtual pw::Status linkCallback(
        const std::shared_ptr<IEndpointCallback> &callback,
        HostHub::DeathRecipientCookie *cookie) = 0;

    virtual pw::Status unlinkCallback(
        const std::shared_ptr<IEndpointCallback> &callback,
        HostHub::DeathRecipientCookie *cookie) = 0;

    virtual bool isRemote(
        const std::shared_ptr<IEndpointCallback> &callback) = 0;

   protected:
    DeathRecipient() = default;
  };

  // Real implementation of DeathRecipient.
  class RealDeathRecipient : public DeathRecipient {
   public:
    RealDeathRecipient();
    RealDeathRecipient(RealDeathRecipient &&) = default;
    RealDeathRecipient &operator=(RealDeathRecipient &&) = default;
    virtual ~RealDeathRecipient() = default;

    pw::Status linkCallback(const std::shared_ptr<IEndpointCallback> &callback,
                            HostHub::DeathRecipientCookie *cookie) override;

    pw::Status unlinkCallback(
        const std::shared_ptr<IEndpointCallback> &callback,
        HostHub::DeathRecipientCookie *cookie) override;

    bool isRemote(
        const std::shared_ptr<IEndpointCallback> &callback) override;

   private:
    ndk::ScopedAIBinder_DeathRecipient mDeathRecipient;
  };

  // Represents an embedded MessageHub. Stores the hub details as well as a map
  // of all endpoints hosted by the hub.
  struct EmbeddedHub {
    std::unordered_map<int64_t, std::pair<EndpointInfo, bool>> idToEndpoint;
    HubInfo info;
  };

  struct ClosedSessionsNotification {
    SafeEndpointCallback callback;
    std::vector<uint16_t> closedSessions;
  };

  struct DataFlowPruneNotification {
    SafeEndpointCallback callback;
    DataFlowId dataFlowId;
    EndpointId prunedEndpoint;
    std::vector<EndpointId> endpointsToNotify;
  };

  // The hub id reserved for the ContextHub service.
  static constexpr int64_t kContextHubServiceHubId = 0x416e64726f696400;

  // The Linux uid of the system_server.
  static constexpr uid_t kSystemServerUid = 1000;

  // Invoked on client death. Cleans up references to the client.
  static void onClientDeath(void *cookie);

  // Constructor used by tests to inject a mock DeathRecipient.
  MessageHubManager(const std::shared_ptr<DataFlowManager> &dataFlowManager,
                    std::unique_ptr<DeathRecipient> deathRecipient,
                    HostHubDownCb cb)
      : mDataFlowManager(dataFlowManager),
        mHostHubDownCb(std::move(cb)),
        mDeathRecipient(std::move(deathRecipient)) {}

  // Adds an embedded endpoint to the cache.
  bool addEmbeddedEndpointLocked(const EndpointInfo &endpoint) REQUIRES(mLock);

  // Returns pw::OkStatus() if the given embedded endpoint (with service, if
  // given), is in the cache.
  pw::Status embeddedEndpointExistsLocked(
      const EndpointId &id, std::optional<std::string> serviceDescriptor)
      REQUIRES(mLock);

  // Returns a pointer to an embedded endpoint entry if it exists.
  pw::Result<std::pair<EndpointInfo, bool> *> lookupEmbeddedEndpointLocked(
      const EndpointId &id) REQUIRES(mLock);

  // Maps pruned data flows to notifications to be sent to host endpoints.
  void appendDataFlowPruneNotificationsLocked(
      const EndpointId &prunedEndpoint,
      std::vector<DataFlowPruneNotification> &notifications)
      REQUIRES(mLock);

  void sendDataFlowPruneNotifications(
      const std::vector<DataFlowPruneNotification> &notifications);

  // Returns a map of hub id to a pair of the HostHub and the subset of the
  // provided endpoints that are on the hub.
  std::unordered_map<int64_t, std::pair<HostHub *, std::vector<EndpointId>>>
  mapEndpointsByHostHubIdLocked(const std::vector<EndpointId> &endpoints)
      REQUIRES(mLock);

  // Returns pw::OkStatus() iff the data flow manager was initialized.
  pw::Status checkDataFlowManager() const;

  // DataFlowManager instance shared with the ContextHubV4Impl.
  std::shared_ptr<DataFlowManager> mDataFlowManager;

  // Callback to pass up the id of a host hub for a client that disconnected.
  HostHubDownCb mHostHubDownCb;

  // Death recipient handling clients' disconnections.
  std::unique_ptr<DeathRecipient> mDeathRecipient;

  // Guards hub, endpoint, and session state.
  mutable std::mutex mLock;

  // Map of EmbeddedHubs.
  std::unordered_map<int64_t, EmbeddedHub> mIdToEmbeddedHub GUARDED_BY(mLock);

  // Map of HostHubs for registered IContextHub V4+ clients.
  std::unordered_map<int64_t, std::shared_ptr<HostHub>> mIdToHostHub
      GUARDED_BY(mLock);

  // Next session id from which to allocate ranges.
  uint16_t mNextSessionId GUARDED_BY(mLock) = kHostSessionIdBase;

  // True if the embedded hub cache is initialized.
  bool mIdToEmbeddedHubReady GUARDED_BY(mLock) = false;
};

}  // namespace android::hardware::contexthub::common::implementation
