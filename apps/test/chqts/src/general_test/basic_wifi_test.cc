/*
 * Copyright (C) 2018 The Android Open Source Project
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

#include <general_test/basic_wifi_test.h>

#include <algorithm>
#include <cinttypes>
#include <cmath>

#include <shared/macros.h>
#include <shared/send_message.h>
#include <shared/time_util.h>

#include "chre/util/macros.h"
#include "chre/util/nanoapp/log.h"
#include "chre/util/time.h"
#include "chre/util/unique_ptr.h"
#include "chre_api/chre.h"

using nanoapp_testing::sendSuccessToHost;

#define LOG_TAG "[BasicWifiTest]"

/*
 * Test to check expected functionality of the CHRE WiFi APIs.
 *
 * 1. If scan monitor is not supported, skips to 3;
 *    otherwise enables scan monitor.
 * 2. Checks async result of enabling scan monitor.
 * 3. If on demand WiFi scan is not supported, skips to 5;
 *    otherwise sends default scan request.
 * 4. Checks the result of on demand WiFi scan.
 * 5. If scan monitor is supported then disables scan monitor;
 *    otherwise go to step 7.
 * 6. Checks async result of disabling scan monitor.
 * 7. If a scan has ever happened runs the ranging test; otherwise
 *    go to the end.
 * 8. Checks the ranging test result.
 * 9. end
 */
namespace general_test {

namespace {

//! A fake/unused cookie to pass into the enable configure scan monitoring async
//! request.
constexpr uint32_t kEnableScanMonitoringCookie = 0x1337;

//! A fake/unused cookie to pass into the disable configure scan monitoring
//! async request.
constexpr uint32_t kDisableScanMonitoringCookie = 0x1338;

//! A fake/unused cookie to pass into request ranging async.
constexpr uint32_t kRequestRangingCookie = 0xefac;

//! A fake/unused cookie to pass into request scan async.
constexpr uint32_t kOnDemandScanCookie = 0xcafe;

//! Starting frequency of band 2.4 GHz
constexpr uint32_t kWifiBandStartFreq_2_4_GHz = 2407;

//! Starting frequency of band 5 GHz
constexpr uint32_t kWifiBandStartFreq_5_GHz = 5000;

//! Frequency of channel 14
constexpr uint32_t kWifiBandFreqOfChannel_14 = 2484;

//! The amount of time to allow between an operation timing out and the event
//! being delivered to the test.
constexpr uint32_t kTimeoutWiggleRoomNs = 2 * chre::kOneSecondInNanoseconds;

// Number of seconds waited before retrying when an on demand wifi scan fails.
constexpr uint64_t kOnDemandScanTimeoutNs = 7 * chre::kOneSecondInNanoseconds;

/**
 * Calls API testConfigureScanMonitorAsync. Sends fatal failure to host
 * if API call fails.
 *
 * @param enable Set to true to enable monitoring scan results,
 *        false to disable.
 * @param cookie An opaque value that will be included in the chreAsyncResult
 *        sent in relation to this request.
 */
void testConfigureScanMonitorAsync(bool enable, const void *cookie) {
  LOGI("Starts scan monitor configure test: %s", enable ? "enable" : "disable");
  if (!chreWifiConfigureScanMonitorAsync(enable, cookie)) {
    if (enable) {
      EXPECT_FAIL_RETURN("Failed to request to enable scan monitor.");
    } else {
      EXPECT_FAIL_RETURN("Failed to request to disable scan monitor.");
    }
  }
}

/**
 * Calls API chreWifiRequestScanAsyncDefault. Sends fatal failure to host
 * if API call fails.
 */
void testRequestScanAsync() {
  LOGI("Starts on demand scan test");
  // Request a fresh scan to ensure the correct scan type is performed.
  constexpr struct chreWifiScanParams kParams = {
      /*.scanType=*/CHRE_WIFI_SCAN_TYPE_ACTIVE,
      /*.maxScanAgeMs=*/0,  // 0 seconds
      /*.frequencyListLen=*/0,
      /*.frequencyList=*/NULL,
      /*.ssidListLen=*/0,
      /*.ssidList=*/NULL,
      /*.radioChainPref=*/CHRE_WIFI_RADIO_CHAIN_PREF_DEFAULT,
      /*.channelSet=*/CHRE_WIFI_CHANNEL_SET_NON_DFS};
  if (!chreWifiRequestScanAsync(&kParams, &kOnDemandScanCookie)) {
    EXPECT_FAIL_RETURN("Failed to request for on-demand WiFi scan.");
  }
}

/**
 * Validates center frequency and channel. Sends fatal failure to host
 * when appropriate based on API version.
 *
 * @param centerFrequency center frequency of a WiFi scan result.
 * @param band band 2.4/5 GHz.
 * @param apiVersion CHRE API version.
 * @param fieldName name of the frequency field being validated.
 */
void validateFreqAndChannel(uint32_t centerFrequency, uint8_t band,
                            uint32_t apiVersion, const char *fieldName) {
  uint32_t startFrequency = 0;
  uint8_t maxChannelNumber = 0;
  if (band == CHRE_WIFI_BAND_2_4_GHZ) {
    // channel 14 (centerFrequency = 2484) is not applicable for this test.
    if (centerFrequency == kWifiBandFreqOfChannel_14) {
      return;
    }
    startFrequency = kWifiBandStartFreq_2_4_GHz;
    maxChannelNumber = 13;
  } else if (band == CHRE_WIFI_BAND_5_GHZ) {
    startFrequency = kWifiBandStartFreq_5_GHz;
    maxChannelNumber = 200;
  } else {
    LOGE("Invalid band for wifi scan result. Band: %" PRIu8, band);
  }
  // TODO(b/537462477): change this to failure after QCom support this
  // correctly.
  if (centerFrequency == 0) {
    LOGW("%s is 0 for band %" PRIu8, fieldName, band);
    return;
  }
  if (centerFrequency < startFrequency ||
      (centerFrequency - startFrequency) % 5 != 0) {
    LOGE("%s (%" PRIu32 ") must be >= %" PRIu32
         " and (%s - %" PRIu32 ") must be a multiple of 5",
         fieldName, centerFrequency, startFrequency, fieldName,
         startFrequency);
    if (apiVersion >= CHRE_API_VERSION_1_12) {
      EXPECT_FAIL_RETURN("Invalid center frequency for wifi scan result.");
    }
  }

  uint32_t channelNumber = (centerFrequency - startFrequency) / 5;
  if (channelNumber < 1 || channelNumber > maxChannelNumber) {
    LOGE("channelNumber for %s must be between 1 and %" PRIu8
         ", "
         "got channelNumber: %" PRIu32,
         fieldName, maxChannelNumber, channelNumber);
    if (apiVersion >= CHRE_API_VERSION_1_12) {
      EXPECT_FAIL_RETURN("Invalid primary channel for wifi scan result.");
    }
  }
}

/**
 * Validates centerFreqPrimary and centerFreqSecondary.
 */
void validateCenterFreq(const chreWifiScanResult &result, uint32_t apiVersion) {
  if (result.channelWidth == CHRE_WIFI_CHANNEL_WIDTH_20_MHZ) {
    if (result.centerFreqPrimary != 0 &&
        result.centerFreqPrimary != result.primaryChannel &&
        apiVersion >= CHRE_API_VERSION_1_12) {
      EXPECT_FAIL_RETURN(
          "centerFreqPrimary must be set to 0 or match primaryChannel if "
          "channelWidth is 20MHZ");
    }
  } else {
    validateFreqAndChannel(result.centerFreqPrimary, result.band, apiVersion,
                           "centerFreqPrimary");
  }

  if (result.channelWidth == CHRE_WIFI_CHANNEL_WIDTH_80_PLUS_80_MHZ) {
    validateFreqAndChannel(result.centerFreqSecondary, result.band, apiVersion,
                           "centerFreqSecondary");
  } else {
    // TODO(b/537462477): change this to failure after QCom support this
    // correctly.
    if (result.centerFreqSecondary != 0) {
      LOGW("centerFreqSecondary must be 0 if channelWidth is not 80+80MHZ");
    }
  }
}

void validateVenueInfo(const chreWifiScanResult &result) {
  // Flag an error if venueGroup or venueType is a reserved value
  // For a given venueGroup, flag an error if the venueType is a reserved value.
  uint8_t firstReservedValueTable[13] = {1, 16, 10, 4, 2, 6, 6, 5, 1, 1, 8, 7, 6};
  EXPECT_LT_OR_RETURN(result.venueGroup, 13, "venueGroup is a reserved value");
  EXPECT_LT_OR_RETURN(result.venueType,
                      firstReservedValueTable[result.venueGroup],
                      "venueType is a reserved value for the given venueGroup");
}

/**
 * Validates that RSSI is within sane limits.
 */
void validateRssi(int8_t rssi) {
  // It's possible for WiFi RSSI to be positive if the phone is placed
  // right next to a high-power AP (e.g. transmitting at 20 dBm),
  // in which case RSSI will be < 20 dBm. Place a high threshold to check
  // against values likely to be erroneous (36 dBm/4W).
  if (rssi >= 36) {
    LOGE("Received unexpected RSSI value: %" PRId8, rssi);
  }
  EXPECT_LT_OR_RETURN(rssi, 36, "RSSI is greater than 36");
}

/**
 * Verifies that the BSSID of the each access point in the ranging results
 * matches one of the BSSIDs from the access points in the scan results.
 */
void validateRangingEventArray(const struct chreWifiScanResult *results,
                               size_t resultsSize,
                               const struct chreWifiRangingEvent *event) {
  uint8_t matchesFound = 0;
  for (size_t j = 0; j < event->resultCount; j++) {
    for (size_t i = 0; i < resultsSize; i++) {
      if (memcmp(results[i].bssid, event->results[j].macAddress,
                 CHRE_WIFI_BSSID_LEN) == 0) {
        matchesFound++;
        break;
      }
    }
  }

  if (matchesFound != event->resultCount) {
    LOGI("scan results BSSIDs:");
    for (size_t i = 0; i < resultsSize; i++) {
      LOGI("%02x:%02x:%02x:%02x:%02x:%02x", results[i].bssid[0], results[i].bssid[1],
          results[i].bssid[2], results[i].bssid[3], results[i].bssid[4],
          results[i].bssid[5]);
    }
    LOGI("ranging results BSSIDs:");
    for (size_t i = 0; i < event->resultCount; i++) {
      LOGI("%02x:%02x:%02x:%02x:%02x:%02x", event->results[i].macAddress[0],
          event->results[i].macAddress[1], event->results[i].macAddress[2],
          event->results[i].macAddress[3], event->results[i].macAddress[4],
          event->results[i].macAddress[5]);
    }
    EXPECT_FAIL_RETURN(
        "BSSID(s) from the ranging request were not found in the ranging result");
  }
}

/**
 * Validates the location configuration information returned by a ranging result
 * is compliant with the formatting specified at @see chreWifiLci.
 */
void validateLci(const struct chreWifiRangingResult::chreWifiLci *lci) {
  // Per RFC 6225 2.3, there are 25 fractional bits and up to 9 integer bits
  // used for lat / lng so verify that no bits outside those are used.
  constexpr int64_t kMaxLat = INT64_C(90) << 25;
  constexpr int64_t kMaxLng = INT64_C(180) << 25;
  EXPECT_IN_RANGE_OR_RETURN(lci->latitude, -1 * kMaxLat, kMaxLat,
                            "LCI's latitude is outside the range of -90 to 90");
  EXPECT_IN_RANGE_OR_RETURN(
      lci->longitude, -1 * kMaxLng, kMaxLng,
      "LCI's longitude is outside the range of -180 to 180");

  // According to RFC 6225, values greater than 34 are reserved
  constexpr uint8_t kMaxLatLngUncertainty = 34;
  EXPECT_LE_OR_RETURN(lci->latitudeUncertainty, kMaxLatLngUncertainty,
                      "LCI's latitude uncertainty is greater than 34");
  EXPECT_LE_OR_RETURN(lci->longitudeUncertainty, kMaxLatLngUncertainty,
                      "LCI's longitude uncertainty is greater than 34");

  if (lci->altitudeType == CHRE_WIFI_LCI_ALTITUDE_TYPE_METERS) {
    // Highest largely populated city in the world, El Alto, Bolivia, is 4300
    // meters and the tallest building in the world is 828 meters so the upper
    // bound for this range should be 5500 meters (contains some padding).
    constexpr int32_t kMaxAltitudeMeters = 5500 << 8;

    // Lowest largely populated city in the world, Baku, Azerbaijan, is 28
    // meters below sea level so -100 meters should be a good lower bound.
    constexpr int32_t kMinAltitudeMeters = (100 << 8) * -1;
    EXPECT_IN_RANGE_OR_RETURN(
        lci->altitude, kMinAltitudeMeters, kMaxAltitudeMeters,
        "LCI's altitude is outside of the range of -25 to 500 meters");

    // According to RFC 6225, values greater than 30 are reserved
    constexpr uint8_t kMaxAltitudeUncertainty = 30;
    EXPECT_LE_OR_RETURN(lci->altitudeUncertainty, kMaxAltitudeUncertainty,
                        "LCI's altitude certainty is greater than 30");
  } else if (lci->altitudeType == CHRE_WIFI_LCI_ALTITUDE_TYPE_FLOORS) {
    // Tallest building has 163 floors. Assume -5 to 100 floors is a sane range.
    constexpr int32_t kMaxAltitudeFloors = 100 << 8;
    constexpr int32_t kMinAltitudeFloors = (5 << 8) * -1;
    EXPECT_IN_RANGE_OR_RETURN(
        lci->altitude, kMinAltitudeFloors, kMaxAltitudeFloors,
        "LCI's altitude is outside of the range of -5 to 100 floors");
  } else if (lci->altitudeType != CHRE_WIFI_LCI_ALTITUDE_TYPE_UNKNOWN) {
    EXPECT_FAIL_RETURN(
        "LCI's altitude type was not unknown, floors, or meters");
  }
}

}  // anonymous namespace

BasicWifiTest::BasicWifiTest() : Test(CHRE_API_VERSION_1_1) {}

void BasicWifiTest::setUp(uint32_t messageSize, const void * /* message */) {
  if (messageSize != 0) {
    EXPECT_FAIL_RETURN("Expected 0 byte message, got more bytes:",
                       &messageSize);
  } else {
    mWifiCapabilities = chreWifiGetCapabilities();
    startScanMonitorTestStage();
  }
}

void BasicWifiTest::handleEvent(uint32_t /* senderInstanceId */,
                                uint16_t eventType, const void *eventData) {
  EXPECT_NE_OR_RETURN(eventData, nullptr, "Received null eventData");
  LOGI("Received event type %" PRIu16, eventType);
  switch (eventType) {
    case CHRE_EVENT_WIFI_ASYNC_RESULT:
      handleChreWifiAsyncEvent(static_cast<const chreAsyncResult *>(eventData));
      break;
    case CHRE_EVENT_WIFI_SCAN_RESULT: {
      if (mScanMonitorEnabled && !mNextScanResultWasRequested) {
        LOGI(
            "Ignoring scan monitor scan result while waiting on requested scan"
            " result");
        break;
      }

      if (!scanEventExpected()) {
        EXPECT_FAIL_RETURN("WiFi scan event received when not requested");
      }
      const auto *result = static_cast<const chreWifiScanEvent *>(eventData);
      LOGI("Received wifi scan result, result count: %" PRIu8,
           result->resultCount);

      if (!isActiveWifiScanType(result)) {
        LOGW("Received unexpected scan type %" PRIu8, result->scanType);
      }

      // The first chreWifiScanResult is expected to come immediately,
      // but a long delay is possible if it's implemented incorrectly,
      // e.g. the async result comes right away (before the scan is actually
      // completed), then there's a long delay to the scan result.
      constexpr uint64_t maxDelayNs = 100 * chre::kOneMillisecondInNanoseconds;
      bool delayExceeded = (mStartTimestampNs != 0) &&
                           (chreGetTime() - mStartTimestampNs > maxDelayNs);
      if (delayExceeded) {
        EXPECT_FAIL_RETURN(
            "Did not receive chreWifiScanResult within 100 milliseconds.");
      }
      // Do not reset mStartTimestampNs here, because it is used for the
      // subsequent RTT ranging timestamp validation.
      validateWifiScanEvent(result);
      break;
    }
    case CHRE_EVENT_WIFI_RANGING_RESULT: {
      if (!rangingEventExpected()) {
        EXPECT_FAIL_RETURN("WiFi ranging event received when not requested");
      }
      const auto *result = static_cast<const chreWifiRangingEvent *>(eventData);
      // Allow some wiggle room between the expected timeout and when the event
      // would actually be delivered to the test.
      if (mStartTimestampNs != 0 &&
          chreGetTime() - mStartTimestampNs >
              CHRE_WIFI_RANGING_RESULT_TIMEOUT_NS + kTimeoutWiggleRoomNs) {
        EXPECT_FAIL_RETURN(
            "Did not receive chreWifiRangingEvent within the ranging timeout");
      }
      validateRangingEvent(result);
      // Ensure timestamp is reset after everything is validated as it's used to
      // validate the ranging event
      mStartTimestampNs = 0;
      mTestSuccessMarker.markStageAndSuccessOnFinish(
          BASIC_WIFI_TEST_STAGE_SCAN_RTT);
      break;
    }
    case CHRE_EVENT_TIMER: {
      const uint32_t *timerHandle = static_cast<const uint32_t *>(eventData);
      if (mScanTimeoutTimerHandle != CHRE_TIMER_INVALID &&
          timerHandle == &mScanTimeoutTimerHandle) {
        mScanTimeoutTimerHandle = CHRE_TIMER_INVALID;
        startScanAsyncTestStage();
      }
      break;
    }
    default:
      unexpectedEvent(eventType);
      break;
  }
}

void BasicWifiTest::handleChreWifiAsyncEvent(const chreAsyncResult *result) {
  if (!mCurrentWifiRequest.has_value()) {
    EXPECT_FAIL_RETURN("Unexpected async result");
  }
  LOGI("Received a wifi async event. request type: %" PRIu8
       " error code: %" PRIu8,
       result->requestType, result->errorCode);
  if (result->requestType == CHRE_WIFI_REQUEST_TYPE_REQUEST_SCAN) {
    if (result->success) {
      mNextScanResultWasRequested = true;
    } else if (mNumScanRetriesRemaining > 0) {
      LOGI("Wait for %" PRIu64 " seconds and try again",
           kOnDemandScanTimeoutNs / chre::kOneSecondInNanoseconds);
      mNumScanRetriesRemaining--;
      mScanTimeoutTimerHandle = chreTimerSet(
          /* duration= */ kOnDemandScanTimeoutNs, &mScanTimeoutTimerHandle,
          /* oneShot= */ true);
      return;
    }
  }

  // Some ranging async requests are expected to fail. Validate those separately.
  if (result->requestType != CHRE_WIFI_REQUEST_TYPE_RANGING) {
    validateChreAsyncResult(result, mCurrentWifiRequest.value());
  }
  processChreWifiAsyncResult(result);
}

void BasicWifiTest::processChreWifiAsyncResult(const chreAsyncResult *result) {
  switch (result->requestType) {
    case CHRE_WIFI_REQUEST_TYPE_RANGING:
      if (!mExpectedRangingAsyncResult.has_value()) {
        EXPECT_FAIL_RETURN("Unexpected ranging async result");
      }

      // Note that a ranging async result failure is expected if no ranging
      // capable APs are found.
      if (!result->success) {
        if (!mExpectedRangingAsyncResult.value()) {
          // Received the expected async failure, so mark the RTT stage as complete.
          mStartTimestampNs = 0;
          mTestSuccessMarker.markStageAndSuccessOnFinish(
              BASIC_WIFI_TEST_STAGE_SCAN_RTT);
        } else {
          EXPECT_FAIL_RETURN("Unexpected ranging async result failure");
        }
      }

      mExpectedRangingAsyncResult.reset();
      break;
    case CHRE_WIFI_REQUEST_TYPE_REQUEST_SCAN:
      LOGI("Wifi scan result validated");
      if (mScanTimeoutTimerHandle != CHRE_TIMER_INVALID) {
        chreTimerCancel(mScanTimeoutTimerHandle);
        mScanTimeoutTimerHandle = CHRE_TIMER_INVALID;
      }
      break;
    case CHRE_WIFI_REQUEST_TYPE_CONFIGURE_SCAN_MONITOR:
      if (mCurrentWifiRequest->cookie == &kDisableScanMonitoringCookie) {
        if (result->success) {
          mScanMonitorEnabled = false;
        }
        mTestSuccessMarker.markStageAndSuccessOnFinish(
            BASIC_WIFI_TEST_STAGE_SCAN_MONITOR);
        mStartTimestampNs = chreGetTime();
        startRangingAsyncTestStage();
      } else {
        if (result->success) {
          mScanMonitorEnabled = true;
        }
        startScanAsyncTestStage();
      }
      break;
    default:
      EXPECT_FAIL_RETURN_UINT8("Received unexpected requestType %d",
                               result->requestType);
      break;
  }
}

bool BasicWifiTest::isActiveWifiScanType(const chreWifiScanEvent *eventData) {
  return (eventData->scanType == CHRE_WIFI_SCAN_TYPE_ACTIVE);
}

void BasicWifiTest::startScanMonitorTestStage() {
  LOGI("startScanMonitorTestStage - Wifi capabilities: %" PRIu32,
       mWifiCapabilities);
  if (mWifiCapabilities & CHRE_WIFI_CAPABILITIES_SCAN_MONITORING) {
    testConfigureScanMonitorAsync(true /* enable */,
                                  &kEnableScanMonitoringCookie);
    resetCurrentWifiRequest(&kEnableScanMonitoringCookie,
                            CHRE_WIFI_REQUEST_TYPE_CONFIGURE_SCAN_MONITOR,
                            CHRE_ASYNC_RESULT_TIMEOUT_NS);
  } else {
    mTestSuccessMarker.markStageAndSuccessOnFinish(
        BASIC_WIFI_TEST_STAGE_SCAN_MONITOR);
    startScanAsyncTestStage();
  }
}

void BasicWifiTest::startScanAsyncTestStage() {
  if (mWifiCapabilities & CHRE_WIFI_CAPABILITIES_ON_DEMAND_SCAN) {
    testRequestScanAsync();
    resetCurrentWifiRequest(&kOnDemandScanCookie,
                            CHRE_WIFI_REQUEST_TYPE_REQUEST_SCAN,
                            CHRE_WIFI_SCAN_RESULT_TIMEOUT_NS);
  } else if (mWifiCapabilities & CHRE_WIFI_CAPABILITIES_SCAN_MONITORING) {
    mTestSuccessMarker.markStageAndSuccessOnFinish(
        BASIC_WIFI_TEST_STAGE_SCAN_ASYNC);
    testConfigureScanMonitorAsync(false /* enable */,
                                  &kDisableScanMonitoringCookie);
    resetCurrentWifiRequest(&kDisableScanMonitoringCookie,
                            CHRE_WIFI_REQUEST_TYPE_CONFIGURE_SCAN_MONITOR,
                            CHRE_ASYNC_RESULT_TIMEOUT_NS);
  } else {
    mTestSuccessMarker.markStageAndSuccessOnFinish(
        BASIC_WIFI_TEST_STAGE_SCAN_ASYNC);
    mStartTimestampNs = chreGetTime();
    startRangingAsyncTestStage();
  }
}

void BasicWifiTest::startRangingAsyncTestStage() {
  // If no scans were received, the test has nothing to range with so simply
  // mark it as a success.
  if (mWifiCapabilities & CHRE_WIFI_CAPABILITIES_RTT_RANGING &&
      mLatestWifiScanResults.size() != 0) {
    testRequestRangingAsync();
    resetCurrentWifiRequest(&kRequestRangingCookie,
                            CHRE_WIFI_REQUEST_TYPE_RANGING,
                            CHRE_WIFI_RANGING_RESULT_TIMEOUT_NS);
  } else {
    mTestSuccessMarker.markStageAndSuccessOnFinish(
        BASIC_WIFI_TEST_STAGE_SCAN_RTT);
  }
}

/**
 * Calls API chreWifiRequestRangingAsync. Sends fatal failure to host if the
 * API call fails.
 */
void BasicWifiTest::testRequestRangingAsync() {
  const struct chreWifiScanResult* aps = mLatestWifiScanResults.data();
  uint8_t length = static_cast<uint8_t>(mLatestWifiScanResults.size());

  LOGI("Starts ranging test");
  // Sending an array larger than CHRE_WIFI_RANGING_LIST_MAX_LEN will cause
  // an immediate failure.
  uint8_t maxLength =
      std::min(length, static_cast<uint8_t>(CHRE_WIFI_RANGING_LIST_MAX_LEN));

  auto targetList =
      chre::MakeUniqueArray<struct chreWifiRangingTarget[]>(maxLength);
  EXPECT_NE_OR_RETURN(targetList, nullptr,
                      "Failed to allocate array for issuing a ranging request");

  uint8_t targetCount = 0;
  for (uint8_t i = 0; i < length && targetCount < maxLength; i++) {
    if (BITMASK_HAS_VALUE(aps[i].flags,
                          CHRE_WIFI_SCAN_RESULT_FLAGS_IS_FTM_RESPONDER)) {
      chreWifiRangingTargetFromScanResult(&aps[i], &targetList[targetCount]);
      targetCount++;
    }
  }

  if (targetCount > 0) {
    LOGI("Found %" PRIu8 " RTT-capable AP(s)", targetCount);
    mExpectedRangingAsyncResult = true;
  } else {
    LOGI("No RTT-capable APs found, expecting ranging request will fail");
    mExpectedRangingAsyncResult = false;
    // Populate the target list with APs known to not support ranging to verify
    // that the ranging request fails as expected.
    for (uint8_t i = 0; i < maxLength; i++) {
      chreWifiRangingTargetFromScanResult(&aps[i], &targetList[i]);
      targetCount++;
    }
  }

  mExpectedRangingResultCount = targetCount;
  struct chreWifiRangingParams params = {.targetListLen = targetCount,
                                         .targetList = targetList.get()};
  if (!chreWifiRequestRangingAsync(&params, &kRequestRangingCookie)) {
    EXPECT_FAIL_RETURN("Failed to request ranging for a list of WiFi scans.");
    mExpectedRangingAsyncResult.reset();
  }
}


void BasicWifiTest::resetCurrentWifiRequest(const void *cookie,
                                            uint8_t requestType,
                                            uint64_t timeoutNs) {
  chreAsyncRequest request = {.cookie = cookie,
                              .requestType = requestType,
                              .requestTimeNs = chreGetTime(),
                              .timeoutNs = timeoutNs};
  mCurrentWifiRequest = request;
}

void BasicWifiTest::validateWifiScanEvent(const chreWifiScanEvent *eventData) {
  if (eventData->version != CHRE_WIFI_SCAN_EVENT_VERSION) {
    EXPECT_FAIL_RETURN_UINT8("Got unexpected scan event version %d",
                             eventData->version);
  }

  if (mNextExpectedIndex != eventData->eventIndex) {
    LOGE("Expected index: %" PRIu32 ", received index: %" PRIu8,
         mNextExpectedIndex, eventData->eventIndex);
    EXPECT_FAIL_RETURN("Received out-of-order events");
  }
  mNextExpectedIndex++;

  if (eventData->eventIndex == 0) {
    mWiFiScanResultRemaining = eventData->resultTotal;
  }
  if (mWiFiScanResultRemaining < eventData->resultCount) {
    LOGE("Remaining scan results %" PRIu32 ", received %" PRIu8,
         mWiFiScanResultRemaining, eventData->resultCount);
    EXPECT_FAIL_RETURN("Received too many WiFi scan results");
  }
  mWiFiScanResultRemaining -= eventData->resultCount;

  validateWifiScanResult(eventData->resultCount, eventData->results);

  // Save the latest results for future tests retaining old data if the new
  // scan is empty (so the test has something to use).
  if (eventData->resultCount > 0) {
    mLatestWifiScanResults.copy_array(eventData->results,
                                      eventData->resultCount);
  }

  LOGI("Remaining scan result is %" PRIu32, mWiFiScanResultRemaining);

  if (mWiFiScanResultRemaining == 0) {
    mNextExpectedIndex = 0;
    mNextScanResultWasRequested = false;
    mTestSuccessMarker.markStageAndSuccessOnFinish(
        BASIC_WIFI_TEST_STAGE_SCAN_ASYNC);
    if (mWifiCapabilities & CHRE_WIFI_CAPABILITIES_SCAN_MONITORING) {
      testConfigureScanMonitorAsync(false /* enable */,
                                    &kDisableScanMonitoringCookie);
      resetCurrentWifiRequest(&kDisableScanMonitoringCookie,
                              CHRE_WIFI_REQUEST_TYPE_CONFIGURE_SCAN_MONITOR,
                              CHRE_ASYNC_RESULT_TIMEOUT_NS);
    } else {
      mStartTimestampNs = chreGetTime();
      startRangingAsyncTestStage();
    }
  }
}

void BasicWifiTest::validateWifiScanResult(uint8_t count,
                                           const chreWifiScanResult *results) {
  for (uint8_t i = 0; i < count; ++i) {
    LOGI("Scan result [%" PRIu8 "]: band %" PRIu8 ", channelWidth %" PRIu8
         ", primaryChannel %" PRIu32 ", centerFreqPrimary %" PRIu32
         ", centerFreqSecondary %" PRIu32 ", rssi %" PRId8,
         i, results[i].band, results[i].channelWidth, results[i].primaryChannel,
         results[i].centerFreqPrimary, results[i].centerFreqSecondary,
         results[i].rssi);

    if (results[i].ssidLen > CHRE_WIFI_SSID_MAX_LEN) {
      EXPECT_FAIL_RETURN_UINT8("Got unexpected ssidLen %d", results[i].ssidLen);
    }

    // TODO: Enable fatal failures on band, RSSI, and primary channel
    //       validations when proper error waiver is implemented in CHQTS.
    if (results[i].band != CHRE_WIFI_BAND_2_4_GHZ &&
        results[i].band != CHRE_WIFI_BAND_5_GHZ) {
      LOGE("Got unexpected band %d", results[i].band);
    }

    validateRssi(results[i].rssi);

    validateFreqAndChannel(results[i].primaryChannel, results[i].band,
                           mApiVersion, "primaryChannel");
    validateCenterFreq(results[i], mApiVersion);
    if (mWifiCapabilities & CHRE_WIFI_CAPABILITIES_VENUE_INFO) {
      validateVenueInfo(results[i]);
    } else if (mApiVersion >= CHRE_API_VERSION_1_12) {
      EXPECT_EQ_OR_RETURN(
          results[i].venueInfo, 0,
          "Received non-zero venue info when capability not set");
    }
  }
}

void BasicWifiTest::validateRangingEvent(
    const chreWifiRangingEvent *eventData) {
  if (eventData->version != CHRE_WIFI_RANGING_EVENT_VERSION) {
    EXPECT_FAIL_RETURN_UINT8("Got unexpected ranging event version %d",
                             eventData->version);
  }

  EXPECT_EQ_OR_RETURN(eventData->resultCount, mExpectedRangingResultCount,
                      "RTT ranging result count was not the same as the "
                      "requested target list size");
  validateRangingEventArray(mLatestWifiScanResults.data(),
                            mLatestWifiScanResults.size(), eventData);

  for (uint8_t i = 0; i < eventData->resultCount; i++) {
    auto &result = eventData->results[i];
    auto currentTime = chreGetTime();
    if (result.timestamp < mStartTimestampNs ||
        result.timestamp > currentTime) {
      LOGE("Invalid Ranging result timestamp = %" PRIu64 " (%" PRIu64
           ", %" PRIu64 "). Status = %" PRIu8,
           result.timestamp, mStartTimestampNs, currentTime, result.status);
      EXPECT_FAIL_RETURN("Invalid ranging result timestamp");
    }

    if (result.status != CHRE_WIFI_RANGING_STATUS_SUCCESS) {
      if (result.rssi != 0 || result.distance != 0 ||
          result.distanceStdDev != 0) {
        EXPECT_FAIL_RETURN(
            "Ranging result with failure status had non-zero state");
      }
    } else {
      validateRssi(result.rssi);

      // TODO(b/289432591): Use EXPECT_FAIL to check ranging distance
      // results.
      constexpr uint32_t kMaxDistanceMillimeters = 100 * 1000;
      if (result.distance > kMaxDistanceMillimeters) {
        LOGE("Ranging result was more than 100 meters away %" PRIu32,
             result.distance);
      }

      constexpr uint32_t kMaxStdDevMillimeters = 10 * 1000;
      if (result.distanceStdDev > kMaxStdDevMillimeters) {
        LOGE("Ranging result distance stddev was more than 10 meters %" PRIu32,
             result.distanceStdDev);
      }

      if (result.flags & CHRE_WIFI_RTT_RESULT_HAS_LCI) {
        validateLci(&result.lci);
      }
    }
  }
}

bool BasicWifiTest::rangingEventExpected() {
  return mTestSuccessMarker.isStageMarked(BASIC_WIFI_TEST_STAGE_SCAN_ASYNC) &&
         !mTestSuccessMarker.isStageMarked(BASIC_WIFI_TEST_STAGE_SCAN_RTT);
}

bool BasicWifiTest::scanEventExpected() {
  bool scanMonitoringFinished =
      mTestSuccessMarker.isStageMarked(BASIC_WIFI_TEST_STAGE_SCAN_MONITOR);
  bool onDemandScanFinished =
      mTestSuccessMarker.isStageMarked(BASIC_WIFI_TEST_STAGE_SCAN_ASYNC);
  if (mWifiCapabilities & CHRE_WIFI_CAPABILITIES_SCAN_MONITORING) {
    return !scanMonitoringFinished && !onDemandScanFinished;
  } else {
    return scanMonitoringFinished && !onDemandScanFinished;
  }
}

}  // namespace general_test
