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

package com.google.android.gts.locationcontext;

import static com.google.common.truth.Truth.assertWithMessage;

import android.hardware.location.ContextHubInfo;
import android.hardware.location.NanoAppBinary;

import com.google.android.chre.test.chqts.ChreSensorConfigureAsyncValidator;
import com.google.android.utils.chre.ContextHubHostTestUtil;

import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.runner.RunWith;
import org.junit.runners.JUnit4;

@RunWith(JUnit4.class)
public class GtsContextHubSensorConfigureAsyncTest extends GtsContextHubTestBase {
    @Rule public final GtsContextHubTestModeRule mTestModeRule = new GtsContextHubTestModeRule();

    private ChreSensorConfigureAsyncValidator mValidator;

    @Before
    public void setUp() {
        if (ContextHubHostTestUtil.isStaticNanoappsMode()) {
            mValidator = new ChreSensorConfigureAsyncValidator(
                    getContextHubManager(), getContextHubInfo());
        } else {
            ContextHubInfo contextHubInfo = getContextHubInfo();
            NanoAppBinary apiTestBinary =
                    ContextHubHostTestUtil.createNanoAppBinary(
                            contextHubInfo, "chre_api_test.napp");
            NanoAppBinary apiTestSensorsBinary =
                    ContextHubHostTestUtil.createNanoAppBinary(
                            contextHubInfo, "chre_api_test_sensors.napp");
            mValidator = new ChreSensorConfigureAsyncValidator(
                    getContextHubManager(), getContextHubInfo(),
                    apiTestBinary, apiTestSensorsBinary);
        }
    }

    @Test
    public void runTest() throws Exception {
        assertWithMessage("mValidator is null. setUp() method must not have been called.")
                .that(mValidator)
                .isNotNull();
        mValidator.validate();
    }
}
