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

import androidx.test.runner.AndroidJUnit4;

import com.google.android.chre.test.setting.ContextHubGnssSettingsTestExecutor;
import com.google.android.utils.chre.ContextHubHostTestUtil;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.runner.RunWith;

/**
 * A test to check for behavior when GNSS settings are changed.
 */
@RunWith(AndroidJUnit4.class)
public class GtsContextHubGnssSettingsTest extends GtsContextHubTestBase {
    @Rule public final GtsContextHubTestModeRule mTestModeRule = new GtsContextHubTestModeRule();

    private ContextHubGnssSettingsTestExecutor mExecutor;

    @Before
    public void setUp() {
        if (ContextHubHostTestUtil.isStaticNanoappsMode()) {
            mExecutor = new ContextHubGnssSettingsTestExecutor();
        } else {
            mExecutor = new ContextHubGnssSettingsTestExecutor(
                    ContextHubHostTestUtil.createNanoAppBinary(
                            getContextHubInfo(), "chre_settings_test.napp"));
        }
        mExecutor.setUp();
    }

    @Test
    public void gnssLocationTest() throws InterruptedException {
        mExecutor.runGnssLocationTest();
    }

    @Test
    public void gnssMeasurementTest() throws InterruptedException {
        mExecutor.runGnssMeasurementTest();
    }

    @After
    public void tearDown() throws InterruptedException {
        mExecutor.tearDown();
    }
}
