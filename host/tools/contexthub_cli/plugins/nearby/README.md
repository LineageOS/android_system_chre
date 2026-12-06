# Nearby Presence contexthub_cli Plugin

This directory contains the `libnearby_plugin` shared library, which is a plugin for the Android `contexthub_cli` host tool.

The plugin is designed to control the **Nearby Presence nanoapp** (ID: `0x476f6f676c001031`) running in the Context Hub Runtime Environment (CHRE). It enables developers to trigger and stop realistic background BLE scanning and Tracker Scanning for functional verification and **power consumption measurements**.

---

## Supported Commands

### 1. `start_scan [latency_ms]`
Configures Fast Pair and Nearby Presence BLE scan filters and starts background scanning. Accepts an optional integer argument `latency_ms` to specify the batching delay (defaults to `2000` ms if omitted).
*   **Fast Pair Filter**: Configures a Fast Pair Subsequent Pairing filter (Data Element key `9`, value is 16 bytes of `0`).
*   **Nearby Presence Filter**: Configures a Nearby Presence V0 filter (intent set to `1` / Presence).
*   **Hardware Offload**: Once received, the nanoapp automatically configures the Bluetooth controller with hardware filters for the Fast Pair Service UUID (`0xFE2C`) and Presence Service UUID (`0xFCF1`). This allows the main Application Processor (AP) to sleep while the controller filters advertisements in hardware.

### 2. `monitor_results [duration_s] [expand]`
Synchronously listens on the Context Hub IPC channel for matching BLE advertisement reports (`MESSAGE_FILTER_RESULTS` / message type `3`) transmitted by the Nearby nanoapp and formats them to console output.
*   **Duration (`duration_s`)**: Optional integer specifying listen duration in seconds. Defaults to `0` (indefinite monitoring until `Ctrl+C`).
*   **Payload Expansion (`expand`)**: Optional keyword `'expand'` prints entire un-truncated hexadecimal payloads for service data and data elements (default truncates payloads longer than 16 bytes).

### 3. `stop_scan`
Clears active Fast Pair and Nearby Presence BLE scan filters in the nanoapp.
*   **Behavior**: Sends an empty filter list (`filter_count = 0`). The nanoapp interprets this as the host no longer being interested in BLE events and disables the hardware BLE scan to save power.

### 4. `start_tracker_scan`
Configures SPOT (0xFEAA), AirTag (0x004C), and DULT (0xFCB2) hardware BLE scan filters with default parameters (sample interval, max tracker count, lost timeout, etc.) and starts tracker scanning in the nanoapp.

### 5. `stop_tracker_scan`
Clears tracker scan filters (`hardware_filter_count = 0`), instructing the nanoapp to stop tracker scanning.

### 6. `flush_tracker_reports`
Manually sends an on-demand flush request (`FlushTrackerReports`) to instruct the nanoapp to flush buffered tracker reports immediately.

---

## Build & Deploy Instructions

### 1. Set Up the Build Environment
Before building, initialize the Android build environment and select your target product:
```bash
source build/envsetup.sh
lunch <target_product>
```

### 2. Build the Plugin
Compile the shared library using `m`:
```bash
m libnearby_plugin
```
The output binary will be located at:
`out/target/product/<device_name>/vendor/lib64/libnearby_plugin.so`

### 3. Deploy to the Device
Ensure your device is rooted and `/vendor` is remounted as read-write:
```bash
adb root
adb remount
# (If remount requires a reboot, run: adb reboot && adb wait-for-device && adb root && adb remount)
```
If the plugin directory does not exist on the device, create it, then push the library:
```bash
adb shell mkdir -p /vendor/lib64/contexthub_cli_plugins/
adb push out/target/product/<device_name>/vendor/lib64/libnearby_plugin.so /vendor/lib64/contexthub_cli_plugins/
```

---

## Usage & Expected Output

### 1. Verify the Plugin is Loaded
Run `listPlugins` to verify that `contexthub_cli` successfully detects the plugin:
```bash
adb shell /vendor/bin/contexthub_cli listPlugins
```
**Expected Output:**
```
--------------------------------------------------------------------------------
Plugin:      [libnearby_plugin]
  Path:      /vendor/lib64/contexthub_cli_plugins/libnearby_plugin.so
  Endpoint:  0x476f6f676c001031
  Commands:
    start_scan [latency_ms]
      Configure Fast Pair and Nearby Presence BLE filters and start scanning.
      Optional latency_ms sets batching delay in milliseconds (default: 2000 ms).

    monitor_results [duration_s] [expand]
      Listen for and print live BLE scan results from nanoapp.
      Optional duration_s sets listen time in seconds (default: 0 = indefinite).
      Optional expand outputs un-truncated payloads (default: truncated at 16B).

    stop_scan
      Clear Fast Pair and Nearby Presence scan filters and stop scanning.

    start_tracker_scan
      Configure SPOT, AirTag, and DULT tracker scan filters with default parameters and start scanning.

    stop_tracker_scan
      Clear tracker scan filters and stop tracker scanning.

    flush_tracker_reports
      Manually request nanoapp to flush buffered tracker reports.
--------------------------------------------------------------------------------
```

### 2. Start Scanning
Run the `start_scan` command (optionally specifying custom latency in milliseconds):
```bash
# Default 2s batching latency
adb shell /vendor/bin/contexthub_cli runPlugin libnearby_plugin start_scan

# Custom 500ms batching latency
adb shell /vendor/bin/contexthub_cli runPlugin libnearby_plugin start_scan 500
```
**Expected Terminal Output:**
```
initConnection:190: ContextHubCli is successfully (re)connected to CHRE HAL
Auto-registering endpoint hub...
Starting executing plugin handle libnearby_plugin
Sent Nearby BLE filters to Nearby nanoapp. Waiting for acknowledgment...
Received a message (PID 5155)!
   From: 0x476f6f676c001031
     To: 0x1
   Body: (type 1 size 3) 0x060000

Nearby nanoapp acknowledged filter config: Success. Scanning should start.
Finished executing plugin handle: libnearby_plugin
```

### 3. Monitor Scan Results
Run `monitor_results` to listen for and format incoming matching BLE advertisements reported by the Nearby nanoapp (`MESSAGE_FILTER_RESULTS` / message type `3`):
```bash
# Listen indefinitely with default 16-byte payload truncation
adb shell /vendor/bin/contexthub_cli runPlugin libnearby_plugin monitor_results

# Listen for 30 seconds with default 16-byte truncation
adb shell /vendor/bin/contexthub_cli runPlugin libnearby_plugin monitor_results 30

# Listen for 30 seconds with full un-truncated hexadecimal payloads
adb shell /vendor/bin/contexthub_cli runPlugin libnearby_plugin monitor_results 30 expand
```
**Expected Terminal Output:**
```
Monitoring Nearby BLE scan results for 30 seconds... [Truncated at 16B]
Received bulk report (2 results):
  Filter ID: 0 | Type: FastPair | RSSI: -65 dBm | TxPower: -12 dBm
    MAC: 11:22:33:44:55:66
    Service Data (6 bytes): [FE 2C 00 01 02 03]
  Filter ID: 1 | Type: Presence | RSSI: -72 dBm
    MAC: AA:BB:CC:DD:EE:FF
    Service Data (32 bytes): [FC F1 01 02 03 04 05 06 07 08 09 0A 0B 0C 0D 0E ... (+ 16 more bytes)]
Finished monitoring.
```

### 4. Stop Scanning
Run the `stop_scan` command:
```bash
adb shell /vendor/bin/contexthub_cli runPlugin libnearby_plugin stop_scan
```
**Expected Terminal Output:**
```
initConnection:190: ContextHubCli is successfully (re)connected to CHRE HAL
Auto-registering endpoint hub...
Starting executing plugin handle libnearby_plugin
Cleared filters. Waiting for acknowledgment...
Received a message (PID 6860)!
   From: 0x476f6f676c001031
     To: 0x1
   Body: (type 1 size 3) 0x060000

Nearby nanoapp acknowledged filter config: Success. Scanning should stop.
Finished executing plugin handle: libnearby_plugin
```

### 5. Start Tracker Scan
Run the `start_tracker_scan` command:
```bash
adb shell /vendor/bin/contexthub_cli runPlugin libnearby_plugin start_tracker_scan
```
**Expected Terminal Output:**
```
initConnection:190: ContextHubCli is successfully (re)connected to CHRE HAL
Auto-registering endpoint hub...
Starting executing plugin handle libnearby_plugin
Sent Tracker scan config to Nearby nanoapp. Waiting for ack...
Received a message (PID 7073)!
   From: 0x476f6f676c001031
     To: 0x1
   Body: (type 7 size 4) 0x08011000

Nearby nanoapp acknowledged Tracker scan config: Success. Tracker scanning started.
Finished executing plugin handle: libnearby_plugin
```

### 6. Flush Tracker Reports
Run the `flush_tracker_reports` command:
```bash
adb shell /vendor/bin/contexthub_cli runPlugin libnearby_plugin flush_tracker_reports
```
**Expected Terminal Output:**
```
initConnection:190: ContextHubCli is successfully (re)connected to CHRE HAL
Auto-registering endpoint hub...
Starting executing plugin handle libnearby_plugin
Sent FlushTrackerReports to Nearby nanoapp. Waiting for ack...
Received a message (PID 2e4d)!
   From: 0x476f6f676c001031
     To: 0x1
   Body: (type 8 size 13c) 0x0aa50208c0aeb6d0c99e41101318012206e3a27287fa2a287f30c0ffffffffffffffff013aff011eff4c0012191010462c58894909abb12baab37175c022346f75983aa4022500000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000401f1212080210bcb6e8880118f9f9ec880120002801

Received a message (PID 2a05)!
   From: 0x476f6f676c001031
     To: 0x1
   Body: (type 7 size 4) 0x08021000

Nearby nanoapp acknowledged FlushTrackerReports: Success.
Finished executing plugin handle: libnearby_plugin
```

**Output Explanation:**
*   **Type 8 Message (`MESSAGE_TRACKER_REPORT` / `0x13c` bytes)**: Nanopb-encoded Tracker Report sent by the Nearby nanoapp. It contains device metadata, BLE advertising data and tracking history.
*   **Type 7 Message (`MESSAGE_EXT_CONFIG_RESPONSE` / `4` bytes)**: Success acknowledgment (`0x08021000`) for Request ID `2` (`flush_tracker_reports`).

### 7. Stop Tracker Scan
Run the `stop_tracker_scan` command:
```bash
adb shell /vendor/bin/contexthub_cli runPlugin libnearby_plugin stop_tracker_scan
```
**Expected Terminal Output:**
```
initConnection:190: ContextHubCli is successfully (re)connected to CHRE HAL
Auto-registering endpoint hub...
Starting executing plugin handle libnearby_plugin
Sent stop Tracker scan config to Nearby nanoapp. Waiting for ack...
Received a message (PID 7083)!
   From: 0x476f6f676c001031
     To: 0x1
   Body: (type 7 size 4) 0x08011000

Nearby nanoapp acknowledged stop Tracker scan: Success.
Finished executing plugin handle: libnearby_plugin
```

