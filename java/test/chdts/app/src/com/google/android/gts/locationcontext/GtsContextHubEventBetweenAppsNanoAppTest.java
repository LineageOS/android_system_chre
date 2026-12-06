/*
 * Copyright (C) 2025 The Android Open Source Project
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
package com.google.android.gts.locationcontext;

import static com.google.android.utils.chre.ContextHubHostTestUtil.createNanoAppBinary;

import androidx.test.runner.AndroidJUnit4;

import com.google.android.chre.test.chqts.ContextHubEventBetweenAppsTestExecutor;
import com.google.android.utils.chre.ContextHubHostTestUtil;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.runner.RunWith;

/**
 * Verify sending a CHRE event between two nanoapps.
 *
 * <p>We also check that we get the correct App IDs, and valid instance IDs, for these two nanoapps.
 *
 * <p>Protocol: There are two nanoapps here, so we'll talk in term of app0 and app1. All data
 * involving the host is sent little endian.
 *
 * <p>Host to app0: EVENT_BETWEEN_APPS0, no data Host to app1: EVENT_BETWEEN_APPS1, no data app0 to
 * host: CONTINUE, 64-bit app ID, 32-bit instance ID app1 to host: CONTINUE, 64-bit app ID, 32-bit
 * instance ID Host to app1: CONTINUE, app0's 32-bit instance ID Host to app0: CONTINUE, app1's
 * 32-bit instance ID [app0 sends message to app1] app1 to host: SUCCESS
 */
@RunWith(AndroidJUnit4.class)
public class GtsContextHubEventBetweenAppsNanoAppTest extends GtsContextHubTestBase {
    @Rule public final GtsContextHubTestModeRule mTestModeRule = new GtsContextHubTestModeRule();

    private final ContextHubEventBetweenAppsTestExecutor mExecutor;
    private static final long TIMEOUT_SECONDS = 10;
    private static final long GENERAL_TEST_NANOAPP_ID = 0x476f6f6754000000L;
    private static final long GENERAL_TEST_2_NANOAPP_ID = 0x476f6f6754000001L;

    public GtsContextHubEventBetweenAppsNanoAppTest() {
        if (ContextHubHostTestUtil.isStaticNanoappsMode()) {
            mExecutor =
                    new ContextHubEventBetweenAppsTestExecutor(
                            getContextHubManager(),
                            getContextHubInfo(),
                            GENERAL_TEST_NANOAPP_ID,
                            GENERAL_TEST_2_NANOAPP_ID);
        } else {
            mExecutor =
                    new ContextHubEventBetweenAppsTestExecutor(
                            getContextHubManager(),
                            getContextHubInfo(),
                            createNanoAppBinary(getContextHubInfo(), "general_test.napp"),
                            createNanoAppBinary(getContextHubInfo(), "general_test2.napp"));
        }
    }

    @Before
    public void setUp() {
        mExecutor.init();
    }

    @Test
    public void eventBetweenAppsTest() throws InterruptedException {
        mExecutor.run(TIMEOUT_SECONDS);
    }

    @After
    public void tearDown() {
        mExecutor.deinit();
    }
}
