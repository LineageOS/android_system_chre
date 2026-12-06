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

#ifndef CHRE_PAL_PW_ALLOCATOR_H_
#define CHRE_PAL_PW_ALLOCATOR_H_

#include "chre/pal/system.h"
#include "pw_allocator/allocator.h"
#include "pw_assert/assert.h"

//! A basic implementation of the pw::Allocator interface that uses the
//! existing allocation functionality provided by chrePalSystemApi.
class ChrePalPwAllocator : public pw::Allocator {
 public:
  static constexpr pw::allocator::Capabilities kCapabilities = 0;

  constexpr ChrePalPwAllocator(const struct chrePalSystemApi *systemApi)
      : Allocator(kCapabilities), api(systemApi) {
    PW_ASSERT(api != nullptr);
  }

 private:
  void *DoAllocate(pw::allocator::Layout layout) override {
    return api->memoryAlloc(layout.size());
  }

  void DoDeallocate(void *ptr) override {
    api->memoryFree(ptr);
  }

  bool DoResize([[maybe_unused]] void* ptr,
                [[maybe_unused]] size_t new_size) override {
    return false;
  }

  const struct chrePalSystemApi *api;
};

#endif  // CHRE_PAL_PW_ALLOCATOR_H_
