# MotionContext Test App

This privileged application is used to test the `MotionContext` HAL.

## Build and Install

### 1. Build the app
```bash
m MotionContextTestApp
```

### 2. Install as a System/Privileged App
Since this is a privileged app testing a custom HAL, it requires specific permissions.

If installing on a new device build for the first time:
```bash
adb root
adb remount
adb push out/target/product/<target>/system/priv-app/MotionContextTestApp/MotionContextTestApp.apk /system/priv-app/
adb push privapp-permissions-motioncontexttest.xml /etc/permissions/
adb reboot
```

For subsequent updates, a standard install usually suffices:
```bash
adb install -r out/target/product/<target>/system/priv-app/MotionContextTestApp/MotionContextTestApp.apk
```

## SEPolicy Note
This app communicates directly with a custom HAL interface. If explicit SEPolicy rules have not been defined for this test app, Binder communication may be blocked.

For testing purposes, you can temporarily disable SEPolicy enforcement:
```bash
adb root
adb shell setenforce 0
```

## Usage
1. Connect to HAL via the "Connect" button.
2. Configure desired Dwell times and enable state for subscriptions.
3. Tap "Set Subscription" to push configuration to HAL.
4. View scrolling logs below for events received.
