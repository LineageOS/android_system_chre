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

#ifndef CHRE_PLATFORM_TINYSYS_ATOMIC_REF_IMPL_H_
#define CHRE_PLATFORM_TINYSYS_ATOMIC_REF_IMPL_H_

#include "chre/platform/atomic_ref.h"
#include "chre/variant/config.h"

namespace chre {

constexpr bool AtomicUint32Ref::is_always_lock_free() {
  return true;
}

inline uint32_t AtomicUint32Ref::operator=(uint32_t desired) {
  store(desired);
  return desired;
}

inline uint32_t AtomicUint32Ref::load() const {
  mb();
  return mAtomic;
}

inline void AtomicUint32Ref::store(uint32_t desired) {
  mAtomic = desired;
  mb();
}

inline uint32_t AtomicUint32Ref::exchange(uint32_t desired) {
  return atomic_swap(&mAtomic, desired);
}

inline uint32_t AtomicUint32Ref::fetch_add(uint32_t arg) {
  return atomic_add(&mAtomic, arg);
}

inline uint32_t AtomicUint32Ref::fetch_increment() {
  return fetch_add(1);
}

inline uint32_t AtomicUint32Ref::fetch_sub(uint32_t arg) {
  return atomic_add(&mAtomic, ~arg + 1);
}

inline uint32_t AtomicUint32Ref::fetch_decrement() {
  return fetch_sub(1);
}

}  // namespace chre

#endif  // CHRE_PLATFORM_TINYSYS_ATOMIC_REF_IMPL_H_