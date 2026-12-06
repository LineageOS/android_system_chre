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

#ifndef CHRE_UTIL_TEST_UTIL_H_
#define CHRE_UTIL_TEST_UTIL_H_

namespace chre {

/**
 * A type that only supports copy operations and tracks the number of active
 * allocations to help detect memory leaks in tests.
 */
class CopyOnlyMemoryTrackingType {
 public:
  static int sActiveAllocations;

  CopyOnlyMemoryTrackingType() : mData(nullptr) {
    allocate();
  }

  CopyOnlyMemoryTrackingType(const CopyOnlyMemoryTrackingType & /*other*/)
      : mData(nullptr) {
    allocate();
  }

  CopyOnlyMemoryTrackingType &operator=(
      const CopyOnlyMemoryTrackingType &other) {
    if (this != &other) {
      if (!mData) {
        allocate();
      }
    }
    return *this;
  }

  ~CopyOnlyMemoryTrackingType() {
    if (mData) {
      delete[] mData;
      sActiveAllocations--;
    }
  }

 private:
  void allocate() {
    mData = new char[100];
    sActiveAllocations++;
  }

  char *mData;
};

}  // namespace chre

#endif  // CHRE_UTIL_TEST_UTIL_H_
