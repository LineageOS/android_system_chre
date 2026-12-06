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

#include "chre/core/event_loop.h"
#include "chre/core/event_loop_manager.h"
#include "chre/util/unique_ptr.h"

#include "gtest/gtest.h"
#include "inc/test_util.h"
#include "test_base.h"
#include "test_event_queue.h"
#include "test_util.h"

namespace chre {
namespace {

struct SetupData {
  uint64_t *ptrA;
  uint64_t *ptrB;
  EventLoop *eventLoop;
};

void triggerNestedUnloadCallback(uint16_t /* type */, void *data,
                                 void * /* extraData */) {
  auto *setup = static_cast<SetupData *>(data);
  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::HandleUnloadNanoapp, setup->ptrA,
      testFinishUnloadingNanoappCallback, /* extraData= */ nullptr,
      setup->eventLoop);

  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::HandleUnloadNanoapp, setup->ptrB,
      testFinishUnloadingNanoappCallback, /* extraData= */ nullptr,
      setup->eventLoop);

  memoryFree(setup);
}

class UnloadReentrancyTest : public SingleThreadTestBase {};

TEST_F(UnloadReentrancyTest, NestedUnloadNanoappReentrancy) {
  class AppB : public TestNanoapp {
   public:
    explicit AppB() : TestNanoapp(TestNanoappInfo{.id = 0x1234567800000002}) {}
  };

  class AppA : public TestNanoapp {
   public:
    explicit AppA() : TestNanoapp(TestNanoappInfo{.id = 0x1234567800000001}) {}
  };

  // Load App B first (index 0), then App A (index 1).
  uint64_t appIdB = loadNanoapp(MakeUnique<AppB>());
  uint64_t appIdA = loadNanoapp(MakeUnique<AppA>());

  EventLoop &eventLoop = EventLoopManagerSingleton::get()->getEventLoop();

  uint64_t *ptrA = memoryAlloc<uint64_t>();
  ASSERT_NE(ptrA, nullptr);
  *ptrA = appIdA;

  uint64_t *ptrB = memoryAlloc<uint64_t>();
  ASSERT_NE(ptrB, nullptr);
  *ptrB = appIdB;

  SetupData *setup = memoryAlloc<SetupData>();
  ASSERT_NE(setup, nullptr);
  setup->ptrA = ptrA;
  setup->ptrB = ptrB;
  setup->eventLoop = &eventLoop;

  // Defer a single setup callback that will execute on the EventLoop thread and
  // push both unload callbacks to mEvents atomically. This guarantees that
  // Unload(B) sits directly behind Unload(A) in mEvents before either is
  // popped.
  EventLoopManagerSingleton::get()->deferCallback(
      SystemCallbackType::HandleUnloadNanoapp, setup,
      triggerNestedUnloadCallback, /* extraData= */ nullptr, &eventLoop);

  // Wait for both unload completion events.
  TestEventQueueSingleton::get()->waitForEvent(
      CHRE_EVENT_SIMULATION_TEST_NANOAPP_UNLOADED);
  TestEventQueueSingleton::get()->waitForEvent(
      CHRE_EVENT_SIMULATION_TEST_NANOAPP_UNLOADED);

  unregisterAllTestNanoapps();
}

}  // namespace
}  // namespace chre
