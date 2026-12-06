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

#include "chre/util/nanoapp/data_flow_sink.h"

#include "chre/util/nanoapp/data_flow_manager.h"
#include "chre/util/status.h"
#include "chre_api/chre/data_flow.h"
#include "pw_status/status.h"

namespace chre {

DataFlowSinkBase::DataFlowSinkBase(uint64_t hubId, uint32_t dataFlowId,
                                   DataFlowSinkCallback &callback, Type type)
    : mCallback(&callback),
      mHubId(hubId),
      mDataFlowId(dataFlowId),
      mType(type) {
  DataFlowManagerSingleton::get()->addSink(*this);
}

DataFlowSinkBase::DataFlowSinkBase(DataFlowSinkBase &&other) {
  replace(other);
  mCallback = other.mCallback;
  mHubId = other.mHubId;
  mDataFlowId = other.mDataFlowId;
  mType = other.mType;
  other.mDataFlowId = CHRE_DATA_FLOW_ID_INVALID;
}

DataFlowSinkBase &DataFlowSinkBase::operator=(DataFlowSinkBase &&other) {
  if (this != &other && !other.unlisted()) {
    replace(other);
    mCallback = other.mCallback;
    mHubId = other.mHubId;
    mDataFlowId = other.mDataFlowId;
    mType = other.mType;
    other.mDataFlowId = CHRE_DATA_FLOW_ID_INVALID;
  }
  return *this;
}

DataFlowSinkBase::~DataFlowSinkBase() {
  unlist();
  if (mDataFlowId != CHRE_DATA_FLOW_ID_INVALID) {
    chreDataFlowSinkDisable(mHubId, mDataFlowId);
  }
}

pw::Status DataFlowSinkBase::getState() const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t status = chreDataFlowSinkGetState(mHubId, mDataFlowId);
  return toPwStatus(status);
}

pw::Status DataFlowSinkBase::popInternal(pw::ByteSpan &buffer) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t numBytes = buffer.size();
  uint32_t status =
      chreDataFlowSinkPop(mHubId, mDataFlowId, buffer.data(), &numBytes);
  if (status == CHRE_STATUS_OK) {
    buffer = buffer.first(numBytes);
  }
  return toPwStatus(status);
}

pw::Result<pw::ConstByteSpan> DataFlowSinkBase::peekInternal(
    uint32_t size) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  const void *data = nullptr;
  uint32_t numBytes = 0;
  uint32_t status =
      chreDataFlowSinkPeek(mHubId, mDataFlowId, size, &data, &numBytes);
  if (status == CHRE_STATUS_OK) {
    return pw::ConstByteSpan(static_cast<const std::byte *>(data), numBytes);
  }
  return toPwStatus(status);
}

pw::Status DataFlowSinkBase::releaseInternal(uint32_t size) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t status = chreDataFlowSinkRelease(mHubId, mDataFlowId, size);
  return toPwStatus(status);
}

pw::Status DataFlowSinkBase::seekInternal(uint32_t offset) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t status = chreDataFlowSinkSeek(mHubId, mDataFlowId, offset);
  return toPwStatus(status);
}

pw::Result<uint32_t> DataFlowSinkBase::getOffsetInternal() const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t offset = 0;
  uint32_t status = chreDataFlowSinkGetOffset(mHubId, mDataFlowId, &offset);
  if (status == CHRE_STATUS_OK) {
    return offset;
  }
  return toPwStatus(status);
}

pw::Status DataFlowSinkBase::enableInternal(uint64_t hubId,
                                            uint32_t dataFlowId) {
  uint32_t status = chreDataFlowSinkEnable(hubId, dataFlowId);
  return toPwStatus(status);
}

pw::Result<DataFlowSinkBase *> DataFlowSinkBase::lookup(uint64_t hubId,
                                                        uint32_t dataFlowId,
                                                        Type type) {
  if (!DataFlowManagerSingleton::isInitialized()) {
    return pw::Status::FailedPrecondition();
  }
  DataFlowSinkBase *base =
      DataFlowManagerSingleton::get()->findSink(hubId, dataFlowId);
  if (base == nullptr) {
    return pw::Status::NotFound();
  }
  if (base->type() != type) {
    return pw::Status::InvalidArgument();
  }
  return base;
}

pw::Result<uint32_t> DataFlowSinkBase::getHeadSizeInternal() const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t size;
  uint32_t status =
      chreDataFlowSinkGetHeadVariableElementSize(mHubId, mDataFlowId, &size);
  if (status == CHRE_STATUS_OK) {
    return size;
  }
  return toPwStatus(status);
}

}  // namespace chre
