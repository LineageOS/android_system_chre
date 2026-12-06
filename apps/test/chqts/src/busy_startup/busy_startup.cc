/*
 * Copyright (C) 2016 Android Open Source Project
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

/**
 * Nanoapp which performs a number of operations within nanoappStart().
 *
 * This nanoapp is to confirm a number of CHRE methods can be invoked from
 * within nanoappStart().  There are other tests which test each of these
 * CHRE methods more in depth.  We're just doing a consistency check that
 * calling from nanoappStart() works at all.
 *
 * Specifically, we're testing:
 * o chreHeapAlloc() and chreHeapFree()
 * o chreGetInstanceId()
 * o chreSendEvent() [*]
 * o chreTimerSet() [*]
 * o chreSensorFindDefault() and chreSensorConfigure() [*]
 * o chreSendMessageToHostEndpoint() [**]
 *
 * [*] These require nanoappHandleEvent() to be called successfully in order
 *     to confirm.
 * [**] This is confirmed by the host receiving this message.
 *
 * This isn't a "general" test, so it doesn't have a standard communication
 * protocol.  Notably, the Host doesn't send any messages to this nanoapp.
 *
 * Protocol:
 * Nanoapp to Host: kContinue
 * Nanoapp to Host: kSuccess
 */

#include <cinttypes>

#include <chre/util/macros.h>
#include <chre/util/nanoapp/log.h>

#include <shared/macros.h>
#include <shared/send_message.h>
#include <shared/test_success_marker.h>
#include <shared/time_util.h>
#include "chre_api/chre.h"

#define LOG_TAG "[BusyStartup]"

#ifdef CHRE_NANOAPP_INTERNAL
namespace chre {
namespace {
#endif  // CHRE_NANOAPP_INTERNAL

/**
 * A helper macro to perform an assertion, clean up asynchronous state,
 * and return from the current function.
 *
 * This macro acts as a safe wrapper around EXPECT_FAIL_RETURN. If a failure
 * occurs while the test host is actively waiting for a result, this macro
 * cancels the 9-second fallback timer and resets the pending flag to prevent
 * race conditions or firing callbacks on a terminated app.
 */
#define FAIL_AND_RETURN(...)         \
  do {                               \
    gHostQueryState.reset();         \
    EXPECT_FAIL_RETURN(__VA_ARGS__); \
  } while (0)

/**
 * A helper macro to perform an assertion with a uint8_t value, clean up
 * asynchronous state, and return from the current function.
 *
 * This acts as a safe wrapper around EXPECT_FAIL_RETURN_UINT8.
 */
#define FAIL_AND_RETURN_UINT8(message, value) \
  do {                                        \
    gHostQueryState.reset();                  \
    EXPECT_FAIL_RETURN_UINT8(message, value); \
  } while (0)

using nanoapp_testing::MessageType;

using nanoapp_testing::sendMessageToHost;
using nanoapp_testing::sendSuccessToHost;
using nanoapp_testing::TestSuccessMarker;

static bool gInMethod = false;
static uint32_t gInstanceId;
static uint32_t gTimerId;
static uint32_t gSensorHandle;
static bool gSensorSupported = false;

/**
 * List of candidate sensors to test, in order of preference.
 *
 * This test dynamically selects the first available sensor from this list.
 * If none of these sensors are supported by the device, the sensor stage
 * of the test is safely skipped. This ensures compatibility with devices
 * that lack certain sensors.
 */
static const uint8_t kCandidateSensors[] = {
    CHRE_SENSOR_TYPE_ACCELEROMETER,
    CHRE_SENSOR_TYPE_GYROSCOPE,
    CHRE_SENSOR_TYPE_GEOMAGNETIC_FIELD,
    CHRE_SENSOR_TYPE_PRESSURE,
};

static uint8_t gSensorType;
static uint16_t gBiasEventType = 0;

/**
 * RAII wrapper to automatically manage the gInMethod reentrancy flag.
 * Sets the flag to true upon creation and guarantees it is set to false
 * when the object goes out of scope, even if an early return occurs.
 */
class ReentrancyGuard {
 public:
  ReentrancyGuard() {
    gInMethod = true;
  }
  ~ReentrancyGuard() {
    gInMethod = false;
  }
};

/**
 * Busy startup stages and total number of stages.
 */
enum BusyStartupStage {
  BUSY_STARTUP_STAGE_SELF_EVENT = 0,
  BUSY_STARTUP_STAGE_TIMER,
  BUSY_STARTUP_STAGE_SENSOR,
  BUSY_STARTUP_STAGE_COUNT,
};

/**
 * Manages the state and fallback timer for the host's query result request.
 */
class HostQueryState {
 public:
  uint32_t timerHandle = CHRE_TIMER_INVALID;

  /**
   * Returns true if the host is actively waiting for a result.
   */
  bool isPending() const {
    return timerHandle != CHRE_TIMER_INVALID;
  }

  /**
   * Starts the 9-second fallback timer.
   */
  void start() {
    if (!isPending()) {
      timerHandle = chreTimerSet(9000000000ULL, &timerHandle, true);
    }
  }

  /**
   * Safely cancels the fallback timer and clears the pending state.
   */
  void reset() {
    if (timerHandle != CHRE_TIMER_INVALID) {
      chreTimerCancel(timerHandle);
      timerHandle = CHRE_TIMER_INVALID;
    }
  }
};

static HostQueryState gHostQueryState;

//! TestSuccessMarker object to mark success of a stage.
TestSuccessMarker gTestSuccessMarker =
    TestSuccessMarker(BUSY_STARTUP_STAGE_COUNT);

constexpr uint16_t kEventType = CHRE_EVENT_FIRST_USER_VALUE;

static void sendSuccessResponse() {
  gHostQueryState.reset();
  sendSuccessToHost();
}

static void markStageAndCheckSuccess(BusyStartupStage stage) {
  gTestSuccessMarker.markStageAndSuccessOnFinish(stage);
  if (gTestSuccessMarker.isAllFinished()) {
    gHostQueryState.reset();
  }
}

static void checkSelfEvent(uint16_t eventType, const uint32_t *eventData) {
  if (eventType != kEventType) {
    uint32_t e = eventType;
    FAIL_AND_RETURN("Event from self, bad event type:", &e);
  }
  if (eventData == nullptr) {
    FAIL_AND_RETURN("Event from self, null data");
  }
  if (*eventData != gInstanceId) {
    FAIL_AND_RETURN("Event from self, bad data:", eventData);
  }

  markStageAndCheckSuccess(BUSY_STARTUP_STAGE_SELF_EVENT);
}

static void checkTimerEvent(const uint32_t *eventData) {
  if (eventData == nullptr) {
    FAIL_AND_RETURN("TimerEvent, null data");
  }
  if (*eventData != gInstanceId) {
    FAIL_AND_RETURN("TimerEvent, bad data:", eventData);
  }

  markStageAndCheckSuccess(BUSY_STARTUP_STAGE_TIMER);
}

static void checkSensorEvent(const void *eventData) {
  const chreSensorDataHeader *header =
      static_cast<const chreSensorDataHeader *>(eventData);
  if (header == nullptr) {
    FAIL_AND_RETURN("sensorEvent, null data");
  }
  if (header->sensorHandle != gSensorHandle) {
    FAIL_AND_RETURN("sensorEvent for wrong handle", &header->sensorHandle);
  }
  if (header->readingCount == 0) {
    FAIL_AND_RETURN("sensorEvent has readingCount of 0");
  }
  if (header->reserved != 0) {
    FAIL_AND_RETURN("sensorEvent has non-zero reserved field");
  }

  if (chreGetApiVersion() < CHRE_API_VERSION_1_3) {
    if (header->accuracy != 0) {
      FAIL_AND_RETURN("sensorEvent has non-zero reserved field");
    }
  } else if (header->accuracy > CHRE_SENSOR_ACCURACY_HIGH) {
    FAIL_AND_RETURN_UINT8("Sensor accuracy is not within valid range: ",
                          header->accuracy);
  }

  markStageAndCheckSuccess(BUSY_STARTUP_STAGE_SENSOR);
}

void nanoappHandleEvent(uint32_t senderInstanceId, uint16_t eventType,
                        const void *eventData) {
  if (gInMethod) {
    FAIL_AND_RETURN("CHRE reentered nanoapp");
  }
  ReentrancyGuard guard;
  const uint32_t *intData = static_cast<const uint32_t *>(eventData);
  if (senderInstanceId == gInstanceId) {
    checkSelfEvent(eventType, intData);

  } else if (senderInstanceId == CHRE_INSTANCE_ID) {
    if (eventType == CHRE_EVENT_MESSAGE_FROM_HOST) {
      auto *msg = static_cast<const chreMessageFromHostData *>(eventData);
      if (msg->messageType ==
          static_cast<uint32_t>(nanoapp_testing::MessageType::kQueryResult)) {
        if (gHostQueryState.isPending()) {
          LOGW("Host query already pending, ignoring");
        } else {
          if (gTestSuccessMarker.isAllFinished()) {
            sendSuccessResponse();
          } else {
            gHostQueryState.start();
          }
        }
      } else {
        LOGE("Unexpected message type 0x%" PRIx32, msg->messageType);
      }
    } else if (eventType == CHRE_EVENT_TIMER) {
      if (eventData == &gHostQueryState.timerHandle) {
        gHostQueryState.reset();
        if (!gTestSuccessMarker.isAllFinished()) {
          LOGE(
              "Busy Startup Timeout! Stages complete: Self=%d, Timer=%d, "
              "Sensor=%d",
              gTestSuccessMarker.isStageMarked(BUSY_STARTUP_STAGE_SELF_EVENT),
              gTestSuccessMarker.isStageMarked(BUSY_STARTUP_STAGE_TIMER),
              gTestSuccessMarker.isStageMarked(BUSY_STARTUP_STAGE_SENSOR));
          nanoapp_testing::sendFailureToHost(
              "Timeout waiting for busy startup stages");
        }
      } else {
        checkTimerEvent(intData);
      }
    } else if (gSensorSupported &&
               eventType == CHRE_EVENT_SENSOR_DATA_EVENT_BASE + gSensorType) {
      checkSensorEvent(eventData);
    } else if (eventType == CHRE_EVENT_SENSOR_SAMPLING_CHANGE ||
               (gSensorSupported && gBiasEventType != 0 &&
                eventType == gBiasEventType)) {
      // This could have been generated when we configured the
      // sensor.  We just ignore it.
    } else {
      uint32_t e = eventType;
      FAIL_AND_RETURN("Unexpected event from CHRE:", &e);
    }
  } else {
    FAIL_AND_RETURN("Unexpected senderInstanceId", &senderInstanceId);
  }
}

bool nanoappStart(void) {
  ReentrancyGuard guard;
  void *ptr = chreHeapAlloc(15);
  if (ptr == nullptr) {
    // TODO(b/32326854): We're not able to send messages from
    //     nanoappStart(), so we just use LOGE() here, and make
    //     the user look through the logs to determine why this failed.
    LOGE("Unable to malloc in start");
    return false;
  }
  gInstanceId = chreGetInstanceId();
  if (gInstanceId == CHRE_INSTANCE_ID) {
    LOGE("Got bad instance ID in start");
    return false;
  }

  // Send an event to ourself.
  if (!chreSendEvent(kEventType, &gInstanceId, nullptr, gInstanceId)) {
    LOGE("Failed chreSendEvent in start");
    return false;
  }

  // One shot timer that should trigger very quickly.
  gTimerId = chreTimerSet(1, &gInstanceId, true);
  if (gTimerId == CHRE_TIMER_INVALID) {
    LOGE("Failed chreTimerSet in start");
    return false;
  }

  // We don't have a way to confirm the 'free' worked, we'll just look
  // to see that we didn't crash.  We intentionally move this 'free' to
  // be not immediately after the 'alloc', and still before we're done
  // calling other methods.
  chreHeapFree(ptr);

  // Dynamically find a supported sensor
  gSensorSupported = false;
  for (size_t i = 0; i < ARRAY_SIZE(kCandidateSensors); ++i) {
    uint8_t sensorType = kCandidateSensors[i];
    if (chreSensorFindDefault(sensorType, &gSensorHandle)) {
      gSensorType = sensorType;
      gSensorSupported = true;

      // Set the corresponding bias event ID to ignore later
      if (sensorType == CHRE_SENSOR_TYPE_ACCELEROMETER) {
        gBiasEventType = CHRE_EVENT_SENSOR_ACCELEROMETER_BIAS_INFO;
      } else if (sensorType == CHRE_SENSOR_TYPE_GYROSCOPE) {
        gBiasEventType = CHRE_EVENT_SENSOR_GYROSCOPE_BIAS_INFO;
      } else if (sensorType == CHRE_SENSOR_TYPE_GEOMAGNETIC_FIELD) {
        gBiasEventType = CHRE_EVENT_SENSOR_GEOMAGNETIC_FIELD_BIAS_INFO;
      }

      LOGI("Selected sensor type %" PRIu8 " for test", gSensorType);
      break;
    }
  }

  if (gSensorSupported) {
    // Configure sensor request at 50 Hz (reasonable rate, e.g. for AR)
    // TODO(b/517651843): Add a way to find the range of possible sample rates
    if (!chreSensorConfigure(gSensorHandle,
                             CHRE_SENSOR_CONFIGURE_MODE_CONTINUOUS,
                             20 * nanoapp_testing::kOneMillisecondInNanoseconds,
                             CHRE_SENSOR_LATENCY_ASAP)) {
      LOGE("Failed sensorConfigure in start");
      return false;
    }
  } else {
    LOGW("No candidate sensors supported, skipping sensor stage");
    markStageAndCheckSuccess(BUSY_STARTUP_STAGE_SENSOR);
  }

  // TODO(b/32326854): Confirm we can send a message to the host.

  return true;
}

void nanoappEnd(void) {
  if (gSensorSupported && !chreSensorConfigureModeOnly(
                              gSensorHandle, CHRE_SENSOR_CONFIGURE_MODE_DONE)) {
    FAIL_AND_RETURN("Unable to configure sensor mode to DONE");
  }

  if (gInMethod) {
    // This message won't be noticed by the host; but hopefully the
    // fatal failure prevents a clean unload of the app and fails the test.
    FAIL_AND_RETURN("nanoappEnd called in reentrant manner");
  }
}

#ifdef CHRE_NANOAPP_INTERNAL
}  // anonymous namespace
}  // namespace chre

#include "chre/platform/static_nanoapp_init.h"
#include "chre/util/nanoapp/app_id.h"
#include "chre/util/system/napp_permissions.h"

CHRE_STATIC_NANOAPP_INIT(BusyStartup, 0x476f6f6754fffffc, 0x00000000,
                         chre::NanoappPermissions::CHRE_PERMS_NONE);
#endif  // CHRE_NANOAPP_INTERNAL
