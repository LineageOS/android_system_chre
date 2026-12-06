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

#ifndef LOCATION_LBS_CONTEXTHUB_TEST_SUITE_CHRE_FAKE_API_CHRE_API_DATA_FLOW_FAKE_H_
#define LOCATION_LBS_CONTEXTHUB_TEST_SUITE_CHRE_FAKE_API_CHRE_API_DATA_FLOW_FAKE_H_

#include <cstddef>
#include <cstdint>

#include "chre_api/chre/data_flow.h"

namespace lbs::contexthub {

// This class can be used in conjunction with
// FakeChreApiProvider::SetChreApiFunctions to overwrite what the CHRE data flow
// API functions return in unit tests and when run on the CHRE simulator.
class ChreApiDataFlowFunctions {
 public:
  virtual ~ChreApiDataFlowFunctions() = default;

  // These APIs are defined at
  // chre_api/include/chre_api/chre/data_flow.h
  virtual uint32_t CreateAsync(uint32_t sinkDomains,
                               uint64_t minAverageWriteIntervalNs,
                               uint32_t maxAverageWriteBandwidthBytesPerSecond,
                               uint32_t sinkPermissions, uint32_t elementSize,
                               uint32_t alignment, uint32_t minElementCount,
                               uint32_t maxElementCount, const char *name,
                               uint32_t *dataFlowId);
  virtual uint32_t Destroy(uint32_t dataFlowId);
  virtual uint32_t SourceAddSinkAsync(
      uint64_t hubId, uint64_t endpointId, uint32_t dataFlowId,
      const struct chreDataFlowSinkPolicy *sinkPolicy);
  virtual uint32_t SourceAddSinkOverSessionAsync(
      uint64_t hubId, uint64_t endpointId, uint32_t dataFlowId,
      const struct chreDataFlowSinkPolicy *sinkPolicy, void *message,
      size_t messageSize, uint32_t messageType, uint16_t sessionId,
      uint32_t messagePermissions, chreMessageFreeFunction *freeCallback);
  virtual uint32_t SourceConfigureSink(
      uint64_t hubId, uint64_t endpointId, uint32_t dataFlowId,
      const struct chreDataFlowSinkPolicy *sinkPolicy);
  virtual uint32_t SourceReserve(uint32_t dataFlowId, uint32_t numBytes,
                                 void **data, uint32_t *reservedBytes);
  virtual uint32_t SourceCommit(uint32_t dataFlowId, uint32_t numBytes);
  virtual uint32_t SourcePush(uint32_t dataFlowId, const void *data,
                              uint32_t numBytes, bool allOrNothing,
                              uint32_t *numberOfBytesPushed);
  virtual uint32_t SourceTruncateCurVariableElement(uint32_t dataFlowId,
                                                    uint32_t size);
  virtual uint32_t SourceGetSize(uint32_t dataFlowId, bool includeReserved,
                                 uint32_t *size);
  virtual uint32_t SourceGetCapacity(uint32_t dataFlowId, uint32_t *capacity);
  virtual uint32_t SinkEnable(uint64_t hubId, uint32_t dataFlowId);
  virtual uint32_t SinkDisable(uint64_t hubId, uint32_t dataFlowId);
  virtual uint32_t SinkGetState(uint64_t hubId, uint32_t dataFlowId);
  virtual uint32_t SinkPeek(uint64_t hubId, uint32_t dataFlowId,
                            uint32_t numRequestedBytes, const void **data,
                            uint32_t *numBytes);
  virtual uint32_t SinkRelease(uint64_t hubId, uint32_t dataFlowId,
                               uint32_t numBytes);
  virtual uint32_t SinkPop(uint64_t hubId, uint32_t dataFlowId, void *data,
                           uint32_t *numBytes);
  virtual uint32_t SinkSeek(uint64_t hubId, uint32_t dataFlowId,
                            uint32_t offset);
  virtual uint32_t SinkGetOffset(uint64_t hubId, uint32_t dataFlowId,
                                 uint32_t *offset);
  virtual uint32_t SinkGetHeadVariableElementSize(uint64_t hubId,
                                                  uint32_t dataFlowId,
                                                  uint32_t *size);
};

}  // namespace lbs::contexthub

#endif  // LOCATION_LBS_CONTEXTHUB_TEST_SUITE_CHRE_FAKE_API_CHRE_API_DATA_FLOW_FAKE_H_
