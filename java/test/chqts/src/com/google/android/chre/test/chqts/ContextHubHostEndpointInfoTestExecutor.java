/*
 * Copyright (C) 2023 The Android Open Source Project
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

import android.hardware.location.ContextHubClient;
import android.hardware.location.NanoAppBinary;

import androidx.annotation.NonNull;

import com.google.android.utils.chre.ChreApiTestUtil;

import java.util.List;
import java.util.Objects;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;

import dev.chre.rpc.proto.ChreApiTest;

/** Test to ensure CHRE HostEndpoint related API works as expected. */
public class ContextHubHostEndpointInfoTestExecutor extends ContextHubChreApiTestExecutor {
    private static final int HOST_ENDPOINT_NOTIFICATION_TYPE_DISCONNECT = 0;
    private static final int CHRE_HOST_ENDPOINT_NOTIFICATION_EVENT = 0x0008;

    /**
     * Constructs an executor for a dynamically loaded nanoapp.
     *
     * @param nanoapp The binary of the dynamically loaded nanoapp to test.
     */
    public ContextHubHostEndpointInfoTestExecutor(NanoAppBinary nanoapp) {
        super(nanoapp);
    }

    /**
     * Constructs an executor for a statically linked (preloaded) nanoapp. This constructor defaults
     * to using the CHRE_API_TEST_NANOAPP_ID.
     */
    public ContextHubHostEndpointInfoTestExecutor() {
        super(CHRE_API_TEST_NANOAPP_ID);
    }

    /**
     * Validates if the host endpoint info stored in ChreApiTest Nanoapp is as expected.
     *
     * @param id the host endpoint id of the host endpoint.
     * @param success true if we are expecting to retrieve host endpoint info by this id, otherwise
     *     false.
     */
    private void validateHostEndpointInfoById(int id, boolean success) {
        ChreApiTest.ChreGetHostEndpointInfoOutput response =
                getRpcClient().chreGetHostEndpointInfo(id);
        if (!success) {
            assertWithMessage("Received host endpoint info for not connected id")
                    .that(response.getStatus())
                    .isFalse();
        } else {
            assertWithMessage("Did not receive host endpoint info")
                    .that(response.getStatus())
                    .isTrue();
            assertWithMessage("Host endpoint Id mismatch")
                    .that(response.getHostEndpointId())
                    .isEqualTo(id);
            assertWithMessage("IsNameValid should be true")
                    .that(response.getIsNameValid())
                    .isTrue();
            assertWithMessage("IsTagValid should be false")
                    .that(response.getIsTagValid())
                    .isFalse();
            assertWithMessage("Host endpoint name mismatch")
                    .that(response.getEndpointName())
                    .isEqualTo(mContext.getPackageName());
        }
    }

    /**
     * Test if we can get host endpoint info by id for connected host endpoint, and if we get
     * failure result to query unconnected host endpoint info.
     */
    public void testGetHostEndpointInfo() throws Exception {
        ContextHubClient firstClient = mContextHubManager.createClient(mContextHub, this);
        ContextHubClient secondClient = mContextHubManager.createClient(mContextHub, this);
        int firstClientHubId = firstClient.getId();
        int secondClientHubId = secondClient.getId();
        validateHostEndpointInfoById(firstClientHubId, true);
        validateHostEndpointInfoById(secondClientHubId, true);

        secondClient.close();

        validateHostEndpointInfoById(firstClientHubId, true);
        validateHostEndpointInfoById(secondClientHubId, false);

        firstClient.close();
    }

    /**
     * Validates if the nanoapp received a proper host endpoint notification disconnection event.
     *
     * @param id host endpoint id for the most recent disconnected host endpoint.
     * @param events host endpoint notification events received by the nanoapp.
     */
    private void validateChreHostEndpointNotification(
            int id, @NonNull List<ChreApiTest.GeneralEventsMessage> events) throws Exception {
        Objects.requireNonNull(events);
        assertWithMessage("Should have exactly receive 1 host endpoint notification")
                .that(events.size())
                .isEqualTo(1);
        ChreApiTest.ChreHostEndpointNotification hostEndpointNotification =
                events.get(0).getChreHostEndpointNotification();
        assertWithMessage("Event status should be true").that(events.get(0).getStatus()).isTrue();
        assertWithMessage("Host endpoint Id mismatch")
                .that(hostEndpointNotification.getHostEndpointId())
                .isEqualTo(id);

        assertWithMessage("Not receive HOST_ENDPOINT_NOTIFICATION_TYPE_DISCONNECT")
                .that(hostEndpointNotification.getNotificationType())
                .isEqualTo(HOST_ENDPOINT_NOTIFICATION_TYPE_DISCONNECT);
    }

    /**
     * Asks the test nanoapp to configure host endpoint notification.
     *
     * @param hostEndpointId which host endpoint to get notification.
     * @param enable true to enable host endpoint notification, false to disable.
     */
    private void configureHostEndpointNotification(int hostEndpointId, boolean enable) {
        ChreApiTest.Status response =
                getRpcClient().chreConfigureHostEndpointNotifications(hostEndpointId, enable);
        assertWithMessage("Failed to configure host endpoint notification")
                .that(response.getStatus())
                .isTrue();
    }

    /**
     * Test if we can register host endpoint notification and if it receives the event once a
     * registered host endpoint got disconnected.
     */
    public void testGetHostEndpointNotificationOnDisconnect() throws Exception {
        ContextHubClient client = mContextHubManager.createClient(mContextHub, this);
        int clientHostEndpointId = client.getId();
        configureHostEndpointNotification(clientHostEndpointId, true);
        Future<List<ChreApiTest.GeneralEventsMessage>> eventsFuture =
                getRpcClient()
                        .gatherEvents(
                                CHRE_HOST_ENDPOINT_NOTIFICATION_EVENT,
                                /* eventCount= */ 1,
                                ChreApiTestUtil.RPC_TIMEOUT_IN_NS);
        client.close();
        List<ChreApiTest.GeneralEventsMessage> events =
                eventsFuture.get(2 * ChreApiTestUtil.RPC_TIMEOUT_IN_NS, TimeUnit.NANOSECONDS);
        validateChreHostEndpointNotification(clientHostEndpointId, events);
    }
}
