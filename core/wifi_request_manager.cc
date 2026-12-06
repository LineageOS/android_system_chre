/*
 * Copyright (C) 2016 The Android Open Source Project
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

#ifdef CHRE_WIFI_SUPPORT_ENABLED

#include "chre/core/wifi_request_manager.h"

#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "chre/core/event_loop_manager.h"
#include "chre/core/settings.h"
#include "chre/core/system_health_monitor.h"
#include "chre/platform/context.h"
#include "chre/platform/fatal_error.h"
#include "chre/platform/log.h"
#include "chre/platform/system_time.h"
#include "chre/util/enum.h"
#include "chre/util/nested_data_ptr.h"
#include "chre/util/system/debug_dump.h"
#include "chre/util/system/event_callbacks.h"
#include "chre_api/chre/version.h"

// The default timeout values can be overwritten to lower the runtime
// for tests. Timeout values cannot be overwritten with a bigger value.
#ifdef CHRE_TEST_ASYNC_RESULT_TIMEOUT_NS
static_assert(CHRE_TEST_ASYNC_RESULT_TIMEOUT_NS <=
              CHRE_ASYNC_RESULT_TIMEOUT_NS);
#undef CHRE_ASYNC_RESULT_TIMEOUT_NS
#define CHRE_ASYNC_RESULT_TIMEOUT_NS CHRE_TEST_ASYNC_RESULT_TIMEOUT_NS
#endif

#ifdef CHRE_TEST_WIFI_RANGING_RESULT_TIMEOUT_NS
static_assert(CHRE_TEST_WIFI_RANGING_RESULT_TIMEOUT_NS <=
              CHRE_WIFI_RANGING_RESULT_TIMEOUT_NS);
#undef CHRE_WIFI_RANGING_RESULT_TIMEOUT_NS
#define CHRE_WIFI_RANGING_RESULT_TIMEOUT_NS \
  CHRE_TEST_WIFI_RANGING_RESULT_TIMEOUT_NS
#endif

#ifdef CHRE_TEST_WIFI_SCAN_RESULT_TIMEOUT_NS
static_assert(CHRE_TEST_WIFI_SCAN_RESULT_TIMEOUT_NS <=
              CHRE_WIFI_SCAN_RESULT_TIMEOUT_NS);
#undef CHRE_WIFI_SCAN_RESULT_TIMEOUT_NS
#define CHRE_WIFI_SCAN_RESULT_TIMEOUT_NS CHRE_TEST_WIFI_SCAN_RESULT_TIMEOUT_NS
#endif

namespace chre {

WifiRequestManager::DebugLogEntry
WifiRequestManager::DebugLogEntry::forScanRequest(
    uint16_t nanoappInstanceId, const chreWifiScanParams &scanParams,
    bool syncResult, uint32_t timerHandle) {
  DebugLogEntry entry;
  entry.timestamp = SystemTime::getMonotonicTime();
  entry.logType = WifiScanLogType::SCAN_REQUEST;
  entry.scanRequest.nanoappInstanceId = nanoappInstanceId;
  entry.scanRequest.maxScanAgeMs =
      (scanParams.maxScanAgeMs > UINT16_MAX)
          ? UINT16_MAX
          : static_cast<uint16_t>(scanParams.maxScanAgeMs);
  entry.scanRequest.scanType = scanParams.scanType;
  entry.scanRequest.radioChainPref = scanParams.radioChainPref;
  entry.scanRequest.channelSet = scanParams.channelSet;
  entry.scanRequest.syncResult = syncResult;
  entry.scanRequest.timerHandle = timerHandle;
  return entry;
}

WifiRequestManager::DebugLogEntry
WifiRequestManager::DebugLogEntry::forScanResponse(uint16_t nanoappInstanceId,
                                                   bool pending,
                                                   uint8_t errorCode) {
  DebugLogEntry entry;
  entry.timestamp = SystemTime::getMonotonicTime();
  entry.logType = WifiScanLogType::SCAN_RESPONSE;
  entry.scanResponse.nanoappInstanceId = nanoappInstanceId;
  entry.scanResponse.pending = pending;
  entry.scanResponse.errorCode = errorCode;
  return entry;
}

WifiRequestManager::DebugLogEntry
WifiRequestManager::DebugLogEntry::forScanEvent(
    const chreWifiScanEvent &scanEvent) {
  DebugLogEntry entry;
  entry.timestamp = SystemTime::getMonotonicTime();
  entry.logType = WifiScanLogType::SCAN_EVENT;
  entry.scanEvent.resultCount = scanEvent.resultCount;
  entry.scanEvent.resultTotal = scanEvent.resultTotal;
  entry.scanEvent.eventIndex = scanEvent.eventIndex;
  entry.scanEvent.scanType = scanEvent.scanType;
  int64_t scanAgeMs = static_cast<int64_t>(entry.timestamp.toRawNanoseconds() -
                                           scanEvent.referenceTime) /
                      static_cast<int64_t>(kOneMillisecondInNanoseconds);
  entry.scanEvent.scanAgeMs = (scanAgeMs > INT32_MAX) ? INT32_MAX
                              : (scanAgeMs < INT32_MIN)
                                  ? INT32_MIN
                                  : static_cast<int32_t>(scanAgeMs);
  return entry;
}

WifiRequestManager::DebugLogEntry
WifiRequestManager::DebugLogEntry::forScanMonitorRequest(
    uint16_t nanoappInstanceId, bool enable, bool syncResult) {
  DebugLogEntry entry;
  entry.timestamp = SystemTime::getMonotonicTime();
  entry.logType = WifiScanLogType::SCAN_MONITOR_REQUEST;
  entry.scanMonitorRequest.nanoappInstanceId = nanoappInstanceId;
  entry.scanMonitorRequest.enable = enable;
  entry.scanMonitorRequest.syncResult = syncResult;
  return entry;
}

WifiRequestManager::DebugLogEntry
WifiRequestManager::DebugLogEntry::forScanMonitorResult(
    uint16_t nanoappInstanceId, bool enabled, uint8_t errorCode) {
  DebugLogEntry entry;
  entry.timestamp = SystemTime::getMonotonicTime();
  entry.logType = WifiScanLogType::SCAN_MONITOR_RESULT;
  entry.scanMonitorResult.nanoappInstanceId = nanoappInstanceId;
  entry.scanMonitorResult.enabled = enabled;
  entry.scanMonitorResult.errorCode = errorCode;
  return entry;
}

WifiRequestManager::WifiRequestManager() {
  // Reserve space for at least one scan monitoring nanoapp. This ensures that
  // the first asynchronous push_back will succeed. Future push_backs will be
  // synchronous and failures will be returned to the client.
  if (!mScanMonitorNanoapps.reserve(1)) {
    FATAL_ERROR_OOM();
  }
}

void WifiRequestManager::init() {
  mPlatformWifi.init();
}

uint32_t WifiRequestManager::getCapabilities() {
  return mPlatformWifi.getCapabilities();
}

void WifiRequestManager::dispatchQueuedConfigureScanMonitorRequests() {
  while (!mPendingScanMonitorRequests.empty()) {
    const auto &stateTransition = mPendingScanMonitorRequests.front();
    bool hasScanMonitorRequest =
        nanoappHasScanMonitorRequest(stateTransition.nanoappInstanceId);
    if (scanMonitorIsInRequestedState(stateTransition.enable,
                                      hasScanMonitorRequest)) {
      // We are already in the target state so just post an event indicating
      // success
      postScanMonitorAsyncResultEventFatal(
          stateTransition.nanoappInstanceId, true /* success */,
          stateTransition.enable, CHRE_ERROR_NONE, stateTransition.cookie);
    } else if (scanMonitorStateTransitionIsRequired(stateTransition.enable,
                                                    hasScanMonitorRequest)) {
      bool syncResult =
          mPlatformWifi.configureScanMonitor(stateTransition.enable);
      addDebugLog(DebugLogEntry::forScanMonitorRequest(
          stateTransition.nanoappInstanceId, stateTransition.enable,
          syncResult));
      if (!syncResult) {
        postScanMonitorAsyncResultEventFatal(
            stateTransition.nanoappInstanceId, false /* success */,
            stateTransition.enable, CHRE_ERROR, stateTransition.cookie);
      } else {
        mConfigureScanMonitorTimeoutHandle = setConfigureScanMonitorTimer();
        break;
      }
    } else {
      CHRE_ASSERT_LOG(false, "Invalid scan monitor state");
    }
    mPendingScanMonitorRequests.pop();
  }
}

void WifiRequestManager::handleConfigureScanMonitorTimeout() {
  mConfigureScanMonitorTimeoutHandle = CHRE_TIMER_INVALID;
  if (mPendingScanMonitorRequests.empty()) {
    LOGE("Configure Scan Monitor timer timed out with no pending request.");
  } else {
    EventLoopManagerSingleton::get()->getSystemHealthMonitor().onFailure(
        HealthCheckId::WifiConfigureScanMonitorTimeout);
    mPendingScanMonitorRequests.pop();

    dispatchQueuedConfigureScanMonitorRequests();
  }
}

TimerHandle WifiRequestManager::setConfigureScanMonitorTimer() {
  auto callback = [](uint16_t /*type*/, void * /*data*/, void * /*extraData*/) {
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .handleConfigureScanMonitorTimeout();
  };

  return EventLoopManagerSingleton::get()->setDelayedCallback(
      SystemCallbackType::RequestTimeoutEvent, nullptr, callback,
      Nanoseconds(CHRE_ASYNC_RESULT_TIMEOUT_NS));
}

bool WifiRequestManager::configureScanMonitor(Nanoapp *nanoapp, bool enable,
                                              const void *cookie) {
  CHRE_ASSERT(nanoapp);

  uint16_t instanceId = nanoapp->getInstanceId();
  bool hasScanMonitorRequest = nanoappHasScanMonitorRequest(instanceId);
  if (!mPendingScanMonitorRequests.empty()) {
    return addScanMonitorRequestToQueue(nanoapp, enable, cookie);
  }
  if (scanMonitorIsInRequestedState(enable, hasScanMonitorRequest)) {
    // The scan monitor is already in the requested state. A success event can
    // be posted immediately.
    return postScanMonitorAsyncResultEvent(instanceId, /*success=*/true, enable,
                                           CHRE_ERROR_NONE, cookie);
  }
  if (!scanMonitorStateTransitionIsRequired(enable, hasScanMonitorRequest)) {
    CHRE_ASSERT_LOG(false, "Inconsistent scan monitor state");
    return false;
  }
  if (!addScanMonitorRequestToQueue(nanoapp, enable, cookie)) {
    return false;
  }

  bool success = mPlatformWifi.configureScanMonitor(enable);
  addDebugLog(
      DebugLogEntry::forScanMonitorRequest(instanceId, enable, success));
  if (!success) {
    mPendingScanMonitorRequests.pop_back();
    LOGE("Failed to enable the scan monitor for nanoapp instance %" PRIu16,
         instanceId);
    return false;
  }

  mConfigureScanMonitorTimeoutHandle = setConfigureScanMonitorTimer();
  return true;
}

uint32_t WifiRequestManager::disableAllSubscriptions(Nanoapp *nanoapp) {
  uint32_t numSubscriptionsDisabled = 0;

  // Disable active scan monitoring.
  if (nanoappHasScanMonitorRequest(nanoapp->getInstanceId()) ||
      nanoappHasPendingScanMonitorRequest(nanoapp->getInstanceId())) {
    numSubscriptionsDisabled++;
    configureScanMonitor(nanoapp, false /*enabled*/, nullptr /*cookie*/);
  }

  // Disable active NAN subscriptions.
  for (size_t i = 0; i < mNanoappSubscriptions.size(); ++i) {
    if (mNanoappSubscriptions[i].nanoappInstanceId ==
        nanoapp->getInstanceId()) {
      numSubscriptionsDisabled++;
      nanSubscribeCancel(nanoapp, mNanoappSubscriptions[i].subscriptionId);
    }
  }

  return numSubscriptionsDisabled;
}

bool WifiRequestManager::requestRangingByType(RangingType type,
                                              const void *rangingParams) {
  bool success = false;
  if (type == RangingType::WIFI_AP) {
    auto *params =
        static_cast<const struct chreWifiRangingParams *>(rangingParams);
    success = mPlatformWifi.requestRanging(params);
  } else {
    auto *params =
        static_cast<const struct chreWifiNanRangingParams *>(rangingParams);
    success = mPlatformWifi.requestNanRanging(params);
  }
  if (success) {
    mRequestRangingTimeoutHandle = setRangingRequestTimer();
  }
  return success;
}

bool WifiRequestManager::updateRangingRequest(RangingType type,
                                              PendingRangingRequest &request,
                                              const void *rangingParams) {
  bool success = false;
  if (type == RangingType::WIFI_AP) {
    auto *params =
        static_cast<const struct chreWifiRangingParams *>(rangingParams);
    success = request.targetList.copy_array(params->targetList,
                                            params->targetListLen);
  } else {
    auto *params =
        static_cast<const struct chreWifiNanRangingParams *>(rangingParams);
    std::memcpy(request.nanRangingParams.macAddress, params->macAddress,
                CHRE_WIFI_BSSID_LEN);
    success = true;
  }
  return success;
}

bool WifiRequestManager::sendRangingRequest(PendingRangingRequest &request) {
  bool success = false;

  if (request.type == RangingType::WIFI_AP) {
    struct chreWifiRangingParams params = {};
    params.targetListLen = static_cast<uint8_t>(request.targetList.size());
    params.targetList = request.targetList.data();
    success = mPlatformWifi.requestRanging(&params);
  } else {
    struct chreWifiNanRangingParams params;
    std::memcpy(params.macAddress, request.nanRangingParams.macAddress,
                CHRE_WIFI_BSSID_LEN);
    success = mPlatformWifi.requestNanRanging(&params);
  }
  if (success) {
    mRequestRangingTimeoutHandle = setRangingRequestTimer();
  }
  return success;
}

void WifiRequestManager::handleRangingRequestTimeout() {
  mRequestRangingTimeoutHandle = CHRE_TIMER_INVALID;
  if (mPendingRangingRequests.empty()) {
    LOGE("Request ranging timer timed out with no pending request.");
  } else {
    EventLoopManagerSingleton::get()->getSystemHealthMonitor().onFailure(
        HealthCheckId::WifiRequestRangingTimeout);
    mPendingRangingRequests.pop();
    while (!mPendingRangingRequests.empty() && !dispatchQueuedRangingRequest());
  }
}

TimerHandle WifiRequestManager::setRangingRequestTimer() {
  auto callback = [](uint16_t /*type*/, void * /*data*/, void * /*extraData*/) {
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .handleRangingRequestTimeout();
  };

  return EventLoopManagerSingleton::get()->setDelayedCallback(
      SystemCallbackType::RequestTimeoutEvent, nullptr, callback,
      Nanoseconds(CHRE_WIFI_RANGING_RESULT_TIMEOUT_NS));
}

bool WifiRequestManager::requestRanging(RangingType rangingType,
                                        Nanoapp *nanoapp,
                                        const void *rangingParams,
                                        const void *cookie) {
  CHRE_ASSERT(nanoapp);
  CHRE_ASSERT(rangingParams);

  bool success = false;
  if (!mPendingRangingRequests.emplace()) {
    LOGE("Can't issue new RTT request; pending queue full");
  } else {
    PendingRangingRequest &req = mPendingRangingRequests.back();
    req.nanoappInstanceId = nanoapp->getInstanceId();
    req.cookie = cookie;
    if (mPendingRangingRequests.size() == 1) {
      // First in line; dispatch request immediately
      if (!areRequiredSettingsEnabled()) {
        // Treat as success but post async failure per API.
        success = true;
        postRangingAsyncResult(CHRE_ERROR_FUNCTION_DISABLED);
        mPendingRangingRequests.pop_back();
      } else if (!requestRangingByType(rangingType, rangingParams)) {
        LOGE("WiFi ranging request of type %d failed",
             static_cast<int>(rangingType));
        mPendingRangingRequests.pop_back();
      } else {
        success = true;
      }
    } else {
      success = updateRangingRequest(rangingType, req, rangingParams);
      if (!success) {
        LOG_OOM();
        mPendingRangingRequests.pop_back();
      }
    }
  }
  return success;
}

void WifiRequestManager::handleScanRequestTimeout() {
  mScanRequestTimeoutHandle = CHRE_TIMER_INVALID;
  if (mPendingScanRequests.empty()) {
    LOGE("Scan Request timer timed out with no pending request.");
  } else {
    EventLoopManagerSingleton::get()->getSystemHealthMonitor().onFailure(
        HealthCheckId::WifiScanResponseTimeout);
    // Reset the scan accumulator logic to prevent interference with the next
    // scan request.
    resetScanEventResultCountAccumulator();
    mPendingScanRequests.pop();
    dispatchQueuedScanRequests();
  }
}

TimerHandle WifiRequestManager::setScanRequestTimer() {
  CHRE_ASSERT(mScanRequestTimeoutHandle == CHRE_TIMER_INVALID);

  auto callback = [](uint16_t /*type*/, void * /*data*/, void * /*extraData*/) {
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .handleScanRequestTimeout();
  };

  return EventLoopManagerSingleton::get()->setDelayedCallback(
      SystemCallbackType::RequestTimeoutEvent, nullptr, callback,
      Nanoseconds(CHRE_WIFI_SCAN_RESULT_TIMEOUT_NS));
}

void WifiRequestManager::cancelScanRequestTimer() {
  if (mScanRequestTimeoutHandle != CHRE_TIMER_INVALID) {
    EventLoopManagerSingleton::get()->cancelDelayedCallback(
        mScanRequestTimeoutHandle);
    mScanRequestTimeoutHandle = CHRE_TIMER_INVALID;
  }
}

void WifiRequestManager::cancelConfigureScanMonitorTimer() {
  if (mConfigureScanMonitorTimeoutHandle != CHRE_TIMER_INVALID) {
    EventLoopManagerSingleton::get()->cancelDelayedCallback(
        mConfigureScanMonitorTimeoutHandle);
    mConfigureScanMonitorTimeoutHandle = CHRE_TIMER_INVALID;
  }
}

void WifiRequestManager::cancelRangingRequestTimer() {
  if (mRequestRangingTimeoutHandle != CHRE_TIMER_INVALID) {
    EventLoopManagerSingleton::get()->cancelDelayedCallback(
        mRequestRangingTimeoutHandle);
    mRequestRangingTimeoutHandle = CHRE_TIMER_INVALID;
  }
}

bool WifiRequestManager::nanoappHasPendingScanRequest(
    uint16_t instanceId) const {
  for (const auto &scanRequest : mPendingScanRequests) {
    if (scanRequest.nanoappInstanceId == instanceId) {
      return true;
    }
  }
  return false;
}

bool WifiRequestManager::requestScan(Nanoapp *nanoapp,
                                     const struct chreWifiScanParams *params,
                                     const void *cookie) {
  CHRE_ASSERT(nanoapp);

  // Handle compatibility with nanoapps compiled against API v1.1, which doesn't
  // include the radioChainPref parameter in chreWifiScanParams
  struct chreWifiScanParams paramsCompat;
  if (nanoapp->getTargetApiVersion() < CHRE_API_VERSION_1_2) {
    memcpy(&paramsCompat, params, offsetof(chreWifiScanParams, radioChainPref));
    paramsCompat.radioChainPref = CHRE_WIFI_RADIO_CHAIN_PREF_DEFAULT;
    params = &paramsCompat;
  }

  uint16_t nanoappInstanceId = nanoapp->getInstanceId();
  if (nanoappHasPendingScanRequest(nanoappInstanceId)) {
    LOGE("Can't issue new scan request: nanoapp: 0x%" PRIx64
         " already has a pending request",
         nanoapp->getAppId());
    return false;
  }

  if (!mPendingScanRequests.emplace(nanoappInstanceId, cookie)) {
    LOG_OOM();
    return false;
  }

  PendingScanRequest &req = mPendingScanRequests.back();
  if (!copyScanParamsToRequest(req, params)) {
    mPendingScanRequests.pop_back();
    return false;
  }

  if (!EventLoopManagerSingleton::get()
           ->getSettingManager()
           .getSettingEnabled(Setting::WIFI_AVAILABLE)) {
    // Treat as success, but send an async failure per API contract.
    handleScanResponse(false /* pending */, CHRE_ERROR_FUNCTION_DISABLED);
    return true;
  }

  // If this is the only request, and we can serve it now, attempt to do so
  if (mPendingScanRequests.size() == 1 && !mScanRequestResultsArePending) {
    dispatchQueuedScanRequests();
  }

  return true;
}

void WifiRequestManager::handleScanMonitorStateChange(bool enabled,
                                                      uint8_t errorCode) {
  struct CallbackState {
    bool enabled;
    uint8_t errorCode;
  };

  auto callback = [](uint16_t /*type*/, void *data, void * /*extraData*/) {
    CallbackState cbState = NestedDataPtr<CallbackState>(data);
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .handleScanMonitorStateChangeSync(cbState.enabled, cbState.errorCode);
  };

  CallbackState cbState = {};
  cbState.enabled = enabled;
  cbState.errorCode = errorCode;
  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::WifiScanMonitorStateChange,
      NestedDataPtr<CallbackState>(cbState), callback);
}

void WifiRequestManager::handleScanResponse(bool pending, uint8_t errorCode) {
  struct CallbackState {
    bool pending;
    uint8_t errorCode;
  };

  auto callback =
      [](uint16_t /*type*/, void *data, void * /*extraData*/)
          CHRE_REQUIRES(getMultiThreadingApiMutex()) {
            CallbackState cbState = NestedDataPtr<CallbackState>(data);
            EventLoopManagerSingleton::get()
                ->getWifiRequestManager()
                .handleScanResponseSync(cbState.pending, cbState.errorCode);
          };

  CallbackState cbState = {};
  cbState.pending = pending;
  cbState.errorCode = errorCode;
  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::WifiRequestScanResponse,
      NestedDataPtr<CallbackState>(cbState), callback);
}

void WifiRequestManager::handleRangingEvent(
    uint8_t errorCode, struct chreWifiRangingEvent *event) {
  auto callback = [](uint16_t /*type*/, void *data, void *extraData) {
    uint8_t cbErrorCode = NestedDataPtr<uint8_t>(extraData);
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .handleRangingEventSync(
            cbErrorCode, static_cast<struct chreWifiRangingEvent *>(data));
  };

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::WifiHandleRangingEvent, event, callback,
      NestedDataPtr<uint8_t>(errorCode));
}

void WifiRequestManager::handleScanEvent(struct chreWifiScanEvent *event) {
  auto callback = [](uint16_t /*type*/, void *data, void * /*extraData*/)
                      CHRE_REQUIRES(getMultiThreadingApiMutex()) {
                        auto *scanEvent =
                            static_cast<struct chreWifiScanEvent *>(data);
                        EventLoopManagerSingleton::get()
                            ->getWifiRequestManager()
                            .handleScanEventSync(scanEvent);
                      };

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::WifiHandleScanEvent, event, callback);
}

void WifiRequestManager::handleNanServiceIdentifierEventSync(
    uint8_t errorCode, uint32_t subscriptionId) {
  if (!mPendingNanSubscribeRequests.empty()) {
    auto &req = mPendingNanSubscribeRequests.front();
    chreWifiNanIdentifierEvent *event =
        memoryAlloc<chreWifiNanIdentifierEvent>();

    if (event == nullptr) {
      LOG_OOM();
    } else {
      event->id = subscriptionId;
      event->result.requestType = CHRE_WIFI_REQUEST_TYPE_NAN_SUBSCRIBE;
      event->result.success = (errorCode == CHRE_ERROR_NONE);
      event->result.errorCode = errorCode;
      event->result.cookie = req.cookie;

      if (errorCode == CHRE_ERROR_NONE) {
        // It is assumed that the NAN discovery engine guarantees a unique ID
        // for each subscription - avoid redundant checks on uniqueness here.
        if (!mNanoappSubscriptions.push_back(NanoappNanSubscriptions(
                req.nanoappInstanceId, subscriptionId))) {
          LOG_OOM();
          // Even though the subscription request was able to successfully
          // obtain an ID, CHRE ran out of memory and couldn't store the
          // instance ID - subscription ID pair. Indicate this in the event
          // result.
          // TODO(b/204226580): Cancel the subscription if we run out of
          // memory.
          event->result.errorCode = CHRE_ERROR_NO_MEMORY;
        }
      }

      EventLoopManagerSingleton::get()->postEventOrDie(
          CHRE_EVENT_WIFI_NAN_IDENTIFIER_RESULT, event, freeEventDataCallback,
          req.nanoappInstanceId);
    }

    mPendingNanSubscribeRequests.pop();
    dispatchQueuedNanSubscribeRequestWithRetry();
  } else {
    LOGE("Received a NAN identifier event with no pending request!");
  }
}

void WifiRequestManager::handleNanServiceIdentifierEvent(
    uint8_t errorCode, uint32_t subscriptionId) {
  auto callback = [](uint16_t /*type*/, void *data, void *extraData) {
    uint8_t errorCode = NestedDataPtr<uint8_t>(data);
    uint32_t subscriptionId = NestedDataPtr<uint32_t>(extraData);
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .handleNanServiceIdentifierEventSync(errorCode, subscriptionId);
  };

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::WifiNanServiceIdEvent,
      NestedDataPtr<uint8_t>(errorCode), callback,
      NestedDataPtr<uint32_t>(subscriptionId));
}

bool WifiRequestManager::getNappIdFromSubscriptionId(
    uint32_t subscriptionId, uint16_t *nanoappInstanceId) {
  bool success = false;
  for (auto &sub : mNanoappSubscriptions) {
    if (sub.subscriptionId == subscriptionId) {
      *nanoappInstanceId = sub.nanoappInstanceId;
      success = true;
      break;
    }
  }
  return success;
}

void WifiRequestManager::handleNanServiceDiscoveryEventSync(
    struct chreWifiNanDiscoveryEvent *event) {
  CHRE_ASSERT(event != nullptr);
  uint16_t nanoappInstanceId;
  if (getNappIdFromSubscriptionId(event->subscribeId, &nanoappInstanceId)) {
    EventLoopManagerSingleton::get()->postEventOrDie(
        CHRE_EVENT_WIFI_NAN_DISCOVERY_RESULT, event,
        freeNanDiscoveryEventCallback, nanoappInstanceId);
  } else {
    LOGE("Failed to find a nanoapp owning subscription ID %" PRIu32,
         event->subscribeId);
  }
}

void WifiRequestManager::handleNanServiceDiscoveryEvent(
    struct chreWifiNanDiscoveryEvent *event) {
  auto callback = [](uint16_t /*type*/, void *data, void * /*extraData*/) {
    auto *event = static_cast<chreWifiNanDiscoveryEvent *>(data);
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .handleNanServiceDiscoveryEventSync(event);
  };

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::WifiNanServiceDiscoveryEvent, event, callback);
}

void WifiRequestManager::handleNanServiceLostEventSync(uint32_t subscriptionId,
                                                       uint32_t publisherId) {
  uint16_t nanoappInstanceId;
  if (getNappIdFromSubscriptionId(subscriptionId, &nanoappInstanceId)) {
    chreWifiNanSessionLostEvent *event =
        memoryAlloc<chreWifiNanSessionLostEvent>();
    if (event == nullptr) {
      LOG_OOM();
    } else {
      event->id = subscriptionId;
      event->peerId = publisherId;
      EventLoopManagerSingleton::get()->postEventOrDie(
          CHRE_EVENT_WIFI_NAN_SESSION_LOST, event, freeEventDataCallback,
          nanoappInstanceId);
    }
  } else {
    LOGE("Failed to find a nanoapp owning subscription ID %" PRIu32,
         subscriptionId);
  }
}

void WifiRequestManager::handleNanServiceLostEvent(uint32_t subscriptionId,
                                                   uint32_t publisherId) {
  auto callback = [](uint16_t /*type*/, void *data, void *extraData) {
    auto subscriptionId = NestedDataPtr<uint32_t>(data);
    auto publisherId = NestedDataPtr<uint32_t>(extraData);
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .handleNanServiceLostEventSync(subscriptionId, publisherId);
  };

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::WifiNanServiceSessionLostEvent,
      NestedDataPtr<uint32_t>(subscriptionId), callback,
      NestedDataPtr<uint32_t>(publisherId));
}

void WifiRequestManager::handleNanServiceTerminatedEventSync(
    uint8_t errorCode, uint32_t subscriptionId) {
  uint16_t nanoappInstanceId;
  if (getNappIdFromSubscriptionId(subscriptionId, &nanoappInstanceId)) {
    chreWifiNanSessionTerminatedEvent *event =
        memoryAlloc<chreWifiNanSessionTerminatedEvent>();
    if (event == nullptr) {
      LOG_OOM();
    } else {
      event->id = subscriptionId;
      event->reason = errorCode;
      EventLoopManagerSingleton::get()->postEventOrDie(
          CHRE_EVENT_WIFI_NAN_SESSION_TERMINATED, event, freeEventDataCallback,
          nanoappInstanceId);
    }
  } else {
    LOGE("Failed to find a nanoapp owning subscription ID %" PRIu32,
         subscriptionId);
  }
}

void WifiRequestManager::handleNanServiceSubscriptionCanceledEventSync(
    uint8_t errorCode, uint32_t subscriptionId) {
  for (size_t i = 0; i < mNanoappSubscriptions.size(); ++i) {
    if (mNanoappSubscriptions[i].subscriptionId == subscriptionId) {
      if (errorCode != CHRE_ERROR_NONE) {
        LOGE("Subscription %" PRIu32 " cancelation error: %" PRIu8,
             subscriptionId, errorCode);
      }
      mNanoappSubscriptions.erase(i);
      break;
    }
  }
}

void WifiRequestManager::handleNanServiceTerminatedEvent(
    uint8_t errorCode, uint32_t subscriptionId) {
  auto callback = [](uint16_t /*type*/, void *data, void *extraData) {
    auto errorCode = NestedDataPtr<uint8_t>(data);
    auto subscriptionId = NestedDataPtr<uint32_t>(extraData);
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .handleNanServiceTerminatedEventSync(errorCode, subscriptionId);
  };

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::WifiNanServiceTerminatedEvent,
      NestedDataPtr<uint8_t>(errorCode), callback,
      NestedDataPtr<uint32_t>(subscriptionId));
}

void WifiRequestManager::handleNanServiceSubscriptionCanceledEvent(
    uint8_t errorCode, uint32_t subscriptionId) {
  auto callback = [](uint16_t /*type*/, void *data, void *extraData) {
    auto errorCode = NestedDataPtr<uint8_t>(data);
    auto subscriptionId = NestedDataPtr<uint32_t>(extraData);
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .handleNanServiceSubscriptionCanceledEventSync(errorCode,
                                                       subscriptionId);
  };

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::WifiNanServiceTerminatedEvent,
      NestedDataPtr<uint8_t>(errorCode), callback,
      NestedDataPtr<uint32_t>(subscriptionId));
}

void WifiRequestManager::dumpDebugLog(const DebugLogEntry &log,
                                      DebugDumpWrapper &debugDump) const {
  debugDump.print("  ts=%" PRIu64 " ", log.timestamp.toRawNanoseconds());
  switch (log.logType) {
    case WifiScanLogType::SCAN_REQUEST:
      debugDump.print(
          "scanReq: nappId=%" PRIu16 " scanType=%" PRIu8
          " maxScanAge(ms)=%" PRIu16 " radioChainPref=%" PRIu8
          " channelSet=%" PRIu8 " syncResult=%d timerHandle=0x%" PRIx32 "\n",
          log.scanRequest.nanoappInstanceId, log.scanRequest.scanType,
          log.scanRequest.maxScanAgeMs, log.scanRequest.radioChainPref,
          log.scanRequest.channelSet, log.scanRequest.syncResult,
          log.scanRequest.timerHandle);
      break;
    case WifiScanLogType::SCAN_RESPONSE:
      debugDump.print("scanRsp: nappId=0x%" PRIx16 " pending=%" PRIu8
                      " errorCode=%" PRIu8 "\n",
                      log.scanResponse.nanoappInstanceId,
                      log.scanResponse.pending, log.scanResponse.errorCode);
      break;
    case WifiScanLogType::SCAN_EVENT:
      debugDump.print("scanEvt: resultCount=%" PRIu8 " resultTotal=%" PRIu8
                      " eventIndex=%" PRIu8 " scanType=%" PRIu8
                      " scanAge(ms)=%" PRId32 "\n",
                      log.scanEvent.resultCount, log.scanEvent.resultTotal,
                      log.scanEvent.eventIndex, log.scanEvent.scanType,
                      log.scanEvent.scanAgeMs);
      break;
    case WifiScanLogType::SCAN_MONITOR_REQUEST:
      debugDump.print("scanMonReq: nappId=0x%" PRIx16 " enable=%" PRIu8
                      " syncResult=%" PRIu8 "\n",
                      log.scanMonitorRequest.nanoappInstanceId,
                      log.scanMonitorRequest.enable,
                      log.scanMonitorRequest.syncResult);
      break;
    case WifiScanLogType::SCAN_MONITOR_RESULT:
      debugDump.print("scanMonRes: nappId=0x%" PRIx16 " enabled=%" PRIu8
                      " errorCode=%" PRIu8 "\n",
                      log.scanMonitorResult.nanoappInstanceId,
                      log.scanMonitorResult.enabled,
                      log.scanMonitorResult.errorCode);
      break;
    default:
      debugDump.print("unknown log type %" PRIu8 "\n", asBaseType(log.logType));
  }
}

void WifiRequestManager::logStateToBuffer(DebugDumpWrapper &debugDump) const {
  debugDump.print("\nWIFI:\n");
  debugDump.print(" Scan monitor: %s\n",
                  scanMonitorIsEnabled() ? "enabled" : "disabled");

  if (scanMonitorIsEnabled()) {
    debugDump.print(" Scan monitor nanoapps:\n");
    for (uint16_t instanceId : mScanMonitorNanoapps) {
      debugDump.print("  nappId=0x%" PRIx16 "\n", instanceId);
    }
  }

  if (!mPendingScanRequests.empty()) {
    debugDump.print(" Pending scan requests:\n");
    for (const auto &request : mPendingScanRequests) {
      debugDump.print("  nappId=%" PRIu16 "\n", request.nanoappInstanceId);
    }
  }

  if (!mPendingScanMonitorRequests.empty()) {
    debugDump.print(" Pending scan monitor requests:\n");
    for (const auto &transition : mPendingScanMonitorRequests) {
      debugDump.print("  enable=%s nappId=0x%" PRIx16 "\n",
                      transition.enable ? "true" : "false",
                      transition.nanoappInstanceId);
    }
  }

  size_t i = mDebugLogs.size();
  debugDump.print(" Last %zu debug entries:\n", i);
  while (i-- > 0) {
    dumpDebugLog(mDebugLogs[i], debugDump);
  }

  debugDump.print(" API error distribution (error-code indexed):\n");
  debugDump.print("   Scan monitor:\n");
  debugDump.logErrorHistogram(mScanMonitorErrorHistogram,
                              ARRAY_SIZE(mScanMonitorErrorHistogram));
  debugDump.print("   Active Scan:\n");
  debugDump.logErrorHistogram(mActiveScanErrorHistogram,
                              ARRAY_SIZE(mActiveScanErrorHistogram));

  if (!mNanoappSubscriptions.empty()) {
    debugDump.print(" Active NAN service subscriptions:\n");
    for (const auto &sub : mNanoappSubscriptions) {
      debugDump.print("  nappID=0x%" PRIx16 " sub ID=%" PRIu32 "\n",
                      sub.nanoappInstanceId, sub.subscriptionId);
    }
  }

  if (!mPendingNanSubscribeRequests.empty()) {
    debugDump.print(" Pending NAN service subscriptions:\n");
    for (const auto &req : mPendingNanSubscribeRequests) {
      debugDump.print("  nappID=%" PRIu16 " (type %" PRIu8 ") to svc: %s\n",
                      req.nanoappInstanceId, req.type, req.service.data());
    }
  }
}

bool WifiRequestManager::scanMonitorIsEnabled() const {
  return !mScanMonitorNanoapps.empty();
}

bool WifiRequestManager::nanoappHasScanMonitorRequest(
    uint16_t instanceId, size_t *nanoappIndex) const {
  size_t index = mScanMonitorNanoapps.find(instanceId);
  bool hasScanMonitorRequest = (index != mScanMonitorNanoapps.size());
  if (hasScanMonitorRequest && nanoappIndex != nullptr) {
    *nanoappIndex = index;
  }

  return hasScanMonitorRequest;
}

bool WifiRequestManager::scanMonitorIsInRequestedState(
    bool requestedState, bool nanoappHasRequest) const {
  return (requestedState == scanMonitorIsEnabled() ||
          (!requestedState &&
           (!nanoappHasRequest || mScanMonitorNanoapps.size() > 1)));
}

bool WifiRequestManager::scanMonitorStateTransitionIsRequired(
    bool requestedState, bool nanoappHasRequest) const {
  return ((requestedState && mScanMonitorNanoapps.empty()) ||
          (!requestedState && nanoappHasRequest &&
           mScanMonitorNanoapps.size() == 1));
}

bool WifiRequestManager::addScanMonitorRequestToQueue(Nanoapp *nanoapp,
                                                      bool enable,
                                                      const void *cookie) {
  PendingScanMonitorRequest scanMonitorStateTransition;
  scanMonitorStateTransition.nanoappInstanceId = nanoapp->getInstanceId();
  scanMonitorStateTransition.cookie = cookie;
  scanMonitorStateTransition.enable = enable;

  bool success = mPendingScanMonitorRequests.push(scanMonitorStateTransition);
  if (!success) {
    LOGE("Too many scan monitor state transitions");
  }

  return success;
}

bool WifiRequestManager::nanoappHasPendingScanMonitorRequest(
    uint16_t instanceId) const {
  const int numRequests = static_cast<int>(mPendingScanMonitorRequests.size());
  for (int i = numRequests - 1; i >= 0; i--) {
    const PendingScanMonitorRequest &request =
        mPendingScanMonitorRequests[static_cast<size_t>(i)];
    // The last pending request determines the state of the scan monitoring.
    if (request.nanoappInstanceId == instanceId) {
      return request.enable;
    }
  }

  return false;
}

bool WifiRequestManager::updateNanoappScanMonitoringList(bool enable,
                                                         uint16_t instanceId) {
  EventLoop *eventLoop =
      EventLoopManagerSingleton::get()->getEventLoopByInstanceId(instanceId);
  CHRE_ASSERT(eventLoop != nullptr);

  bool success = true;
  Nanoapp *nanoapp = eventLoop->findNanoappByInstanceId(instanceId);
  size_t nanoappIndex;
  bool hasExistingRequest =
      nanoappHasScanMonitorRequest(instanceId, &nanoappIndex);

  if (nanoapp == nullptr) {
    // When the scan monitoring is disabled from inside nanoappEnd() or when
    // CHRE cleanup the subscription automatically it is possible that the
    // current method is called after the nanoapp is unloaded. In such a case
    // we still want to remove the nanoapp from mScanMonitorNanoapps.
    if (!enable && hasExistingRequest) {
      mScanMonitorNanoapps.erase(nanoappIndex);
    } else {
      LOGW("Failed to update scan monitoring list for non-existent nanoapp");
    }
  } else {
    if (enable) {
      if (!hasExistingRequest) {
        // The scan monitor was successfully enabled for this nanoapp and
        // there is no existing request. Add it to the list of scan monitoring
        // nanoapps.
        success = mScanMonitorNanoapps.push_back(instanceId);
        if (!success) {
          LOG_OOM();
        } else {
          nanoapp->registerForBroadcastEvent(CHRE_EVENT_WIFI_SCAN_RESULT);
        }
      }
    } else if (hasExistingRequest) {
      // The scan monitor was successfully disabled for a previously enabled
      // nanoapp. Remove it from the list of scan monitoring nanoapps.
      mScanMonitorNanoapps.erase(nanoappIndex);
      nanoapp->unregisterForBroadcastEvent(CHRE_EVENT_WIFI_SCAN_RESULT);
    }  // else disabling an inactive request, treat as success per the CHRE API.
  }

  return success;
}

bool WifiRequestManager::postScanMonitorAsyncResultEvent(
    uint16_t nanoappInstanceId, bool success, bool enable, uint8_t errorCode,
    const void *cookie) {
  // Allocate and post an event to the nanoapp requesting wifi.
  bool eventPosted = false;
  // Reserve the memory for the AsyncResult first so that if we run out of
  // memory during updateNanoappScanMonitoringList we can still post the event.
  chreAsyncResult *event = memoryAlloc<chreAsyncResult>();
  // If we failed to enable, don't add the nanoapp to the list, but always
  // remove it if it was trying to disable. This keeps us from getting stuck in
  // a state where we think the scan monitor is enabled (because the list is
  // non-empty) when we actually aren't sure (e.g. the scan monitor disablement
  // may have been handled but delivering the result ran into an error).
  if (event == nullptr) {
    LOG_OOM();
    return false;
  }

  if ((!success && enable) ||
      updateNanoappScanMonitoringList(enable, nanoappInstanceId)) {
    event->requestType = CHRE_WIFI_REQUEST_TYPE_CONFIGURE_SCAN_MONITOR;
    event->success = success;
    event->errorCode = errorCode;
    event->reserved = 0;
    event->cookie = cookie;

    if (errorCode < CHRE_ERROR_SIZE) {
      mScanMonitorErrorHistogram[errorCode]++;
    } else {
      LOGE("Undefined error in ScanMonitorAsyncResult: %" PRIu8, errorCode);
    }

    EventLoopManagerSingleton::get()->postEventOrDie(
        CHRE_EVENT_WIFI_ASYNC_RESULT, event, freeEventDataCallback,
        nanoappInstanceId);
    eventPosted = true;
  } else {
    LOGE(
        "Failed to post scan monitor async result event. success=%d, enable=%d",
        success, enable);
    memoryFree(event);
  }

  return eventPosted;
}

void WifiRequestManager::postScanMonitorAsyncResultEventFatal(
    uint16_t nanoappInstanceId, bool success, bool enable, uint8_t errorCode,
    const void *cookie) {
  if (!postScanMonitorAsyncResultEvent(nanoappInstanceId, success, enable,
                                       errorCode, cookie)) {
    FATAL_ERROR("Failed to send WiFi scan monitor async result event");
  }
}

bool WifiRequestManager::postScanRequestAsyncResultEvent(
    uint16_t nanoappInstanceId, bool success, uint8_t errorCode,
    const void *cookie) {
  // TODO: the body of this function can be extracted to a common helper for use
  // across this function, postScanMonitorAsyncResultEvent,
  // postRangingAsyncResult, and GnssSession::postAsyncResultEvent
  bool eventPosted = false;
  chreAsyncResult *event = memoryAlloc<chreAsyncResult>();
  if (event == nullptr) {
    LOG_OOM();
  } else {
    event->requestType = CHRE_WIFI_REQUEST_TYPE_REQUEST_SCAN;
    event->success = success;
    event->errorCode = errorCode;
    event->reserved = 0;
    event->cookie = cookie;

    if (errorCode < CHRE_ERROR_SIZE) {
      mActiveScanErrorHistogram[errorCode]++;
    } else {
      LOGE("Undefined error in ScanRequestAsyncResult: %" PRIu8, errorCode);
    }

    EventLoopManagerSingleton::get()->postEventOrDie(
        CHRE_EVENT_WIFI_ASYNC_RESULT, event, freeEventDataCallback,
        nanoappInstanceId);
    eventPosted = true;
  }

  return eventPosted;
}

void WifiRequestManager::handleScanEventSync(chreWifiScanEvent *event) {
  addDebugLog(DebugLogEntry::forScanEvent(*event));

  // Check if there is a pending active WiFi scan, and send a unicast event
  // to the requesting nanoapp. Since this event will be broadcasted to all
  // event loops for (potentially) scan monitor handling, we postpone the
  // event freeing to the broadcast event.
  if (!mPendingScanRequests.empty()) {
    uint16_t requesterId = mPendingScanRequests.front().nanoappInstanceId;
    if (!nanoappHasScanMonitorRequest(requesterId)) {
      EventLoopManagerSingleton::get()->postEventOrDie(
          CHRE_EVENT_WIFI_SCAN_RESULT, event, /* freeCallback= */ nullptr,
          requesterId);
    }
  }

  bool resultsComplete = false;
  if (mScanRequestResultsArePending) {
    mScanEventResultCountAccumulator += event->resultCount;
    if (mScanEventResultCountAccumulator >= event->resultTotal) {
      // Nanoapps may only have one pending scan request at a time, tracked by
      // mPendingScanRequests. Pop this scan request now to allow the nanoapp to
      // request a new scan when it receives the last wifi scan result event.
      mScanEventResultCountAccumulator = 0;
      cancelScanRequestTimer();
      if (!mPendingScanRequests.empty()) {
        mPendingScanRequests.pop();
      }
      resultsComplete = true;
    }
  }

  // Clear after event distribution to block new requests from being dispatched
  // before this request is completed.
  if (resultsComplete) {
    mScanRequestResultsArePending = false;
  }

  if (!mScanRequestResultsArePending) {
    dispatchQueuedScanRequests();
  }

  auto freeCallback = [](uint16_t /* eventType*/, void *eventData) {
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .releaseWifiScanEvent(static_cast<chreWifiScanEvent *>(eventData));
  };
  EventLoopManagerSingleton::get()->postEventOrDie(
      CHRE_EVENT_WIFI_SCAN_RESULT, event, freeCallback, kBroadcastInstanceId);
}

void WifiRequestManager::handleScanMonitorStateChangeSync(bool enabled,
                                                          uint8_t errorCode) {
  cancelConfigureScanMonitorTimer();

  addDebugLog(DebugLogEntry::forScanMonitorResult(
      mPendingScanMonitorRequests.empty()
          ? kSystemInstanceId
          : mPendingScanMonitorRequests.front().nanoappInstanceId,
      enabled, errorCode));
  if (mPendingScanMonitorRequests.empty()) {
    LOGE(
        "Scan monitor change with no pending requests (enabled %d "
        "errorCode %" PRIu8 ")",
        enabled, errorCode);
    EventLoopManagerSingleton::get()->getSystemHealthMonitor().onFailure(
        HealthCheckId::UnexpectedWifiScanMonitorStateChange);
  }

  // Success is defined as having no errors ... in life ༼ つ ◕_◕ ༽つ
  bool success = (errorCode == CHRE_ERROR_NONE);
  if (!mPendingScanMonitorRequests.empty()) {
    const auto &stateTransition = mPendingScanMonitorRequests.front();
    success &= (stateTransition.enable == enabled);
    postScanMonitorAsyncResultEventFatal(stateTransition.nanoappInstanceId,
                                         success, stateTransition.enable,
                                         errorCode, stateTransition.cookie);
    mPendingScanMonitorRequests.pop();
  }

  dispatchQueuedConfigureScanMonitorRequests();
}

void WifiRequestManager::postNanAsyncResultEvent(uint16_t nanoappInstanceId,
                                                 uint8_t requestType,
                                                 bool success,
                                                 uint8_t errorCode,
                                                 const void *cookie) {
  chreAsyncResult *event = memoryAlloc<chreAsyncResult>();
  if (event == nullptr) {
    LOG_OOM();
  } else {
    event->requestType = requestType;
    event->cookie = cookie;
    event->errorCode = errorCode;
    event->success = success;

    EventLoopManagerSingleton::get()->postEventOrDie(
        CHRE_EVENT_WIFI_ASYNC_RESULT, event, freeEventDataCallback,
        nanoappInstanceId);
  }
}

void WifiRequestManager::handleScanResponseSync(bool pending,
                                                uint8_t errorCode) {
  addDebugLog(DebugLogEntry::forScanResponse(
      mPendingScanRequests.empty()
          ? kSystemInstanceId
          : mPendingScanRequests.front().nanoappInstanceId,
      pending, errorCode));
  if (mPendingScanRequests.empty()) {
    EventLoopManagerSingleton::get()->getSystemHealthMonitor().onFailure(
        HealthCheckId::UnexpectedWifiScanResponse);
  }

  if (!pending && errorCode == CHRE_ERROR_NONE) {
    LOGE("Invalid wifi scan response");
    errorCode = CHRE_ERROR;
  }

  if (!mPendingScanRequests.empty()) {
    bool success = (pending && errorCode == CHRE_ERROR_NONE);
    if (!success) {
      LOGW("Wifi scan request failed: pending %d, errorCode %" PRIu8, pending,
           errorCode);
    }
    PendingScanRequest &currentScanRequest = mPendingScanRequests.front();

    // Set a flag to indicate that results may be pending.
    mScanRequestResultsArePending = pending;

    // Note: The scan response must be posted asynchronously to ensure proper
    // ordering between the scan result and the scan events.
    postScanRequestAsyncResultEvent(currentScanRequest.nanoappInstanceId,
                                    success, errorCode,
                                    currentScanRequest.cookie);

    if (!pending) {
      // If the scan results are not pending, pop the first event since it's no
      // longer waiting for anything. Otherwise, wait for the results to be
      // delivered and then pop the first request.
      cancelScanRequestTimer();
      mPendingScanRequests.pop();
      dispatchQueuedScanRequests();
    }
  }
}

bool WifiRequestManager::postRangingAsyncResult(uint8_t errorCode) {
  bool eventPosted = false;

  if (mPendingRangingRequests.empty()) {
    LOGE("Unexpected ranging event callback");
  } else {
    auto *event = memoryAlloc<struct chreAsyncResult>();
    if (event == nullptr) {
      LOG_OOM();
    } else {
      const PendingRangingRequest &req = mPendingRangingRequests.front();

      event->requestType = CHRE_WIFI_REQUEST_TYPE_RANGING;
      event->success = (errorCode == CHRE_ERROR_NONE);
      event->errorCode = errorCode;
      event->reserved = 0;
      event->cookie = req.cookie;

      EventLoopManagerSingleton::get()->postEventOrDie(
          CHRE_EVENT_WIFI_ASYNC_RESULT, event, freeEventDataCallback,
          req.nanoappInstanceId);
      eventPosted = true;
    }
  }

  return eventPosted;
}

bool WifiRequestManager::dispatchQueuedRangingRequest() {
  bool success = false;
  uint8_t asyncError = CHRE_ERROR_NONE;
  PendingRangingRequest &req = mPendingRangingRequests.front();

  if (!areRequiredSettingsEnabled()) {
    asyncError = CHRE_ERROR_FUNCTION_DISABLED;
  } else if (!sendRangingRequest(req)) {
    asyncError = CHRE_ERROR;
  } else {
    success = true;
  }

  if (asyncError != CHRE_ERROR_NONE) {
    postRangingAsyncResult(asyncError);
    mPendingRangingRequests.pop();
  }

  return success;
}

bool WifiRequestManager::dispatchQueuedNanSubscribeRequest() {
  bool success = false;

  if (!mPendingNanSubscribeRequests.empty()) {
    uint8_t asyncError = CHRE_ERROR_NONE;
    const auto &req = mPendingNanSubscribeRequests.front();
    struct chreWifiNanSubscribeConfig config = {};
    buildNanSubscribeConfigFromRequest(req, &config);

    if (!areRequiredSettingsEnabled()) {
      asyncError = CHRE_ERROR_FUNCTION_DISABLED;
    } else if (!mPlatformWifi.nanSubscribe(&config)) {
      asyncError = CHRE_ERROR;
    }

    if (asyncError != CHRE_ERROR_NONE) {
      postNanAsyncResultEvent(req.nanoappInstanceId,
                              CHRE_WIFI_REQUEST_TYPE_NAN_SUBSCRIBE,
                              false /*success*/, asyncError, req.cookie);
      mPendingNanSubscribeRequests.pop();
    } else {
      success = true;
    }
  }
  return success;
}

void WifiRequestManager::dispatchQueuedNanSubscribeRequestWithRetry() {
  while (!mPendingNanSubscribeRequests.empty() &&
         !dispatchQueuedNanSubscribeRequest());
}

bool WifiRequestManager::dispatchQueuedScanRequests() {
  while (!mPendingScanRequests.empty() &&
         !mPendingScanRequests.front().dispatched) {
    uint8_t asyncError = CHRE_ERROR_NONE;
    PendingScanRequest &currentScanRequest = mPendingScanRequests.front();

    if (!EventLoopManagerSingleton::get()
             ->getSettingManager()
             .getSettingEnabled(Setting::WIFI_AVAILABLE)) {
      asyncError = CHRE_ERROR_FUNCTION_DISABLED;
    } else {
      bool syncResult =
          mPlatformWifi.requestScan(&currentScanRequest.scanParams);
      uint32_t timerHandle = CHRE_TIMER_INVALID;
      if (!syncResult) {
        asyncError = CHRE_ERROR;
      } else {
        currentScanRequest.dispatched = true;
        mScanRequestTimeoutHandle = setScanRequestTimer();
        timerHandle = mScanRequestTimeoutHandle;
      }
      addDebugLog(DebugLogEntry::forScanRequest(
          currentScanRequest.nanoappInstanceId, currentScanRequest.scanParams,
          syncResult, timerHandle));
      if (syncResult) {
        return true;
      }
    }

    postScanRequestAsyncResultEvent(currentScanRequest.nanoappInstanceId,
                                    false /*success*/, asyncError,
                                    currentScanRequest.cookie);
    mPendingScanRequests.pop();
  }
  return false;
}

void WifiRequestManager::handleRangingEventSync(
    uint8_t errorCode, struct chreWifiRangingEvent *event) {
  cancelRangingRequestTimer();

  if (!areRequiredSettingsEnabled()) {
    errorCode = CHRE_ERROR_FUNCTION_DISABLED;
  }

  if (postRangingAsyncResult(errorCode)) {
    if (errorCode != CHRE_ERROR_NONE) {
      LOGW("RTT ranging failed with error %d", errorCode);
      if (event != nullptr) {
        freeWifiRangingEventCallback(CHRE_EVENT_WIFI_RANGING_RESULT, event);
      }
    } else {
      EventLoopManagerSingleton::get()->postEventOrDie(
          CHRE_EVENT_WIFI_RANGING_RESULT, event, freeWifiRangingEventCallback,
          mPendingRangingRequests.front().nanoappInstanceId);
    }
    mPendingRangingRequests.pop();
  }

  // If we have any pending requests, try issuing them to the platform until the
  // first one succeeds.
  while (!mPendingRangingRequests.empty() && !dispatchQueuedRangingRequest());
}

void WifiRequestManager::freeWifiRangingEventCallback(uint16_t /* eventType */,
                                                      void *eventData) {
  auto *event = static_cast<struct chreWifiRangingEvent *>(eventData);
  EventLoopManagerSingleton::get()
      ->getWifiRequestManager()
      .mPlatformWifi.releaseRangingEvent(event);
}

void WifiRequestManager::freeNanDiscoveryEventCallback(uint16_t /* eventType */,
                                                       void *eventData) {
  auto *event = static_cast<struct chreWifiNanDiscoveryEvent *>(eventData);
  EventLoopManagerSingleton::get()
      ->getWifiRequestManager()
      .mPlatformWifi.releaseNanDiscoveryEvent(event);
}

bool WifiRequestManager::nanSubscribe(
    Nanoapp *nanoapp, const struct chreWifiNanSubscribeConfig *config,
    const void *cookie) {
  CHRE_ASSERT(nanoapp);

  bool success = false;

  if (!areRequiredSettingsEnabled()) {
    success = true;
    postNanAsyncResultEvent(
        nanoapp->getInstanceId(), CHRE_WIFI_REQUEST_TYPE_NAN_SUBSCRIBE,
        false /*success*/, CHRE_ERROR_FUNCTION_DISABLED, cookie);
  } else {
    if (!mPendingNanSubscribeRequests.emplace()) {
      LOG_OOM();
    } else {
      auto &req = mPendingNanSubscribeRequests.back();
      req.nanoappInstanceId = nanoapp->getInstanceId();
      req.cookie = cookie;
      if (!copyNanSubscribeConfigToRequest(req, config)) {
        LOG_OOM();
      }

      if (mNanIsAvailable) {
        if (mPendingNanSubscribeRequests.size() == 1) {
          // First in line; dispatch request immediately.
          success = mPlatformWifi.nanSubscribe(config);
          if (!success) {
            mPendingNanSubscribeRequests.pop_back();
          }
        } else {
          success = true;
        }
      } else {
        success = true;
        sendNanConfiguration(true /*enable*/);
      }
    }
  }
  return success;
}

bool WifiRequestManager::nanSubscribeCancel(Nanoapp *nanoapp,
                                            uint32_t subscriptionId) {
  bool success = false;
  for (size_t i = 0; i < mNanoappSubscriptions.size(); ++i) {
    if (mNanoappSubscriptions[i].subscriptionId == subscriptionId &&
        mNanoappSubscriptions[i].nanoappInstanceId ==
            nanoapp->getInstanceId()) {
      success = mPlatformWifi.nanSubscribeCancel(subscriptionId);
      break;
    }
  }

  if (!success) {
    LOGE("Failed to cancel subscription %" PRIu32 " for napp %" PRIu16,
         subscriptionId, nanoapp->getInstanceId());
  }

  return success;
}

bool WifiRequestManager::copyScanParamsToRequest(
    PendingScanRequest &req, const struct chreWifiScanParams *params) {
  req.scanParams = *params;
  req.scanParams.frequencyList = nullptr;
  req.scanParams.ssidList = nullptr;

  bool success = true;
  if (params->frequencyListLen > 0 && params->frequencyList != nullptr) {
    success &= req.frequencyList.copy_array(params->frequencyList,
                                            params->frequencyListLen);
  } else {
    req.scanParams.frequencyListLen = 0;
  }

  if (params->ssidListLen > 0 && params->ssidList != nullptr) {
    success &= req.ssidList.copy_array(params->ssidList, params->ssidListLen);
  } else {
    req.scanParams.ssidListLen = 0;
  }

  if (success) {
    req.scanParams.frequencyList = req.frequencyList.data();
    req.scanParams.ssidList = req.ssidList.data();
  } else {
    LOG_OOM();
  }

  return success;
}

bool WifiRequestManager::copyNanSubscribeConfigToRequest(
    PendingNanSubscribeRequest &req,
    const struct chreWifiNanSubscribeConfig *config) {
  bool success = false;
  req.type = config->subscribeType;

  if (req.service.copy_array(config->service,
                             std::strlen(config->service) + 1) &&
      req.serviceSpecificInfo.copy_array(config->serviceSpecificInfo,
                                         config->serviceSpecificInfoSize) &&
      req.matchFilter.copy_array(config->matchFilter,
                                 config->matchFilterLength)) {
    success = true;
  } else {
    LOG_OOM();
  }

  return success;
}

void WifiRequestManager::buildNanSubscribeConfigFromRequest(
    const PendingNanSubscribeRequest &req,
    struct chreWifiNanSubscribeConfig *config) {
  config->subscribeType = req.type;
  config->service = req.service.data();
  config->serviceSpecificInfo = req.serviceSpecificInfo.data();
  config->serviceSpecificInfoSize =
      static_cast<uint32_t>(req.serviceSpecificInfo.size());
  config->matchFilter = req.matchFilter.data();
  config->matchFilterLength = static_cast<uint32_t>(req.matchFilter.size());
}

inline bool WifiRequestManager::areRequiredSettingsEnabled() {
  SettingManager &settingManager =
      EventLoopManagerSingleton::get()->getSettingManager();
  return settingManager.getSettingEnabled(Setting::LOCATION) &&
         settingManager.getSettingEnabled(Setting::WIFI_AVAILABLE);
}

void WifiRequestManager::cancelNanSubscriptionsAndInformNanoapps() {
  for (size_t i = 0; i < mNanoappSubscriptions.size(); ++i) {
    chreWifiNanSessionTerminatedEvent *event =
        memoryAlloc<chreWifiNanSessionTerminatedEvent>();
    if (event == nullptr) {
      LOG_OOM();
    } else {
      event->id = mNanoappSubscriptions[i].subscriptionId;
      event->reason = CHRE_ERROR_FUNCTION_DISABLED;
      EventLoopManagerSingleton::get()->postEventOrDie(
          CHRE_EVENT_WIFI_NAN_SESSION_TERMINATED, event, freeEventDataCallback,
          mNanoappSubscriptions[i].nanoappInstanceId);
    }
  }
  mNanoappSubscriptions.clear();
}

void WifiRequestManager::cancelNanPendingRequestsAndInformNanoapps() {
  for (size_t i = 0; i < mPendingNanSubscribeRequests.size(); ++i) {
    auto &req = mPendingNanSubscribeRequests[i];
    chreAsyncResult *event = memoryAlloc<chreAsyncResult>();
    if (event == nullptr) {
      LOG_OOM();
      break;
    } else {
      event->requestType = CHRE_WIFI_REQUEST_TYPE_NAN_SUBSCRIBE;
      event->success = false;
      event->errorCode = CHRE_ERROR_FUNCTION_DISABLED;
      event->cookie = req.cookie;
      EventLoopManagerSingleton::get()->postEventOrDie(
          CHRE_EVENT_WIFI_ASYNC_RESULT, event, freeEventDataCallback,
          req.nanoappInstanceId);
    }
  }
  mPendingNanSubscribeRequests.clear();
}

void WifiRequestManager::handleNanAvailabilitySync(bool available) {
  PendingNanConfigType nanState =
      available ? PendingNanConfigType::ENABLE : PendingNanConfigType::DISABLE;
  mNanIsAvailable = available;

  if (nanState == mNanConfigRequestToHostPendingType) {
    mNanConfigRequestToHostPending = false;
    mNanConfigRequestToHostPendingType = PendingNanConfigType::UNKNOWN;
  }

  if (available) {
    dispatchQueuedNanSubscribeRequestWithRetry();
  } else {
    cancelNanPendingRequestsAndInformNanoapps();
    cancelNanSubscriptionsAndInformNanoapps();
  }
}

void WifiRequestManager::updateNanAvailability(bool available) {
  auto callback = [](uint16_t /*type*/, void *data, void * /*extraData*/) {
    bool cbAvail = NestedDataPtr<bool>(data);
    EventLoopManagerSingleton::get()
        ->getWifiRequestManager()
        .handleNanAvailabilitySync(cbAvail);
  };

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::WifiNanAvailabilityEvent,
      NestedDataPtr<bool>(available), callback);
}

void WifiRequestManager::sendNanConfiguration(bool enable) {
  PendingNanConfigType requiredState =
      enable ? PendingNanConfigType::ENABLE : PendingNanConfigType::DISABLE;
  if (!mNanConfigRequestToHostPending ||
      (mNanConfigRequestToHostPendingType != requiredState)) {
    mNanConfigRequestToHostPending = true;
    mNanConfigRequestToHostPendingType = requiredState;
    EventLoopManagerSingleton::get()
        ->getHostCommsManager()
        .sendNanConfiguration(enable);
  }
}

void WifiRequestManager::onSettingChanged(Setting setting, bool enabled) {
  if ((setting == Setting::WIFI_AVAILABLE) && !enabled) {
    cancelNanPendingRequestsAndInformNanoapps();
    cancelNanSubscriptionsAndInformNanoapps();
  }
}

}  // namespace chre

#endif  // CHRE_WIFI_SUPPORT_ENABLED
