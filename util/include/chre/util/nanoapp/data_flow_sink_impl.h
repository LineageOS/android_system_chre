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

#include "chre/util/nanoapp/data_flow_sink.h"
#include "chre/util/status.h"
#include "chre_api/chre.h"
#include "pw_result/result.h"
#include "pw_span/span.h"
#include "pw_status/status.h"
#include "pw_status/try.h"

namespace chre {

template <typename ElementType>
pw::Result<DataFlowSink<ElementType>> DataFlowSink<ElementType>::create(
    const chreDataFlowSinkInfo &info, DataFlowSinkCallback &callback) {
  if (info.elementSize != sizeof(ElementType) ||
      info.alignment != alignof(ElementType)) {
    return pw::Status::FailedPrecondition();
  }
  PW_TRY(enableInternal(info.hubId, info.dataFlowId));
  return DataFlowSink<ElementType>(info.hubId, info.dataFlowId, callback);
}

template <typename ElementType>
pw::Result<DataFlowSink<ElementType> *> DataFlowSink<ElementType>::lookup(
    uint64_t hubId, uint32_t dataFlowId) {
  return DataFlowSinkBase::lookup(hubId, dataFlowId, Type::kFixedSize)
      .transform([](DataFlowSinkBase *base) {
        return static_cast<DataFlowSink<ElementType> *>(base);
      });
}

template <typename ElementType>
pw::Result<ElementType> DataFlowSink<ElementType>::pop() const {
  ElementType element;
  pw::ByteSpan buffer = pw::as_writable_bytes(pw::span(&element, 1));
  PW_TRY(popInternal(buffer));
  return element;
}

template <typename ElementType>
pw::Status DataFlowSink<ElementType>::pop(
    pw::span<ElementType> elements) const {
  pw::ByteSpan buffer = pw::as_writable_bytes(elements);
  return popInternal(buffer);
}

template <typename ElementType>
pw::Result<pw::span<const ElementType>> DataFlowSink<ElementType>::peek(
    uint32_t numElements) const {
  PW_TRY_ASSIGN(auto byteSpan, peekInternal(numElements * sizeof(ElementType)));
  return pw::span<const ElementType>(
      reinterpret_cast<const ElementType *>(byteSpan.data()),
      byteSpan.size() / sizeof(ElementType));
}

template <typename ElementType>
pw::Status DataFlowSink<ElementType>::release(uint32_t numElements) const {
  return releaseInternal(numElements * sizeof(ElementType));
}

template <typename ElementType>
pw::Status DataFlowSink<ElementType>::seek(uint32_t offsetElements) const {
  return seekInternal(offsetElements * sizeof(ElementType));
}

template <typename ElementType>
pw::Result<uint32_t> DataFlowSink<ElementType>::getOffset() const {
  PW_TRY_ASSIGN(auto offsetBytes, getOffsetInternal());
  return offsetBytes / sizeof(ElementType);
}

inline pw::Result<chre::VariableDataFlowSink>
chre::VariableDataFlowSink::create(const chreDataFlowSinkInfo &info,
                                   DataFlowSinkCallback &callback) {
  if (info.elementSize != CHRE_DATA_FLOW_ELEMENT_SIZE_VARIABLE) {
    return pw::Status::FailedPrecondition();
  }
  PW_TRY(enableInternal(info.hubId, info.dataFlowId));
  return VariableDataFlowSink(info.hubId, info.dataFlowId, callback);
}

inline pw::Result<VariableDataFlowSink *> VariableDataFlowSink::lookup(
    uint64_t hubId, uint32_t dataFlowId) {
  return DataFlowSinkBase::lookup(hubId, dataFlowId, Type::kVariableSize)
      .transform([](DataFlowSinkBase *base) {
        return static_cast<VariableDataFlowSink *>(base);
      });
}

inline pw::Result<uint32_t> chre::VariableDataFlowSink::getHeadSize() const {
  return getHeadSizeInternal();
}

inline pw::Status chre::VariableDataFlowSink::pop(pw::ByteSpan &element) const {
  return popInternal(element);
}

inline pw::Result<pw::ConstByteSpan> chre::VariableDataFlowSink::peek() const {
  return peekInternal(0);
}

inline pw::Status chre::VariableDataFlowSink::release() const {
  return releaseInternal(0);
}

inline pw::Status chre::VariableDataFlowSink::seek(uint32_t offsetBytes) const {
  return seekInternal(offsetBytes);
}

inline pw::Result<uint32_t> chre::VariableDataFlowSink::getOffset() const {
  return getOffsetInternal();
}

}  // namespace chre
