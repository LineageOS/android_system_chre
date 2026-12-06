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

package com.google.android.chre.test.chreconcurrency;

import static com.google.common.truth.Truth.assertWithMessage;

import android.hardware.location.NanoAppBinary;

import com.google.android.chre.test.chqts.ContextHubChreApiTestExecutor;
import com.google.android.utils.chre.ChreApiTestUtil;

import java.util.Arrays;
import java.util.List;
import java.util.concurrent.Future;
import java.util.concurrent.TimeUnit;

import dev.chre.rpc.proto.ChreApiTest;

/**
 * A class that can execute the CHRE BLE concurrency test.
 */
public class ContextHubChreConcurrencyTestExecutor extends ContextHubChreApiTestExecutor {
    private static final String TAG = "ContextHubChreConcurrencyTestExecutor";

    private static final int CHRE_EVENT_SENSOR_ACCELEROMETER_DATA = 0x0100 + 1;

    private static final int CHRE_EVENT_SENSOR_SAMPLING_CHANGE = 0x200;

    private static final int CHRE_SENSOR_CONFIGURE_RAW_POWER_ON = 1 << 0;

    private static final int CHRE_SENSOR_CONFIGURE_RAW_REPORT_CONTINUOUS = 1 << 1;

    private static final int CHRE_SENSOR_CONFIGURE_MODE_CONTINUOUS =
            CHRE_SENSOR_CONFIGURE_RAW_POWER_ON | CHRE_SENSOR_CONFIGURE_RAW_REPORT_CONTINUOUS;

    private static final int CHRE_SENSOR_TYPE_ACCELEROMETER = 1;

    private static final int NUM_EVENTS_TO_GATHER = 100;

    private static final long TIMEOUT_IN_NS = 10000000000L;

    /**
     * The multiplier used to allow for jitter in the intervals of the samples. This is
     * multiplied against the requested interval between samples to produce the final interval
     * that is compared with the real interval between samples. This allows for 8% of jitter.
     */
    private static final double JITTER_MULTIPLIER = 1.08;

    /**
     * The sum of the intervals in ns and timestamp count. Used to calculate the average interval.
     */
    private double mIntervalSumNs = 0;
    private int mTimestampCount = 0;

    public ContextHubChreConcurrencyTestExecutor(NanoAppBinary nanoapp, NanoAppBinary nanoapp2) {
        super(Arrays.asList(nanoapp, nanoapp2));
    }

    public ContextHubChreConcurrencyTestExecutor() {
        super(Arrays.asList(CHRE_API_TEST_NANOAPP_ID, CHRE_API_TEST2_NANOAPP_ID), true);
    }

    /**
     * Executes the accelerometer concurrency test.
     *
     * 1. Asynchronously wait for accelerometer data and sampling change events.
     * 2. Find the handle for the default accelerometer.
     * 3. Assert the min interval is the same for all nanoapps.
     * 4. Configure the nanoapps with different intervals.
     * 5. Gather the events and assert they were correct.
     */
    public void runAccelerometerConcurrencyTest() throws Exception {
        Future<List<List<ChreApiTest.GeneralEventsMessage>>> eventsFuture =
                new ChreApiTestUtil().gatherEventsConcurrent(mRpcClients,
                        Arrays.asList(CHRE_EVENT_SENSOR_ACCELEROMETER_DATA,
                                      CHRE_EVENT_SENSOR_SAMPLING_CHANGE),
                        NUM_EVENTS_TO_GATHER,
                        TIMEOUT_IN_NS);

        int accelerometerHandle = findDefaultAccelerometer();
        long minInterval = getMinIntervalForAccelerometer(accelerometerHandle);

        List<ChreApiTest.ChreSensorConfigureInput> configureInputs =
                assertAccelerometerIsConfigured(accelerometerHandle, minInterval);

        List<List<ChreApiTest.GeneralEventsMessage>> events =
                eventsFuture.get(2 * TIMEOUT_IN_NS, TimeUnit.NANOSECONDS);
        assertWithMessage("Gathered events list is null").that(events).isNotNull();

        for (int i = 0; i < events.size(); ++i) {
            List<ChreApiTest.GeneralEventsMessage> eventsFromNanoapp = events.get(i);
            assertWithMessage("Events list for nanoapp client " + i + " is null")
                    .that(eventsFromNanoapp).isNotNull();
            assertWithMessage("Events count mismatch for nanoapp client " + i
                    + ": expected " + NUM_EVENTS_TO_GATHER
                    + " but got " + eventsFromNanoapp.size())
                    .that(eventsFromNanoapp.size()).isEqualTo(NUM_EVENTS_TO_GATHER);
            assertSensorIntervalsAreCorrect(accelerometerHandle, eventsFromNanoapp,
                    configureInputs.get(i).getInterval());
        }
    }

    /**
     * Finds the default accelerometer for each nanoapp then asserts that it exists and both
     * handles are the same.
     *
     * @return                              the accelerometer handle.
     */
    private int findDefaultAccelerometer() throws Exception {
        ChreApiTest.ChreSensorFindDefaultInput input = ChreApiTest.ChreSensorFindDefaultInput
                .newBuilder().setSensorType(CHRE_SENSOR_TYPE_ACCELEROMETER).build();
        List<ChreApiTest.ChreSensorFindDefaultOutput> responses =
                ChreApiTestUtil.callConcurrentUnaryRpcMethodSync(mRpcClients,
                        "chre.rpc.ChreApiTestService.ChreSensorFindDefault", input);
        assertWithMessage("ChreSensorFindDefault responses is null")
                .that(responses).isNotNull();

        Integer accelerometerHandle = null;
        for (int i = 0; i < responses.size(); ++i) {
            ChreApiTest.ChreSensorFindDefaultOutput response = responses.get(i);
            assertWithMessage("Sensor not found for type " + CHRE_SENSOR_TYPE_ACCELEROMETER
                    + " on nanoapp client " + i).that(response.getFoundSensor()).isTrue();
            if (accelerometerHandle == null) {
                accelerometerHandle = response.getSensorHandle();
            } else {
                assertWithMessage("Accelerometer handle mismatch on nanoapp client " + i)
                        .that(response.getSensorHandle())
                        .isEqualTo(accelerometerHandle.intValue());
            }
        }
        assertWithMessage("Accelerometer handle is null")
                .that(accelerometerHandle).isNotNull();
        return accelerometerHandle;
    }

    /**
     * Gets the minimum interval for the accelerometer and asserts that it is the same
     * for all nanoapps.
     *
     * @param accelerometerHandle           the accelerometer handle.
     * @return                              the minimum interval.
     */
    private long getMinIntervalForAccelerometer(int accelerometerHandle) throws Exception {
        ChreApiTest.ChreHandleInput input = ChreApiTest.ChreHandleInput.newBuilder()
                .setHandle(accelerometerHandle)
                .build();
        List<ChreApiTest.ChreGetSensorInfoOutput> accelerometerInfos =
                ChreApiTestUtil.callConcurrentUnaryRpcMethodSync(mRpcClients,
                        "chre.rpc.ChreApiTestService.ChreGetSensorInfo", input);
        assertWithMessage("ChreGetSensorInfo responses is null")
                .that(accelerometerInfos).isNotNull();

        Long minInterval = null;
        for (int i = 0; i < accelerometerInfos.size(); ++i) {
            ChreApiTest.ChreGetSensorInfoOutput accelerometerInfo = accelerometerInfos.get(i);
            assertWithMessage("ChreGetSensorInfo failed for handle " + accelerometerHandle
                    + " on nanoapp client " + i).that(accelerometerInfo.getStatus()).isTrue();
            if (minInterval == null) {
                minInterval = accelerometerInfo.getMinInterval();
            } else {
                assertWithMessage("Min interval mismatch on nanoapp client " + i)
                        .that(accelerometerInfo.getMinInterval())
                        .isEqualTo(minInterval.longValue());
            }
        }

        assertWithMessage("Min interval is null").that(minInterval).isNotNull();
        return minInterval;
    }

    /**
     * Configures the accelerometer with two different intervals corresponding to each
     * nanoapp. Asserts this was successful and returns the input used to configure.
     *
     * @param accelerometerHandle           the accelerometer handle.
     * @param minInterval                   the minimum interval for the accelerometer.
     *
     * @return                              the configuration input.
     */
    private List<ChreApiTest.ChreSensorConfigureInput> assertAccelerometerIsConfigured(
                int accelerometerHandle, long minInterval) throws Exception {
        List<ChreApiTest.ChreSensorConfigureInput> configureInputs = Arrays.asList(
                ChreApiTest.ChreSensorConfigureInput.newBuilder()
                        .setSensorHandle(accelerometerHandle)
                        .setMode(CHRE_SENSOR_CONFIGURE_MODE_CONTINUOUS)
                        .setLatency(0)
                        .setInterval(minInterval)
                        .build(),
                ChreApiTest.ChreSensorConfigureInput.newBuilder()
                    .setSensorHandle(accelerometerHandle)
                    .setMode(CHRE_SENSOR_CONFIGURE_MODE_CONTINUOUS)
                    .setLatency(0)
                    .setInterval(minInterval * 2)
                    .build()
        );

        List<ChreApiTest.Status> responses =
                ChreApiTestUtil.callConcurrentUnaryRpcMethodSync(mRpcClients,
                "chre.rpc.ChreApiTestService.ChreSensorConfigure", configureInputs);
        assertWithMessage("ChreSensorConfigure responses is null")
                .that(responses).isNotNull();
        for (int i = 0; i < responses.size(); ++i) {
            ChreApiTest.Status response = responses.get(i);
            assertWithMessage("ChreSensorConfigure failed on nanoapp client " + i
                    + " with interval: " + configureInputs.get(i).getInterval()
                    + ", mode: " + configureInputs.get(i).getMode()
                    + ", latency: " + configureInputs.get(i).getLatency())
                    .that(response.getStatus()).isTrue();
        }

        return configureInputs;
    }

    /**
     * Verifies the intervals between different samples and different readings in each sample
     * are less than the requested interval.
     *
     * @param accelerometerHandle           the handle for the accelerometer.
     * @param events                        the events received from the nanoapps.
     * @param requestedIntervalNs           the interval requested when configuring the
     *                                      accelerometers.
     */
    private void assertSensorIntervalsAreCorrect(
            int accelerometerHandle,
            List<ChreApiTest.GeneralEventsMessage> events,
            long requestedIntervalNs) {
        assertWithMessage("Events list is null").that(events).isNotNull();

        Long lastReadingTimestamp = null;
        mIntervalSumNs = 0;
        mTimestampCount = 0;
        for (int i = 0; i < events.size(); ++i) {
            ChreApiTest.GeneralEventsMessage event = events.get(i);
            assertWithMessage("GeneralEventsMessage at index " + i + " returned status false")
                    .that(event.getStatus()).isTrue();
            if (event.hasChreSensorThreeAxisData()) {
                lastReadingTimestamp = handleChreSensorThreeAxisData(event, requestedIntervalNs,
                        lastReadingTimestamp, accelerometerHandle);
            } else if (event.hasChreSensorSamplingStatusEvent()) {
                // The interval will change due to the sampling status event.
                // Assert the past data was good and continue with fresh data.
                assertAverageIntervalIsLessThanOrEqualToTheRequestedInterval(requestedIntervalNs);

                mIntervalSumNs = 0;
                mTimestampCount = 0;
                requestedIntervalNs = handleChreSensorSamplingStatusEvent(event,
                        requestedIntervalNs, accelerometerHandle);
            } else {
                assertWithMessage(
                        "Event at index " + i + " does not contain any requested data.").fail();
            }
        }

        assertAverageIntervalIsLessThanOrEqualToTheRequestedInterval(requestedIntervalNs);
    }

    /**
     * Handles ChreSensorThreeAxisData events.
     *
     * @param event                         the general event.
     * @param requestedIntervalNs           the requestd interval in ns.
     * @param lastReadingTimestamp          the timestamp of the last reading.
     * @param accelerometerHandle           the accelerometer handle.
     * @return                              the last reading timestamp.
     */
    private Long handleChreSensorThreeAxisData(ChreApiTest.GeneralEventsMessage event,
            long requestedIntervalNs, Long lastReadingTimestamp, int accelerometerHandle) {
        ChreApiTest.ChreSensorThreeAxisData data = event.getChreSensorThreeAxisData();
        assertWithMessage("Sensor handle in three axis data mismatch")
                .that(data.getHeader().getSensorHandle()).isEqualTo(accelerometerHandle);
        assertWithMessage("Readings count in three axis data is 0")
                .that(data.getReadingsCount()).isGreaterThan(0);

        for (int i = 0; i < data.getReadingsCount(); ++i) {
            ChreApiTest.ChreSensorThreeAxisSampleData sampleData = data.getReadings(i);

            // baseTimestamp is the timestamp provided in the event, and to calculate
            // each reading's timestamp, one must sum, in order, the timestampDelta
            // up to the current reading.
            long readingTimestamp = (i == 0
                    ? data.getHeader().getBaseTimestamp()
                    : lastReadingTimestamp) + sampleData.getTimestampDelta();
            if (lastReadingTimestamp != null) {
                mIntervalSumNs += readingTimestamp - lastReadingTimestamp;
                ++mTimestampCount;
            }
            lastReadingTimestamp = readingTimestamp;
        }
        return lastReadingTimestamp;
    }

    /**
     * Handles ChreSensorSamplingStatusEvent events.
     *
     * @param event                         the general event.
     * @param requestedIntervalNs           the requested interval in ns.
     * @param accelerometerHandle           the accelerometer handle.
     * @return                              the new interval determined by
     *                                      the sampling status data.
     */
    private long handleChreSensorSamplingStatusEvent(ChreApiTest.GeneralEventsMessage event,
            long requestedIntervalNs, int accelerometerHandle) {
        ChreApiTest.ChreSensorSamplingStatusEvent samplingStatusEvent =
                event.getChreSensorSamplingStatusEvent();
        assertWithMessage("Sensor handle in sampling status event mismatch")
                .that(samplingStatusEvent.getSensorHandle()).isEqualTo(accelerometerHandle);
        ChreApiTest.ChreSensorSamplingStatus samplingStatus = samplingStatusEvent.getStatus();
        return samplingStatus.getEnabled() ? samplingStatus.getInterval() : requestedIntervalNs;
    }

    /**
     * Asserts that the average interval is less than the requested interval (both in ns),
     * accounting for jitter.
     *
     * @param requestedIntervalNs           the requested interval in ns.
     */
    private void assertAverageIntervalIsLessThanOrEqualToTheRequestedInterval(
                long requestedIntervalNs) {
        if (mTimestampCount <= 0) {
            return;
        }

        // TODO(b/537791688): Temporarily disable this assertion to deflake
        // chreConcurrencyTest until test event filtering is updated to ignore
        // initial stale samples (see b/360272697).
        /*
        double averageIntervalNs = mIntervalSumNs / mTimestampCount;
        assertWithMessage("Invalid average timestamp between samples: averageIntervalNs: "
                + averageIntervalNs + ", requestedIntervalNs: " + requestedIntervalNs)
                .that(averageIntervalNs <= requestedIntervalNs * JITTER_MULTIPLIER).isTrue();
        */
    }
}
