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

#include "MessageUtils.h"

#include <aidl/android/hardware/motioncontext/EventDeliveryReason.h>
#include <aidl/android/hardware/motioncontext/MotionEvent.h>

namespace aidl::android::hardware::motioncontext::util {

using ::aidl::android::hardware::contexthub::Message;

namespace {
unimoc::MotionState convertToUnimocMotionState(MotionState state) {
  switch (state) {
    case MotionState::STILL:
      return unimoc::MOTION_STATE_STILL;
    case MotionState::LOCAL_MOTION:
      return unimoc::MOTION_STATE_LOCAL_MOTION;
    case MotionState::LOCATION_CHANGING_MOTION:
      return unimoc::MOTION_STATE_LOCATION_MOTION;
    case MotionState::UNKNOWN:
    default:
      return unimoc::MOTION_STATE_UNKNOWN;
  }
}

MotionState convertToAidlMotionState(unimoc::MotionState state) {
  switch (state) {
    case unimoc::MOTION_STATE_STILL:
      return MotionState::STILL;
    case unimoc::MOTION_STATE_LOCAL_MOTION:
      return MotionState::LOCAL_MOTION;
    case unimoc::MOTION_STATE_LOCATION_MOTION:
      return MotionState::LOCATION_CHANGING_MOTION;
    case unimoc::MOTION_STATE_UNKNOWN:
    default:
      return MotionState::UNKNOWN;
  }
}

EventDeliveryReason convertToAidlEventDeliveryReason(
    unimoc::EventDeliveryReason reason) {
  switch (reason) {
    case unimoc::EVENT_DELIVERY_REASON_CONFIGURED:
      return EventDeliveryReason::MOTION_SUBSCRIPTION_CONFIGURED;
    case unimoc::EVENT_DELIVERY_REASON_TRIGGERED:
    default:
      return EventDeliveryReason::MOTION_SUBSCRIPTION_TRIGGERED;
  }
}

}  // namespace

Message createEnableMotionContextMessage() {
  Message msg;
  msg.type = unimoc::ENABLE_MOTION_CONTEXT;
  return msg;
}

Message createDisableMotionContextMessage() {
  Message msg;
  msg.type = unimoc::DISABLE_MOTION_CONTEXT;
  return msg;
}

Message createMotionSubscriptionRequestMessage(
    const std::vector<MotionSubscription> &in_subscriptions, int32_t client_id,
    int32_t in_cookie) {
  Message msg;
  msg.type = unimoc::MOTION_SUBSCRIPTION_REQUEST;
  unimoc::MotionSubscriptionRequest request;
  request.set_client_id(client_id);
  request.set_cookie(in_cookie);
  for (const auto &subscription : in_subscriptions) {
    unimoc::MotionSubscription *unimoc_subscription =
        request.add_subscriptions();
    unimoc_subscription->set_target_state(
        convertToUnimocMotionState(subscription.targetState));
    unimoc_subscription->set_dwell_time_millis(subscription.dwellTimeMs);
  }
  msg.content.resize(request.ByteSizeLong());
  request.SerializeToArray(msg.content.data(), msg.content.size());
  return msg;
}

bool parseMotionEventCallback(const Message &message,
                              unimoc::MotionEventCallback *callback) {
  if (message.type != unimoc::MOTION_EVENT_CALLBACK) {
    return false;
  }
  return callback->ParseFromArray(message.content.data(),
                                  message.content.size());
}

bool parseMotionContextErrorCallback(
    const Message &message, unimoc::MotionContextErrorCallback *callback) {
  if (message.type != unimoc::MOTION_CONTEXT_ERROR_CALLBACK) {
    return false;
  }
  return callback->ParseFromArray(message.content.data(),
                                  message.content.size());
}

MotionEvent convertToAidlMotionEvent(const unimoc::MotionEvent &unimoc_event) {
  MotionEvent event;
  if (unimoc_event.has_previous_state()) {
    event.previousState =
        convertToAidlMotionState(unimoc_event.previous_state());
  }
  if (unimoc_event.has_current_state()) {
    event.currentState = convertToAidlMotionState(unimoc_event.current_state());
  }
  if (unimoc_event.has_duration_millis()) {
    event.durationMs = unimoc_event.duration_millis();
  }
  if (unimoc_event.has_reason()) {
    event.deliveryReason =
        convertToAidlEventDeliveryReason(unimoc_event.reason());
  }
  if (unimoc_event.has_sequence_number()) {
    event.sequenceNumber = unimoc_event.sequence_number();
  }
  return event;
}

ErrorCode convertToAidlErrorCode(
    const unimoc::MotionContextError &unimoc_error) {
  switch (unimoc_error) {
    case unimoc::MOTION_CONTEXT_ERROR_MOTION_SUBSCRIPTION_FAILED:
      return ErrorCode::MOTION_SUBSCRIPTION_FAILED;
    case unimoc::MOTION_CONTEXT_ERROR_NO_ERROR:
    default:
      return ErrorCode::NO_ERROR;
  }
}

}  // namespace aidl::android::hardware::motioncontext::util