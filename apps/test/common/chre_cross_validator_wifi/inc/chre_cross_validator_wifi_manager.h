/*
 * Copyright (C) 2020 The Android Open Source Project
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

#ifndef CHRE_CROSS_VALIDATOR_WIFI_MANAGER_H_
#define CHRE_CROSS_VALIDATOR_WIFI_MANAGER_H_

#include <pb_common.h>
#include <pb_decode.h>
#include <pb_encode.h>

#include <cinttypes>
#include <cstdint>

#include "chre/util/dynamic_vector.h"
#include "chre/util/fixed_string_builder.h"
#include "chre/util/singleton.h"
#include "chre_api/chre.h"
#include "chre_api/chre/wifi.h"
#include "chre_cross_validation_wifi.nanopb.h"
#include "chre_test_common.nanopb.h"
#include "wifi_scan_result.h"

namespace chre::cross_validator_wifi {

/**
 * Class to manage a CHRE cross validator wifi nanoapp.
 */
class Manager {
 public:
  /**
   * Handle a CHRE event.
   *
   * @param senderInstanceId The instand ID that sent the event.
   * @param eventType The type of the event.
   * @param eventData The data for the event.
   */
  void handleEvent(uint32_t senderInstanceId, uint16_t eventType,
                   const void *eventData);

 private:
  struct CrossValidatorState {
    uint16_t hostEndpoint;
  };

  chre_cross_validation_wifi_Step mStep = chre_cross_validation_wifi_Step_INIT;

  //! Struct that holds some information about the state of the cross validator
  CrossValidatorState mCrossValidatorState;

  DynamicVector<WifiScanResult> mApScanResults;

  // Nanoapp might receive multiple batches when there are different host asking
  // for scan.
  // This stores each batch separately to allow individual verification.
  DynamicVector<DynamicVector<chreWifiScanResult>> mChreScanResults;

  // The expected max chre scan results to be validated. This number is an
  // arbitrary number we assume that CHRE can handle. It is perfectly fine for
  // CHRE to receive more result.
  uint8_t mExpectedMaxChreResultCanHandle = 100;

  // Bool for tracking if we have seen the start of a scan result series. Used
  // to avoid catching the tail end of a previous scan result.
  bool mScanStartSeen = false;

  //! The number of CHRE scan result batches that have been processed and
  //! verified.
  size_t mNumChreScanResultsProcessed = 0;

  //! Bools indicating that data collection is complete for each side
  bool mApDataCollectionDone = false;
  bool mChreDataCollectionDone = false;

  //! The timer handle for the data collection timeout.
  uint32_t mTimeoutTimerHandle = CHRE_TIMER_INVALID;

  /**
   * Handle a message from the host.
   * @param senderInstanceId The instance id of the sender.
   * @param data The message from the host's data.
   */
  void handleMessageFromHost(uint32_t senderInstanceId,
                             const chreMessageFromHostData *data);

  /**
   * Handle a step start message from the host.
   *
   * @param stepStartCommand The step start command proto.
   */
  void handleStepStartMessage(
      chre_cross_validation_wifi_StepStartCommand stepStartCommand);

  /**
   * Handle a timer event.
   *
   * @param eventData The cookie passed to the timer.
   */
  void handleTimerEvent(const void *eventData);

  /**
   * Sends the test result to host.
   *
   * @param errorMessage Error message string if the test failed, or nullptr if
   * the test succeeded.
   */
  void sendTestResult(const char *errorMessage = nullptr) const;

  /**
   * Sends the test result to host.
   *
   * @param errorMessage Error message string builder. If empty, the test is
   * considered successful.
   */
  void sendTestResult(const FixedStringBuilder<256> &errorMessage) const;

  /**
   * @param capabilitiesFromChre The number with flags that represent the
   *        different wifi capabilities.
   * @return The wifi capabilities proto message for the host.
   */
  static chre_cross_validation_wifi_WifiCapabilities
  makeWifiCapabilitiesMessage(uint32_t capabilitiesFromChre);

  /**
   * Handle a wifi scan result data message sent from AP.
   *
   * @param hostData The message.
   */
  void handleDataMessage(const chreMessageFromHostData *hostData);

  /**
   * Handle a wifi scan result event from a CHRE event.
   *
   * @param event the wifi scan event from CHRE api.
   */
  void handleWifiScanResult(const chreWifiScanEvent *event);

  /**
   * Compare the AP and CHRE wifi scan results and send test result to host.
   */
  void compareAndSendResultToHost();

  /**
   * Verify the wifi scan results are matching between AP and CHRE.
   *
   * @return true if a matching batch was found.
   */
  bool verifyScanResults();

  /**
   * Verify that the number of AP and CHRE scan results fall within expected
   * bounds.
   *
   * @param apResults List of AP scan results.
   * @param chreBatch Current batch of CHRE scan results.
   * @param maxExpected The expected max CHRE results.
   * @return true if counts are valid.
   */
  bool verifyScanResultCounts(
      const DynamicVector<WifiScanResult> &apResults,
      const DynamicVector<chreWifiScanResult> &chreBatch, uint8_t maxExpected);

  /**
   * Verify that each result in the CHRE batch has a matching valid result in
   * the AP results.
   *
   * @param chreBatch Current batch of CHRE scan results.
   * @param apResults List of AP scan results (modified to track 'seen' state).
   * @return true if all CHRE results match AP results.
   */
  bool verifyChreResultsMatchAp(
      const DynamicVector<chreWifiScanResult> &chreBatch,
      DynamicVector<WifiScanResult> &apResults);

  /**
   * Verify that all expected AP results were seen in the CHRE batch.
   *
   * @param apResults List of AP scan results.
   * @return true if all expected AP results were seen.
   */
  bool verifyApResultsSeenInChre(
      const DynamicVector<WifiScanResult> &apResults);

  /**
   * Get the scan result that has the same bssid as the scan result passed.
   *
   * @param results        The list of scan results to search through.
   * @param queryResult    The result to search with.
   *
   * @return               The index of the matched scan result in the list if
   *                       found, otherwise SIZE_MAX.
   */
  static size_t getMatchingScanResultIndex(
      const DynamicVector<WifiScanResult> &results,
      const WifiScanResult &queryResult);

  /**
   * Handle wifi async result event with event data.
   *
   * @param result The data for the event.
   */
  void handleWifiAsyncResult(const chreAsyncResult *result);

  //! Buffer to store the detailed reason for the last verification failure.
  FixedStringBuilder<256> mLastErrorMsg;

  /**
   * Helper to store an error message in mLastErrorMsg.
   */
  void setLastError(const char *errorMsg);
};

// The chre cross validator manager singleton.
typedef chre::Singleton<Manager> ManagerSingleton;

}  // namespace chre::cross_validator_wifi

#endif  // CHRE_CROSS_VALIDATOR_WIFI_MANAGER_H_
