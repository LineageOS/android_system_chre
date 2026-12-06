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

#include <cstdint>
#include <type_traits>

#include "chre/util/non_copyable.h"
#include "chre_api/chre.h"
#include "pw_bytes/span.h"
#include "pw_containers/intrusive_list.h"
#include "pw_result/result.h"
#include "pw_span/span.h"
#include "pw_status/status.h"

namespace chre {

// Forward declaration to avoid circular dependency.
class DataFlowSinkBase;

/**
 * Callback interface for data flow sink events.
 *
 * This class uses the DataFlowSinkBase class to allow a single callback
 * implementation to be used with both the templated DataFlowSink and
 * untemplated VariableDataFlowSink types. An instance of the callback could
 * be mapped to a single sink or used across multiple sinks.
 */
class DataFlowSinkCallback {
 public:
  virtual ~DataFlowSinkCallback() = default;

  /**
   * Callback invoked on CHRE_EVENT_DATA_FLOW_ALERT.
   *
   * Indicates that new data is available for consumption.
   *
   * @param sink A reference to the corresponding *DataFlowSink instance.
   */
  virtual void onDataAlert(const DataFlowSinkBase &sink) = 0;

  /**
   * Callback invoked on CHRE_EVENT_DATA_FLOW_STOPPED.
   *
   * Triggered when the system has identified that the source has stopped
   * writing to the data flow.
   *
   * @param sink A reference to the corresponding *DataFlowSink instance.
   */
  virtual void onSourceStopped(const DataFlowSinkBase &sink) = 0;

 protected:
  DataFlowSinkCallback() = default;
};

/** Base class for fixed- and variable-size element data flow sinks. */
class DataFlowSinkBase
    : public pw::containers::future::IntrusiveList<DataFlowSinkBase>::Item,
      public NonCopyable {
 public:
  /** The types of sinks. */
  enum class Type {
    kFixedSize,
    kVariableSize,
  };

  /**
   * Disables this nanoapp as a sink of the data flow.
   *
   * The registered DataFlowSinkCallback will never be invoked with this
   * instance after the destructor runs.
   *
   * See {@link chreDataFlowSinkDisable()} for more details.
   */
  virtual ~DataFlowSinkBase();

  /**
   * Gets the state of the sink on the data flow.
   *
   * See {@link chreDataFlowSinkGetState()} for more details.
   *
   * @return The state of the sink, or an error status.
   */
  pw::Status getState() const;

  /** @return The hub ID associated with the data flow source. */
  uint64_t hubId() const {
    return mHubId;
  }

  /** @return The ID of this data flow. */
  uint32_t dataFlowId() const {
    return mDataFlowId;
  }

  /** @return The callback for this data flow. */
  DataFlowSinkCallback &callback() const {
    return *mCallback;
  }

  /** @return The type of this sink. */
  Type type() const {
    return mType;
  }

 protected:
  // Wraps {@link chreDataFlowSinkEnable()}.
  static pw::Status enableInternal(uint64_t hubId, uint32_t dataFlowId);

  // Looks up a *DataFlowSink instance.
  static pw::Result<DataFlowSinkBase *> lookup(uint64_t hubId,
                                               uint32_t dataFlowId, Type type);

  DataFlowSinkBase(uint64_t hubId, uint32_t dataFlowId,
                   DataFlowSinkCallback &callback, Type type);
  DataFlowSinkBase(DataFlowSinkBase &&other);
  DataFlowSinkBase &operator=(DataFlowSinkBase &&other);

  // Wrappers for chreDataFlowSink* APIs with different semantics between fixed
  // and variable size element data flows.
  pw::Result<uint32_t> getHeadSizeInternal() const;
  pw::Status popInternal(pw::ByteSpan &buffer) const;
  pw::Result<pw::ConstByteSpan> peekInternal(uint32_t size) const;
  pw::Status releaseInternal(uint32_t size) const;
  pw::Status seekInternal(uint32_t offset) const;
  pw::Result<uint32_t> getOffsetInternal() const;

  DataFlowSinkCallback *mCallback;
  uint64_t mHubId;
  uint32_t mDataFlowId;
  Type mType;
};

/**
 * A wrapper around the CHRE API for data flow sinks. This class represents a
 * sink of fixed-size trivially copyable elements. This class is thread
 * hostile and expected to only be used in a single-threaded nanoapp context.
 */
template <typename ElementType>
class DataFlowSink : public DataFlowSinkBase {
  static_assert(std::is_trivially_copyable_v<ElementType>,
                "ElementType must be trivially copyable");

 public:
  /**
   * Enables this nanoapp to be a sink of the given data flow.
   *
   * See {@link chreDataFlowSinkEnable()} for more details.
   *
   * @param info The info received on CHRE_EVENT_DATA_FLOW_SINK_CREATED.
   * @param callback The callback to use for events for this sink.
   * @return A Result containing the created DataFlowSink on success, or a
   *     status indicating the failure reason.
   */
  static pw::Result<DataFlowSink<ElementType>> create(
      const chreDataFlowSinkInfo &info, DataFlowSinkCallback &callback);

  /**
   * Looks up a DataFlowSink instance.
   *
   * @param hubId The hub ID of the sink.
   * @param dataFlowId The ID of the data flow.
   * @return A Result containing a pointer to the sink on success, or an error
   *     status.
   */
  static pw::Result<DataFlowSink<ElementType> *> lookup(uint64_t hubId,
                                                        uint32_t dataFlowId);

  DataFlowSink(DataFlowSink &&other) : DataFlowSinkBase(std::move(other)) {}
  DataFlowSink &operator=(DataFlowSink &&other) {
    DataFlowSinkBase::operator=(std::move(other));
    return *this;
  }
  virtual ~DataFlowSink() = default;

  /**
   * Pops the first element from the data flow.
   *
   * See {@link chreDataFlowSinkPop()} for more details.
   *
   * @return The element popped from the data flow on success, or an error
   *     status.
   */
  pw::Result<ElementType> pop() const;

  /**
   * Pops elements from the data flow into the given span.
   *
   * See {@link chreDataFlowSinkPop()} for more details.
   *
   * @param elements The span to pop elements into. The size will be the number
   * of elements popped on success.
   * @return OK on success, or an error status.
   */
  pw::Status pop(pw::span<ElementType> elements) const;

  /**
   * Returns a const view over the next contiguous block of data, up to
   * numElements.
   *
   * See {@link chreDataFlowSinkPeek()} for more details.
   *
   * @param numElements The requested number of elements to peek.
   * @return A span representing the peeked data on success, or an error status.
   *     The size of the span may be less than numElements.
   */
  pw::Result<pw::span<const ElementType>> peek(uint32_t numElements) const;

  /**
   * Releases the first numElements elements from the data flow.
   *
   * See {@link chreDataFlowSinkRelease()} for more details.
   *
   * @param numElements The number of elements to release.
   * @return OK on success, or an error status.
   */
  pw::Status release(uint32_t numElements) const;

  /**
   * Seeks the sink's read pointer on the given data flow.
   *
   * See {@link chreDataFlowSinkSeek()} for more details.
   *
   * @param offsetElements The number of elements behind the current write
   * index.
   * @return OK on success, or an error status.
   */
  pw::Status seek(uint32_t offsetElements) const;

  /**
   * Retrieve the number of elements available for this sink to read.
   *
   * See {@link chreDataFlowSinkGetOffset()} for more details.
   *
   * @return The offset in elements on success, or an error status.
   */
  pw::Result<uint32_t> getOffset() const;

 private:
  DataFlowSink(uint64_t hubId, uint32_t dataFlowId,
               DataFlowSinkCallback &callback)
      : DataFlowSinkBase(hubId, dataFlowId, callback, Type::kFixedSize) {}
};

/**
 * A wrapper around the CHRE API for data flow sinks with variable size
 * elements. This class is thread hostile and expected to only be used in a
 * single-threaded nanoapp context.
 */
class VariableDataFlowSink : public DataFlowSinkBase {
 public:
  /**
   * Enables this nanoapp to be a sink of the given data flow.
   *
   * See {@link chreDataFlowSinkEnable()} for more details.
   *
   * @param info The info received on CHRE_EVENT_DATA_FLOW_SINK_CREATED.
   * @param callback The callback to use for events for this sink.
   * @return A Result containing the created VariableDataFlowSink on success, or
   *     a status indicating the failure reason.
   */
  static pw::Result<VariableDataFlowSink> create(
      const chreDataFlowSinkInfo &info, DataFlowSinkCallback &callback);

  /**
   * Looks up a VariableDataFlowSink instance.
   *
   * @param hubId The hub ID of the sink.
   * @param dataFlowId The ID of the data flow.
   * @return A Result containing a pointer to the sink on success, or an error
   *     status.
   */
  static pw::Result<VariableDataFlowSink *> lookup(uint64_t hubId,
                                                   uint32_t dataFlowId);

  VariableDataFlowSink(VariableDataFlowSink &&other)
      : DataFlowSinkBase(std::move(other)) {}
  VariableDataFlowSink &operator=(VariableDataFlowSink &&other) {
    DataFlowSinkBase::operator=(std::move(other));
    return *this;
  }
  virtual ~VariableDataFlowSink() = default;

  /**
   * Returns the size of the head element in bytes.
   *
   * Calling this while peek()ing the current head element will still return the
   * same value.
   *
   * See {@link chreDataFlowSinkGetHeadVariableElementSize()} for more details.
   *
   * @return The size of the head element in bytes on success, or an error
   *     status.
   */
  pw::Result<uint32_t> getHeadSize() const;

  /**
   * Pops an element from the data flow into the given span.
   *
   * See {@link chreDataFlowSinkPop()} for more details.
   *
   * @param element The span to pop the element into. The size must be greater
   * than or equal to the size of the element. The span is resized to fit the
   * element.
   * @return OK on success, or an error status.
   */
  pw::Status pop(pw::ByteSpan &element) const;

  /**
   * Returns a view over the next contiguous span of the head element.
   *
   * See {@link chreDataFlowSinkPeek()} for more details.
   *
   * @return A span representing the peeked data on success, or an error status.
   */
  pw::Result<pw::ConstByteSpan> peek() const;

  /**
   * Releases the head element of the data flow.
   *
   * NOTE: This invalidates any views obtained from peek().
   *
   * See {@link chreDataFlowSinkRelease()} for more details.
   *
   * @return OK on success, or an error status.
   */
  pw::Status release() const;

  /**
   * Seeks the sink's read pointer on the given data flow.
   *
   * See {@link chreDataFlowSinkSeek()} for more details.
   *
   * @param offsetBytes The number of bytes behind the current write index.
   * @return OK on success, or an error status.
   */
  pw::Status seek(uint32_t offsetBytes) const;

  /**
   * Retrieve the number of bytes available for this sink to read.
   *
   * See {@link chreDataFlowSinkGetOffset()} for more details.
   *
   * @return The offset in bytes on success, or an error status.
   */
  pw::Result<uint32_t> getOffset() const;

 private:
  VariableDataFlowSink(uint64_t hubId, uint32_t dataFlowId,
                       DataFlowSinkCallback &callback)
      : DataFlowSinkBase(hubId, dataFlowId, callback, Type::kVariableSize) {}
};

}  // namespace chre

#include "chre/util/nanoapp/data_flow_sink_impl.h"  // IWYU pragma: export
