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

package com.google.android.location.motioncontexttest;

import android.app.Activity;
import android.graphics.Color;
import android.hardware.motioncontext.IMotionContext;
import android.hardware.motioncontext.IMotionContextCallback;
import android.hardware.motioncontext.IMotionContextClient;
import android.hardware.motioncontext.MotionEvent;
import android.hardware.motioncontext.MotionState;
import android.hardware.motioncontext.MotionSubscription;
import android.os.Bundle;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.ServiceManager;
import android.text.InputType;
import android.util.Log;
import android.view.ViewGroup.LayoutParams;
import android.widget.Button;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStreamReader;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * MotionContext Test App
 *
 * <p>This application is used to test the MotionContext HAL. It allows enabling/disabling
 * subscriptions for different motion states (Still, Local Motion, Location Motion) and displays
 * events received from the HAL.
 */
public class MainActivity extends Activity {
    private static final String TAG = "MotionContextTest";
    private static final String SERVICE_NAME =
            "android.hardware.motioncontext.IMotionContext/default";

    private ExecutorService mExecutor;
    private Process mLogcatProcess;
    private TextView mLogTextView;
    private ScrollView mScrollView;
    private Button mConnectHalButton;

    private IMotionContextClient mHalClient;
    private TextView mHalStatusLabel;

    private final IBinder.DeathRecipient mDeathRecipient =
            new IBinder.DeathRecipient() {
                @Override
                public void binderDied() {
                    log("CRITICAL: MotionContext HAL service died!");
                    runOnUiThread(
                            () -> {
                                if (mHalStatusLabel != null) {
                                    mHalStatusLabel.setText(R.string.hal_status_crashed);
                                    mHalStatusLabel.setTextColor(Color.RED);
                                }
                                resetConnectButton();
                                mHalClient = null;
                            });
                }
            };

    private final IMotionContextCallback mHalCallback =
            new IMotionContextCallback.Stub() {
                @Override
                public void onMotionContextError(byte errorCode, int cookie) {
                    log("HAL Callback: ErrorCode=" + errorCode + ", cookie=" + cookie);
                }

                @Override
                public void onMotionEvent(MotionEvent motionEvent) {
                    log(
                            "HAL Callback: MotionEvent: current="
                                    + motionStateToString(motionEvent.currentState)
                                    + ", previous="
                                    + motionStateToString(motionEvent.previousState)
                                    + ", seq="
                                    + motionEvent.sequenceNumber);

                    if (mHalClient != null) {
                        try {
                            mHalClient.ackEvent(motionEvent.sequenceNumber);
                            log("ACKed event seq=" + motionEvent.sequenceNumber);
                        } catch (RemoteException e) {
                            log("Failed to ACK event: " + e.getMessage());
                        }
                    }
                }

                @Override
                public int getInterfaceVersion() {
                    return IMotionContextCallback.VERSION;
                }

                @Override
                public String getInterfaceHash() {
                    return IMotionContextCallback.HASH;
                }
            };

    private EditText mStillDwellEdit;
    private Button mStillEnableButton;
    private boolean mIsStillEnabled = false;

    private EditText mLocalMotionDwellEdit;
    private Button mLocalMotionEnableButton;
    private boolean mIsLocalMotionEnabled = false;

    private EditText mLocationMotionDwellEdit;
    private Button mLocationMotionEnableButton;
    private boolean mIsLocationMotionEnabled = false;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        LinearLayout layout = new LinearLayout(this);
        layout.setOrientation(LinearLayout.VERTICAL);
        layout.setFitsSystemWindows(true);

        mHalStatusLabel = new TextView(this);
        mHalStatusLabel.setText(R.string.hal_status_disconnected);
        mHalStatusLabel.setTextColor(Color.RED);
        layout.addView(
                mHalStatusLabel,
                new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));

        mConnectHalButton = new Button(this);
        mConnectHalButton.setText(R.string.connect_hal_button);
        mConnectHalButton.setOnClickListener(
                v -> {
                    if (mHalClient != null) {
                        log("Already connected to HAL.");
                        return;
                    }
                    log("Connecting to MotionContext HAL...");
                    mConnectHalButton.setEnabled(false);
                    mConnectHalButton.setText(R.string.connecting);
                    connectToHal();
                });
        layout.addView(
                mConnectHalButton,
                new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));

        Button clearLogsButton = new Button(this);
        clearLogsButton.setText(R.string.clear_logs);
        clearLogsButton.setOnClickListener(
                v -> {
                    if (mLogTextView != null) {
                        mLogTextView.setText("");
                    }
                });
        layout.addView(
                clearLogsButton,
                new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));

        // Layout Params for rows
        LinearLayout.LayoutParams rowParams =
                new LinearLayout.LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT);
        LinearLayout.LayoutParams labelParams =
                new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1.0f);
        LinearLayout.LayoutParams editParams =
                new LinearLayout.LayoutParams(0, LayoutParams.WRAP_CONTENT, 1.0f);
        LinearLayout.LayoutParams buttonParams =
                new LinearLayout.LayoutParams(LayoutParams.WRAP_CONTENT, LayoutParams.WRAP_CONTENT);

        // Still Row
        LinearLayout stillRow = new LinearLayout(this);
        stillRow.setOrientation(LinearLayout.HORIZONTAL);
        TextView stillLabel = new TextView(this);
        stillLabel.setText(R.string.still_label);
        stillLabel.setTextColor(Color.BLACK);
        mStillDwellEdit = new EditText(this);
        mStillDwellEdit.setHint(R.string.dwell_hint);
        mStillDwellEdit.setInputType(InputType.TYPE_CLASS_NUMBER);
        mStillEnableButton = new Button(this);
        mStillEnableButton.setText(R.string.disabled_label);
        mStillEnableButton.setTextColor(Color.RED);
        mStillEnableButton.setOnClickListener(
                v -> {
                    mIsStillEnabled = !mIsStillEnabled;
                    mStillEnableButton.setText(
                            mIsStillEnabled ? R.string.enabled_label : R.string.disabled_label);
                    mStillEnableButton.setTextColor(mIsStillEnabled ? Color.GREEN : Color.RED);
                });
        stillRow.addView(stillLabel, labelParams);
        stillRow.addView(mStillDwellEdit, editParams);
        stillRow.addView(mStillEnableButton, buttonParams);
        layout.addView(stillRow, rowParams);

        // Local Motion Row
        LinearLayout localRow = new LinearLayout(this);
        localRow.setOrientation(LinearLayout.HORIZONTAL);
        TextView localLabel = new TextView(this);
        localLabel.setText(R.string.local_motion_label);
        localLabel.setTextColor(Color.BLACK);
        mLocalMotionDwellEdit = new EditText(this);
        mLocalMotionDwellEdit.setHint(R.string.dwell_hint);
        mLocalMotionDwellEdit.setInputType(InputType.TYPE_CLASS_NUMBER);
        mLocalMotionEnableButton = new Button(this);
        mLocalMotionEnableButton.setText(R.string.disabled_label);
        mLocalMotionEnableButton.setTextColor(Color.RED);
        mLocalMotionEnableButton.setOnClickListener(
                v -> {
                    mIsLocalMotionEnabled = !mIsLocalMotionEnabled;
                    mLocalMotionEnableButton.setText(
                            mIsLocalMotionEnabled
                                    ? R.string.enabled_label
                                    : R.string.disabled_label);
                    mLocalMotionEnableButton.setTextColor(
                            mIsLocalMotionEnabled ? Color.GREEN : Color.RED);
                });
        localRow.addView(localLabel, labelParams);
        localRow.addView(mLocalMotionDwellEdit, editParams);
        localRow.addView(mLocalMotionEnableButton, buttonParams);
        layout.addView(localRow, rowParams);

        // Location Motion Row
        LinearLayout locationRow = new LinearLayout(this);
        locationRow.setOrientation(LinearLayout.HORIZONTAL);
        TextView locationLabel = new TextView(this);
        locationLabel.setText(R.string.location_motion_label);
        locationLabel.setTextColor(Color.BLACK);
        mLocationMotionDwellEdit = new EditText(this);
        mLocationMotionDwellEdit.setHint(R.string.dwell_hint);
        mLocationMotionDwellEdit.setInputType(InputType.TYPE_CLASS_NUMBER);
        mLocationMotionEnableButton = new Button(this);
        mLocationMotionEnableButton.setText(R.string.disabled_label);
        mLocationMotionEnableButton.setTextColor(Color.RED);
        mLocationMotionEnableButton.setOnClickListener(
                v -> {
                    mIsLocationMotionEnabled = !mIsLocationMotionEnabled;
                    mLocationMotionEnableButton.setText(
                            mIsLocationMotionEnabled
                                    ? R.string.enabled_label
                                    : R.string.disabled_label);
                    mLocationMotionEnableButton.setTextColor(
                            mIsLocationMotionEnabled ? Color.GREEN : Color.RED);
                });
        locationRow.addView(locationLabel, labelParams);
        locationRow.addView(mLocationMotionDwellEdit, editParams);
        locationRow.addView(mLocationMotionEnableButton, buttonParams);
        layout.addView(locationRow, rowParams);

        // Set Subscription Button
        Button setSubButton = new Button(this);
        setSubButton.setText(R.string.set_subscription_label);
        setSubButton.setOnClickListener(v -> sendSubscriptionRequest());
        layout.addView(setSubButton, rowParams);

        mScrollView = new ScrollView(this);
        mLogTextView = new TextView(this);
        mLogTextView.setText(R.string.starting_log);
        mLogTextView.setTextColor(Color.BLACK);
        mLogTextView.setTextSize(16f);
        mScrollView.setBackgroundColor(Color.LTGRAY);
        mScrollView.addView(
                mLogTextView,
                new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.WRAP_CONTENT));

        layout.addView(
                mScrollView,
                new LayoutParams(LayoutParams.MATCH_PARENT, LayoutParams.MATCH_PARENT));

        setContentView(layout);

        mExecutor = Executors.newSingleThreadExecutor();
        startLogcatReader();
    }

    private void sendSubscriptionRequest() {
        if (mHalClient == null) {
            log("Cannot send subscription: HAL client not connected.");
            return;
        }

        java.util.List<MotionSubscription> subsList = new java.util.ArrayList<>();
        StringBuilder summary = new StringBuilder("Subscription Summary: ");

        if (mIsStillEnabled) {
            MotionSubscription sub = new MotionSubscription();
            sub.targetState = MotionState.STILL;
            long dwellS = getDwellTime(mStillDwellEdit);
            sub.dwellTimeMs = (int) (dwellS * 1000);
            subsList.add(sub);
            summary.append("Still(").append(dwellS).append("s) ");
        }

        if (mIsLocalMotionEnabled) {
            MotionSubscription sub = new MotionSubscription();
            sub.targetState = MotionState.LOCAL_MOTION;
            long dwellS = getDwellTime(mLocalMotionDwellEdit);
            sub.dwellTimeMs = (int) (dwellS * 1000);
            subsList.add(sub);
            summary.append("Local(").append(dwellS).append("s) ");
        }

        if (mIsLocationMotionEnabled) {
            MotionSubscription sub = new MotionSubscription();
            sub.targetState = MotionState.LOCATION_CHANGING_MOTION;
            long dwellS = getDwellTime(mLocationMotionDwellEdit);
            sub.dwellTimeMs = (int) (dwellS * 1000);
            subsList.add(sub);
            summary.append("Location(").append(dwellS).append("s) ");
        }

        if (subsList.isEmpty()) {
            summary.append("None (Clearing subscriptions)");
        }

        log(summary.toString());

        try {
            mHalClient.configureMotionSubscription(
                    subsList.toArray(new MotionSubscription[0]), /* cookie= */ 1);
            log("Subscription requested via HAL API.");
        } catch (RemoteException e) {
            log("Failed to send HAL subscription: " + e.getMessage());
            Log.e(TAG, "HAL send error", e);
        }
    }

    private long getDwellTime(EditText edit) {
        String text = edit.getText().toString();
        if (text.isEmpty()) {
            return 0;
        }
        try {
            return Long.parseLong(text);
        } catch (NumberFormatException e) {
            return 0;
        }
    }

    private void connectToHal() {
        mExecutor.execute(
                () -> {
                    try {
                        log("Querying ServiceManager for: " + SERVICE_NAME);
                        IBinder binder = ServiceManager.getService(SERVICE_NAME);

                        if (binder != null) {
                            log("SUCCESS: Got Binder for " + SERVICE_NAME);

                            try {
                                binder.linkToDeath(mDeathRecipient, 0);
                                log("Linked to death of " + SERVICE_NAME);
                            } catch (RemoteException e) {
                                log("WARNING: Failed to link to death of " + SERVICE_NAME);
                            }

                            IMotionContext motionContextHal =
                                     IMotionContext.Stub.asInterface(binder);

                            if (motionContextHal != null) {
                                log("Registering client with HAL...");
                                mHalClient = motionContextHal.registerClient(mHalCallback);
                                if (mHalClient != null) {
                                    log("SUCCESS: Client registered with HAL.");
                                    runOnUiThread(
                                            () -> {
                                                mHalStatusLabel.setText(
                                                        R.string.hal_status_connected);
                                                mHalStatusLabel.setTextColor(Color.GREEN);
                                                mConnectHalButton.setText(R.string.connected);
                                                // Keep button disabled as requested: "no further
                                                // action should be taken"
                                            });
                                } else {
                                    log(
                                            "FAILURE: Failed to register client with HAL (returned"
                                                + " null).");
                                    resetConnectButton();
                                }
                            } else {
                                log("FAILURE: Failed to cast binder to IMotionContext.");
                                resetConnectButton();
                            }
                        } else {
                            log("FAILURE: ServiceManager returned null for " + SERVICE_NAME);
                            resetConnectButton();

                            // Try listing services to see what's available
                            log("Listing all services...");
                            String[] services = ServiceManager.listServices();
                            for (String service : services) {
                                if (service.contains("motion") || service.contains("context")) {
                                    log("  Found potential candidate: " + service);
                                }
                            }
                        }
                    } catch (Exception e) {
                        log("Error connecting to HAL: " + e.getMessage());
                        Log.e(TAG, "HAL connection error", e);
                        resetConnectButton();
                    }
                });
    }

    private void resetConnectButton() {
        runOnUiThread(
                () -> {
                    mConnectHalButton.setEnabled(true);
                    mConnectHalButton.setText(R.string.connect_hal_button);
                });
    }

    private void log(String message) {
        Log.d(TAG, message);
        runOnUiThread(
                () -> {
                    if (mLogTextView != null) {
                        mLogTextView.append(message + "\n");
                    }
                    if (mScrollView != null) {
                        mScrollView.post(() -> mScrollView.fullScroll(ScrollView.FOCUS_DOWN));
                    }
                });
    }

    private String motionStateToString(int state) {
        switch (state) {
            case MotionState.UNKNOWN:
                return "UNKNOWN";
            case MotionState.STILL:
                return "STILL";
            case MotionState.LOCAL_MOTION:
                return "LOCAL_MOTION";
            case MotionState.LOCATION_CHANGING_MOTION:
                return "LOCATION_CHANGING_MOTION";
            default:
                return "INVALID(" + state + ")";
        }
    }

    private void startLogcatReader() {
        Executors.newSingleThreadExecutor()
                .execute(
                        () -> {
                            try {
                                log("Starting Logcat Reader...");
                                ProcessBuilder pb =
                                        new ProcessBuilder(
                                                "/system/bin/logcat",
                                                "-v",
                                                "brief",
                                                "MotionContextDirectChreClient:D",
                                                "MotionContextService:D",
                                                "MotionContextChreClientImpl:D",
                                                "*:S");
                                mLogcatProcess = pb.start();

                                // Launch a separate thread for stderr
                                startStderrReader(mLogcatProcess);

                                // Read stdout in this thread
                                BufferedReader bufferedReader =
                                        new BufferedReader(
                                                new InputStreamReader(
                                                        mLogcatProcess.getInputStream()));

                                String line;
                                while ((line = bufferedReader.readLine()) != null) {
                                    final String logLine = line;
                                    log("[HAL] " + logLine);
                                }
                                log("Logcat Reader stopped.");
                            } catch (IOException e) {
                                Log.e(TAG, "Failed to read logcat", e);
                                log("Error reading HAL logs: " + e.getMessage());
                            }
                        });
    }

    private void startStderrReader(Process process) {
        Executors.newSingleThreadExecutor()
                .execute(
                        () -> {
                            try {
                                BufferedReader errReader =
                                        new BufferedReader(
                                                new InputStreamReader(process.getErrorStream()));
                                String errLine;
                                while ((errLine = errReader.readLine()) != null) {
                                    log("[HAL-ERR] " + errLine);
                                }
                            } catch (IOException e) {
                                Log.e(TAG, "Failed to read logcat stderr", e);
                            }
                        });
    }

    @Override
    protected void onDestroy() {
        super.onDestroy();
        log("App destroying, clearing subscriptions if possible...");
        if (mHalClient != null) {
            try {
                // Clear subscriptions by sending an empty list
                mHalClient.configureMotionSubscription(new MotionSubscription[0], /* cookie= */ 0);
                log("Subscriptions cleared in onDestroy.");
            } catch (RemoteException e) {
                Log.e(TAG, "Failed to clear subscriptions in onDestroy", e);
            }
        }

        if (mLogcatProcess != null) {
            mLogcatProcess.destroy();
            mLogcatProcess = null;
        }

        if (mExecutor != null) {
            mExecutor.shutdownNow();
            mExecutor = null;
        }
    }
}
