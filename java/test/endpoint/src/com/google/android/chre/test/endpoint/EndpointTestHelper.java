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
package com.google.android.chre.test.endpoint;

import static com.google.common.truth.Truth.assertWithMessage;

/** Utility class for context hub endpoint tests. */
public class EndpointTestHelper {

    /** Interface for a task that can throw an InterruptedException. */
    @FunctionalInterface
    public interface InterruptibleTask {
        /**
         * Executes the task.
         *
         * @throws InterruptedException if the task is interrupted.
         */
        void run() throws InterruptedException;
    }

    /**
     * Helper function to load a nanoapp, wait for its endpoint to be discovered,
     * and execute a cleanup task.
     *
     * @param loadNanoappTask The task to load the nanoapp.
     * @param waitTask The task to wait for endpoint discovery.
     * @param unregisterTask The cleanup task to unregister the discovery callback.
     */
    public static void loadAndDiscoverNanoapp(
            Runnable loadNanoappTask, InterruptibleTask waitTask, Runnable unregisterTask) {
        try {
            loadNanoappTask.run();
            waitTask.run();
        } catch (InterruptedException e) {
            assertWithMessage("Interrupted while waiting for endpoint discovery").fail();
        } finally {
            unregisterTask.run();
        }
    }
}
