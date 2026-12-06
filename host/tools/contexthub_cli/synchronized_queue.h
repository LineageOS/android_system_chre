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

#pragma once

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <queue>

namespace android::chre::contexthub_cli {

/**
 * @brief A thread-safe, bounded queue for synchronizing data between threads.
 *
 * This queue allows producers to push items (dropping the oldest if the queue
 * reaches its maximum size) and consumers to block and pop items with a
 * timeout.
 */
template <typename T>
class SynchronizedQueue {
 public:
  explicit SynchronizedQueue(size_t maxQueueSize = 100)
      : kMaxQueueSize(maxQueueSize) {}

  void push(const T &message) {
    {
      std::lock_guard<std::mutex> lock(mMutex);
      if (mQueue.size() >= kMaxQueueSize) {
        mQueue.pop();
      }
      mQueue.push(message);
    }
    mCv.notify_one();
  }

  bool pop(T &message, std::chrono::milliseconds timeout) {
    std::unique_lock<std::mutex> lock(mMutex);
    bool success =
        mCv.wait_for(lock, timeout, [this]() { return !mQueue.empty(); });
    if (success) {
      message = mQueue.front();
      mQueue.pop();
      return true;
    }
    return false;
  }

  void flush() {
    std::lock_guard<std::mutex> lock(mMutex);
    std::queue<T> emptyQueue;
    std::swap(mQueue, emptyQueue);
  }

 private:
  std::queue<T> mQueue;
  std::mutex mMutex;
  std::condition_variable mCv;
  const size_t kMaxQueueSize;
};

}  // namespace android::chre::contexthub_cli
