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
package com.google.android.chre.test.chqts;

import static com.google.common.truth.Truth.assertWithMessage;

import android.hardware.location.ContextHubInfo;
import android.hardware.location.ContextHubManager;
import android.hardware.location.NanoAppBinary;

import java.nio.BufferUnderflowException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/**
 * Verify sending a CHRE event between two nanoapps.
 *
 * <p>We also check that we get the correct nanoApp IDs and sane nanoApp instance IDs.
 *
 * <p>Protocol: There are two nanoapps here, so we'll talk in term of app0 and app1. All data
 * involving the host is sent little endian.
 *
 * <p>Host to app0: EVENT_BETWEEN_APPS0, no data Host to app1: EVENT_BETWEEN_APPS1, no data app0 to
 * host: CONTINUE, 64-bit app ID, 32-bit instance ID app1 to host: CONTINUE, 64-bit app ID, 32-bit
 * instance ID Host to app1: CONTINUE, app0's 32-bit instance ID Host to app0: CONTINUE, app1's
 * 32-bit instance ID [app0 sends message to app1] app1 to host: SUCCESS
 */
public class ContextHubEventBetweenAppsTestExecutor extends ContextHubGeneralTestExecutor {
    /** A container class to store information supplied by the nanoapps. */
    private class AppInfo {
        public long appId;
        public int instanceId;
        public boolean haveInfo = false;
    }

    private final long mNanoAppId0;
    private final long mNanoAppId1;
    private AppInfo[] mAppInfo = new AppInfo[] {new AppInfo(), new AppInfo()};

    public ContextHubEventBetweenAppsTestExecutor(
            ContextHubManager manager,
            ContextHubInfo info,
            NanoAppBinary binary0,
            NanoAppBinary binary1) {
        super(
                manager,
                info,
                new GeneralTestNanoApp(
                        binary0, ContextHubTestConstants.TestNames.EVENT_BETWEEN_APPS0),
                new GeneralTestNanoApp(
                        binary1, ContextHubTestConstants.TestNames.EVENT_BETWEEN_APPS1));
        mNanoAppId0 = binary0.getNanoAppId();
        mNanoAppId1 = binary1.getNanoAppId();
    }

    public ContextHubEventBetweenAppsTestExecutor(
            ContextHubManager manager, ContextHubInfo info, Long nanoAppId0, Long nanoAppId1) {
        super(
                manager,
                info,
                new GeneralTestNanoApp(
                        nanoAppId0, ContextHubTestConstants.TestNames.EVENT_BETWEEN_APPS0),
                new GeneralTestNanoApp(
                        nanoAppId1, ContextHubTestConstants.TestNames.EVENT_BETWEEN_APPS1));
        mNanoAppId0 = nanoAppId0;
        mNanoAppId1 = nanoAppId1;
    }

    @Override
    protected void handleMessageFromNanoApp(
            long nanoAppId, ContextHubTestConstants.MessageType type, byte[] data) {
        assertWithMessage("Unexpected message type " + type)
                .that(type)
                .isEqualTo(ContextHubTestConstants.MessageType.CONTINUE);

        int index = (nanoAppId == mNanoAppId0) ? 0 : 1;
        assertWithMessage("Multiple CONTINUE messages from app 0x" + Long.toHexString(nanoAppId))
                .that(mAppInfo[index].haveInfo)
                .isFalse();

        ByteBuffer buffer = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
        try {
            mAppInfo[index].appId = buffer.getLong();
            mAppInfo[index].instanceId = buffer.getInt();
            mAppInfo[index].haveInfo = true;
        } catch (BufferUnderflowException e) {
            assertWithMessage(
                            "Not enough data provided in CONTINUE message from 0x"
                                    + Long.toHexString(nanoAppId))
                    .fail();
        }
        assertWithMessage(
                        "Too much data provided in CONTINUE message from 0x"
                                + Long.toHexString(nanoAppId))
                .that(buffer.hasRemaining())
                .isFalse();

        int otherIndex = 1 - index;
        if (!mAppInfo[otherIndex].haveInfo) {
            // We need to wait to get the info from the other app.
            return;
        }

        assertWithMessage("Incorrect app ID given for 0x" + Long.toHexString(mNanoAppId0))
                .that(mAppInfo[0].appId)
                .isEqualTo(mNanoAppId0);
        assertWithMessage("Incorrect app ID given for 0x" + Long.toHexString(mNanoAppId1))
                .that(mAppInfo[1].appId)
                .isEqualTo(mNanoAppId1);
        assertWithMessage("Both nanoapps given identical instance IDs")
                .that(mAppInfo[0].instanceId)
                .isNotEqualTo(mAppInfo[1].instanceId);

        // Consistency checks pass.  We'll send the data down.
        buffer =
                ByteBuffer.allocate(4)
                        .order(ByteOrder.LITTLE_ENDIAN)
                        .putInt(mAppInfo[0].instanceId);
        sendMessageToNanoAppOrFail(
                mNanoAppId1, ContextHubTestConstants.MessageType.CONTINUE.asInt(), buffer.array());

        buffer.clear();
        buffer.putInt(mAppInfo[1].instanceId);
        sendMessageToNanoAppOrFail(
                mNanoAppId0, ContextHubTestConstants.MessageType.CONTINUE.asInt(), buffer.array());
    }
}
