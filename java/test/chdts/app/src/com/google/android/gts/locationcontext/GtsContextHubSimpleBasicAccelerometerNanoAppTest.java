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

import android.util.Log;

import androidx.test.runner.AndroidJUnit4;

import com.google.android.chre.test.chqts.ContextHubSimpleGeneralTestExecutor;
import com.google.android.chre.test.chqts.ContextHubTestConstants.TestNames;
import com.google.android.utils.chre.ChreTestUtil;
import com.google.android.utils.chre.ContextHubHostTestUtil;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.runner.RunWith;

/**
 * Checks that the simple basic accelerometer functionality works.
 */
@RunWith(AndroidJUnit4.class)
public class GtsContextHubSimpleBasicAccelerometerNanoAppTest extends GtsContextHubTestBase {
    private static final String TAG = "GtsContextHubSimpleBasicAccelerometerNanoAppTest";

    @Rule
    public final GtsContextHubTestModeRule mTestModeRule = new GtsContextHubTestModeRule();

    private final ContextHubSimpleGeneralTestExecutor mExecutor;

    private static final long TIMEOUT_SECONDS = 5;
    private static final long RESTRICT_SENSORS_WAIT_MS = 500;

    public GtsContextHubSimpleBasicAccelerometerNanoAppTest() {
        if (ContextHubHostTestUtil.isStaticNanoappsMode()) {
            mExecutor = new ContextHubSimpleGeneralTestExecutor(
                    getContextHubManager(),
                    getContextHubInfo(),
                    TestNames.BASIC_ACCELEROMETER);
        } else {
            mExecutor = new ContextHubSimpleGeneralTestExecutor(
                    getContextHubManager(),
                    getContextHubInfo(),
                    createNanoAppBinary(getContextHubInfo(), "general_test.napp"),
                    TestNames.BASIC_ACCELEROMETER);
        }
    }

    @Before
    public void setUp() throws InterruptedException {
        Log.d(TAG, "restrict sensors for BASIC_ACCELEROMETER test");
        ChreTestUtil.restrictSensors("com.google.android.gts.locationcontext"
                + ".GtsContextHubSimpleBasicAccelerometerNanoAppTest");
        Thread.sleep(RESTRICT_SENSORS_WAIT_MS);
        mExecutor.init();
    }

    @Test
    public void testBasicAccelerometer() throws InterruptedException {
        mExecutor.run(TIMEOUT_SECONDS);
    }

    @After
    public void tearDown() {
        if (mExecutor != null) {
            mExecutor.deinit();
        }
        ChreTestUtil.unrestrictSensors();
    }
}
