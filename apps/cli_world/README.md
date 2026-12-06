# CLI World Nanoapp

`cli_world` is a sample nanoapp designed to demonstrate the plugin system of the
`contexthub_cli` tool.

## Purpose

The app serves as a target for testing and demonstrating how host-side plugins
can interact with nanoapps using different communication paradigms:
*   **Direct Commands**: Simple request-response interactions.
*   **Streaming**: Continuous data flow from the nanoapp.
*   **RPC**: Remote Procedure Calls between host and nanoapp.

## Install the Nanoapp

Refer to the [CHRE Development Tools](../../tools/dev/README.md) for
instructions on how to set up the CHRE dev environment, build, and flash the
`cli_world` nanoapp.

## Install the Plugins

Build and upload the plugins for `cli_world`:

```bash
m libcli_world_plugin_ping libcli_world_plugin_stream libcli_world_plugin_rpc
```

```bash
adb root
adb remount
adb shell mkdir -p /vendor/lib64/contexthub_cli_plugins/
adb push out/target/product/${TARGET_PRODUCT}/vendor/lib64/libcli_world_plugin_ping.so /vendor/lib64/contexthub_cli_plugins/
adb push out/target/product/${TARGET_PRODUCT}/vendor/lib64/libcli_world_plugin_stream.so /vendor/lib64/contexthub_cli_plugins/
adb push out/target/product/${TARGET_PRODUCT}/vendor/lib64/libcli_world_plugin_rpc.so /vendor/lib64/contexthub_cli_plugins/
```

## Interacting with Plugins

Use main tool command `listPlugins` to discover the runtime plugin handle
for each plugin. For detailed instructions on the `contexthub_cli` tool,
see the [contexthub_cli
README](../../host/tools/contexthub_cli/README.md).

1.  **Run `secure_ping` command from plugin 1:**
    ```bash
    adb shell /vendor/bin/contexthub_cli runPlugin 1 secure_ping
    ```
    *Performs a multi-step handshake with the nanoapp (Challenge -> Response -> Ack) using legacy connectionless messaging.*

    *Expected response:*
    ```
    Sent handshake challenge. Waiting for response...
    Received handshake response.
    Handshake verified successfully!
    ```

2.  **Run `stream_data` command from plugin 2:**
    ```bash
    adb shell /vendor/bin/contexthub_cli runPlugin 2 stream_data 5000
    ```
    *Streams simulated sensor data for the specified duration (5000 ms in this example) using session-based messaging.*

    *Expected response:*
    ```
    Started streaming for 5000 ms...
    Received sample: 1
    Received sample: 2
    ...
    Streaming completed successfully.
    ```

3.  **Run `rpc_ping` command from plugin 3:**
    ```bash
    adb shell /vendor/bin/contexthub_cli runPlugin 3 rpc_ping 1
    ```
    *Sends a ping with a number (1 in this example) using Pigweed RPC.*

    *Expected response:*
    ```
    Sent handshake challenge to discover ID. Waiting for response...
    Using Discovered Host Endpoint ID: 0x...
    RPC Ping response: 2
    ```


