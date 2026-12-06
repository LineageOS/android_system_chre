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

import com.google.android.chre.test.chqts.ContextHubSendMessageToHostTestExecutor;
import com.google.android.utils.chre.ContextHubHostTestUtil;

import org.junit.After;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.runner.RunWith;

/**
 * Check chreSendMessageToHost() works, along with an empty message from the
 * host to the nanoapp.
 *
 * Test execution, message interception (hacking), timing validation, and
 * static/dynamic nanoapp routing are completely delegated to
 * {@link ContextHubSendMessageToHostTestExecutor}.
 */
@RunWith(AndroidJUnit4.class)
public class GtsContextHubSendMessageToHostNanoAppTest extends GtsContextHubTestBase {
    @Rule
    public final GtsContextHubTestModeRule mTestModeRule = new GtsContextHubTestModeRule();

    private final ContextHubSendMessageToHostTestExecutor mExecutor;

    private static final long TIMEOUT_SECONDS = 15;

    public GtsContextHubSendMessageToHostNanoAppTest() {
        if (ContextHubHostTestUtil.isStaticNanoappsMode()) {
            mExecutor = new ContextHubSendMessageToHostTestExecutor(
                    getContextHubManager(),
                    getContextHubInfo());
        } else {
            mExecutor = new ContextHubSendMessageToHostTestExecutor(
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
    public void testSendMessageToHost() throws InterruptedException {
        mExecutor.run(TIMEOUT_SECONDS);
    }

    @After
    public void tearDown() {
        mExecutor.deinit();
    }
}
