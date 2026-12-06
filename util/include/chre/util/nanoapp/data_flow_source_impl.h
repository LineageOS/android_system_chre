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

#include "chre/util/nanoapp/data_flow_source.h"
#include "chre/util/status.h"
#include "pw_bytes/span.h"
#include "pw_result/result.h"
#include "pw_span/span.h"
#include "pw_status/status.h"
#include "pw_status/try.h"

namespace chre {

template <typename ElementType>
pw::Result<DataFlowSource<ElementType>>
DataFlowSource<ElementType>::createAsync(
    uint32_t sinkDomains, uint64_t minAverageWriteIntervalNs,
    uint32_t maxAverageWriteBandwidthBytesPerSecond, uint32_t sinkPermissions,
    uint32_t minElementCount, uint32_t maxElementCount, const char *name,
    DataFlowSourceCallback &callback) {
  return createAsyncInternal(sinkDomains, minAverageWriteIntervalNs,
                             maxAverageWriteBandwidthBytesPerSecond,
                             sinkPermissions, sizeof(ElementType),
                             alignof(ElementType), minElementCount,
                             maxElementCount, name)
      .transform([&callback](uint32_t dataFlowId) {
        return DataFlowSource<ElementType>(dataFlowId, callback);
      });
}

template <typename ElementType>
pw::Result<DataFlowSource<ElementType> *> DataFlowSource<ElementType>::lookup(
    uint32_t dataFlowId) {
  return DataFlowSourceBase::lookup(dataFlowId, Type::kFixedSize)
      .transform([](DataFlowSourceBase *base) {
        return static_cast<DataFlowSource<ElementType> *>(base);
      });
}

template <typename ElementType>
pw::Status DataFlowSource<ElementType>::push(const ElementType &element) const {
  return pushInternal(pw::as_bytes(pw::span(&element, 1))).status();
}

template <typename ElementType>
pw::Result<uint32_t> DataFlowSource<ElementType>::push(
    pw::span<const ElementType> elements, bool allOrNothing) const {
  PW_TRY_ASSIGN(auto bytes, pushInternal(pw::as_bytes(elements), allOrNothing));
  return bytes / static_cast<uint32_t>(sizeof(ElementType));
}

template <typename ElementType>
pw::Result<pw::span<ElementType>> DataFlowSource<ElementType>::reserve(
    uint32_t numElements) const {
  PW_TRY_ASSIGN(auto byteSpan,
                reserveInternal(numElements * sizeof(ElementType)));
  return pw::span<ElementType>(
      reinterpret_cast<ElementType *>(byteSpan.data()),
      byteSpan.size() / static_cast<uint32_t>(sizeof(ElementType)));
}

template <typename ElementType>
pw::Status DataFlowSource<ElementType>::commit(uint32_t numElements) const {
  return commitInternal(numElements * sizeof(ElementType));
}

template <typename ElementType>
pw::Result<uint32_t> DataFlowSource<ElementType>::size(
    bool includeReserved) const {
  PW_TRY_ASSIGN(auto sizeBytes, sizeInternal(includeReserved));
  return sizeBytes / static_cast<uint32_t>(sizeof(ElementType));
}

template <typename ElementType>
pw::Result<uint32_t> DataFlowSource<ElementType>::capacity() const {
  PW_TRY_ASSIGN(auto capacityBytes, capacityInternal());
  return capacityBytes / static_cast<uint32_t>(sizeof(ElementType));
}

inline pw::Result<VariableDataFlowSource> VariableDataFlowSource::createAsync(
    uint32_t sinkDomains, uint64_t minAverageWriteIntervalNs,
    uint32_t maxAverageWriteBandwidthBytesPerSecond, uint32_t sinkPermissions,
    uint32_t minByteCount, uint32_t maxByteCount, const char *name,
    DataFlowSourceCallback &callback) {
  return createAsyncInternal(sinkDomains, minAverageWriteIntervalNs,
                             maxAverageWriteBandwidthBytesPerSecond,
                             sinkPermissions,
                             CHRE_DATA_FLOW_ELEMENT_SIZE_VARIABLE,
                             CHRE_DATA_FLOW_ELEMENT_ALIGNMENT_UNALIGNED,
                             minByteCount, maxByteCount, name)
      .transform([&callback](uint32_t dataFlowId) {
        return VariableDataFlowSource(dataFlowId, callback);
      });
}

inline pw::Result<VariableDataFlowSource *> VariableDataFlowSource::lookup(
    uint32_t dataFlowId) {
  return DataFlowSourceBase::lookup(dataFlowId, Type::kVariableSize)
      .transform([](DataFlowSourceBase *base) {
        return static_cast<VariableDataFlowSource *>(base);
      });
}

inline pw::Status VariableDataFlowSource::push(
    pw::ConstByteSpan element) const {
  return pushInternal(element).status();
}

inline pw::Result<pw::ByteSpan> VariableDataFlowSource::reserve(
    uint32_t numBytes) const {
  return reserveInternal(numBytes);
}

inline pw::Status VariableDataFlowSource::truncate(uint32_t numBytes) const {
  return truncateInternal(numBytes);
}

inline pw::Status VariableDataFlowSource::commit() const {
  return commitInternal(0);
}

inline pw::Result<uint32_t> VariableDataFlowSource::size(
    bool includeReserved) const {
  return sizeInternal(includeReserved);
}

inline pw::Result<uint32_t> VariableDataFlowSource::capacity() const {
  return capacityInternal();
}

}  // namespace chre
