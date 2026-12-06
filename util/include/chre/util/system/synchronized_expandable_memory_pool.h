/*
 * Copyright (C) 2022 The Android Open Source Project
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

#ifndef CHRE_UTIL_SYSTEM_SYNCHRONIZED_EXPANDABLE_MEMORY_POOL_H_
#define CHRE_UTIL_SYSTEM_SYNCHRONIZED_EXPANDABLE_MEMORY_POOL_H_

#include <limits>
#include <type_traits>
#include <utility>

#include "chre/platform/mutex.h"
#include "chre/util/dynamic_vector.h"
#include "chre/util/fixed_size_vector.h"
#include "chre/util/memory_pool.h"
#include "chre/util/unique_ptr.h"

namespace chre {

/**
 * A constant used to indicate that a container has a dynamic extent (size is
 * not known at compile time).
 */
inline constexpr size_t kDynamicExtent = std::numeric_limits<size_t>::max();

/**
 * A policy class used to specialize the storage and operations of
 * SynchronizedExpandableMemoryPool based on whether kMaxMemoryPoolCount is
 * kDynamicExtent or a fixed value.
 */
template <typename ElementType, size_t kMemoryPoolSize,
          size_t kMaxMemoryPoolCount>
struct ExpandableMemoryPoolStorage {
  using Block = ::chre::MemoryPool<ElementType, kMemoryPoolSize>;
  using StorageType = FixedSizeVector<UniquePtr<Block>, kMaxMemoryPoolCount>;

  static size_t getFreeSpaceCount(size_t size) {
    return kMaxMemoryPoolCount * kMemoryPoolSize - size;
  }

  static bool full(size_t size) {
    return kMaxMemoryPoolCount * kMemoryPoolSize == size;
  }

  static bool pushOneBlock(StorageType &storage, UniquePtr<Block> &&block) {
    bool success = false;
    if (storage.size() < kMaxMemoryPoolCount) {
      storage.push_back(std::move(block));
      success = true;
    }
    return success;
  }
};

/**
 * Partial specialization of ExpandableMemoryPoolStorage for kDynamicExtent.
 */
template <typename ElementType, size_t kMemoryPoolSize>
struct ExpandableMemoryPoolStorage<ElementType, kMemoryPoolSize,
                                   kDynamicExtent> {
  using Block = ::chre::MemoryPool<ElementType, kMemoryPoolSize>;
  using StorageType = DynamicVector<UniquePtr<Block>>;

  static size_t getFreeSpaceCount(size_t /*size*/) {
    return kDynamicExtent;
  }

  static bool full(size_t /*size*/) {
    return false;
  }

  static bool pushOneBlock(StorageType &storage, UniquePtr<Block> &&block) {
    return storage.push_back(std::move(block));
  }
};

/**
 * This is a similar data structure to chre::SynchronizedMemoryPool with a more
 * optimized memory usage. This data structure will allocate new storage as
 * needed and in segments as opposed to SynchronizedMemoryPool that allocates
 * the entire storage once and as a continuous block. It will also deallocate
 * storage once it's not used for a long time to balance memory usage and
 * thrashing. These properties lead to lower average-case memory usage and
 * prevent heap fragmentation.
 *
 * @tparam ElementType The element to store in this expandable memory pool.
 * @tparam kMemoryPoolSize The size of each element pool (each block).
 * @tparam kMaxMemoryPoolCount The maximum number of memory blocks.
 */
template <typename ElementType, size_t kMemoryPoolSize,
          size_t kMaxMemoryPoolCount = kDynamicExtent>
class SynchronizedExpandableMemoryPool : public NonCopyable {
  using Block = ::chre::MemoryPool<ElementType, kMemoryPoolSize>;
  using StoragePolicy =
      ExpandableMemoryPoolStorage<ElementType, kMemoryPoolSize,
                                  kMaxMemoryPoolCount>;
  static_assert(kMemoryPoolSize > 0);

 public:
  /**
   * Function used to decide if an element in the pool matches a certain
   * condition.
   */
  using MatchingFunction = typename Block::MatchingFunction;

  /**
   * Constructs a new Synchronized Expandable Memory Pool object.
   *
   * The maximum memory that this pool will allocate is kMaxMemoryPoolCount *
   * kMemoryPoolSize * sizeof(ElementType).
   *
   * @param staticBlockCount The number of blocks that will be allocated in the
   * constructor and will only be deallocated by the destructor. Needs to be
   * greater than zero to avoid thrashing.
   */
  SynchronizedExpandableMemoryPool(size_t staticBlockCount = 1);

  /**
   * Allocates space for an object, constructs it and returns the pointer to
   * that object. This method is thread-safe and a lock will be acquired
   * upon entry to this method.
   *
   * @param args The arguments to be forwarded to the constructor of the object.
   * @return A pointer to a constructed object or nullptr if the allocation
   *         fails.
   */
  template <typename... Args>
  ElementType *allocate(Args &&...args);

  /**
   * Releases the memory of a previously allocated element. The pointer provided
   * here must be one that was produced by a previous call to the allocate()
   * function. The destructor is invoked on the object. This method is
   * thread-safe and a lock will be acquired upon entry to this method.
   *
   * @param element A pointer to an element that was previously allocated by the
   *        allocate() function.
   */
  void deallocate(ElementType *element);

  /**
   * Searches the active blocks in the memory pool, calling
   * the matchingFunction. The first element such that
   * matchingFunction returns true is returned, else nullptr.
   * This method is thread-safe and a lock will be acquired
   * upon entry to this method.
   *
   * @param matchingFunction The function to match. The matching function will
   *        be called with the container's lock held, so it must not operate on
   *        the container itself, otherwise a deadlock will occur.
   * @param data The data passed to matchingFunction.
   * @return The first matching element or nullptr if not found.
   */
  ElementType *find(MatchingFunction *matchingFunction, void *data);

  /**
   * @return The number of new elements that this memory pool can add.
   */
  size_t getFreeSpaceCount();

  /**
   * @return The number of blocks currently in the memory pool.
   */
  size_t getBlockCount();

  /**
   * @return True if the memory pool is full.
   */
  inline bool full();

  /**
   * @return True if the memory pool is empty (contains no allocated elements).
   */
  inline bool empty();

 private:
  //! Number of blocks that will be allocated in the beginning and will only be
  //! deallocated by the destructor.
  const size_t kStaticBlockCount;

  //! Number of elements that this memory pool currently holds.
  size_t mSize = 0;

  //! The mutex used to guard access to this memory pool.
  Mutex mMutex;

  //! A container that wraps around non-synchronized MemoryPools used to
  //! implement this thread-safe and expandable version.
  typename StoragePolicy::StorageType mMemoryPoolPtrs;

  /**
   * Push one memory pool to the end of the vector.
   *
   * @return True if a new memory pool can be allocated.
   */
  bool pushOneBlock();

  /**
   * @return True if this block is more than half full.
   */
  bool isHalfFullBlock(Block *block);
};

}  // namespace chre

#include "chre/util/system/synchronized_expandable_memory_pool_impl.h"  // IWYU pragma: export

#endif  // CHRE_UTIL_SYSTEM_SYNCHRONIZED_EXPANDABLE_MEMORY_POOL_H_
