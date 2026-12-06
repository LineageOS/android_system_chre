# Context Hub CLI

`contexthub_cli` is a command-line tool used to interact with the Context
Hub Runtime Environment (CHRE) via the AIDL HAL. It allows developers to load,
unload, and query nanoapps, send messages to nanoapps, and interact with the
system using a plugin architecture.

## Building and Installation

To build the tool:

```bash
m contexthub_cli
```

Push the binary to the device:

```bash
adb root
adb remount
adb push out/target/product/${TARGET_PRODUCT}/vendor/bin/contexthub_cli \
  /vendor/bin/
```

## Usage

The tool supports two modes of operation (applicable to both standard and
custom plugin commands):

*   **Direct Mode**: Executes a single command and exits. It establishes a HAL
    connection, performs the operation, and disconnects (though it can
    maintain a connection if the command requires it, e.g., when used with
    plugin). If a command fails in this mode, the tool terminates immediately.
    Triggered by running `contexthub_cli <command> ...` directly from
    the host shell.
*   **Interactive Mode**: Reuses a single persistent connection to the HAL
    across multiple commands. If a command fails in this mode, the connection
    remains active, allowing user to continue. Triggered by running
    `contexthub_cli connect` to enter the session, and then executing
    commands within it.

### Standard Commands

*   `getContextHubs`: Lists all available context hubs.
*   `query`: Shows all loaded nanoapps (system apps excluded).
*   `load <APP_NAME | /PATH/TO/APP_NAME>`: Loads the nanoapp specified by name.
*   `unload <HEX_NANOAPP_ID | APP_NAME | /PATH/TO/APP_NAME>`: Unloads nanoapp.
*   `sendMessage <HEX_ENDPOINT_ID> <HEX_NANOAPP_ID | APP_NAME | /PATH/TO/APP_NAME> <HEX_PAYLOAD>`:
    Sends a raw byte payload to a nanoapp.

### Plugin System

The tool features a plugin system that allows dynamic loading of vendor shared
libraries (plugins) to interact with specific nanoapps.

Plugins must implement the `IEndpointPlugin` interface. They support both
connectionless and new session-based messaging models, and can be
configured for a specific hub ID, endpoint ID, and service descriptor. The
interface enables bidirectional messaging between the plugin and the targeted
nanoapp/endpoint with timeout support. Commands are routed through loaded
plugins in order until one handles it, allowing multiple plugins to target the
same nanoapp/endpoint.

#### Plugin Commands

*   `listPlugins`: Lists all discovered nanoapp plugins and related runtime
    handles.

    Example usage:
    ```bash
    adb shell /vendor/bin/contexthub_cli listPlugins
    ```

    Expected response lists discovered plugins with their handles, paths,
    target nanoapp/endpoint IDs, and supported commands. Example format:
    ```
    Plugin [<handle>] <plugin_path>
      Endpoint ID: <nanoapp_id/endpoint_id>
    Supported commands:
      <command_name>
        <description>
    ```

*   `adb shell /vendor/bin/contexthub_cli runPlugin <PLUGIN_HANDLE> <COMMAND_NAME> [ARGS...]`:
    Runs a command provided by a plugin.

> [!NOTE]
> The tool searches for plugins in `/vendor/lib64/contexthub_cli_plugins/` by default.

## Example Nanoapp

An example nanoapp demonstrating the plugin system is available in
[system/chre/apps/cli_world](../../../apps/cli_world). It includes plugins
that work with this tool to perform handshakes, stream data, and execute RPCs.
