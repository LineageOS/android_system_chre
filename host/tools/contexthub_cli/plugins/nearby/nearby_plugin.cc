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

#include "ble_filter.pb.h"
#include "filter.pb.h"
#include "nearby_extension.pb.h"
#include "pb_decode.h"
#include "pb_encode.h"
#include "plugin_interface.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <string>
#include <vector>

namespace android::chre::contexthub_cli::nearby {

/**
 * @brief A contexthub_cli plugin to interact with the Nearby Presence nanoapp.
 *
 * This plugin allows developers to trigger BLE scanning in the Nearby nanoapp
 * using realistic Nearby BLE filters (Fast Pair + Presence) for power and
 * functional testing. It communicates with the nanoapp using the Context Hub
 * HAL's legacy messaging API.
 */
class NearbyPlugin : public IEndpointPlugin {
 public:
  NearbyPlugin() = default;
  ~NearbyPlugin() override = default;

  /**
   * @brief Returns the configuration for the Nearby plugin.
   */
  const PluginConfig *getPluginConfig() const override {
    static const PluginConfig config = {
        .pluginVersion = PLUGIN_INTERFACE_VERSION_CURRENT,
        .endpointId = 0x476f6f676c001031,  // Nearby App ID
        .messagingModel = MessagingModel::LEGACY,
        .serviceDescriptor = nullptr};
    return &config;
  }

  static constexpr uint32_t kDefaultLatencyMs = 2000;  // 2s default latency

  // CHRE Nearby Extension Message Types
  static constexpr uint32_t kMessageTypeExtConfigRequest = 6;
  static constexpr uint32_t kMessageTypeExtConfigResponse = 7;

  // Tracker Filter Default Constants
  static constexpr int32_t kDefaultRssiThreshold = 127;
  static constexpr uint32_t kDefaultSampleIntervalMs = 60000;
  static constexpr uint32_t kDefaultMaxTrackerCount = 30;
  static constexpr uint32_t kDefaultNotifyThresholdTrackerCount = 28;
  static constexpr uint32_t kDefaultMaxHistoryCount = 20;
  static constexpr uint32_t kDefaultLostTimeoutMs = 90000;
  static constexpr uint32_t kDefaultOpportunisticFlushThresholdTimeMs = 300000;
  static constexpr uint32_t kDefaultActiveIntervalMs = 0;
  static constexpr uint32_t kDefaultActiveWindowMs = 0;

  /**
   * @brief Prints help information for the supported commands.
   */
  void printHelp() const override {
    std::cout
        << "Supported commands:\n"
        << "  start_scan [latency_ms]\n"
        << "    Configure Fast Pair and Nearby Presence BLE filters and start "
           "scanning.\n"
        << "    Optional latency_ms sets batching delay in milliseconds "
           "(default: "
        << kDefaultLatencyMs << " ms).\n"
        << "  monitor_results [duration_s] [expand]\n"
        << "    Listen for and print live BLE scan results from nanoapp.\n"
        << "    Optional duration_s sets listen time in seconds "
           "(default: 0 = indefinite).\n"
        << "    Optional keyword 'expand' outputs un-truncated payloads "
           "(default: truncated at 16B).\n"
        << "  stop_scan\n"
        << "    Clear Fast Pair and Nearby Presence scan filters and stop "
           "scanning.\n"
        << "  start_tracker_scan\n"
        << "    Configure SPOT, AirTag, and DULT tracker scan filters with default "
           "parameters and start scanning.\n"
        << "  stop_tracker_scan\n"
        << "    Clear tracker scan filters and stop tracker scanning.\n"
        << "  flush_tracker_reports\n"
        << "    Manually request nanoapp to flush buffered tracker "
           "reports.\n";
  }

  /**
   * @brief Routes the command execution to the appropriate helper function.
   */
  bool executeCommand(const Command &command,
                      IPluginContext *context) override {
    if (std::strcmp(command.name, "start_scan") == 0) {
      if (command.argumentCount > 1) {
        std::cerr << "Too many arguments for start_scan. Expected at most 1 "
                     "argument (latency_ms)."
                  << std::endl;
        return false;
      }
      uint32_t latencyMs = kDefaultLatencyMs;
      if (command.argumentCount == 1) {
        const char *arg = command.arguments[0];
        const char *parseStart = (arg[0] == '+') ? arg + 1 : arg;
        auto [ptr, ec] =
            std::from_chars(parseStart, arg + std::strlen(arg), latencyMs);
        if (ec != std::errc() || *ptr != '\0') {
          std::cerr << "Invalid latency_ms argument: " << arg
                    << ". Must be a non-negative integer." << std::endl;
          return false;
        }
      }
      return executeStartScan(context, latencyMs);
    } else if (std::strcmp(command.name, "monitor_results") == 0) {
      if (command.argumentCount > 2) {
        std::cerr << "Too many arguments for monitor_results. Usage: "
                     "monitor_results [duration_s] [expand]"
                  << std::endl;
        return false;
      }
      uint32_t durationSec = 0;  // Default 0 = indefinite
      bool expand = false;
      bool durationSet = false;
      for (int i = 0; i < command.argumentCount; i++) {
        const char *arg = command.arguments[i];
        if (std::strcmp(arg, "expand") == 0) {
          if (expand) {
            std::cerr << "Duplicate keyword 'expand' provided." << std::endl;
            return false;
          }
          expand = true;
        } else {
          if (durationSet) {
            std::cerr << "Multiple duration arguments provided. Only one "
                         "duration_s is allowed."
                      << std::endl;
            return false;
          }
          const char *parseStart = (arg[0] == '+') ? arg + 1 : arg;
          auto [ptr, ec] =
              std::from_chars(parseStart, arg + std::strlen(arg), durationSec);
          if (ec != std::errc() || *ptr != '\0') {
            std::cerr << "Invalid argument for monitor_results: " << arg
                      << ". Expected integer duration_s or keyword 'expand'."
                      << std::endl;
            return false;
          }
          durationSet = true;
        }
      }
      return executeMonitorResults(context, durationSec, expand);
    } else if (std::strcmp(command.name, "stop_scan") == 0) {
      if (command.argumentCount > 0) {
        std::cerr << "stop_scan does not accept any arguments." << std::endl;
        return false;
      }
      return executeStopScan(context);
    } else if (std::strcmp(command.name, "start_tracker_scan") == 0) {
      if (command.argumentCount > 0) {
        std::cerr << "start_tracker_scan does not accept any arguments."
                  << std::endl;
        return false;
      }
      return executeStartTrackerScan(context);
    } else if (std::strcmp(command.name, "stop_tracker_scan") == 0) {
      if (command.argumentCount > 0) {
        std::cerr << "stop_tracker_scan does not accept any arguments."
                  << std::endl;
        return false;
      }
      return executeStopTrackerScan(context);
    } else if (std::strcmp(command.name, "flush_tracker_reports") == 0) {
      if (command.argumentCount > 0) {
        std::cerr << "flush_tracker_reports does not accept any arguments."
                  << std::endl;
        return false;
      }
      return executeFlushTrackerReports(context);
    }
    return false;
  }

 private:
  /**
   * @brief Helper to encode ExtConfigRequest, send it, and wait for
   * acknowledgment.
   */
  bool sendExtConfigRequestAndAwaitAck(
      IPluginContext *context,
      const nearby_extension_ExtConfigRequest &request) {
    uint8_t buffer[2048];
    pb_ostream_t stream = pb_ostream_from_buffer(buffer, sizeof(buffer));
    if (!pb_encode(&stream, nearby_extension_ExtConfigRequest_fields,
                   &request)) {
      std::cerr << "Failed to encode ExtConfigRequest." << std::endl;
      return false;
    }

    PluginMessage msg = {.messageType = kMessageTypeExtConfigRequest,
                         .messageBodySize = stream.bytes_written,
                         .messageBody = buffer};

    if (!context->sendMessage(msg)) {
      std::cerr << "Failed to send EXT_CONFIG_REQUEST." << std::endl;
      return false;
    }

    PluginMessage response;
    auto startTime = std::chrono::steady_clock::now();
    constexpr int64_t kTimeoutMs = 2000;

    while (true) {
      auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - startTime)
                         .count();
      int64_t remaining = kTimeoutMs - elapsed;
      if (remaining <= 0) {
        std::cerr << "Timed out waiting for EXT_CONFIG_RESPONSE ack."
                  << std::endl;
        return false;
      }

      if (!context->receiveMessage(
              response, static_cast<uint32_t>(
                            std::min<int64_t>(remaining, kTimeoutMs)))) {
        continue;
      }

      if (response.messageType == kMessageTypeExtConfigResponse) {
        nearby_extension_ExtConfigResponse extResp =
            nearby_extension_ExtConfigResponse_init_zero;
        pb_istream_t inStream = pb_istream_from_buffer(
            static_cast<const pb_byte_t *>(response.messageBody),
            response.messageBodySize);
        if (!pb_decode(&inStream, nearby_extension_ExtConfigResponse_fields,
                       &extResp)) {
          std::cerr << "Failed to decode EXT_CONFIG_RESPONSE." << std::endl;
          return false;
        }

        if (extResp.has_result && extResp.result == 0) {
          return true;
        }

        std::cerr << "Received error response from Nearby nanoapp (result="
                  << extResp.result << ")." << std::endl;
        return false;
      }
    }
    return false;
  }

  /**
   * @brief Configures SPOT, AirTag, and DULT tracker scan filters and starts scanning.
   */
  bool executeStartTrackerScan(IPluginContext *context) {
    nearby_extension_ExtConfigRequest request =
        nearby_extension_ExtConfigRequest_init_zero;
    request.has_request_id = true;
    request.request_id = 1;
    request.which_config =
        nearby_extension_ExtConfigRequest_tracker_filter_config_tag;

    auto &cfg = request.config.tracker_filter_config;
    cfg.has_rssi_threshold = true;
    cfg.rssi_threshold = kDefaultRssiThreshold;
    cfg.has_sample_interval_ms = true;
    cfg.sample_interval_ms = kDefaultSampleIntervalMs;
    cfg.has_max_tracker_count = true;
    cfg.max_tracker_count = kDefaultMaxTrackerCount;
    cfg.has_notify_threshold_tracker_count = true;
    cfg.notify_threshold_tracker_count = kDefaultNotifyThresholdTrackerCount;
    cfg.has_max_history_count = true;
    cfg.max_history_count = kDefaultMaxHistoryCount;
    cfg.has_lost_timeout_ms = true;
    cfg.lost_timeout_ms = kDefaultLostTimeoutMs;
    cfg.has_opportunistic_flush_threshold_time_ms = true;
    cfg.opportunistic_flush_threshold_time_ms =
        kDefaultOpportunisticFlushThresholdTimeMs;
    cfg.has_active_interval_ms = true;
    cfg.active_interval_ms = kDefaultActiveIntervalMs;
    cfg.has_active_window_ms = true;
    cfg.active_window_ms = kDefaultActiveWindowMs;

    constexpr auto kAdTypeServiceData16 =
        static_cast<nearby_extension_ChreBleGenericFilter_ChreBleAdType>(0x16);
    constexpr auto kAdTypeManufacturer =
        static_cast<nearby_extension_ChreBleGenericFilter_ChreBleAdType>(0xFF);

    // Filter 0: SPOT Service Data (0xFEAA, 0x40 frame type)
    auto &spot = cfg.hardware_filter[0];
    spot.has_type = true;
    spot.type = kAdTypeServiceData16;
    spot.has_len = true;
    spot.len = 3;
    spot.has_data = true;
    spot.data[0] = 0xAA;
    spot.data[1] = 0xFE;
    spot.data[2] = 0x40;
    spot.has_data_mask = true;
    spot.data_mask[0] = 0xFF;
    spot.data_mask[1] = 0xFF;
    spot.data_mask[2] = 0xF0;

    // Filter 1: Apple AirTag Manufacturer Data (0x004C, 0x12 0x19)
    auto &atag = cfg.hardware_filter[1];
    atag.has_type = true;
    atag.type = kAdTypeManufacturer;
    atag.has_len = true;
    atag.len = 4;
    atag.has_data = true;
    atag.data[0] = 0x4C;
    atag.data[1] = 0x00;
    atag.data[2] = 0x12;
    atag.data[3] = 0x19;
    atag.has_data_mask = true;
    atag.data_mask[0] = 0xFF;
    atag.data_mask[1] = 0xFF;
    atag.data_mask[2] = 0xFF;
    atag.data_mask[3] = 0xFF;

    // Filter 2: DULT Service Data (0xFCB2, 0x00 0x19)
    auto &dult = cfg.hardware_filter[2];
    dult.has_type = true;
    dult.type = kAdTypeServiceData16;
    dult.has_len = true;
    dult.len = 4;
    dult.has_data = true;
    dult.data[0] = 0xB2;
    dult.data[1] = 0xFC;
    dult.data[2] = 0x00;
    dult.data[3] = 0x19;
    dult.has_data_mask = true;
    dult.data_mask[0] = 0xFF;
    dult.data_mask[1] = 0xFF;
    dult.data_mask[2] = 0x00;
    dult.data_mask[3] = 0xFF;

    cfg.hardware_filter_count = 3;

    std::cout
        << "Sent Tracker scan config to Nearby nanoapp. Waiting for ack..."
        << std::endl;

    if (sendExtConfigRequestAndAwaitAck(context, request)) {
      std::cout << "Nearby nanoapp acknowledged Tracker scan config: Success. "
                << "Tracker scanning started." << std::endl;
      return true;
    }
    return false;
  }

  /**
   * @brief Clears tracker scan filters, stopping tracker scanning.
   */
  bool executeStopTrackerScan(IPluginContext *context) {
    nearby_extension_ExtConfigRequest request =
        nearby_extension_ExtConfigRequest_init_zero;
    request.has_request_id = true;
    request.request_id = 1;
    request.which_config =
        nearby_extension_ExtConfigRequest_tracker_filter_config_tag;

    request.config.tracker_filter_config.hardware_filter_count = 0;

    std::cout
        << "Sent stop Tracker scan config to Nearby nanoapp. Waiting for ack..."
        << std::endl;

    if (sendExtConfigRequestAndAwaitAck(context, request)) {
      std::cout << "Nearby nanoapp acknowledged stop Tracker scan: Success."
                << std::endl;
      return true;
    }
    return false;
  }

  /**
   * @brief Sends FlushTrackerReports to request an on-demand report flush.
   */
  bool executeFlushTrackerReports(IPluginContext *context) {
    nearby_extension_ExtConfigRequest request =
        nearby_extension_ExtConfigRequest_init_zero;
    request.has_request_id = true;
    request.request_id = 2;
    request.which_config =
        nearby_extension_ExtConfigRequest_flush_tracker_reports_tag;

    std::cout
        << "Sent FlushTrackerReports to Nearby nanoapp. Waiting for ack..."
        << std::endl;

    if (sendExtConfigRequestAndAwaitAck(context, request)) {
      std::cout << "Nearby nanoapp acknowledged FlushTrackerReports: Success."
                << std::endl;
      return true;
    }
    return false;
  }
  /**
   * @brief Helper to encode filters, send them, and wait for acknowledgment.
   *
   * Encapsulates the common logic of Nanopb encoding, sending the
   * MESSAGE_FILTERS message, and synchronously waiting for the SUCCESS/FAILURE
   * ack from the nanoapp.
   */
  bool sendFiltersAndAwaitAck(IPluginContext *context,
                              const nearby_BleFilters &filters) {
    size_t size;
    if (!pb_get_encoded_size(&size, nearby_BleFilters_fields, &filters)) {
      std::cerr << "Failed to get BleFilters size." << std::endl;
      return false;
    }

    std::vector<uint8_t> buffer(size);

    pb_ostream_t stream = pb_ostream_from_buffer(buffer.data(), size);
    if (!pb_encode(&stream, nearby_BleFilters_fields, &filters)) {
      std::cerr << "Failed to encode BleFilters." << std::endl;
      return false;
    }

    PluginMessage msg = {.messageType = lbs_FilterMessageType_MESSAGE_FILTERS,
                         .messageBody = buffer.data(),
                         .messageBodySize = size};

    if (!context->sendMessage(msg)) {
      std::cerr << "Failed to send MESSAGE_FILTERS." << std::endl;
      return false;
    }

    // Synchronously wait for the nanoapp's acknowledgment.
    // We loop to ignore any interleaved filter results (MESSAGE_FILTER_RESULTS)
    // that might already be in flight, while strictly respecting the total
    // timeout.
    PluginMessage response;
    auto startTime = std::chrono::steady_clock::now();
    constexpr int64_t kTimeoutMs = 2000;

    bool success = false;
    bool timedOut = false;
    bool ackFailure = false;

    while (true) {
      auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::steady_clock::now() - startTime)
                         .count();
      int64_t remainingTimeoutMs = kTimeoutMs - elapsed;
      if (remainingTimeoutMs <= 0) {
        timedOut = true;
        break;
      }

      if (!context->receiveMessage(response,
                                   static_cast<uint32_t>(remainingTimeoutMs))) {
        timedOut = true;
        break;
      }

      if (response.messageType == lbs_FilterMessageType_MESSAGE_SUCCESS) {
        success = true;
        break;
      } else if (response.messageType ==
                 lbs_FilterMessageType_MESSAGE_FAILURE) {
        ackFailure = true;
        break;
      } else if (response.messageType ==
                 lbs_FilterMessageType_MESSAGE_FILTER_RESULTS) {
        // Silently ignore interleaved filter results that were already in
        // flight.
      } else {
        // Ignore other non-terminal message types (e.g. heartbeats, status
        // updates) to prevent premature command failure, while warning the
        // developer.
        std::cout << "Ignored unexpected message type from Nearby nanoapp: "
                  << response.messageType << std::endl;
      }
    }

    if (success) {
      return true;
    }

    if (timedOut) {
      std::cerr << "Timed out waiting for acknowledgment from Nearby nanoapp."
                << std::endl;
    } else if (ackFailure) {
      std::cerr << "Nearby nanoapp acknowledged filter config: Failure."
                << std::endl;
    }

    return false;
  }

  /**
   * @brief Configures Fast Pair and Nearby Presence BLE filters and starts
   * scanning.
   */
  bool executeStartScan(IPluginContext *context, uint32_t latencyMs) {
    nearby_BleFilters filters = nearby_BleFilters_init_zero;

    // Verify that the generated struct has enough capacity for our 2 Nearby
    // BLE filters.
    size_t maxFilters = std::size(filters.filter);
    if (maxFilters < 2) {
      std::cerr
          << "BleFilters struct has insufficient capacity for Nearby filters: "
          << maxFilters << " < 2" << std::endl;
      return false;
    }

    // Filter 0: Fast Pair Subsequent Pair
    filters.filter[0].has_id = true;
    filters.filter[0].id = 0;
    filters.filter[0].has_latency_ms = true;
    filters.filter[0].latency_ms = latencyMs;

    // Verify that the generated struct has enough capacity for the DataElement.
    size_t maxDataElements = std::size(filters.filter[0].data_element);
    if (maxDataElements < 1) {
      std::cerr
          << "BleFilter struct has insufficient capacity for DataElements: "
          << maxDataElements << " < 1" << std::endl;
      return false;
    }
    filters.filter[0].data_element_count = 1;

    filters.filter[0].data_element[0].has_key = true;
    filters.filter[0].data_element[0].key =
        nearby_DataElement_ElementType_DE_FAST_PAIR_ACCOUNT_KEY;

    // Verify that the value buffer has enough capacity for the 16-byte Fast
    // Pair Account Key.
    constexpr size_t kFastPairAccountKeyLength = 16;
    size_t maxValueSize = std::size(filters.filter[0].data_element[0].value);
    if (maxValueSize < kFastPairAccountKeyLength) {
      std::cerr << "DataElement value buffer is too small for Fast Pair key: "
                << maxValueSize << " < " << kFastPairAccountKeyLength
                << std::endl;
      return false;
    }

    filters.filter[0].data_element[0].has_value = true;
    filters.filter[0].data_element[0].has_value_length = true;
    filters.filter[0].data_element[0].value_length = kFastPairAccountKeyLength;
    // Note: Nanopb's nearby_BleFilters_init_zero already zeroes out the value
    // buffer, so no explicit memset is needed.

    // Filter 1: Nearby Presence V0
    filters.filter[1].has_id = true;
    filters.filter[1].id = 1;
    filters.filter[1].has_latency_ms = true;
    filters.filter[1].latency_ms = latencyMs;
    filters.filter[1].has_intent = true;
    filters.filter[1].intent = 1;  // Presence intent
    // Note: data_element_count for Filter 1 is implicitly 0 due to init_zero.
    filters.filter_count = 2;

    std::cout << "Sent Nearby BLE filters to Nearby nanoapp. Waiting for "
                 "acknowledgment..."
              << std::endl;

    if (sendFiltersAndAwaitAck(context, filters)) {
      std::cout << "Nearby nanoapp acknowledged filter config: Success. "
                << "Scanning should start." << std::endl;
      return true;
    }
    return false;
  }

  /**
   * @brief Clears Fast Pair and Nearby Presence scan filters, which instructs
   * the nanoapp to stop scanning.
   */
  bool executeStopScan(IPluginContext *context) {
    nearby_BleFilters filters = nearby_BleFilters_init_zero;
    filters.filter_count = 0;

    std::cout << "Cleared filters. Waiting for acknowledgment..." << std::endl;

    if (sendFiltersAndAwaitAck(context, filters)) {
      std::cout << "Nearby nanoapp acknowledged filter config: Success. "
                << "Scanning should stop." << std::endl;
      return true;
    }
    return false;
  }

  static void formatHexBuffer(std::ostream &os, const uint8_t *data, size_t len,
                              bool expand, const char *separator = " ",
                              bool brackets = true) {
    if (brackets) os << "[";
    size_t limit = (expand || len <= 16) ? len : 16;
    auto oldFlags = os.flags();
    auto oldFill = os.fill();
    os << std::hex << std::uppercase << std::setfill('0');
    for (size_t i = 0; i < limit; i++) {
      if (i > 0) os << separator;
      os << std::setw(2) << static_cast<int>(data[i]);
    }
    os.flags(oldFlags);
    os.fill(oldFill);
    if (!expand && len > 16) {
      os << " ... (+ " << (len - 16) << " more bytes)";
    }
    if (brackets) os << "]";
  }

  static void printSingleResult(std::ostream &os,
                                const nearby_BleFilterResult &res,
                                bool expand) {
    os << "  Filter ID: " << res.id;
    if (res.has_result_type) {
      const char *typeStr = "Unknown";
      if (res.result_type ==
          nearby_BleFilterResult_ResultType_RESULT_PRESENCE) {
        typeStr = "Presence";
      } else if (res.result_type ==
                 nearby_BleFilterResult_ResultType_RESULT_FAST_PAIR) {
        typeStr = "FastPair";
      }
      os << " | Type: " << typeStr;
    }
    if (res.has_rssi) os << " | RSSI: " << res.rssi << " dBm";
    if (res.has_tx_power) os << " | TxPower: " << res.tx_power << " dBm";
    os << "\n";

    if (res.has_bluetooth_address) {
      os << "    MAC: ";
      formatHexBuffer(os, res.bluetooth_address, sizeof(res.bluetooth_address),
                      /*expand=*/true, /*separator=*/":", /*brackets=*/false);
      os << "\n";
    }

    if (res.has_ble_service_data) {
      const uint8_t *dataPtr = res.ble_service_data;
      size_t validLen = sizeof(res.ble_service_data);
      if (res.has_result_type &&
          res.result_type ==
              nearby_BleFilterResult_ResultType_RESULT_FAST_PAIR &&
          res.ble_service_data[0] > 0 &&
          res.ble_service_data[0] < sizeof(res.ble_service_data)) {
        validLen = res.ble_service_data[0];
        dataPtr = res.ble_service_data + 1;
      }
      os << "    Service Data (" << validLen << " bytes): ";
      formatHexBuffer(os, dataPtr, validLen, expand);
      os << "\n";
    }

    for (pb_size_t i = 0; i < res.data_element_count; i++) {
      const auto &de = res.data_element[i];
      os << "    Data Element [key=" << de.key << "] (" << de.value_length
         << " bytes): ";
      formatHexBuffer(os, de.value, de.value_length, expand);
      os << "\n";
    }
  }

  struct DecodeCallbackArg {
    bool expand;
    std::vector<nearby_BleFilterResult> results;
  };

  static bool filterResultDecodeCallback(pb_istream_t *stream,
                                         const pb_field_t * /*field*/,
                                         void **arg) {
    auto *cbArg = static_cast<DecodeCallbackArg *>(*arg);
    nearby_BleFilterResult res = nearby_BleFilterResult_init_zero;
    if (!pb_decode(stream, nearby_BleFilterResult_fields, &res)) {
      return false;
    }
    cbArg->results.push_back(res);
    return true;
  }

  static void decodeAndPrintResults(const uint8_t *buffer, size_t size,
                                    bool expand) {
    DecodeCallbackArg cbArg = {.expand = expand, .results = {}};
    nearby_BleFilterResults bulk = nearby_BleFilterResults_init_zero;
    bulk.result.funcs.decode = filterResultDecodeCallback;
    bulk.result.arg = &cbArg;

    pb_istream_t stream = pb_istream_from_buffer(buffer, size);
    if (pb_decode(&stream, nearby_BleFilterResults_fields, &bulk) &&
        !cbArg.results.empty()) {
      std::cout << "Received bulk report (" << cbArg.results.size()
                << " results):\n";
      for (const auto &res : cbArg.results) {
        printSingleResult(std::cout, res, expand);
      }
      return;
    }

    nearby_BleFilterResult single = nearby_BleFilterResult_init_zero;
    stream = pb_istream_from_buffer(buffer, size);
    if (pb_decode(&stream, nearby_BleFilterResult_fields, &single)) {
      std::cout << "Received single result:\n";
      printSingleResult(std::cout, single, expand);
      return;
    }

    std::cerr << "Failed to decode MESSAGE_FILTER_RESULTS payload (" << size
              << " bytes)." << std::endl;
  }

  bool executeMonitorResults(IPluginContext *context, uint32_t durationSec,
                             bool expand) {
    bool indefinite = (durationSec == 0);
    std::cout << "Monitoring Nearby BLE scan results "
              << (indefinite
                      ? "indefinitely (press Ctrl+C to stop)..."
                      : ("for " + std::to_string(durationSec) + " seconds..."))
              << (expand ? " [Full payload expansion]" : " [Truncated at 16B]")
              << std::endl;

    auto startTime = std::chrono::steady_clock::now();
    int64_t totalDurationMs = static_cast<int64_t>(durationSec) * 1000;

    while (true) {
      int64_t remainingMs = 1000;
      if (!indefinite) {
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now() - startTime)
                           .count();
        remainingMs = totalDurationMs - elapsed;
        if (remainingMs <= 0) break;
      }

      PluginMessage msg;
      uint32_t waitMs =
          static_cast<uint32_t>(std::min<int64_t>(remainingMs, 1000));
      if (context->receiveMessage(msg, waitMs)) {
        if (msg.messageType == lbs_FilterMessageType_MESSAGE_FILTER_RESULTS) {
          decodeAndPrintResults(msg.messageBody, msg.messageBodySize, expand);
        }
      }
    }
    std::cout << "Finished monitoring." << std::endl;
    return true;
  }
};

/**
 * @brief Factory function exported by the shared library.
 */
extern "C" IEndpointPlugin *getPluginInstance() {
  static NearbyPlugin plugin;
  return &plugin;
}

}  // namespace android::chre::contexthub_cli::nearby
