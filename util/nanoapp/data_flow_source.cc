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

#include "chre/util/nanoapp/data_flow_source.h"

#include "chre/util/nanoapp/data_flow_manager.h"
#include "chre/util/status.h"
#include "chre_api/chre/data_flow.h"
#include "pw_status/status.h"

namespace chre {

DataFlowSourceBase::DataFlowSourceBase(uint32_t dataFlowId,
                                       DataFlowSourceCallback &callback,
                                       Type type)
    : mCallback(&callback), mDataFlowId(dataFlowId), mType(type) {
  DataFlowManagerSingleton::get()->addSource(*this);
}

DataFlowSourceBase::DataFlowSourceBase(DataFlowSourceBase &&other) {
  replace(other);
  mCallback = other.mCallback;
  mDataFlowId = other.mDataFlowId;
  mType = other.mType;
  other.mDataFlowId = CHRE_DATA_FLOW_ID_INVALID;
}

DataFlowSourceBase &DataFlowSourceBase::operator=(DataFlowSourceBase &&other) {
  if (this != &other && !other.unlisted()) {
    replace(other);
    mCallback = other.mCallback;
    mDataFlowId = other.mDataFlowId;
    mType = other.mType;
    other.mDataFlowId = CHRE_DATA_FLOW_ID_INVALID;
  }
  return *this;
}

DataFlowSourceBase::~DataFlowSourceBase() {
  unlist();
  if (mDataFlowId != CHRE_DATA_FLOW_ID_INVALID) {
    chreDataFlowDestroy(mDataFlowId);
  }
}

pw::Status DataFlowSourceBase::addSinkAsync(
    uint64_t hubId, uint64_t endpointId,
    const chreDataFlowSinkPolicy &sinkPolicy) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t status = chreDataFlowSourceAddSinkAsync(hubId, endpointId,
                                                   mDataFlowId, &sinkPolicy);
  return toPwStatus(status);
}

pw::Status DataFlowSourceBase::addSinkOverSessionAsync(
    uint64_t hubId, uint64_t endpointId,
    const chreDataFlowSinkPolicy &sinkPolicy, uint16_t sessionId,
    pw::ByteSpan message, uint32_t messageType, uint32_t messagePermissions,
    chreMessageFreeFunction *freeCallback) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t status = chreDataFlowSourceAddSinkOverSessionAsync(
      hubId, endpointId, mDataFlowId, &sinkPolicy, message.data(),
      message.size(), messageType, sessionId, messagePermissions, freeCallback);
  return toPwStatus(status);
}

pw::Status DataFlowSourceBase::configureSink(
    uint64_t hubId, uint64_t endpointId,
    const chreDataFlowSinkPolicy &sinkPolicy) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t status = chreDataFlowSourceConfigureSink(hubId, endpointId,
                                                    mDataFlowId, &sinkPolicy);
  return toPwStatus(status);
}

pw::Result<uint32_t> DataFlowSourceBase::pushInternal(pw::ConstByteSpan buffer,
                                                      bool allOrNothing) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t numberOfBytesPushed;
  uint32_t status =
      chreDataFlowSourcePush(mDataFlowId, buffer.data(), buffer.size(),
                             allOrNothing, &numberOfBytesPushed);
  if (status == CHRE_STATUS_OK) {
    return numberOfBytesPushed;
  }
  return toPwStatus(status);
}

pw::Result<pw::ByteSpan> DataFlowSourceBase::reserveInternal(
    uint32_t size) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  void *data = nullptr;
  uint32_t reservedBytes = 0;
  uint32_t status =
      chreDataFlowSourceReserve(mDataFlowId, size, &data, &reservedBytes);
  if (status == CHRE_STATUS_OK) {
    return pw::ByteSpan(static_cast<std::byte *>(data), reservedBytes);
  }
  return toPwStatus(status);
}

pw::Status DataFlowSourceBase::commitInternal(uint32_t size) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t status = chreDataFlowSourceCommit(mDataFlowId, size);
  return toPwStatus(status);
}

pw::Result<uint32_t> DataFlowSourceBase::sizeInternal(
    bool includeReserved) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t sizeInBytes = 0;
  uint32_t status =
      chreDataFlowSourceGetSize(mDataFlowId, includeReserved, &sizeInBytes);
  if (status == CHRE_STATUS_OK) {
    return sizeInBytes;
  }
  return toPwStatus(status);
}

pw::Result<uint32_t> DataFlowSourceBase::capacityInternal() const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  uint32_t capacityInBytes = 0;
  uint32_t status =
      chreDataFlowSourceGetCapacity(mDataFlowId, &capacityInBytes);
  if (status == CHRE_STATUS_OK) {
    return capacityInBytes;
  }
  return toPwStatus(status);
}

pw::Result<uint32_t> DataFlowSourceBase::createAsyncInternal(
    uint32_t sinkDomains, uint64_t minAverageWriteIntervalNs,
    uint32_t maxAverageWriteBandwidthBytesPerSecond, uint32_t sinkPermissions,
    uint32_t elementSize, uint32_t alignment, uint32_t minElementCount,
    uint32_t maxElementCount, const char *name) {
  uint32_t dataFlowId;
  uint32_t status = chreDataFlowCreateAsync(
      sinkDomains, minAverageWriteIntervalNs,
      maxAverageWriteBandwidthBytesPerSecond, sinkPermissions, elementSize,
      alignment, minElementCount, maxElementCount, name, &dataFlowId);
  if (status == CHRE_STATUS_OK) {
    return dataFlowId;
  }
  return toPwStatus(status);
}

pw::Result<DataFlowSourceBase *> DataFlowSourceBase::lookup(uint32_t dataFlowId,
                                                            Type type) {
  if (!DataFlowManagerSingleton::isInitialized()) {
    return pw::Status::FailedPrecondition();
  }
  DataFlowSourceBase *base =
      DataFlowManagerSingleton::get()->findSource(dataFlowId);
  if (base == nullptr) {
    return pw::Status::NotFound();
  }
  if (base->type() != type) {
    return pw::Status::InvalidArgument();
  }
  return base;
}

pw::Status DataFlowSourceBase::truncateInternal(uint32_t size) const {
  if (mDataFlowId == CHRE_DATA_FLOW_ID_INVALID) {
    return pw::Status::NotFound();
  }
  return toPwStatus(
      chreDataFlowSourceTruncateCurVariableElement(mDataFlowId, size));
}

}  // namespace chre
