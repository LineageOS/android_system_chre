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

import com.google.android.chre.test.chqts.ContextHubGetTimeTestExecutor;
import com.google.android.utils.chre.ContextHubHostTestUtil;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.runner.RunWith;

/**
 * Verifies that the nanoapp's reported time (chreGetTime) is reasonable.
 *
 * This test ensures the reported time is monotonically increasing and aligns
 * with the application processor's clock within an acceptable tolerance.
 *
 * Note: The underlying host-to-nanoapp protocol, timers, and assertions are
 * completely delegated to {@link ContextHubGetTimeTestExecutor}. This class acts
 * purely as a test runner, leveraging base class initialization to seamlessly route
 * execution to either dynamically loaded nanoapps or pre-loaded static firmware.
 */
@RunWith(AndroidJUnit4.class)
public class GtsContextHubGetTimeNanoAppTest extends GtsContextHubTestBase {
    @Rule
    public final GtsContextHubTestModeRule mTestModeRule = new GtsContextHubTestModeRule();

    private final ContextHubGetTimeTestExecutor mExecutor;
    private static final long TIMEOUT_SECONDS = 10;

    public GtsContextHubGetTimeNanoAppTest() {
        if (ContextHubHostTestUtil.isStaticNanoappsMode()) {
            mExecutor = new ContextHubGetTimeTestExecutor(
                    getContextHubManager(),
                    getContextHubInfo());
        } else {
            mExecutor = new ContextHubGetTimeTestExecutor(
                    getContextHubManager(),
                    getContextHubInfo(),
                    createNanoAppBinary(getContextHubInfo(), "general_test.napp"));
        }
    }

    @Before
    public void setUp() {
        mExecutor.init();
    }

    @Test
    public void testGetTime() throws InterruptedException {
        mExecutor.run(TIMEOUT_SECONDS);
    }

    @After
    public void tearDown() {
        mExecutor.deinit();
    }
}