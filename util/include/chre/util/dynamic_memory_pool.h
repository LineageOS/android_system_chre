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

#ifndef CHRE_UTIL_DYNAMIC_MEMORY_POOL_H_
#define CHRE_UTIL_DYNAMIC_MEMORY_POOL_H_

#include <cstddef>
#include <type_traits>
#include <utility>

#include "chre/platform/assert.h"
#include "chre/platform/log.h"
#include "chre/platform/memory.h"
#include "chre/util/memory_pool.h"
#include "chre/util/non_copyable.h"
#include "chre/util/pigweed/default_pw_allocator.h"
#include "pw_allocator/allocator.h"

namespace chre {

/**
 * A memory pool that dynamically allocates its internal storage at runtime.
 *
 * This pool behaves similarly to MemoryPool but allows its capacity to be
 * specified at runtime. It pre-allocates an array of elements upon
 * initialization and manages them via an internal free list.
 *
 * @tparam ElementType The type of object to store in the pool.
 */
template <typename ElementType>
class DynamicMemoryPool : public NonCopyable {
 public:
  using MemoryPoolBlock = chre::MemoryPoolBlock<ElementType>;

  /**
   * Constructs a dynamically sized memory pool.
   *
   * @param size The maximum number of elements the pool can hold.
   * @param allocator The allocator to use for internal block storage.
   */
  explicit DynamicMemoryPool(
      size_t size, pw::Allocator &allocator = DefaultPwAllocator::get());

  /**
   * Destroys the memory pool, invoking the destructor of any active elements.
   */
  ~DynamicMemoryPool();

  /**
   * Allocates an element from the pool and constructs it using the provided
   * arguments.
   *
   * @param args The arguments to pass to the element's constructor.
   * @return A pointer to the newly allocated element, or nullptr if the pool
   *         is exhausted.
   */
  template <typename... Args>
  ElementType *allocate(Args &&...args);

  /**
   * Deallocates an element, invoking its destructor and returning it to the
   * free list.
   *
   * @param element A pointer to the element to deallocate. If nullptr, the
   *        function does nothing.
   */
  void deallocate(ElementType *element);

  /**
   * Checks whether the given pointer points to memory managed by this pool.
   *
   * @param element The pointer to check.
   * @return true if the pointer is within this pool's managed memory block,
   *         false otherwise.
   */
  bool containsAddress(ElementType *element);

  /**
   * Allocates raw memory from the pool without calling the constructor.
   *
   * @return A pointer to the allocated memory, or nullptr if exhausted.
   */
  ElementType *allocateMemory();

  /**
   * Deallocates raw memory back to the pool without calling the destructor.
   *
   * @param element A pointer to the memory to deallocate.
   */
  void deallocateMemory(ElementType *element);

 private:
  static constexpr size_t kBitSizeOfUInt32 = sizeof(uint32_t) * 8;

  bool getBlockIndex(ElementType *element, size_t *indexOutput);

  void setBlockActiveStatus(size_t blockIndex, bool isActive);

  size_t mSize = 0;
  pw::Allocator &mAllocator;
  MemoryPoolBlock *mBlocks = nullptr;
  size_t mNextFreeBlockIndex = 0;
  size_t mFreeBlockCount = 0;
  size_t mNumActiveTrackerBlocks = 0;
  uint32_t *mActiveTrackerBlocks = nullptr;
};

}  // namespace chre

#include "chre/util/dynamic_memory_pool_impl.h"

#endif  // CHRE_UTIL_DYNAMIC_MEMORY_POOL_H_
