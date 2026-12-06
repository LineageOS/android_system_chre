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

import android.content.Context;
import android.hardware.location.ContextHubClient;
import android.hardware.location.ContextHubClientCallback;
import android.hardware.location.ContextHubInfo;
import android.hardware.location.ContextHubManager;
import android.hardware.location.NanoAppBinary;

import androidx.test.InstrumentationRegistry;

import com.google.android.utils.chre.ChreApiRpcClient;
import com.google.android.utils.chre.ChreTestUtil;
import com.google.android.utils.chre.pigweed.ChreRpcClient;

import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.atomic.AtomicBoolean;

/** A base class for test executors that uses RPC-Based nanoapp. */
public class ContextHubChreApiTestExecutor extends ContextHubClientCallback {
    public static final long CHRE_API_TEST_NANOAPP_ID = 0x476f6f675400000dL;
    public static final long CHRE_API_TEST2_NANOAPP_ID = 0x476f6f675400000eL;
    public static final long CHRE_API_TEST_SENSORS_NANOAPP_ID = 0x476f6f6754000017L;
    private final List<NanoAppBinary> mNanoAppBinaries;
    private final AtomicBoolean mChreReset = new AtomicBoolean(false);
    protected final Context mContext = InstrumentationRegistry.getTargetContext();
    protected ContextHubManager mContextHubManager;
    protected ContextHubInfo mContextHub;
    private ContextHubClient mContextHubClient;
    protected final List<ChreRpcClient> mRpcClients = new ArrayList<ChreRpcClient>();

    protected final boolean mIsStatic;
    protected final long mNanoAppId;
    private final List<Long> mStaticNanoAppIds = new ArrayList<>();

    /**
     * Constructs an executor for a dynamically loaded nanoapp.
     *
     * @param nanoapp The binary of the dynamically loaded nanoapp to test.
     */
    public ContextHubChreApiTestExecutor(NanoAppBinary nanoapp) {
        this(List.of(nanoapp));
    }

    /**
     * Constructs an executor for a list of dynamically loaded nanoapps.
     *
     * @param nanoapps A list of binaries for the dynamically loaded nanoapps to test.
     */
    public ContextHubChreApiTestExecutor(List<NanoAppBinary> nanoapps) {
        mNanoAppBinaries = nanoapps;
        mIsStatic = false;
        mNanoAppId = nanoapps.isEmpty() ? 0 : nanoapps.get(0).getNanoAppId();
        initializeContextHub();
    }

    /**
     * Constructs an executor for a statically linked (preloaded) nanoapp.
     *
     * @param nanoAppId The ID of the statically preloaded nanoapp to test.
     */
    public ContextHubChreApiTestExecutor(long nanoAppId) {
        this(List.of(nanoAppId), true);
    }

    /**
     * Constructs an executor for one or more statically linked (preloaded) nanoapps.
     *
     * @param isStatic True if these nanoapps are statically linked (preloaded).
     */
    public ContextHubChreApiTestExecutor(List<Long> nanoAppIds, boolean isStatic) {
        mNanoAppBinaries = Collections.emptyList();
        mIsStatic = isStatic;
        mNanoAppId = nanoAppIds.isEmpty() ? 0 : nanoAppIds.get(0);
        mStaticNanoAppIds.addAll(nanoAppIds);
        initializeContextHub();
    }

    /**
     * Initializes the Context Hub environment by retrieving the ContextHubManager, validating its
     * existence, selecting the default Context Hub, and registering this executor as a client.
     */
    private void initializeContextHub() {
        mContextHubManager = mContext.getSystemService(ContextHubManager.class);
        assertWithMessage("ContextHubManager is null").that(mContextHubManager).isNotNull();
        List<ContextHubInfo> contextHubs = mContextHubManager.getContextHubs();
        assertWithMessage("No context hubs found").that(contextHubs).isNotEmpty();
        mContextHub = contextHubs.get(0);
        mContextHubClient = mContextHubManager.createClient(mContextHub, this);
    }

    /** Sets up the RPC client for a given nanoapp ID and adds it to the active clients list. */
    private void setUpRpcClient(long nanoAppId) {
        mRpcClients.add(
                new ChreApiRpcClient(mContextHubManager, mContextHub, nanoAppId, this));
    }

    @Override
    public void onHubReset(ContextHubClient client) {
        mChreReset.set(true);
    }

    /** Should be invoked before run() is invoked to set up the test, e.g. in a @Before method. */
    public void init() {
        for (ChreRpcClient client : mRpcClients) {
            client.close();
        }
        mRpcClients.clear();

        if (!mIsStatic) {
            for (NanoAppBinary nanoapp : mNanoAppBinaries) {
                ChreTestUtil.loadNanoAppAssertSuccess(mContextHubManager, mContextHub, nanoapp);
            }
            for (NanoAppBinary nanoapp : mNanoAppBinaries) {
                setUpRpcClient(nanoapp.getNanoAppId());
            }
        } else {
            for (long nanoAppId : mStaticNanoAppIds) {
                ChreTestUtil.assertNanoAppLoaded(mContextHubManager, mContextHub, nanoAppId);
            }
            for (long nanoAppId : mStaticNanoAppIds) {
                setUpRpcClient(nanoAppId);
            }
        }
    }

    /** Cleans up the test, should be invoked in e.g. @After method. */
    public void deinit() {
        try {
            for (ChreRpcClient client : mRpcClients) {
                client.close();
            }
            mRpcClients.clear();

            for (NanoAppBinary nanoapp : mNanoAppBinaries) {
                ChreTestUtil.unloadNanoAppAssertSuccess(
                        mContextHubManager, mContextHub, nanoapp.getNanoAppId());
            }
            mContextHubClient.close();
        } finally {
            if (mChreReset.get()) {
                assertWithMessage("CHRE reset during the test").fail();
            }
        }
    }

    /**
     * Gets the first RPC client in the list or returns null if the list is null or empty. This is
     * useful for tests with only one nanoapp/client.
     */
    public ChreApiRpcClient getRpcClient() {
        return mRpcClients != null && !mRpcClients.isEmpty()
                ? (ChreApiRpcClient) mRpcClients.get(0)
                : null;
    }
}
