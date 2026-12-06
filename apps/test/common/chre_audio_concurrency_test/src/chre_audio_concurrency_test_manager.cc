/*
 * Copyright (C) 2020 The Android Open Source Project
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

#include "chre_audio_concurrency_test_manager.h"

#include <pb_decode.h>

#include "chre/util/fixed_string_builder.h"

#include "audio_validation.h"

#ifndef LOG_TAG
#define LOG_TAG "[ChreAudioConcurrencyTest]"
#endif

#include "chre/util/nanoapp/tagged_log.h"
#include "chre/util/time.h"
#include "chre_audio_concurrency_test.nanopb.h"
#include "send_message.h"

namespace chre {

using test_shared::checkAudioSamplesAllSame;
using test_shared::checkAudioSamplesAllZeros;
using test_shared::sendEmptyMessageToHost;
using test_shared::sendTestResultToHost;
using test_shared::sendTestResultWithMsgToHost;

namespace audio_concurrency_test {

namespace {

//! The message type to use with sendTestResultToHost()
constexpr uint32_t kTestResultMessageType =
    chre_audio_concurrency_test_MessageType_TEST_RESULT;

//! The maximum number of samples that can be missed before triggering a suspend
//! event. 50 samples at a sample rate of 44100 (typical) is approximately 1 ms
//! of audio gap.
constexpr uint32_t kMaxMissedSamples = 50;

bool isTestSupported() {
  // CHRE audio was supported in CHRE v1.2
  return chreGetVersion() >= CHRE_API_VERSION_1_2;
}

bool getTestStep(const chre_audio_concurrency_test_TestCommand &command,
                 Manager::TestStep *step) {
  bool success = true;
  switch (command.step) {
    case chre_audio_concurrency_test_TestCommand_Step_ENABLE_AUDIO: {
      *step = Manager::TestStep::ENABLE_AUDIO;
      break;
    }
    case chre_audio_concurrency_test_TestCommand_Step_VERIFY_AUDIO_RESUME: {
      *step = Manager::TestStep::VERIFY_AUDIO_RESUME;
      break;
    }
    case chre_audio_concurrency_test_TestCommand_Step_ENABLE_AUDIO_WITH_GAP_VERIFICATION: {
      *step = Manager::TestStep::ENABLE_AUDIO_WITH_GAP_VERIFICATION;
      break;
    }
    default: {
      TLOGE("Unknown test step %d", command.step);
      success = false;
    }
  }

  return success;
}

}  // anonymous namespace

Manager::~Manager() {
  if (mAudioEnabled) {
    chreAudioConfigureSource(kAudioHandle, false /* enable */,
                             0 /* bufferDuration */, 0 /* deliveryInterval */);
  }
  cancelTimeoutTimer();
}

FixedStringBuilder<64> Manager::handleTestCommandMessage(
    uint16_t hostEndpointId, TestStep step) {
  FixedStringBuilder<64> errorMessage;
  // Treat as success if CHRE audio is unsupported
  // TODO: Use all available audio sources
  if (!isTestSupported() || !chreAudioGetSource(kAudioHandle, &mAudioSource)) {
    sendTestResultToHost(hostEndpointId, kTestResultMessageType,
                         true /* success */);
    return errorMessage;
  }
  switch (step) {
    case TestStep::ENABLE_AUDIO_WITH_GAP_VERIFICATION:
    case TestStep::ENABLE_AUDIO: {
      mVerifyAudioGaps = step == TestStep::ENABLE_AUDIO_WITH_GAP_VERIFICATION;

      if (!chreAudioConfigureSource(kAudioHandle, true /* enable */,
                                    mAudioSource.minBufferDuration,
                                    mAudioSource.minBufferDuration)) {
        TLOGE("Failed to configure audio source");
        errorMessage << "Failed to configure audio source";
      } else {
        mAudioEnabled = true;
      }
      break;
    }
    case TestStep::VERIFY_AUDIO_RESUME: {
      break;
    }
    default: {
      TLOGE("Unknown test step %" PRIu8, static_cast<uint8_t>(step));
      errorMessage << "Unknown test step " << step;
      break;
    }
  }

  if (errorMessage.empty()) {
    // Start a timer with a reasonably long timeout to ensure we receive the
    // expected audio data event for this test step.
    if (!setTimeoutTimer(20 /* durationSeconds */)) {
      errorMessage << "Failed to set timeout timer";
    } else {
      mTestSession = TestSession(hostEndpointId, step);
      TLOGI("Starting test step %" PRIu8,
            static_cast<uint8_t>(mTestSession->step));
    }
  }

  return errorMessage;
}

void Manager::handleMessageFromHost(uint32_t senderInstanceId,
                                    const chreMessageFromHostData *hostData) {
  FixedStringBuilder<64> errorMessage;
  uint32_t messageType = hostData->messageType;
  if (senderInstanceId != CHRE_INSTANCE_ID) {
    TLOGE("Incorrect sender instance id: %" PRIu32, senderInstanceId);
    errorMessage << "Incorrect sender instance id " << senderInstanceId;
  } else if (messageType !=
             chre_audio_concurrency_test_MessageType_TEST_COMMAND) {
    TLOGE("Invalid message type %" PRIu32, messageType);
    errorMessage << "Invalid message type " << messageType;
  } else {
    pb_istream_t istream = pb_istream_from_buffer(
        static_cast<const pb_byte_t *>(hostData->message),
        hostData->messageSize);
    chre_audio_concurrency_test_TestCommand testCommand =
        chre_audio_concurrency_test_TestCommand_init_default;

    TestStep step;
    if (!pb_decode(&istream, chre_audio_concurrency_test_TestCommand_fields,
                   &testCommand)) {
      TLOGE("Failed to decode start command error %s", PB_GET_ERROR(&istream));
      errorMessage << "Failed to decode start command "
                   << PB_GET_ERROR(&istream);
    } else if (getTestStep(testCommand, &step)) {
      FixedStringBuilder<64> err =
          handleTestCommandMessage(hostData->hostEndpoint, step);
      if (!err.empty()) {
        errorMessage << err.c_str();
      }
    } else {
      errorMessage << "Unknown test step " << testCommand.step;
    }
  }

  if (!errorMessage.empty()) {
    sendTestResultWithMsgToHost(hostData->hostEndpoint, kTestResultMessageType,
                                false /* success */, errorMessage.c_str());
  }
}

void Manager::handleDataFromChre(uint16_t eventType, const void *eventData) {
  switch (eventType) {
    case CHRE_EVENT_AUDIO_DATA:
      handleAudioDataEvent(static_cast<const chreAudioDataEvent *>(eventData));
      break;

    case CHRE_EVENT_TIMER:
      handleTimer();
      break;

    case CHRE_EVENT_AUDIO_SAMPLING_CHANGE:
      handleAudioSourceStatusEvent(
          static_cast<const chreAudioSourceStatusEvent *>(eventData));
      break;

    default:
      TLOGE("Unexpected event type %" PRIu16, eventType);
  }
}

void Manager::handleTimer() {
  if (mTimerHandle != CHRE_TIMER_INVALID && mTestSession.has_value()) {
    TLOGE("Timed out during test: step %" PRIu8,
          static_cast<uint8_t>(mTestSession->step));
    FixedStringBuilder<64> errorMessage;
    errorMessage << "Audio data timeout step "
                 << static_cast<uint8_t>(mTestSession->step);
    sendTestResultWithMsgToHost(mTestSession->hostEndpointId,
                                kTestResultMessageType, false /* success */,
                                errorMessage.c_str());
    mTestSession.reset();
  }
}

bool Manager::setTimeoutTimer(uint32_t durationSeconds) {
  mTimerHandle = chreTimerSet(durationSeconds * kOneSecondInNanoseconds,
                              nullptr /* cookie */, true /* oneShot */);
  if (mTimerHandle == CHRE_TIMER_INVALID) {
    TLOGE("Failed to set timeout timer");
  }

  return mTimerHandle != CHRE_TIMER_INVALID;
}

void Manager::cancelTimeoutTimer() {
  if (mTimerHandle != CHRE_TIMER_INVALID) {
    chreTimerCancel(mTimerHandle);
    mTimerHandle = CHRE_TIMER_INVALID;
  }
}

FixedStringBuilder<64> Manager::validateAudioDataEvent(
    const chreAudioDataEvent *data) {
  if (data == nullptr) {
    TLOGE("Audio data is nullptr");
    return FixedStringBuilder<64>("Audio data is nullptr");
  }
  if (data->format == CHRE_AUDIO_DATA_FORMAT_8_BIT_U_LAW) {
    if (data->samplesULaw8 == nullptr) {
      TLOGE("samplesULaw8 is nullptr");
      return FixedStringBuilder<64>("samplesULaw8 is nullptr");
    }
  } else if (data->format != CHRE_AUDIO_DATA_FORMAT_16_BIT_SIGNED_PCM) {
    TLOGE("Invalid format %" PRIu8, data->format);
    return FixedStringBuilder<64>("Invalid audio format ") << data->format;
  } else if (data->samplesS16 == nullptr) {
    TLOGE("samplesS16 is nullptr");
    return FixedStringBuilder<64>("samplesS16 is nullptr");
  } else if (data->sampleCount == 0) {
    TLOGE("Audio sample count is 0");
    return FixedStringBuilder<64>("Audio sample count is 0");
  } else if (data->sampleCount <
             static_cast<uint64_t>(
                 static_cast<double>(mAudioSource.minBufferDuration) *
                 static_cast<double>(data->sampleRate) /
                 kOneSecondInNanoseconds)) {
    TLOGE("Audio sample count is less than minimum");
    return FixedStringBuilder<64>("Audio sample count is less than minimum");
  } else if (!checkAudioSamplesAllZeros(data->samplesS16, data->sampleCount)) {
    TLOGE("Audio samples are all zero");
    return FixedStringBuilder<64>("Audio samples are all zero");
  } else if (!checkAudioSamplesAllSame(data->samplesS16, data->sampleCount)) {
    TLOGE("Audio samples are all the same");
    return FixedStringBuilder<64>("Audio samples are all the same");
  }

  // Verify that timestamp increases.
  static uint64_t lastTimestamp = 0;
  bool timestampValid = data->timestamp > lastTimestamp;
  lastTimestamp = data->timestamp;
  if (!timestampValid) {
    return FixedStringBuilder<64>("Audio data timestamp did not increase");
  }

  // Verify the gap was properly announced.
  bool gapValidationValid = true;
  double sampleTimeInNs =
      kOneSecondInNanoseconds / static_cast<double>(data->sampleRate);
  if (mLastAudioBufferEndTimestampNs.has_value() &&
      data->timestamp > *mLastAudioBufferEndTimestampNs) {
    uint64_t gapNs = data->timestamp - *mLastAudioBufferEndTimestampNs;
    if (static_cast<double>(gapNs) > kMaxMissedSamples * sampleTimeInNs &&
        !mSawSuspendAudioEvent) {
      TLOGE(
          "Audio data gap detected without receiving a "
          "CHRE_EVENT_AUDIO_SAMPLING_CHANGE event.");
      TLOGE("gap = %" PRIu64 " ns", gapNs);
      gapValidationValid = false;
    }
  }

  // Record last audio timestamp at end of buffer
  mLastAudioBufferEndTimestampNs =
      data->timestamp +
      static_cast<uint64_t>(data->sampleCount * sampleTimeInNs);

  if (mVerifyAudioGaps && !gapValidationValid) {
    return FixedStringBuilder<64>(
        "Audio data gap detected without "
        "CHRE_EVENT_AUDIO_SAMPLING_CHANGE event");
  }

  return FixedStringBuilder<64>();
}

void Manager::handleAudioDataEvent(const chreAudioDataEvent *data) {
  if (!mTestSession.has_value()) {
    return;
  }

  FixedStringBuilder<64> errorMessage = validateAudioDataEvent(data);
  if (!errorMessage.empty()) {
    sendTestResultWithMsgToHost(mTestSession->hostEndpointId,
                                kTestResultMessageType, false /* success */,
                                errorMessage.c_str());
    mTestSession.reset();
    return;
  }

  switch (mTestSession->step) {
    case TestStep::ENABLE_AUDIO_WITH_GAP_VERIFICATION:
    case TestStep::ENABLE_AUDIO: {
      cancelTimeoutTimer();
      sendEmptyMessageToHost(
          mTestSession->hostEndpointId,
          chre_audio_concurrency_test_MessageType_TEST_AUDIO_ENABLED);

      // Reset the test session to avoid sending multiple TEST_AUDIO_ENABLED
      // messages to the host, while we wait for the next step.
      mTestSession.reset();
      break;
    }

    case TestStep::VERIFY_AUDIO_RESUME: {
      cancelTimeoutTimer();
      sendTestResultToHost(mTestSession->hostEndpointId, kTestResultMessageType,
                           true /* success */);
      mTestSession.reset();
      break;
    }

    default:
      TLOGE("Unexpected test step %" PRIu8,
            static_cast<uint8_t>(mTestSession->step));
      break;
  }
}

void Manager::handleAudioSourceStatusEvent(
    const chreAudioSourceStatusEvent *data) {
  if (data != nullptr) {
    TLOGI("Audio source status event received");
    TLOGI("Event: handle: %" PRIu32 ", enabled: %s, suspended: %s",
          data->handle, data->status.enabled ? "true" : "false",
          data->status.suspended ? "true" : "false");

    if (mTestSession.has_value() &&
        (mTestSession->step == TestStep::ENABLE_AUDIO ||
         mTestSession->step == TestStep::ENABLE_AUDIO_WITH_GAP_VERIFICATION ||
         mTestSession->step == TestStep::VERIFY_AUDIO_RESUME) &&
        data->handle == kAudioHandle && data->status.suspended) {
      mSawSuspendAudioEvent = true;
    }
  } else if (mTestSession.has_value()) {
    TLOGE("Invalid data (data == nullptr)");
    sendTestResultWithMsgToHost(mTestSession->hostEndpointId,
                                kTestResultMessageType, false /* success */,
                                "Audio source status data is nullptr");
    mTestSession.reset();
  }
}

void Manager::handleEvent(uint32_t senderInstanceId, uint16_t eventType,
                          const void *eventData) {
  if (eventType == CHRE_EVENT_MESSAGE_FROM_HOST) {
    handleMessageFromHost(
        senderInstanceId,
        static_cast<const chreMessageFromHostData *>(eventData));
  } else if (senderInstanceId == CHRE_INSTANCE_ID) {
    handleDataFromChre(eventType, eventData);
  } else {
    TLOGW("Got unknown event type from senderInstanceId %" PRIu32
          " and with eventType %" PRIu16,
          senderInstanceId, eventType);
  }
}

}  // namespace audio_concurrency_test

}  // namespace chre
