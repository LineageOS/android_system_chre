# Interacting with Nanoapps from Client Code

[TOC]

Code that interacts with a nanoapp, for example within an Android app, is known
as the *client* of the nanoapp. There are two ways to interact with nanoapps
from the host (application processor): (1) Java (above the Context Hub HAL, from
the Android framework or an APK), and (2) native vendor code (beneath the
Context Hub HAL). Most clients, especially those with a UI component, should use
the Java method, unless a vendor-partition native implementation is required
(e.g. if interacting with a nanoapp is used to implement a different HAL, or if
communication with other beneath-HAL modules is required).

Interaction between nanoapps and clients occur through a flexible message
passing interface. Refer to the Nanoapp Developer Guide for recommendations on
how to design a protocol for use with a nanoapp.

## Java APIs

CHRE is exposed to Android apps holding the appropriate permissions through the
[ContextHubManager](https://android.googlesource.com/platform/frameworks/base/+/master/core/java/android/hardware/location/ContextHubManager.java).

To use the Context Hub APIs, your application must have access to the
`ACCESS_CONTEXT_HUB` permission, which is restricted to `signature|privileged`.
This permission must be declared in the app’s [Android
Manifest](https://developer.android.com/guide/topics/manifest/uses-permission-element),
and is only granted to APKs that are signed with the same key as the platform
(“signature” scope) or are preinstalled in the privileged apps folder *and* are
present on the [privileged permission
allowlist](https://source.android.com/devices/tech/config/perms-allowlist).

### Session-Based Messaging (Recommended)

Modern interaction between host client code and CHRE endpoints (nanoapps or
vendor hubs) uses **session-based messaging** APIs defined under
`android.hardware.contexthub.*` and managed by `ContextHubManager`.

Session-based messaging provides reliable bidirectional connection sessions,
structured lifecycle callbacks, and dynamic endpoint discovery by ID or service
descriptor (supporting custom messaging protocols and Pigweed RPC).

The recommended flow for Java nanoapp client code using session-based
messaging is as follows:

1. **Retrieve `ContextHubManager`**:
   Obtain the manager via `Context.getSystemService(ContextHubManager.class)`.
   Confirm device support via `PackageManager.hasSystemFeature()` with
   `PackageManager.FEATURE_CONTEXT_HUB`.
2. **Discover Nanoapp Endpoints**:
   Discover target endpoints (`HubDiscoveryInfo`) either synchronously via
   `ContextHubManager.findEndpoints(String serviceDescriptor)` or
   `findEndpoints(long endpointId)`, or dynamically by registering a
   `HubEndpointDiscoveryCallback` via
   `ContextHubManager.registerEndpointDiscoveryCallback(...)`.
3. **Create and Register a Host `HubEndpoint`**:
   Construct a local endpoint representing your host application using
   `HubEndpoint.Builder`:
   * `setTag(String)`: Sets a diagnostic tag for debugging.
   * `setLifecycleCallback(...)`: Handles session lifecycle events
     (`onSessionOpenRequest`, `onSessionOpened`, `onSessionClosed`).
   * `setMessageCallback(...)`: Handles incoming messages within active
     sessions (`onMessageReceived`).
   * `setServiceInfoCollection(...)`: Optionally publishes host-side services.
   Register the endpoint with the system via
   `ContextHubManager.registerEndpoint(HubEndpoint)`.
4. **Open a Session**:
   Initiate a session to a discovered `HubEndpointInfo` destination using
   `ContextHubManager.openSession(...)`. Note that `openSession(...)` is
   asynchronous and returns immediately. When established,
   `onSessionOpened(HubEndpointSession)` is triggered on your lifecycle
   callback, which you can await using concurrency primitives (e.g.
   `BlockingQueue`). Conversely, if a nanoapp initiates a session to your host
   endpoint, `onSessionOpenRequest(...)` is invoked where you return
   `HubEndpointSessionResult.accept()` or `.reject(...)`.
5. **Send and Receive Messages**:
   Within an active `HubEndpointSession`, send messages to the peer endpoint
   using `session.sendMessage(HubMessage)`. Construct messages via
   `HubMessage.Builder(int messageType, byte[] payload)` or
   `HubMessage.createMessage(...)`, optionally requesting acknowledgement via
   `setResponseRequired(true)`. Incoming messages from the nanoapp are
   delivered to your `HubEndpointMessageCallback.onMessageReceived(...)`.
6. **Teardown**:
   When communication is complete, close the session via
   `HubEndpointSession.close()` and unregister your local endpoint via
   `ContextHubManager.unregisterEndpoint(HubEndpoint)`.

#### Example Usage

```java
// 1. Setup discovery and lifecycle callbacks
BlockingQueue<HubEndpointSession> sessionQueue = new ArrayBlockingQueue<>(1);

HubEndpointLifecycleCallback lifecycleCallback =
    new HubEndpointLifecycleCallback() {
      @Override
      public HubEndpointSessionResult onSessionOpenRequest(
          HubEndpointInfo requester, String serviceDescriptor) {
        return HubEndpointSessionResult.accept();
      }

      @Override
      public void onSessionOpened(HubEndpointSession session) {
        sessionQueue.offer(session);
      }

      @Override
      public void onSessionClosed(HubEndpointSession session, int reason) {
        // Handle session closure
      }
    };

HubEndpointMessageCallback messageCallback =
    new HubEndpointMessageCallback() {
      @Override
      public void onMessageReceived(
          HubEndpointSession session, HubMessage message) {
        int msgType = message.getMessageType();
        byte[] body = message.getMessageBody();
        Log.d(TAG, "Received type: " + msgType + ", len: " + body.length);
      }
    };

// 2. Register local endpoint
HubEndpoint myEndpoint =
    new HubEndpoint.Builder(context)
        .setTag("MyClient")
        .setLifecycleCallback(executor, lifecycleCallback)
        .setMessageCallback(executor, messageCallback)
        .build();
contextHubManager.registerEndpoint(myEndpoint);

// 3. Discover target nanoapp endpoint and open session
List<HubDiscoveryInfo> discoveryList =
    contextHubManager.findEndpoints("com.example.proto.MyService");
if (!discoveryList.isEmpty()) {
  HubEndpointInfo targetEndpoint = discoveryList.get(0).getHubEndpointInfo();
  contextHubManager.openSession(
      myEndpoint, targetEndpoint, "com.example.proto.MyService");
}

// 4. Wait for session readiness and transmit data
HubEndpointSession session = sessionQueue.poll(5, TimeUnit.SECONDS);
if (session != null) {
  HubMessage message =
      new HubMessage.Builder(1234, new byte[] {1, 2, 3})
          .setResponseRequired(true)
          .build();
  ContextHubTransaction<Void> txn = session.sendMessage(message);

  // 5. Teardown session when communication is complete
  session.close();
}
contextHubManager.unregisterEndpoint(myEndpoint);
```

For a comprehensive reference implementation of session-based messaging and
streaming RPC tests, refer to
`java/test/endpoint/src/com/google/android/chre/test/endpoint/ContextHubEndpointEchoExecutor.java`
under `system/chre`.

### Legacy Messaging (`ContextHubClient`)

Prior to session-based messaging, client interactions were managed using
`ContextHubClient`. While these APIs remain supported for existing
applications, new nanoapp client development should use session-based
messaging.

The legacy flow is as follows:

1. Retrieve the ContextHubManager object via
   `Context.getSystemService(ContextHubManager.class)` - this will produce a
   valid handle if the device supports `FEATURE_CONTEXT_HUB` as indicated by
   `PackageManager.hasSystemFeature()`
2. Retrieve a reference to a Context Hub via
   `ContextHubManager.getContextHubs()`
3. Confirm that the nanoapp is loaded and retrieve its version number by calling
   `ContextHubManager.queryNanoApps()`
4. If the nanoapp was found, create a `ContextHubClient` object through
   `ContextHubManager.createClient()`. This can be used to communicate with your
   nanoapp, and receive notifications of system events like reset. Note that the
   `createClient()` API supports two modes of operation, which define how events
   and data are passed to the client: direct callback with
   `ContextHubClientCallback` (requires a persistent process), or
   `PendingIntent` with `ContextHubIntentEvent` (can start an app’s process when
   an event occurs). To send messages to the nanoapp, use
   `ContextHubClient.sendMessageToNanoApp()`.

## Vendor Native

Depending on the details of the platform implementation, you may also be able to
interact with CHRE directly, beneath the Context Hub HAL, by using socket IPC as
exposed by the CHRE daemon reference implementation. This approach has some
advantages, like being able to interact with system nanoapps that are not
exposed at the Java level, and it can be used with other low-level beneath-HAL
code. However, it is not suitable for use from native code within an Android
app.

See `host/common/test/chre_test_client.cc` for an example of how to use this
interface. Note that SELinux configuration is generally required to allowlist
access to the CHRE socket.

## Command Line Tool (HAL Client)

For development, testing, and debugging, CHRE provides an command-line
tool called `contexthub_cli` located under `system/chre/host/tools`. This
tool interacts directly with the Context Hub AIDL HAL, allowing developers to
perform basic operations like loading, unloading, and querying nanoapps, as well
as sending raw byte messages.

To support more advanced interaction without the need to write a dedicated
host application, the tool features a **plugin architecture**. This allows
developers to load vendor-specific and nanoapp-specific shared libraries
(`.so`) at runtime to handle complex protocols and data flows.

The plugin system uses a generic send/receive interface, allowing plugins
to actively manage the communication lifecycle, including support for
streaming data, sync and async messaging, Protobuffer, and RPC.
Plugins must be placed in the `/vendor/lib64/contexthub_cli_plugins/` directory on
the device.

See the [contexthub_cli
README](../host/tools/contexthub_cli/README.md)
for detailed instructions on building and using the tool and its plugins.

