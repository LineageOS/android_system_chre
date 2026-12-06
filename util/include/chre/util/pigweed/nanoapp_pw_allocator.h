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

#pragma once

#include "chre_api/chre.h"

#include "pw_allocator/abstract_allocator.h"
#include "pw_allocator/capability.h"
#include "pw_allocator/layout.h"

namespace chre {

//! An implementation of the pw::Allocator interface that uses the
//! chreHeapAlloc and chreHeapFree functions. This is intended to be used in
//! cases where a nanoapp is using Pigweed modules that make use of a
//! pw::Allocator. Note that it's not recommended to use PwAllocatorProvider +
//! NanoappPwAllocator for CHRE utils, as this introduces more overhead than the
//! more direct solution given by NanoappAllocatorProvider (for static nanoapps)
//! or DefaultAllocatorProvider (for dynamic nanoapps).
class NanoappPwAllocator : public pw::allocator::AbstractAllocator {
 public:
  static constexpr pw::allocator::Capabilities kCapabilities = 0;

  constexpr NanoappPwAllocator()
      : pw::allocator::AbstractAllocator(kCapabilities) {}

 private:
  void *DoAllocate(pw::allocator::Layout layout) override {
    return chreHeapAlloc(layout.size());
  }

  void DoDeallocate(void *ptr) override {
    chreHeapFree(ptr);
  }

  bool DoResize([[maybe_unused]] void* ptr,
                [[maybe_unused]] size_t new_size) override {
    return false;
  }
};

}  // namespace chre
