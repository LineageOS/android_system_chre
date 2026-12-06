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

import android.os.Build;

import androidx.test.runner.AndroidJUnit4;

import com.android.compatibility.common.util.PropertyUtil;

import com.google.android.chre.test.chqts.ContextHubSimpleGeneralTestExecutor;
import com.google.android.chre.test.chqts.ContextHubTestConstants.TestNames;
import com.google.android.utils.chre.ContextHubHostTestUtil;

import org.junit.After;
import org.junit.Assume;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.runner.RunWith;

/**
 * Checks that the simple basic GNSS functionality works.
 */
@RunWith(AndroidJUnit4.class)
public class GtsContextHubSimpleBasicGnssTestNanoAppTest extends GtsContextHubTestBase {
    @Rule
    public final GtsContextHubTestModeRule mTestModeRule = new GtsContextHubTestModeRule();

    private final ContextHubSimpleGeneralTestExecutor mExecutor;

    private static final long TIMEOUT_SECONDS = 5;

    public GtsContextHubSimpleBasicGnssTestNanoAppTest() {
        if (ContextHubHostTestUtil.isStaticNanoappsMode()) {
            mExecutor = new ContextHubSimpleGeneralTestExecutor(
                    getContextHubManager(),
                    getContextHubInfo(),
                    TestNames.BASIC_GNSS_TEST);
        } else {
            mExecutor = new ContextHubSimpleGeneralTestExecutor(
                    getContextHubManager(),
                    getContextHubInfo(),
                    createNanoAppBinary(getContextHubInfo(), "general_test.napp"),
                    TestNames.BASIC_GNSS_TEST);
        }
    }

    @Before
    public void setUp() {
        boolean firstApiCheck = (PropertyUtil.getFirstApiLevel() >= Build.VERSION_CODES.Q);
        boolean sdkCheck = (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S);
        Assume.assumeTrue(firstApiCheck && sdkCheck);

        mExecutor.init();
    }

    @Test
    public void testBasicGnss() throws InterruptedException {
        mExecutor.run(TIMEOUT_SECONDS);
    }

    @After
    public void tearDown() {
        mExecutor.deinit();
    }
}
