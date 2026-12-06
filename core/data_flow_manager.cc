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

#include <cstddef>

#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED

#include "chre/core/chre_message_hub_manager.h"
#include "chre/core/data_flow_manager.h"
#include "chre/core/event_loop.h"
#include "chre/core/event_loop_manager.h"
#include "chre/core/nanoapp.h"
#include "chre/core/shared_data_region_manager.h"
#include "chre/platform/assert.h"
#include "chre/platform/context.h"
#include "chre/platform/fatal_error.h"
#include "chre/util/status.h"
#include "chre/util/system/debug_dump.h"
#include "chre/util/system/event_callbacks.h"
#include "chre/util/system/message_common.h"
#include "chre/util/system/message_router.h"
#include "chre/util/unique_ptr.h"
#include "data_flow/allocators/non_intrusive_pool.h"
#include "data_flow/data_flow_allocator.h"
#include "data_flow/queue.h"
#include "data_flow/untyped_queue.h"

#include <cinttypes>

namespace chre {

using ::android::contexthub::data_flow::AllocatorRegion;
using ::android::contexthub::data_flow::ConsumerPolicyBuilder;
using ::android::contexthub::data_flow::DataFlowAllocator;
using ::android::contexthub::data_flow::getSinkMetadataLayout;
using ::android::contexthub::data_flow::NotificationPolicy;
using ::android::contexthub::data_flow::OverwritePolicy;
using ::android::contexthub::data_flow::PoolRegion;
using ::android::contexthub::data_flow::Region;
using ::android::contexthub::data_flow::RemoteEndpointId;
using ::android::contexthub::data_flow::RemoteNotifyArgs;
using ::android::contexthub::data_flow::ScopedMemoryAccess;
using ::android::contexthub::data_flow::SinkMetadata;
using ::android::contexthub::data_flow::TypedInlineNonIntrusivePool;
using ::android::contexthub::data_flow::UntypedConsumer;
using ::android::contexthub::data_flow::UntypedProducer;
using ::android::contexthub::data_flow::VariableDataConsumer;
using ::android::contexthub::data_flow::VariableDataProducer;
using ::android::contexthub::data_flow::internal::BlockHeader;
using ::android::contexthub::data_flow::internal::ConsumerNode;
using ::android::contexthub::data_flow::internal::ConsumerPolicy;
using ::android::contexthub::data_flow::internal::ElementConfig;
using ::android::contexthub::data_flow::internal::fromOffset;
using ::android::contexthub::data_flow::internal::kOffsetInvalid;
using ::android::contexthub::data_flow::internal::ProducerDesc;
using ::android::contexthub::data_flow::internal::Queue;
using ::android::contexthub::data_flow::internal::ShadowBlockNode;
using ::android::contexthub::data_flow::internal::toOffset;
using ::android::contexthub::data_flow::internal::VariableDataBlockHeader;
using ::android::contexthub::data_flow::internal::VariableElementHeader;
using message::DataFlowAlert;
using message::DataFlowId;
using message::DataFlowSinkRegistration;
using message::DataFlowSinkUnregistration;
using message::DataFlowStopped;
using message::Endpoint;
using message::Message;
using message::MessageRouterSingleton;

namespace {

constexpr uint32_t kIndexInvalid = UINT32_MAX;

const char *logNotificationPolicy(NotificationPolicy policy) {
  switch (policy) {
    case NotificationPolicy::kNever:
      return "Never";
    case NotificationPolicy::kOpportunistic:
      return "Opportunistic";
    case NotificationPolicy::kHighWaterMark:
      return "HighWaterMark";
    case NotificationPolicy::kPeriodic:
      return "Periodic";
    case NotificationPolicy::kStreaming:
      return "Streaming";
    default:
      return "Unknown";
  }
}

const char *logOverwritePolicy(OverwritePolicy policy) {
  switch (policy) {
    case OverwritePolicy::kAllowed:
      return "Allowed";
    case OverwritePolicy::kDisallowed:
      return "Disallowed";
    default:
      return "Unknown";
  }
}

}  // namespace

void DataFlowManager::logDataFlowProperties(
    DebugDumpWrapper &debugDump, const NanoappDataFlow &dataFlow) const {
  debugDump.print(
      "Flow ID: %" PRIu32 ", Nanoapp Instance ID: %" PRIu16 ", Name: %s\n",
      dataFlow.properties.dataFlowId, dataFlow.nanoappInstanceId,
      dataFlow.properties.name != nullptr ? dataFlow.properties.name : "null");
  debugDump.print(
      "  Region ID: %" PRId32 ", Base: 0x%" PRIxPTR ", Size: %" PRIu32 "\n",
      dataFlow.regionId, dataFlow.region.base, dataFlow.region.size);
  debugDump.print(
      "  Properties: elementSize=%" PRIu32 ", alignment=%" PRIu32
      ", minElementCount=%" PRIu32 ", maxElementCount=%" PRIu32
      ", sinkPermissions=0x%" PRIx32 "\n",
      dataFlow.properties.elementSize, dataFlow.properties.alignment,
      dataFlow.properties.minElementCount, dataFlow.properties.maxElementCount,
      dataFlow.properties.sinkPermissions);
}

void DataFlowManager::logQueueMetadata(DebugDumpWrapper &debugDump,
                                       const Queue *queue,
                                       uint32_t queueOffset) const {
  if (queue == nullptr) return;
  debugDump.print("  Central Metadata (Queue) at offset 0x%" PRIx32 ":\n",
                  queueOffset);
  debugDump.print("    Version: %" PRIu8 ".%" PRIu8 "\n", queue->version.major,
                  queue->version.minor);
  debugDump.print("    Source ID: hub=0x%" PRIx64 ", endpoint=0x%" PRIx64 "\n",
                  static_cast<uint64_t>(queue->sourceId.hubId),
                  static_cast<uint64_t>(queue->sourceId.endpointId));
  if (queue->elementConfig.getTag() == ElementConfig::Tag::fixedSize) {
    const auto &fixedSize =
        queue->elementConfig.get<ElementConfig::Tag::fixedSize>();
    debugDump.print("    Element Config (Fixed): size=%" PRId32
                    ", alignment=%" PRId32 "\n",
                    fixedSize.elementSizeBytes,
                    static_cast<int32_t>(fixedSize.elementAlignmentBytes));
  } else if (queue->elementConfig.getTag() ==
             ElementConfig::Tag::variableSize) {
    const auto &varSize =
        queue->elementConfig.get<ElementConfig::Tag::variableSize>();
    debugDump.print("    Element Config (Variable): alignment=%" PRId32 "\n",
                    static_cast<int32_t>(varSize.elementAlignmentBytes));
  }
  debugDump.print("    Epoch: %" PRIu16 ", Block Count: %" PRIu16 "\n",
                  static_cast<uint16_t>(queue->blockListEpoch),
                  static_cast<uint16_t>(
                      static_cast<uint32_t>(queue->blockListEpoch) >> 16));
}

void DataFlowManager::logProducerDesc(DebugDumpWrapper &debugDump,
                                      const ProducerDesc *desc) const {
  if (desc == nullptr) return;
  debugDump.print("  Source Metadata (ProducerDesc):\n");
  debugDump.print("    Write Index: %" PRId32 ", Index Correction: %" PRId32
                  "\n",
                  desc->writeIndex, desc->indexCorrection);
  debugDump.print("    Tail Block Offset: 0x%" PRIx32 "\n",
                  static_cast<uint32_t>(desc->tailBlockOffsetBytes));
  debugDump.print(
      "    Pending Write: %" PRIu32 "\n",
      ::android::contexthub::data_flow::internal::getPendingWrite(*desc));
}

template <typename ProducerType>
void DataFlowManager::logBlockList(DebugDumpWrapper &debugDump,
                                   const Region &region,
                                   const ProducerType &prod) const {
  debugDump.print("  Block List:\n");
  uint32_t count = 0;
  prod.forEachBlock([&](const ShadowBlockNode &shadowBlock, uint32_t offset) {
    const BlockHeader *shmemBlock = shadowBlock.blockHeader;

    uint32_t shmemNextOffset = kOffsetInvalid;
    uint32_t shmemBaseIndex = kIndexInvalid;
    uint32_t shmemSkipIndex = kIndexInvalid;
    if (shmemBlock != nullptr) {
      shmemNextOffset = static_cast<uint32_t>(shmemBlock->nextBlockOffsetBytes);
      shmemBaseIndex = static_cast<uint32_t>(shmemBlock->baseIndex);
      shmemSkipIndex = static_cast<uint32_t>(shmemBlock->skipIndex);
    }

    uint32_t shadowNextOffset =
        shadowBlock.next != nullptr
            ? toOffset(region.base, shadowBlock.next->blockHeader)
            : kOffsetInvalid;

    debugDump.print("    Block %" PRIu32 ": offset=0x%" PRIx32 "\n", count,
                    offset);
    debugDump.print("      Shadow: baseIndex=%" PRIu32 ", skipIndex=%" PRIu32
                    ", nextOffset=0x%" PRIx32 "\n",
                    shadowBlock.baseIndex, shadowBlock.skipIndex,
                    shadowNextOffset);
    debugDump.print("      Shared: baseIndex=%" PRIu32 ", skipIndex=%" PRIu32
                    ", nextOffset=0x%" PRIx32 "\n",
                    shmemBaseIndex, shmemSkipIndex, shmemNextOffset);

    if (shmemNextOffset != shadowNextOffset) {
      debugDump.print("      [WARNING] Shared nextOffset (0x%" PRIx32
                      ") does not match shadow (0x%" PRIx32 ")\n",
                      shmemNextOffset, shadowNextOffset);
    }
    count++;
  });
  debugDump.print("    Total blocks: %" PRIu32 "\n", count);
}

template <typename ConsumerListType>
void DataFlowManager::logSinks(DebugDumpWrapper &debugDump,
                               const ConsumerListType &consumers) const {
  debugDump.print("  Registered Sinks:\n");
  uint32_t sinkCount = 0;
  for (const auto &node : consumers) {
    const auto &sink = static_cast<const ConsumerNode &>(node);
    debugDump.print("    Sink %" PRIu32 ": hub=0x%" PRIx64
                    ", endpoint=0x%" PRIx64 "\n",
                    sinkCount, static_cast<uint64_t>(sink.id.aidlId.hubId),
                    static_cast<uint64_t>(sink.id.aidlId.endpointId));
    debugDump.print("      Policy: notification=%s, overwrite=%s",
                    logNotificationPolicy(sink.policy.notification),
                    logOverwritePolicy(sink.policy.overwrite));
    if (sink.policy.notification == NotificationPolicy::kHighWaterMark ||
        sink.policy.notification == NotificationPolicy::kOpportunistic) {
      debugDump.print(", watermark=%" PRIu32 "\n", sink.policy.watermark);
    } else if (sink.policy.notification == NotificationPolicy::kPeriodic) {
      debugDump.print(", periodMs=%" PRIu32 "\n", sink.policy.periodMs);
    } else {
      debugDump.print("\n");
    }
    if (sink.desc != nullptr) {
      debugDump.print("      Shared Memory Metadata (ConsumerDesc):\n");
      debugDump.print("        Read Index: %" PRId32
                      ", Index Correction: %" PRId32 "\n",
                      sink.desc->readIndex, sink.desc->indexCorrection);
      debugDump.print("        Source Flags: 0x%" PRIx32
                      ", Sink Flags: 0x%" PRIx32 "\n",
                      static_cast<uint32_t>(sink.desc->sourceFlags),
                      static_cast<uint32_t>(sink.desc->sinkFlags));
    } else {
      debugDump.print("      Shared Memory Metadata: null\n");
    }
    sinkCount++;
  }
}

template <typename ProducerType>
void DataFlowManager::logProducerState(DebugDumpWrapper &debugDump,
                                       const NanoappDataFlow &dataFlow,
                                       const ProducerType &prod) const {
  ScopedMemoryAccess memAccess(dataFlow.memoryAccess);
  const Queue *queue = prod.getQueue();
  const ProducerDesc *desc = prod.getProducerDesc();

  if (queue == nullptr || desc == nullptr) {
    debugDump.print("  Producer: Null metadata (queue=%p, desc=%p)\n", queue,
                    desc);
    return;
  }

  logQueueMetadata(debugDump, queue, prod.getQueueOffset());
  logProducerDesc(debugDump, desc);
  logBlockList(debugDump, dataFlow.region, prod);
  logSinks(debugDump, prod.getConsumerList());
}

void DataFlowManager::init() {}

uint32_t DataFlowManager::createDataFlowAsync(
    Nanoapp *nanoapp, uint32_t sinkDomains, uint64_t minAverageWriteIntervalNs,
    uint32_t maxAverageWriteBandwidthBytesPerSecond, uint32_t sinkPermissions,
    uint32_t elementSize, uint32_t alignment, uint32_t minElementCount,
    uint32_t maxElementCount, const char *name, uint32_t *dataFlowId) {
  validateContext();
  if (name == nullptr || dataFlowId == nullptr || elementSize > UINT32_MAX ||
      alignment == 0 || (alignment & (alignment - 1)) != 0 ||
      minElementCount == 0 || minElementCount > maxElementCount ||
      (elementSize > 0 && maxElementCount > UINT32_MAX / elementSize)) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }
  *dataFlowId = CHRE_DATA_FLOW_ID_INVALID;

  pw::UniquePtr<NanoappDataFlow> dataFlow =
      mAllocator.MakeUnique<NanoappDataFlow>();
  if (dataFlow == nullptr) {
    LOG_OOM();
    return CHRE_STATUS_RESOURCE_EXHAUSTED;
  }

  if (!nanoapp->hasPermissions(sinkPermissions)) {
    LOGE("Nanoapp with instance ID 0x%" PRIx16
         " does not have permissions for data flow "
         "%s",
         nanoapp->getInstanceId(), name);
    return CHRE_STATUS_PERMISSION_DENIED;
  }

  for (const NanoappDataFlow &iterDataFlow : mDataFlows) {
    if (strncmp(iterDataFlow.properties.name, name,
                CHRE_DATA_FLOW_NAME_MAX_LEN) == 0) {
      return CHRE_STATUS_ALREADY_EXISTS;
    }
  }

  auto configResult = calculateBlockConfig(minElementCount, maxElementCount,
                                           elementSize, alignment);
  if (!configResult.ok()) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }
  BlockConfig config = *configResult;
  uint32_t sizeFactor =
      elementSize == CHRE_DATA_FLOW_ELEMENT_SIZE_VARIABLE ? 1 : elementSize;
  if (config.blockCapacity > UINT32_MAX / sizeFactor ||
      config.maxBlockCount > UINT32_MAX / (sizeFactor * config.blockCapacity)) {
    LOGE("Failed to create data flow %s for nanoapp instance ID 0x%" PRIx16
         " due to potential overflow",
         name, nanoapp->getInstanceId());
    return CHRE_STATUS_INTERNAL;
  }
  uint32_t minCapacity =
      config.blockCapacity * config.minBlockCount * sizeFactor;
  uint32_t regionSizeRequest = config.minRequiredBytes;
  pw::Result<uintptr_t> maybeCookie =
      EventLoopManagerSingleton::get()
          ->getSharedDataRegionManager()
          .allocateDataFlowRegionAsync(sinkDomains, regionSizeRequest,
                                       minAverageWriteIntervalNs,
                                       maxAverageWriteBandwidthBytesPerSecond);
  if (!maybeCookie.ok()) {
    return maybeCookie.status() == pw::Status::InvalidArgument()
               ? CHRE_STATUS_INVALID_ARGUMENT
               : CHRE_STATUS_RESOURCE_EXHAUSTED;
  }

  dataFlow->properties.name = name;
  dataFlow->properties.dataFlowId = mNextDataFlowId++;
  dataFlow->properties.sinkDomains = sinkDomains;
  dataFlow->properties.sinkPermissions = sinkPermissions;
  dataFlow->properties.minCapacity = minCapacity;
  dataFlow->properties.elementSize = elementSize;
  dataFlow->properties.alignment = alignment;
  dataFlow->properties.minElementCount = minElementCount;
  dataFlow->properties.maxElementCount = maxElementCount;
  dataFlow->properties.blockConfig = config;
  dataFlow->nanoappInstanceId = nanoapp->getInstanceId();
  dataFlow->regionId = kInvalidRegionId;
  dataFlow->cookie = maybeCookie.value();
  dataFlow->memoryAccess = nullptr;
  dataFlow->producer = std::monostate();
  *dataFlowId = dataFlow->properties.dataFlowId;
  mDataFlows.push_back(*dataFlow.Release());
  return CHRE_STATUS_OK;
}

uint32_t DataFlowManager::destroyDataFlow(Nanoapp *nanoapp,
                                          uint32_t dataFlowId) {
  validateContext();
  NanoappDataFlow *dataFlow = nullptr;
  uint32_t status =
      getNanoappDataFlow(dataFlowId, nanoapp->getInstanceId(), &dataFlow);
  if (status != CHRE_STATUS_OK) {
    return status;
  }

  destroyDataFlowInternal(dataFlow);
  return CHRE_STATUS_OK;
}

uint32_t DataFlowManager::sourceAddSinkAsync(
    Nanoapp *nanoapp, uint64_t hubId, uint64_t endpointId, uint32_t dataFlowId,
    const struct chreDataFlowSinkPolicy *sinkPolicy) {
  validateContext();
  return sourceAddSinkAsyncCommon(nanoapp, hubId, endpointId, dataFlowId,
                                  sinkPolicy, /* hasMessage= */ false,
                                  /* message= */ nullptr, /* messageSize= */ 0,
                                  /* messageType= */ 0, /* sessionId= */ 0,
                                  /* messagePermissions= */ 0,
                                  /* freeCallback= */ nullptr,
                                  /* asyncFreeScheduled= */ nullptr);
}

uint32_t DataFlowManager::sourceAddSinkOverSessionAsync(
    Nanoapp *nanoapp, uint64_t hubId, uint64_t endpointId, uint32_t dataFlowId,
    const struct chreDataFlowSinkPolicy *sinkPolicy, void *message,
    size_t messageSize, uint32_t messageType, uint16_t sessionId,
    uint32_t messagePermissions, chreMessageFreeFunction *freeCallback,
    bool &asyncFreeScheduled) {
  validateContext();
  return sourceAddSinkAsyncCommon(
      nanoapp, hubId, endpointId, dataFlowId, sinkPolicy,
      /* hasMessage= */ true, message, messageSize, messageType, sessionId,
      messagePermissions, freeCallback, &asyncFreeScheduled);
}

uint32_t DataFlowManager::sourceConfigureSink(
    Nanoapp *nanoapp, uint64_t hubId, uint64_t endpointId, uint32_t dataFlowId,
    const struct chreDataFlowSinkPolicy *sinkPolicy) {
  validateContext();
  NanoappDataFlow *foundDataFlow = nullptr;
  android::contexthub::data_flow::ConsumerPolicyBuilder policyBuilder;
  RemoteEndpointId remoteId{
      .aidlId = {.hubId = static_cast<int64_t>(hubId),
                 .endpointId = static_cast<int64_t>(endpointId)},
  };
  uint32_t status =
      validateAndGetSinkRequest(nanoapp, hubId, endpointId, dataFlowId,
                                sinkPolicy, &foundDataFlow, &policyBuilder);
  if (status != CHRE_STATUS_OK) {
    return status;
  }

  pw::Status updateStatus = std::visit(
      [&remoteId, &policyBuilder](auto &&producer) -> pw::Status {
        if constexpr (std::is_same_v<std::decay_t<decltype(producer)>,
                                     std::monostate>) {
          return pw::Status::FailedPrecondition();
        } else {
          return producer.getConsumerManager().updateConsumerPolicy(
              remoteId, policyBuilder);
        }
      },
      foundDataFlow->producer);

  if (updateStatus.IsNotFound()) {
    LOGE("Failed to find consumer to update for hub ID 0x%" PRIx64
         " and data flow ID %" PRIu32,
         hubId, dataFlowId);
    return CHRE_STATUS_NOT_FOUND;
  } else if (!updateStatus.ok()) {
    LOGE("Failed to update consumer policy for hub ID 0x%" PRIx64
         " and data flow ID %" PRIu32 ": %s",
         hubId, dataFlowId, updateStatus.str());
    return toChreStatus(updateStatus);
  }

  return CHRE_STATUS_OK;
}

uint32_t DataFlowManager::sourceReserve(Nanoapp *nanoapp, uint32_t dataFlowId,
                                        uint32_t numBytes, void **data,
                                        uint32_t *reservedBytes) {
  validateContext();
  if (data == nullptr || reservedBytes == nullptr) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }

  NanoappDataFlow *foundDataFlow = nullptr;
  uint32_t status =
      getNanoappDataFlow(dataFlowId, nanoapp->getInstanceId(), &foundDataFlow);
  if (status != CHRE_STATUS_OK) {
    return status;
  }

  pw::Result<pw::ByteSpan> reserveResult = std::visit(
      [numBytes](auto &&producer) -> pw::Result<pw::ByteSpan> {
        using T = std::decay_t<decltype(producer)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return pw::Status::FailedPrecondition();
        } else if constexpr (std::is_same_v<T, UntypedProducer>) {
          if (numBytes % producer.getElementSize() != 0) {
            return pw::Status::InvalidArgument();
          }
          return producer.reserve(numBytes / producer.getElementSize());
        } else {
          return producer.reserve(numBytes);
        }
      },
      foundDataFlow->producer);
  if (reserveResult.ok()) {
    *data = reserveResult.value().data();
    *reservedBytes = reserveResult.value().size();
    return CHRE_STATUS_OK;
  }

  *data = nullptr;
  *reservedBytes = 0;
  return toChreStatus(reserveResult.status());
}

uint32_t DataFlowManager::sourceCommit(Nanoapp *nanoapp, uint32_t dataFlowId,
                                       uint32_t numBytes) {
  validateContext();
  NanoappDataFlow *foundDataFlow = nullptr;
  uint32_t status =
      getNanoappDataFlow(dataFlowId, nanoapp->getInstanceId(), &foundDataFlow);
  if (status != CHRE_STATUS_OK) {
    return status;
  }

  pw::Status commitStatus = std::visit(
      [numBytes](auto &&producer) -> pw::Status {
        using T = std::decay_t<decltype(producer)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return pw::Status::FailedPrecondition();
        } else if constexpr (std::is_same_v<T, UntypedProducer>) {
          if (numBytes % producer.getElementSize() != 0) {
            return pw::Status::InvalidArgument();
          }
          return producer.commit(numBytes / producer.getElementSize());
        } else {
          if (numBytes > 0) {
            return producer.commit();
          }
          return pw::OkStatus();
        }
      },
      foundDataFlow->producer);

  if (commitStatus.IsOutOfRange()) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }
  return toChreStatus(commitStatus);
}

uint32_t DataFlowManager::variableSourceTruncate(Nanoapp *nanoapp,
                                                 uint32_t dataFlowId,
                                                 uint32_t size) {
  validateContext();
  NanoappDataFlow *foundDataFlow = nullptr;
  uint32_t status =
      getNanoappDataFlow(dataFlowId, nanoapp->getInstanceId(), &foundDataFlow);
  if (status != CHRE_STATUS_OK) {
    return status;
  }

  return toChreStatus(std::visit(
      [size](auto &&producer) -> pw::Status {
        using T = std::decay_t<decltype(producer)>;
        if constexpr (std::is_same_v<T, VariableDataProducer>) {
          return producer.truncate(size);
        } else {
          return pw::Status::FailedPrecondition();
        }
      },
      foundDataFlow->producer));
}

uint32_t DataFlowManager::sourcePush(Nanoapp *nanoapp, uint32_t dataFlowId,
                                     const void *data, uint32_t numBytes,
                                     bool allOrNothing,
                                     uint32_t *numberOfBytesPushed) {
  validateContext();
  if (data == nullptr || numberOfBytesPushed == nullptr || numBytes == 0) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }

  NanoappDataFlow *foundDataFlow = nullptr;
  uint32_t status =
      getNanoappDataFlow(dataFlowId, nanoapp->getInstanceId(), &foundDataFlow);
  if (status != CHRE_STATUS_OK) {
    return status;
  }

  pw::Result<size_t> pushResult = std::visit(
      [data, numBytes, allOrNothing](auto &&producer) -> pw::Result<size_t> {
        using T = std::decay_t<decltype(producer)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return pw::Status::FailedPrecondition();
        } else if constexpr (std::is_same_v<T, UntypedProducer>) {
          if (numBytes % producer.getElementSize() != 0) {
            return pw::Status::InvalidArgument();
          }
          auto res =
              producer.push(pw::span<const std::byte>(
                                static_cast<const std::byte *>(data), numBytes),
                            allOrNothing);
          if (res.ok()) {
            return res.value() * producer.getElementSize();
          }
          return res.status();
        } else {
          pw::Status producerStatus = producer.push(pw::span<const std::byte>(
              static_cast<const std::byte *>(data), numBytes));
          if (producerStatus.ok()) {
            return numBytes;
          }
          return producerStatus;
        }
      },
      foundDataFlow->producer);

  if (pushResult.ok()) {
    *numberOfBytesPushed = pushResult.value();
    return CHRE_STATUS_OK;
  }

  if (pushResult.status().IsUnavailable() ||
      pushResult.status().IsResourceExhausted()) {
    if (allOrNothing) {
      return CHRE_STATUS_RESOURCE_EXHAUSTED;
    } else {
      *numberOfBytesPushed = 0;
      return CHRE_STATUS_OK;
    }
  }

  return toChreStatus(pushResult.status());
}

uint32_t DataFlowManager::sourceGetSize(Nanoapp *nanoapp, uint32_t dataFlowId,
                                        bool includeReserved, uint32_t *size) {
  validateContext();
  if (size == nullptr) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }

  NanoappDataFlow *foundDataFlow = nullptr;
  uint32_t status =
      getNanoappDataFlow(dataFlowId, nanoapp->getInstanceId(), &foundDataFlow);
  if (status != CHRE_STATUS_OK) {
    return status;
  }

  pw::Result<size_t> result = std::visit(
      [includeReserved](auto &&producer) -> pw::Result<size_t> {
        using T = std::decay_t<decltype(producer)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return pw::Status::FailedPrecondition();
        } else if constexpr (std::is_same_v<T, UntypedProducer>) {
          return producer.size(includeReserved) * producer.getElementSize();
        } else {
          return producer.size(includeReserved);
        }
      },
      foundDataFlow->producer);

  if (!result.ok()) {
    return toChreStatus(result.status());
  }

  *size = result.value();
  return CHRE_STATUS_OK;
}

uint32_t DataFlowManager::sourceGetCapacity(Nanoapp *nanoapp,
                                            uint32_t dataFlowId,
                                            uint32_t *capacity) {
  validateContext();
  if (capacity == nullptr) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }

  NanoappDataFlow *foundDataFlow = nullptr;
  uint32_t status =
      getNanoappDataFlow(dataFlowId, nanoapp->getInstanceId(), &foundDataFlow);
  if (status != CHRE_STATUS_OK) {
    return status;
  }

  pw::Result<size_t> result = std::visit(
      [](auto &&producer) -> pw::Result<size_t> {
        using T = std::decay_t<decltype(producer)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return pw::Status::FailedPrecondition();
        } else if constexpr (std::is_same_v<T, UntypedProducer>) {
          return producer.capacity() * producer.getElementSize();
        } else {
          return producer.capacity();
        }
      },
      foundDataFlow->producer);

  if (!result.ok()) {
    return toChreStatus(result.status());
  }

  *capacity = result.value();
  return CHRE_STATUS_OK;
}

uint32_t DataFlowManager::sinkEnable(Nanoapp *nanoapp, uint64_t hubId,
                                     uint32_t dataFlowId) {
  validateContext();
  auto *sink = findNanoappSinkWithInstanceId(hubId, dataFlowId,
                                             nanoapp->getInstanceId());
  if (sink == nullptr) {
    return CHRE_STATUS_NOT_FOUND;
  } else if (sink->isActive) {
    return CHRE_STATUS_ALREADY_EXISTS;
  } else {
    pw::Result<
        std::variant<std::monostate, UntypedConsumer, VariableDataConsumer>>
        consumer = createConsumer(*sink, nanoapp);
    if (!consumer.ok() ||
        std::holds_alternative<std::monostate>(consumer.value())) {
      removeSink(*sink, nanoapp->getAppId());
      return toChreStatus(consumer.status());
    }

    sink->consumer = std::move(consumer.value());
    sink->isActive = true;
    return CHRE_STATUS_OK;
  }
}

uint32_t DataFlowManager::sinkDisable(Nanoapp *nanoapp, uint64_t hubId,
                                      uint32_t dataFlowId) {
  validateContext();
  auto *sink = findNanoappSinkWithInstanceId(hubId, dataFlowId,
                                             nanoapp->getInstanceId());
  if (sink == nullptr || !sink->isActive) {
    return CHRE_STATUS_NOT_FOUND;
  }
  removeSink(*sink, nanoapp->getAppId());
  return CHRE_STATUS_OK;
}

uint32_t DataFlowManager::sinkGetState(Nanoapp *nanoapp, uint64_t hubId,
                                       uint32_t dataFlowId) {
  validateContext();
  auto *sink = findNanoappSinkWithInstanceId(hubId, dataFlowId,
                                             nanoapp->getInstanceId());
  if (sink == nullptr || !sink->isActive) {
    return CHRE_STATUS_NOT_FOUND;
  }

  return toChreStatus(std::visit(
      [](auto &&consumer) -> pw::Status {
        using T = std::decay_t<decltype(consumer)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return pw::Status::FailedPrecondition();
        } else {
          return consumer.checkState();
        }
      },
      sink->consumer));
}

uint32_t DataFlowManager::sinkPeek(Nanoapp *nanoapp, uint64_t hubId,
                                   uint32_t dataFlowId,
                                   uint32_t numRequestedBytes,
                                   const void **data, uint32_t *numBytes) {
  validateContext();
  if (data == nullptr || numBytes == nullptr) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }
  auto *sink = findNanoappSinkWithInstanceId(hubId, dataFlowId,
                                             nanoapp->getInstanceId());
  if (sink == nullptr || !sink->isActive) {
    return CHRE_STATUS_NOT_FOUND;
  }

  pw::Result<pw::ConstByteSpan> result = std::visit(
      [numRequestedBytes](auto &&consumer) -> pw::Result<pw::ConstByteSpan> {
        using T = std::decay_t<decltype(consumer)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return pw::Status::FailedPrecondition();
        } else if constexpr (std::is_same_v<T, UntypedConsumer>) {
          if (numRequestedBytes % consumer.getElementSize() != 0) {
            return pw::Status::InvalidArgument();
          }
          return consumer.peek(numRequestedBytes / consumer.getElementSize());
        } else {
          return consumer.peek();
        }
      },
      sink->consumer);

  if (result.ok()) {
    *data = result.value().data();
    *numBytes =
        std::min(result.value().size(), static_cast<size_t>(numRequestedBytes));
  }
  return toChreStatus(result.status());
}

uint32_t DataFlowManager::sinkRelease(Nanoapp *nanoapp, uint64_t hubId,
                                      uint32_t dataFlowId, uint32_t numBytes) {
  validateContext();
  auto *sink = findNanoappSinkWithInstanceId(hubId, dataFlowId,
                                             nanoapp->getInstanceId());
  if (sink == nullptr || !sink->isActive) {
    return CHRE_STATUS_NOT_FOUND;
  }

  return toChreStatus(std::visit(
      [numBytes](auto &&consumer) -> pw::Status {
        using T = std::decay_t<decltype(consumer)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return pw::Status::FailedPrecondition();
        } else if constexpr (std::is_same_v<T, UntypedConsumer>) {
          if (numBytes % consumer.getElementSize() != 0) {
            return pw::Status::InvalidArgument();
          }
          return consumer.release(numBytes / consumer.getElementSize());
        } else {
          return consumer.release();
        }
      },
      sink->consumer));
}

uint32_t DataFlowManager::sinkPop(Nanoapp *nanoapp, uint64_t hubId,
                                  uint32_t dataFlowId, void *data,
                                  uint32_t *numBytes) {
  validateContext();
  if (data == nullptr || numBytes == nullptr) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }

  auto *sink = findNanoappSinkWithInstanceId(hubId, dataFlowId,
                                             nanoapp->getInstanceId());
  if (sink == nullptr || !sink->isActive) {
    return CHRE_STATUS_NOT_FOUND;
  }

  pw::Status popStatus = std::visit(
      [data, numBytes](auto &&consumer) -> pw::Status {
        using T = std::decay_t<decltype(consumer)>;
        if constexpr (std::is_same_v<T, UntypedConsumer>) {
          return consumer.pop(
              pw::ByteSpan(static_cast<std::byte *>(data), *numBytes));
        } else if constexpr (std::is_same_v<T, VariableDataConsumer>) {
          pw::ByteSpan buffer(static_cast<std::byte *>(data), *numBytes);
          pw::Status status = consumer.pop(buffer);
          if (status.ok()) {
            *numBytes = static_cast<uint32_t>(buffer.size());
          }
          return status;
        } else {
          return pw::Status::FailedPrecondition();
        }
      },
      sink->consumer);

  return toChreStatus(popStatus);
}

uint32_t DataFlowManager::sinkSeek(Nanoapp *nanoapp, uint64_t hubId,
                                   uint32_t dataFlowId, uint32_t offset) {
  validateContext();
  auto *sink = findNanoappSinkWithInstanceId(hubId, dataFlowId,
                                             nanoapp->getInstanceId());
  if (sink == nullptr || !sink->isActive) {
    return CHRE_STATUS_NOT_FOUND;
  }

  return toChreStatus(std::visit(
      [offset](auto &&consumer) -> pw::Status {
        using T = std::decay_t<decltype(consumer)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return pw::Status::FailedPrecondition();
        } else if constexpr (std::is_same_v<T, UntypedConsumer>) {
          if (offset % consumer.getElementSize() != 0) {
            return pw::Status::InvalidArgument();
          }
          return consumer.resync(offset / consumer.getElementSize());
        } else {
          return consumer.resync(offset);
        }
      },
      sink->consumer));
}

uint32_t DataFlowManager::sinkGetOffset(Nanoapp *nanoapp, uint64_t hubId,
                                        uint32_t dataFlowId, uint32_t *offset) {
  validateContext();
  if (offset == nullptr) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }
  auto *sink = findNanoappSinkWithInstanceId(hubId, dataFlowId,
                                             nanoapp->getInstanceId());
  if (sink == nullptr || !sink->isActive) {
    return CHRE_STATUS_NOT_FOUND;
  }

  pw::Result<size_t> result = std::visit(
      [](auto &&consumer) -> pw::Result<size_t> {
        using T = std::decay_t<decltype(consumer)>;
        if constexpr (std::is_same_v<T, std::monostate>) {
          return pw::Status::FailedPrecondition();
        } else {
          return consumer.size();
        }
      },
      sink->consumer);

  if (result.ok()) {
    *offset = result.value() * (sink->elementSize == 0 ? 1 : sink->elementSize);
  }
  return toChreStatus(result.status());
}

uint32_t DataFlowManager::variableSinkGetHeadVariableElementSize(
    Nanoapp *nanoapp, uint64_t hubId, uint32_t dataFlowId, uint32_t *size) {
  validateContext();
  if (size == nullptr) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }

  auto *sink = findNanoappSinkWithInstanceId(hubId, dataFlowId,
                                             nanoapp->getInstanceId());
  if (sink == nullptr || !sink->isActive) {
    return CHRE_STATUS_NOT_FOUND;
  }

  pw::Result<size_t> result = std::visit(
      [](auto &&consumer) -> pw::Result<size_t> {
        using T = std::decay_t<decltype(consumer)>;
        if constexpr (std::is_same_v<T, VariableDataConsumer>) {
          return consumer.getHeadSize();
        } else {
          return pw::Status::FailedPrecondition();
        }
      },
      sink->consumer);

  if (result.ok()) {
    *size = static_cast<uint32_t>(result.value());
  }
  return toChreStatus(result.status());
}

void DataFlowManager::handleAllocateDataFlowRegionAsyncResult(
    uintptr_t cookie, pw::Status status, int32_t regionId,
    const android::contexthub::data_flow::Region &region,
    android::contexthub::data_flow::MemoryAccess *memoryAccess) {
  validateContext();
  NanoappDataFlow *foundDataFlow = nullptr;
  for (NanoappDataFlow &dataFlow : mDataFlows) {
    if (dataFlow.cookie.has_value() && *dataFlow.cookie == cookie) {
      if (status.ok()) {
        foundDataFlow = &dataFlow;
        break;
      }
    }
  }
  if (foundDataFlow == nullptr) {
    if (!handleAllocateSinkMetadataRegionAsyncResult(cookie, status, regionId,
                                                     region, memoryAccess)) {
      LOGE("Received async allocation result with cookie: %" PRIuPTR
           " and status: %s",
           cookie, status.str());
    }
    return;
  }

  if (status.ok()) {
    foundDataFlow->regionId = regionId;
    foundDataFlow->cookie = std::nullopt;
    foundDataFlow->region = region;
    foundDataFlow->memoryAccess = memoryAccess;

    LOGI(
        "DataFlowManager: Getting or creating allocator for data flow regionId "
        "%" PRId32 " at base %p",
        regionId, reinterpret_cast<void *>(region.base));
    auto *allocator = createAllocator(regionId, region, memoryAccess);
    if (allocator == nullptr) {
      LOGE("Failed to get or create allocator for data flow regionId %" PRId32,
           regionId);
      LOG_OOM();
      status = pw::Status::ResourceExhausted();
    }
    foundDataFlow->allocator = allocator;
    foundDataFlow->memoryAccess = memoryAccess;
    if (status.ok()) {
      status = createProducer(*foundDataFlow);
    }
  }

  auto event = MakeUnique<chreDataFlowCreatedInfo>();
  event->status = toChreStatus(status);
  event->dataFlowId = foundDataFlow->properties.dataFlowId;
  event->minCapacity = foundDataFlow->properties.minCapacity;
  event->sinkDomains = foundDataFlow->properties.sinkDomains;
  event->permissions = foundDataFlow->properties.sinkPermissions;
  EventLoopManagerSingleton::get()->postEventOrDie(
      CHRE_EVENT_DATA_FLOW_CREATED, event.release(), freeEventDataCallback,
      foundDataFlow->nanoappInstanceId);

  if (!status.ok()) {
    deleteItemFromList(mDataFlows, *foundDataFlow);
  }
}

void DataFlowManager::handleAllocatedRegionInvalidated(int32_t regionId) {
  LOGW("A shared data region has been invalidated with region ID: %" PRId32,
       regionId);
  for (auto iter = mDataFlows.begin(); iter != mDataFlows.end();) {
    NanoappDataFlow &dataFlow = *iter;
    if (dataFlow.regionId == regionId) {
      uint16_t nanoappInstanceId = dataFlow.nanoappInstanceId;
      uint32_t dataFlowId = dataFlow.properties.dataFlowId;

      ++iter;
      destroyDataFlowInternal(&dataFlow, /* regionInvalidated= */ true);

      auto event = MakeUnique<chreDataFlowInvalidated>();
      if (event.isNull()) {
        FATAL_ERROR_OOM();
      }
      event->dataFlowId = dataFlowId;
      EventLoopManagerSingleton::get()->postEventOrDie(
          CHRE_EVENT_DATA_FLOW_INVALIDATED, event.release(),
          freeEventDataCallback, nanoappInstanceId);
    } else {
      for (size_t i = 0; i < dataFlow.sinkIdsWithMetadataRegions.size();) {
        const Endpoint &sinkId = dataFlow.sinkIdsWithMetadataRegions[i];
        SinkMetadataRegion *sinkRegion = findSinkMetadataRegion(sinkId);
        CHRE_ASSERT(sinkRegion != nullptr);
        if (sinkRegion->regionId == regionId) {
          destroySink(&dataFlow, sinkId, /* regionInvalidated= */ true);
          dataFlow.sinkIdsWithMetadataRegions.erase(i);
          break;  // Only one matching sink in the list
        } else {
          ++i;
        }
      }
      ++iter;
    }
  }
}

void DataFlowManager::onRegisterDataFlowSink(
    DataFlowSinkRegistration &&registration) {
  validateContext();
  EventLoop *eventLoop = nullptr;
  Nanoapp *nanoapp = getNanoapp(registration.sinkId.messageHubId,
                                registration.sinkId.endpointId, &eventLoop);
  if (nanoapp == nullptr) {
    EventLoopManagerSingleton::get()
        ->getChreMessageHubManager()
        .getMessageHub()
        .reportDataFlowSinkUnregistered({.dataFlowId = registration.dataFlowId,
                                         .endpoint = registration.sinkId});
    LOGE("Received sink registration for unknown nanoapp 0x%" PRIx64
         ": 0x%" PRIx64,
         registration.sinkId.messageHubId, registration.sinkId.endpointId);
    return;
  }

  pw::UniquePtr<NanoappDataFlowSink> sink =
      mAllocator.MakeUnique<NanoappDataFlowSink>();
  if (sink == nullptr) {
    EventLoopManagerSingleton::get()
        ->getChreMessageHubManager()
        .getMessageHub()
        .reportDataFlowSinkUnregistered({.dataFlowId = registration.dataFlowId,
                                         .endpoint = registration.sinkId});
    LOG_OOM();
    return;
  }

  UniquePtr<NanoappSinkRegistrationWithMessage> registrationWithMessage =
      nullptr;
  UniquePtr<chreDataFlowSinkInfo> registrationInfo = nullptr;
  if (registration.sessionMessage.has_value()) {
    registrationWithMessage = MakeUnique<NanoappSinkRegistrationWithMessage>();
    if (registrationWithMessage == nullptr) {
      EventLoopManagerSingleton::get()
          ->getChreMessageHubManager()
          .getMessageHub()
          .reportDataFlowSinkUnregistered(
              {.dataFlowId = registration.dataFlowId,
               .endpoint = registration.sinkId});
      LOG_OOM();
      return;
    }
  } else {
    registrationInfo = MakeUnique<chreDataFlowSinkInfo>();
    if (registrationInfo == nullptr) {
      EventLoopManagerSingleton::get()
          ->getChreMessageHubManager()
          .getMessageHub()
          .reportDataFlowSinkUnregistered(
              {.dataFlowId = registration.dataFlowId,
               .endpoint = registration.sinkId});
      LOG_OOM();
      return;
    }
  }

  SharedDataRegionManager::RegionGuard primaryRegionGuard(
      registration.primaryRegionId);
  if (!primaryRegionGuard.isValid()) {
    EventLoopManagerSingleton::get()
        ->getChreMessageHubManager()
        .getMessageHub()
        .reportDataFlowSinkUnregistered({.dataFlowId = registration.dataFlowId,
                                         .endpoint = registration.sinkId});
    LOGE(
        "Failed to get primary region for sink registration with region ID: "
        "%" PRId32,
        registration.primaryRegionId);
    return;
  }

  SharedDataRegionManager::RegionGuard sinkMetadataRegionGuard;
  if (registration.sinkMetadataRegionId != kInvalidRegionId &&
      registration.sinkMetadataRegionId != registration.primaryRegionId) {
    sinkMetadataRegionGuard =
        SharedDataRegionManager::RegionGuard(registration.sinkMetadataRegionId);
    if (!sinkMetadataRegionGuard.isValid()) {
      EventLoopManagerSingleton::get()
          ->getChreMessageHubManager()
          .getMessageHub()
          .reportDataFlowSinkUnregistered(
              {.dataFlowId = registration.dataFlowId,
               .endpoint = registration.sinkId});
      LOGE(
          "Failed to get sink metadata region for sink registration with "
          "region "
          "ID: %" PRId32,
          registration.sinkMetadataRegionId);
      return;
    }
  }
  auto queueInfo = android::contexthub::data_flow::getQueueInfo(
      primaryRegionGuard.getRegion(), registration.metadataOffset,
      primaryRegionGuard.getMemoryAccess());
  if (!queueInfo.ok()) {
    EventLoopManagerSingleton::get()
        ->getChreMessageHubManager()
        .getMessageHub()
        .reportDataFlowSinkUnregistered({.dataFlowId = registration.dataFlowId,
                                         .endpoint = registration.sinkId});
    LOGE("Failed to get queue info for hub ID 0x%" PRIx64
         " and data flow ID: %" PRIu32 ": %s",
         registration.dataFlowId.hubId, registration.dataFlowId.id,
         queueInfo.status().str());
    return;
  }

  uint16_t instanceId = nanoapp->getInstanceId();
  sink->sourceHubId = registration.sourceId.messageHubId;
  sink->sourceEndpointId = registration.sourceId.endpointId;
  sink->dataFlowId = registration.dataFlowId.id;
  sink->metadataOffset = registration.metadataOffset;
  sink->sinkMetadataOffset = registration.sinkMetadataOffset;
  sink->elementSize = queueInfo->elementSize;
  sink->alignment = queueInfo->alignment;
  sink->nanoappInstanceId = instanceId;
  sink->isActive = false;
  sink->primaryRegionGuard = std::move(primaryRegionGuard);
  sink->sinkMetadataRegionGuard = std::move(sinkMetadataRegionGuard);
  sink->consumer = std::monostate{};

  // Populate the registration event data.
  if (registration.sessionMessage.has_value()) {
    registrationWithMessage->info.hubId = sink->sourceHubId;
    registrationWithMessage->info.endpointId = sink->sourceEndpointId;
    registrationWithMessage->info.dataFlowId = sink->dataFlowId;
    registrationWithMessage->info.elementSize = sink->elementSize;
    registrationWithMessage->info.alignment = sink->alignment;
    registrationWithMessage->info.messageFromEndpointData =
        &registrationWithMessage->sessionMessage;
    registrationWithMessage->sessionMessage.messageType =
        registration.sessionMessage->messageType;
    registrationWithMessage->sessionMessage.messagePermissions =
        registration.sessionMessage->messagePermissions;
    registrationWithMessage->sessionMessage.message =
        registration.sessionMessage->data.get();
    registrationWithMessage->sessionMessage.messageSize =
        registration.sessionMessage->data.size();
    registrationWithMessage->sessionMessage.sessionId =
        registration.sessionMessage->sessionId;
    registrationWithMessage->messageData =
        std::move(registration.sessionMessage->data);
    registrationWithMessage->nanoappInstanceId = instanceId;
  } else {
    registrationInfo->hubId = sink->sourceHubId;
    registrationInfo->endpointId = sink->sourceEndpointId;
    registrationInfo->dataFlowId = sink->dataFlowId;
    registrationInfo->elementSize = sink->elementSize;
    registrationInfo->alignment = sink->alignment;
    registrationInfo->messageFromEndpointData = nullptr;
  }

  mSinks.push_back(*sink.Release());

  // Send the registration event to the nanoapp.
  if (registration.sessionMessage.has_value()) {
    EventLoopManagerSingleton::get()->deferCallback(
        SystemCallbackType::DataFlowSinkRegisteredWithMessageEvent,
        std::move(registrationWithMessage),
        [](SystemCallbackType /* type */,
           UniquePtr<NanoappSinkRegistrationWithMessage> &&data) {
          EventLoop *eventLoop = getCurrentEventLoop();
          CHRE_ASSERT(eventLoop != nullptr);
          eventLoop->distributeEventSync(CHRE_EVENT_DATA_FLOW_SINK_CREATED,
                                         &data->info, data->nanoappInstanceId);
          // The destructor of NanoappSinkRegistrationWithMessage will be
          // called, which will release the message data.
        },
        eventLoop);
  } else {
    EventLoopManagerSingleton::get()->postEventOrDie(
        CHRE_EVENT_DATA_FLOW_SINK_CREATED, registrationInfo.release(),
        freeEventDataCallback, instanceId);
  }
}

void DataFlowManager::onDataFlowSinkUnregistered(
    const DataFlowSinkUnregistration &unregistration) {
  validateContext();
  auto *nanoappDataFlow = findNanoappDataFlow(unregistration.dataFlowId);
  if (!nanoappDataFlow) {
    LOGW("Received data flow sink unregistration for unknown hub ID 0x%" PRIx64
         " and data flow ID: %" PRIu32,
         unregistration.dataFlowId.hubId, unregistration.dataFlowId.id);
    return;
  }

  destroySink(nanoappDataFlow, unregistration.endpoint);
}

void DataFlowManager::onDataFlowStopped(const DataFlowId &dataFlowId) {
  validateContext();
  for (auto iter = mSinks.begin(); iter != mSinks.end();) {
    NanoappDataFlowSink &sink = *iter;
    if (sink.sourceHubId == dataFlowId.hubId &&
        sink.dataFlowId == dataFlowId.id) {
      auto event = MakeUnique<chreDataFlowStoppedInfo>();
      if (event == nullptr) {
        FATAL_ERROR_OOM();
        ++iter;
        continue;
      }

      event->hubId = sink.sourceHubId;
      event->dataFlowId = sink.dataFlowId;
      EventLoopManagerSingleton::get()->postEventOrDie(
          CHRE_EVENT_DATA_FLOW_STOPPED, event.release(), freeEventDataCallback,
          sink.nanoappInstanceId);

      auto nextIter = iter;
      ++nextIter;

      // Disable the consumer before destroying the sink. Since the producer
      // has stopped, the shared memory may no longer be valid, and disabling
      // the consumer prevents it from accessing the memory during destruction.
      std::visit(
          [](auto &&consumer) {
            if constexpr (!std::is_same_v<std::decay_t<decltype(consumer)>,
                                          std::monostate>) {
              consumer.disable();
            }
          },
          sink.consumer);

      deleteItemFromList(mSinks, sink);

      iter = nextIter;
    } else {
      ++iter;
    }
  }
}

void DataFlowManager::onDataFlowAlert(
    const DataFlowId &dataFlowId,
    const DynamicVector<Endpoint> &receiverEndpoints) {
  validateContext();
  for (const Endpoint &endpoint : receiverEndpoints) {
    uint16_t instanceId;
    if (auto *source = findNanoappDataFlow(dataFlowId); source) {
      instanceId = source->nanoappInstanceId;
    } else if (auto *sink = findNanoappSink(dataFlowId.hubId, dataFlowId.id);
               sink) {
      instanceId = sink->nanoappInstanceId;
    } else {
      LOGW("Received data flow alert for unknown source or sink: 0x%" PRIx64
           " : 0x%" PRIx64 " : on hub ID 0x%" PRIx64
           " and data flow ID: %" PRIu32,
           endpoint.messageHubId, endpoint.endpointId, dataFlowId.hubId,
           dataFlowId.id);
      continue;
    }

    auto event = MakeUnique<chreDataFlowNewDataAlert>();
    if (event == nullptr) {
      FATAL_ERROR_OOM();
      continue;
    }
    event->hubId = dataFlowId.hubId;
    event->dataFlowId = dataFlowId.id;

    EventLoopManagerSingleton::get()->postEventOrDie(
        CHRE_EVENT_DATA_FLOW_ALERT, event.release(), freeEventDataCallback,
        instanceId);
  }
}

void DataFlowManager::onNanoappUnload(uint16_t instanceId, uint64_t appId) {
  validateContext();
  for (auto iter = mDataFlows.begin(); iter != mDataFlows.end();) {
    if (iter->nanoappInstanceId == instanceId) {
      NanoappDataFlow &dataFlow = *iter;
      ++iter;
      destroyDataFlowInternal(&dataFlow);
    } else {
      ++iter;
    }
  }

  for (auto iter = mSinks.begin(); iter != mSinks.end();) {
    if (iter->nanoappInstanceId == instanceId) {
      NanoappDataFlowSink &sink = *iter;
      ++iter;
      removeSink(sink, appId);
    } else {
      ++iter;
    }
  }

  for (auto iter = mPendingSinkRegionAllocations.begin();
       iter != mPendingSinkRegionAllocations.end();) {
    PendingSinkRegionAllocation &alloc = *iter;
    ++iter;
    if (alloc.sourceNanoappInstanceId == instanceId) {
      deleteItemFromList(mPendingSinkRegionAllocations, alloc);
    } else {
      for (size_t j = 0; j < alloc.registrations.size();) {
        if (alloc.registrations[j].registration.sinkId.messageHubId ==
                ChreMessageHubManager::kChreMessageHubId &&
            alloc.registrations[j].registration.sinkId.endpointId == appId) {
          alloc.registrations.erase(j);
        } else {
          ++j;
        }
      }

      if (alloc.registrations.empty()) {
        deleteItemFromList(mPendingSinkRegionAllocations, alloc);
      }
    }
  }
}

uint32_t DataFlowManager::buildConsumerPolicy(
    const struct chreDataFlowSinkPolicy *sinkPolicy,
    ConsumerPolicyBuilder *policyBuilderOut) {
  switch (sinkPolicy->newDataAlertPolicy) {
    case CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_NEVER:
      policyBuilderOut->setNeverNotify();
      break;
    case CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_OPPORTUNISTIC:
      policyBuilderOut->setOpportunistic(
          sinkPolicy->newDataAlertPolicyData.lowWatermark);
      break;
    case CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_HIGH_WATER_MARK:
      policyBuilderOut->setHighWaterMark(
          sinkPolicy->newDataAlertPolicyData.highWatermark);
      break;
    case CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_PERIODIC:
      policyBuilderOut->setPeriodic(
          sinkPolicy->newDataAlertPolicyData.periodMs);
      break;
    case CHRE_DATA_FLOW_SINK_NEW_DATA_ALERT_POLICY_STREAMING:
      policyBuilderOut->setStreaming();
      break;
    default:
      LOGE("Invalid new data alert policy: %" PRIu32,
           static_cast<uint32_t>(sinkPolicy->newDataAlertPolicy));
      return CHRE_STATUS_INVALID_ARGUMENT;
  }

  if (sinkPolicy->overwritePolicy ==
      CHRE_DATA_FLOW_SINK_OVERWRITE_POLICY_ALLOWED) {
    policyBuilderOut->setOverwritable();
  } else {
    policyBuilderOut->setNonOverwritable();
  }
  return CHRE_STATUS_OK;
}

pw::Result<DataFlowManager::BlockConfig> DataFlowManager::calculateBlockConfig(
    uint32_t minElementCount, uint32_t maxElementCount, size_t elementSize,
    size_t alignment) {
  size_t calcElementSize;
  ::pw::allocator::Layout blockHeaderLayout;

  if (elementSize == CHRE_DATA_FLOW_ELEMENT_SIZE_VARIABLE) {
    calcElementSize = 1;
    blockHeaderLayout = ::pw::allocator::Layout::Of<VariableDataBlockHeader>();
  } else {
    calcElementSize = elementSize;
    blockHeaderLayout = ::pw::allocator::Layout::Of<BlockHeader>();
  }

  auto configResult = DataFlowAllocator::calculateConfig(
      calcElementSize, alignment, minElementCount, maxElementCount,
      blockHeaderLayout);

  if (!configResult.ok()) {
    LOGE("Cost model planning failed: %s", configResult.status().str());
    return configResult.status();
  }

  const auto &config = *configResult;
  return BlockConfig{config.blockCapacity, config.minBlockCount,
                     config.maxBlockCount, config.minRequiredBytes};
}

Nanoapp *DataFlowManager::getNanoapp(uint64_t hubId, uint64_t endpointId,
                                     EventLoop **eventLoopOut) {
  if (hubId != ChreMessageHubManager::kChreMessageHubId) {
    return nullptr;
  }

  EventLoop *eventLoop =
      EventLoopManagerSingleton::get()->getEventLoopByAppId(endpointId);
  if (eventLoopOut != nullptr) {
    *eventLoopOut = eventLoop;
  }
  if (eventLoop == nullptr) {
    return nullptr;
  }

  return eventLoop->findNanoappByAppId(endpointId);
}

void DataFlowManager::sendDataFlowAlertToRemoteSource(
    uint32_t dataFlowId, uint64_t sourceHubId, uint64_t sourceEndpointId,
    bool waking) {
  Endpoint receiverEndpoint(sourceHubId, sourceEndpointId);
  DataFlowAlert alert = {
      .dataFlowId =
          {
              .hubId = sourceHubId,
              .id = dataFlowId,
          },
      .receiverEndpoints = pw::span<Endpoint>(&receiverEndpoint, 1),
      .waking = waking,
  };
  EventLoopManagerSingleton::get()
      ->getChreMessageHubManager()
      .getMessageHub()
      .reportDataFlowAlert(alert);
}

void DataFlowManager::sendDataFlowAlertToRemoteSink(uint32_t dataFlowId,
                                                    uint64_t sinkHubId,
                                                    uint64_t sinkEndpointId,
                                                    bool waking) {
  Endpoint receiverEndpoint(sinkHubId, sinkEndpointId);
  DataFlowAlert alert = {
      .dataFlowId =
          {
              .hubId = ChreMessageHubManager::kChreMessageHubId,
              .id = dataFlowId,
          },
      .receiverEndpoints = pw::span<Endpoint>(&receiverEndpoint, 1),
      .waking = waking,
  };
  EventLoopManagerSingleton::get()
      ->getChreMessageHubManager()
      .getMessageHub()
      .reportDataFlowAlert(alert);
}

void DataFlowManager::validateContext() const {
  CHRE_ASSERT_LOG(
      inEventLoopThread(),
      "Public DataFlowManager API must be called from inside an event "
      "loop thread");
}

pw::Status DataFlowManager::createProducer(NanoappDataFlow &dataFlow) {
  EventLoop *eventLoop =
      EventLoopManagerSingleton::get()->getEventLoopByInstanceId(
          dataFlow.nanoappInstanceId);
  if (eventLoop == nullptr) {
    LOGE("Event loop not found for data flow");
    return pw::Status::NotFound();
  }

  Nanoapp *nanoapp =
      eventLoop->findNanoappByInstanceId(dataFlow.nanoappInstanceId);
  if (nanoapp == nullptr) {
    LOGE("Nanoapp not found for data flow");
    return pw::Status::NotFound();
  }

  uint32_t dataFlowId = dataFlow.properties.dataFlowId;
  RemoteNotifyArgs notifyArgs = {
      .fn =
          [dataFlowId](const RemoteEndpointId &id, bool waking) {
            EventLoopManagerSingleton::get()
                ->getDataFlowManager()
                .sendDataFlowAlertToRemoteSink(
                    dataFlowId, static_cast<uint64_t>(id.aidlId.hubId),
                    static_cast<uint64_t>(id.aidlId.endpointId), waking);
          },
      .id =
          {
              .aidlId = {.hubId = static_cast<int64_t>(
                             ChreMessageHubManager::kChreMessageHubId),
                         .endpointId =
                             static_cast<int64_t>(nanoapp->getAppId())},
          },
  };

  android::contexthub::data_flow::AllocatorRegion allocatorRegion;
  allocatorRegion.base = dataFlow.region.base;
  allocatorRegion.size = dataFlow.region.size;
  allocatorRegion.allocator = dataFlow.allocator;

  if (dataFlow.properties.elementSize == 0) {
    pw::Result<VariableDataProducer> producer =
        VariableDataProducer::createRemote(
            allocatorRegion, dataFlow.properties.blockConfig.blockCapacity,
            dataFlow.properties.blockConfig.maxBlockCount,
            dataFlow.properties.blockConfig.minBlockCount, mDataNotifier,
            std::move(notifyArgs), dataFlow.memoryAccess, &mAllocator);
    if (!producer.ok()) {
      LOGE("Failed to create variable producer: %s", producer.status().str());
      return producer.status();
    }
    dataFlow.producer = std::move(*producer);
  } else {
    pw::Result<UntypedProducer> producer = UntypedProducer::createRemote(
        allocatorRegion, dataFlow.properties.blockConfig.blockCapacity,
        dataFlow.properties.elementSize, dataFlow.properties.alignment,
        dataFlow.properties.blockConfig.maxBlockCount,
        dataFlow.properties.blockConfig.minBlockCount, mDataNotifier,
        std::move(notifyArgs), dataFlow.memoryAccess, &mAllocator);
    if (!producer.ok()) {
      LOGE("Failed to create untyped producer: %s", producer.status().str());
      return producer.status();
    }
    dataFlow.producer = std::move(*producer);
  }

  return pw::OkStatus();
}

pw::Result<std::variant<std::monostate, UntypedConsumer, VariableDataConsumer>>
DataFlowManager::createConsumer(NanoappDataFlowSink &sink,
                                const Nanoapp *nanoapp) {
  std::variant<std::monostate, UntypedConsumer, VariableDataConsumer> consumer =
      std::monostate{};
  uint32_t dataFlowId = sink.dataFlowId;
  RemoteNotifyArgs notifyArgsOptions = {
      .fn =
          [dataFlowId](const RemoteEndpointId &remoteId, bool waking) {
            EventLoopManagerSingleton::get()
                ->getDataFlowManager()
                .sendDataFlowAlertToRemoteSource(dataFlowId,
                                                 remoteId.aidlId.hubId,
                                                 remoteId.aidlId.endpointId,
                                                 waking);
          },
      .id =
          {
              .aidlId = {.hubId = static_cast<int64_t>(
                             ChreMessageHubManager::kChreMessageHubId),
                         .endpointId =
                             static_cast<int64_t>(nanoapp->getAppId())},
          },
  };

  if (sink.elementSize > 0) {
    auto consumerResult = UntypedConsumer::createRemote(
        sink.primaryRegionGuard.getRegion(),
        sink.sinkMetadataRegionGuard.isValid()
            ? std::make_optional(sink.sinkMetadataRegionGuard.getRegion())
            : std::nullopt,
        sink.metadataOffset, sink.sinkMetadataOffset,
        std::move(notifyArgsOptions),
        sink.primaryRegionGuard.getMemoryAccess());

    if (consumerResult.ok()) {
      consumer = std::move(*consumerResult);
    } else {
      LOGE("Failed to create fixed-sized consumer for hub ID 0x%" PRIx64
           " and data flow ID %" PRIu32 ": %s",
           sink.sourceHubId, sink.dataFlowId, consumerResult.status().str());
      return consumerResult.status();
    }
  } else {
    auto consumerResult = VariableDataConsumer::createRemote(
        sink.primaryRegionGuard.getRegion(),
        sink.sinkMetadataRegionGuard.isValid()
            ? std::make_optional(sink.sinkMetadataRegionGuard.getRegion())
            : std::nullopt,
        sink.metadataOffset, sink.sinkMetadataOffset,
        std::move(notifyArgsOptions),
        sink.primaryRegionGuard.getMemoryAccess());

    if (consumerResult.ok()) {
      consumer = std::move(*consumerResult);
    } else {
      LOGE("Failed to create variable-sized consumer for hub ID 0x%" PRIx64
           " and data flow ID %" PRIu32 ": %s",
           sink.sourceHubId, sink.dataFlowId, consumerResult.status().str());
      return consumerResult.status();
    }
  }
  return consumer;
}

uint32_t DataFlowManager::getNanoappDataFlow(uint32_t dataFlowId,
                                             uint16_t nanoappInstanceId,
                                             NanoappDataFlow **dataFlowOut) {
  for (NanoappDataFlow &dataFlow : mDataFlows) {
    if (dataFlow.properties.dataFlowId == dataFlowId) {
      if (dataFlow.nanoappInstanceId != nanoappInstanceId) {
        LOGE("Nanoapp with instance ID 0x%" PRIx16
             " does not own hub ID 0x%" PRIx64 " and data flow ID %" PRIu32,
             nanoappInstanceId, ChreMessageHubManager::kChreMessageHubId,
             dataFlowId);
        return CHRE_STATUS_PERMISSION_DENIED;
      }
      *dataFlowOut = &dataFlow;
      return CHRE_STATUS_OK;
    }
  }
  LOGE("Hub ID 0x%" PRIx64 " and data flow ID %" PRIu32 " not found",
       ChreMessageHubManager::kChreMessageHubId, dataFlowId);
  return CHRE_STATUS_NOT_FOUND;
}

uint32_t DataFlowManager::validateAndGetSinkRequest(
    Nanoapp *nanoapp, uint64_t hubId, uint64_t endpointId, uint32_t dataFlowId,
    const struct chreDataFlowSinkPolicy *sinkPolicy,
    NanoappDataFlow **dataFlowOut, ConsumerPolicyBuilder *policyBuilderOut) {
  if (sinkPolicy == nullptr) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }

  if (!MessageRouterSingleton::get()
           ->getEndpointInfo(hubId, endpointId)
           .has_value()) {
    return CHRE_STATUS_INVALID_ARGUMENT;
  }

  uint32_t status =
      getNanoappDataFlow(dataFlowId, nanoapp->getInstanceId(), dataFlowOut);
  if (status != CHRE_STATUS_OK) {
    return status;
  }

  status = buildConsumerPolicy(sinkPolicy, policyBuilderOut);
  if (status != CHRE_STATUS_OK) {
    return status;
  }

  return CHRE_STATUS_OK;
}

uint32_t DataFlowManager::sourceAddSinkAsyncCommon(
    Nanoapp *nanoapp, uint64_t hubId, uint64_t endpointId, uint32_t dataFlowId,
    const struct chreDataFlowSinkPolicy *sinkPolicy, bool hasMessage,
    void *message, size_t messageSize, uint32_t messageType, uint16_t sessionId,
    uint32_t messagePermissions, chreMessageFreeFunction *freeCallback,
    bool *asyncFreeScheduled) {
  if (asyncFreeScheduled != nullptr) {
    *asyncFreeScheduled = false;
  }

  NanoappDataFlow *foundDataFlow = nullptr;
  ConsumerPolicyBuilder policyBuilder;
  uint32_t status =
      validateAndGetSinkRequest(nanoapp, hubId, endpointId, dataFlowId,
                                sinkPolicy, &foundDataFlow, &policyBuilder);
  if (status != CHRE_STATUS_OK) {
    return status;
  }

  std::optional<Message> sessionMessage = std::nullopt;
  if (hasMessage) {
    sessionMessage =
        EventLoopManagerSingleton::get()
            ->getChreMessageHubManager()
            .createSessionMessage(message, messageSize, messageType, sessionId,
                                  messagePermissions, freeCallback,
                                  nanoapp->getAppId());
    if (!sessionMessage.has_value()) {
      return CHRE_STATUS_INVALID_ARGUMENT;
    }

    if (asyncFreeScheduled != nullptr) {
      *asyncFreeScheduled = true;
    }
  }

  // Create the sink registration. If a separate sink metadata region isn't
  // required or already exists for the sink endpoint, complete the
  // registration. Otherwise, wait for a pending allocation to complete or start
  // a new one.
  DataFlowSinkRegistration registration{
      .dataFlowId = {.hubId = ChreMessageHubManager::kChreMessageHubId,
                     .id = dataFlowId},
      .sourceId = Endpoint(ChreMessageHubManager::kChreMessageHubId,
                           nanoapp->getAppId()),
      .sinkId = Endpoint(hubId, endpointId),
      .primaryRegionId = foundDataFlow->regionId,
      .sinkMetadataRegionId = kInvalidRegionId,
      .sessionMessage = std::move(sessionMessage),
  };
  bool separateMetadataRegion =
      EventLoopManagerSingleton::get()
          ->getSharedDataRegionManager()
          .sinkOnHubRequiresSeparateMetadataRegion(hubId);
  if (!separateMetadataRegion) {
    return completeSinkRegistration(std::move(registration), policyBuilder,
                                    /*sinkMetadataRegion=*/std::nullopt,
                                    *foundDataFlow);
  } else if (auto *existingSinkRegion =
                 findSinkMetadataRegion(Endpoint(hubId, endpointId));
             existingSinkRegion) {
    registration.sinkMetadataRegionId = existingSinkRegion->regionId;
    status =
        completeSinkRegistration(std::move(registration), policyBuilder,
                                 existingSinkRegion->region, *foundDataFlow);
    if (status == CHRE_STATUS_OK) {
      EventLoopManagerSingleton::get()
          ->getSharedDataRegionManager()
          .incrementAllocatedRegionRefCount(existingSinkRegion->regionId);
      foundDataFlow->sinkIdsWithMetadataRegions.push_back(
          Endpoint(hubId, endpointId));
    }
    return status;
  }
  PendingSinkRegistration pendingReg{.registration = std::move(registration),
                                     .policyBuilder = policyBuilder};
  if (auto *pendingAlloc =
          findPendingSinkRegionAllocation(Endpoint(hubId, endpointId));
      pendingAlloc) {
    pendingAlloc->registrations.push_back(std::move(pendingReg));
    return CHRE_STATUS_OK;
  }
  return allocateSinkMetadataRegionAsync(foundDataFlow, std::move(pendingReg));
}

uint32_t DataFlowManager::allocateSinkMetadataRegionAsync(
    NanoappDataFlow *dataFlow, PendingSinkRegistration &&pendingReg) {
  pw::UniquePtr<PendingSinkRegionAllocation> pendingAlloc =
      mAllocator.MakeUnique<PendingSinkRegionAllocation>();
  if (pendingAlloc == nullptr) {
    LOG_OOM();
    return CHRE_STATUS_RESOURCE_EXHAUSTED;
  }

  pw::Result<uintptr_t> maybeCookie =
      EventLoopManagerSingleton::get()
          ->getSharedDataRegionManager()
          .allocateDataFlowRegionAsync(
              dataFlow->properties.sinkDomains, kSinkMetadataRegionSize,
              CHRE_DATA_FLOW_MIN_AVERAGE_WRITE_INTERVAL_HIGH,
              CHRE_DATA_FLOW_MAX_AVERAGE_WRITE_BANDWIDTH_LOW);
  if (!maybeCookie.ok()) {
    return maybeCookie.status() == pw::Status::InvalidArgument()
               ? CHRE_STATUS_INVALID_ARGUMENT
               : CHRE_STATUS_RESOURCE_EXHAUSTED;
  }

  pendingAlloc->cookie = maybeCookie.value();
  pendingAlloc->sourceNanoappInstanceId = dataFlow->nanoappInstanceId;

  if (!pendingAlloc->registrations.emplace_back(std::move(pendingReg))) {
    LOG_OOM();
    return CHRE_STATUS_RESOURCE_EXHAUSTED;
  }
  mPendingSinkRegionAllocations.push_back(*pendingAlloc.Release());
  return CHRE_STATUS_OK;
}

bool DataFlowManager::handleAllocateSinkMetadataRegionAsyncResult(
    uintptr_t cookie, pw::Status status, int32_t regionId,
    const android::contexthub::data_flow::Region &region,
    android::contexthub::data_flow::MemoryAccess *memoryAccess) {
  LOGI(
      "DataFlowManager: Getting or creating pool for sink metadata "
      "regionId %" PRId32 " at base %p",
      regionId, reinterpret_cast<void *>(region.base));

  auto *pool = createPool(regionId, region, memoryAccess);

  if (pool == nullptr) {
    LOGE("Failed to get or create pool for sink metadata regionId %" PRId32,
         regionId);
    FATAL_ERROR_OOM();
    return false;
  }

  for (PendingSinkRegionAllocation &pendingAlloc :
       mPendingSinkRegionAllocations) {
    if (pendingAlloc.cookie != cookie) {
      continue;
    }
    auto sinkId = pendingAlloc.registrations[0].registration.sinkId;
    bool successfulRegistration = false;

    pw::UniquePtr<SinkMetadataRegion> sinkMetadataRegion =
        mAllocator.MakeUnique<SinkMetadataRegion>();
    if (sinkMetadataRegion == nullptr) {
      FATAL_ERROR_OOM();
      return false;
    }
    sinkMetadataRegion->region = {
        {.base = region.base, .size = region.size},
        .pool = pool,
    };
    sinkMetadataRegion->sinkId = sinkId;
    sinkMetadataRegion->regionId = regionId;

    for (PendingSinkRegistration &registration : pendingAlloc.registrations) {
      auto *dataFlow =
          findNanoappDataFlow(registration.registration.dataFlowId);
      if (!dataFlow) {
        LOGW(
            "Data flow for pending sink region allocation with hub ID "
            "0x%" PRIx64 " and data flow ID %" PRIu32 " not found",
            registration.registration.dataFlowId.hubId,
            registration.registration.dataFlowId.id);
        continue;
      }
      if (!status.ok()) {
        sendDataFlowSinkConfigureDone(
            dataFlow->nanoappInstanceId, dataFlow->properties.dataFlowId,
            registration.registration.sinkId, toChreStatus(status));
        continue;
      }
      const PoolRegion &sinkRegion = sinkMetadataRegion->region;
      registration.registration.sinkMetadataRegionId = regionId;
      if (completeSinkRegistration(std::move(registration.registration),
                                   registration.policyBuilder, sinkRegion,
                                   *dataFlow) == CHRE_STATUS_OK) {
        EventLoopManagerSingleton::get()
            ->getSharedDataRegionManager()
            .incrementAllocatedRegionRefCount(regionId);
        dataFlow->sinkIdsWithMetadataRegions.push_back(sinkId);
        successfulRegistration = true;
      }
    }

    deleteItemFromList(mPendingSinkRegionAllocations, pendingAlloc);

    if (successfulRegistration) {
      LOGI("Sink metadata region allocated for endpoint (%" PRIx64 ", %" PRIx64
           ")",
           sinkId.messageHubId, sinkId.endpointId);
      mSinkMetadataRegions.push_back(*sinkMetadataRegion.Release());
    }

    // Decrement once here as allocate will always increment ref count even if
    // registration fails.
    EventLoopManagerSingleton::get()
        ->getSharedDataRegionManager()
        .decrementAllocatedRegionRefCount(regionId);
    return true;
  }
  return false;
}

uint32_t DataFlowManager::completeSinkRegistration(
    DataFlowSinkRegistration &&registration,
    ConsumerPolicyBuilder &policyBuilder,
    std::optional<PoolRegion> sinkMetadataRegion, NanoappDataFlow &dataFlow) {
  auto returnStatus = toChreStatus(std::visit(
      [&registration, sinkMetadataRegion,
       &policyBuilder](auto &&producer) -> pw::Status {
        if constexpr (std::is_same_v<std::decay_t<decltype(producer)>,
                                     std::monostate>) {
          return pw::Status::Cancelled();
        } else {
          // Initialize consumer state in shared memory, storing the offsets.
          RemoteEndpointId remoteId = {
              .aidlId = {.hubId = static_cast<int64_t>(
                             registration.sinkId.messageHubId),
                         .endpointId = static_cast<int64_t>(
                             registration.sinkId.endpointId)}};
          registration.metadataOffset = producer.getQueueOffset();
          auto result =
              producer.getConsumerManager()
                  .addConsumer(remoteId, policyBuilder,
                               sinkMetadataRegion.has_value()
                                   ? &*sinkMetadataRegion
                                   : nullptr)
                  .or_else([&registration](pw::Status status) {
                    LOGE("Failed to add consumer with hub ID 0x%" PRIx64
                         " and endpoint ID 0x%" PRIx64 ": %s",
                         registration.sinkId.messageHubId,
                         registration.sinkId.endpointId, status.str());
                  });
          PW_TRY_ASSIGN(registration.sinkMetadataOffset, result);

          // Send the registration to MessageRouter.
          if (!EventLoopManagerSingleton::get()
                   ->getChreMessageHubManager()
                   .getMessageHub()
                   .registerDataFlowSink(std::move(registration))) {
            LOGE("Failed to register data flow sink with MessageRouter");
            auto pruneResult = producer.getConsumerManager().pruneConsumers(
                [&remoteId](const RemoteEndpointId &matchId) {
                  return matchId.aidlId == remoteId.aidlId;
                });
            if (!pruneResult.ok()) {
              FATAL_ERROR(
                  "Failed to prune consumer during sink registration "
                  "cleanup");
            };
            return pw::Status::Internal();
          }
          return pw::OkStatus();
        }
      },
      dataFlow.producer));

  // Send the configure done event to the source nanoapp.
  sendDataFlowSinkConfigureDone(dataFlow.nanoappInstanceId,
                                dataFlow.properties.dataFlowId,
                                registration.sinkId, returnStatus);
  return returnStatus;
}

void DataFlowManager::sendDataFlowSinkConfigureDone(uint16_t nanoappInstanceId,
                                                    uint32_t dataFlowId,
                                                    Endpoint endpoint,
                                                    uint32_t status) {
  auto event = MakeUnique<chreDataFlowSinkConfigureInfo>();
  if (event.isNull()) {
    FATAL_ERROR_OOM();
    return;
  }
  event->dataFlowId = dataFlowId;
  event->hubId = endpoint.messageHubId;
  event->endpointId = endpoint.endpointId;
  event->status = status;
  EventLoopManagerSingleton::get()->postEventOrDie(
      CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE, event.release(),
      freeEventDataCallback, nanoappInstanceId);
}

void DataFlowManager::removeSink(NanoappDataFlowSink &sink, uint64_t appId) {
  EventLoopManagerSingleton::get()
      ->getChreMessageHubManager()
      .getMessageHub()
      .reportDataFlowSinkUnregistered(
          {.dataFlowId = {.hubId = sink.sourceHubId, .id = sink.dataFlowId},
           .endpoint =
               Endpoint(ChreMessageHubManager::kChreMessageHubId, appId)});
  deleteItemFromList(mSinks, sink);
}

void DataFlowManager::destroySink(NanoappDataFlow *nanoappDataFlow,
                                  Endpoint endpoint,
                                  bool regionInvalidated) {
  std::visit(
      [&endpoint, nanoappDataFlow](auto &&producer) {
        if constexpr (!std::is_same_v<std::decay_t<decltype(producer)>,
                                      std::monostate>) {
          auto result = producer.getConsumerManager().pruneConsumers(
              [&endpoint](const android::contexthub::data_flow::RemoteEndpointId
                              &matchId) {
                return matchId.aidlId.hubId ==
                           static_cast<int64_t>(endpoint.messageHubId) &&
                       matchId.aidlId.endpointId ==
                           static_cast<int64_t>(endpoint.endpointId);
              });
          if (!result.ok()) {
            LOGE("Failed to prune endpoint (%" PRIx64 ", %" PRIx64
                 ") from data flow %" PRIx32 ": %s",
                 endpoint.messageHubId, endpoint.endpointId,
                 nanoappDataFlow->properties.dataFlowId, result.status().str());
          }
        }
      },
      nanoappDataFlow->producer);

  SinkMetadataRegion *sinkRegion = findSinkMetadataRegion(endpoint);
  cleanupSinkMetadataRegion(sinkRegion, regionInvalidated);

  UniquePtr<chreDataFlowSinkInfo> event = MakeUnique<chreDataFlowSinkInfo>();
  if (event == nullptr) {
    FATAL_ERROR_OOM();
    return;
  }
  event->hubId = endpoint.messageHubId;
  event->endpointId = endpoint.endpointId;
  event->dataFlowId = nanoappDataFlow->properties.dataFlowId;
  event->elementSize = nanoappDataFlow->properties.elementSize;
  event->alignment = nanoappDataFlow->properties.alignment;
  event->messageFromEndpointData = nullptr;

  EventLoopManagerSingleton::get()->postEventOrDie(
      CHRE_EVENT_DATA_FLOW_SINK_STOPPED, event.release(), freeEventDataCallback,
      nanoappDataFlow->nanoappInstanceId);
}

void DataFlowManager::destroyDataFlowInternal(NanoappDataFlow *dataFlow,
                                              bool regionInvalidated) {
  DynamicVector<Endpoint> sinkEndpoints;
  std::visit(
      [&sinkEndpoints, dataFlow](auto &&producer) -> void {
        if constexpr (!std::is_same_v<std::decay_t<decltype(producer)>,
                                      std::monostate>) {
          producer.stop();
          if (!sinkEndpoints.reserve(
                  producer.getConsumerManager().getNumConsumers())) {
            // Fatally exit here since we will not be able to properly report
            // data flow stopped events to all the sinks, violating the API
            // contract.
            FATAL_ERROR_OOM();
          }
          auto result = producer.getConsumerManager().pruneConsumers(
              [&sinkEndpoints](const RemoteEndpointId &endpointId) -> bool {
                sinkEndpoints.emplace_back(endpointId.aidlId.hubId,
                                           endpointId.aidlId.endpointId);
                // Return false to not prune the consumer. It will be cleaned up
                // automatically either when it marks itself removed in shared
                // memory (since stop() was called) or when the data flow is
                // destroyed.
                return false;
              });
          if (!result.ok()) {
            LOGE("Failed to prune endpoints from data flow %" PRIx32 ": %s",
                 dataFlow->properties.dataFlowId, result.status().str());
          }
        }
      },
      dataFlow->producer);

  // Report data flow stopped event to the sinks
  DataFlowStopped stopped;
  stopped.dataFlowId.hubId = ChreMessageHubManager::kChreMessageHubId;
  stopped.dataFlowId.id = dataFlow->properties.dataFlowId;
  stopped.destinationEndpoints = sinkEndpoints;
  EventLoopManagerSingleton::get()
      ->getChreMessageHubManager()
      .getMessageHub()
      .reportDataFlowStopped(stopped);

  // Disable all connected sinks synchronously before the region is deallocated.
  // This prevents the sinks from accessing the deallocated memory during their
  // asynchronous destruction.
  for (NanoappDataFlowSink &sink : mSinks) {
    if (sink.sourceHubId == ChreMessageHubManager::kChreMessageHubId &&
        sink.dataFlowId == dataFlow->properties.dataFlowId) {
      std::visit(
          [](auto &&consumer) {
            if constexpr (!std::is_same_v<std::decay_t<decltype(consumer)>,
                                          std::monostate>) {
              consumer.disable();
            }
          },
          sink.consumer);
    }
  }

  // Clean up the data flow and deallocate regions as appropriate.
  int32_t regionId = dataFlow->regionId;
  auto sinksWithMetadataRegions =
      std::move(dataFlow->sinkIdsWithMetadataRegions);

  deleteItemFromList(mDataFlows, *dataFlow);

  if (!regionInvalidated) {
    EventLoopManagerSingleton::get()
        ->getSharedDataRegionManager()
        .decrementAllocatedRegionRefCount(regionId);
  }
  for (auto &sink : sinksWithMetadataRegions) {
    SinkMetadataRegion *sinkRegion = findSinkMetadataRegion(sink);
    cleanupSinkMetadataRegion(sinkRegion, /* invalidated= */ false);
  }
}

DataFlowManager::NanoappDataFlow *DataFlowManager::findNanoappDataFlow(
    DataFlowId dataFlowId) {
  if (dataFlowId.hubId != ChreMessageHubManager::kChreMessageHubId) {
    return nullptr;
  }
  for (NanoappDataFlow &dataFlow : mDataFlows) {
    if (dataFlow.properties.dataFlowId == dataFlowId.id) {
      return &dataFlow;
    }
  }
  return nullptr;
}

DataFlowManager::NanoappDataFlowSink *
DataFlowManager::findNanoappSinkWithInstanceId(uint64_t hubId,
                                               uint32_t dataFlowId,
                                               uint16_t nanoappInstanceId) {
  if (auto *sink = findNanoappSink(hubId, dataFlowId); sink != nullptr) {
    if (sink->nanoappInstanceId == nanoappInstanceId) {
      return sink;
    }
  }
  return nullptr;
}

DataFlowManager::NanoappDataFlowSink *DataFlowManager::findNanoappSink(
    uint64_t hubId, uint32_t dataFlowId) {
  for (NanoappDataFlowSink &sink : mSinks) {
    if (sink.sourceHubId == hubId && sink.dataFlowId == dataFlowId) {
      return &sink;
    }
  }
  return nullptr;
}

DataFlowManager::PendingSinkRegionAllocation *
DataFlowManager::findPendingSinkRegionAllocation(Endpoint endpoint) {
  for (PendingSinkRegionAllocation &pendingReg :
       mPendingSinkRegionAllocations) {
    if (pendingReg.registrations[0].registration.sinkId == endpoint) {
      return &pendingReg;
    }
  }
  return nullptr;
}

void DataFlowManager::cleanupSinkMetadataRegion(SinkMetadataRegion *region,
                                                bool invalidated) {
  if (region == nullptr) {
    return;
  }

  if (invalidated || EventLoopManagerSingleton::get()
                         ->getSharedDataRegionManager()
                         .decrementAllocatedRegionRefCount(region->regionId)) {
    deleteItemFromList(mSinkMetadataRegions, *region);
  }
}

DataFlowManager::SinkMetadataRegion *DataFlowManager::findSinkMetadataRegion(
    Endpoint endpoint) {
  for (SinkMetadataRegion &sinkMetadataRegion : mSinkMetadataRegions) {
    if (sinkMetadataRegion.sinkId == endpoint) {
      return &sinkMetadataRegion;
    }
  }
  return nullptr;
}

pw::Allocator *DataFlowManager::createAllocator(
    int32_t regionId, const android::contexthub::data_flow::Region &region,
    android::contexthub::data_flow::MemoryAccess *memoryAccess) {
  auto &sharedRegionManager =
      EventLoopManagerSingleton::get()->getSharedDataRegionManager();
  auto *allocator = sharedRegionManager.getAllocator(regionId);
  if (allocator == nullptr) {
    android::contexthub::data_flow::ScopedMemoryAccess memAccessScope(
        memoryAccess);
    auto newAllocator =
        MakeUnique<android::contexthub::data_flow::DataFlowAllocator>(
            pw::span<std::byte>(reinterpret_cast<std::byte *>(region.base),
                                region.size),
            /*localAllocator=*/&mAllocator);
    if (newAllocator != nullptr) {
      allocator = newAllocator.get();
      sharedRegionManager.setAllocator(regionId, std::move(newAllocator));
      LOGI("Created allocator for regionId %" PRId32 " at %p", regionId,
           allocator);
    }
  } else {
    LOGI("Allocator for regionId %" PRId32 " already exists at %p", regionId,
         allocator);
  }
  return allocator;
}

pw::allocator::Pool *DataFlowManager::createPool(
    int32_t regionId, const android::contexthub::data_flow::Region &region,
    android::contexthub::data_flow::MemoryAccess *memoryAccess) {
  auto &sharedRegionManager =
      EventLoopManagerSingleton::get()->getSharedDataRegionManager();
  auto *pool = sharedRegionManager.getPool(regionId);
  if (pool == nullptr) {
    android::contexthub::data_flow::ScopedMemoryAccess memAccessScope(
        memoryAccess);
    constexpr size_t kMaxSinksPerRegion =
        kSinkMetadataRegionSize / sizeof(SinkMetadata);
    auto newPool = MakeUnique<
        TypedInlineNonIntrusivePool<SinkMetadata, kMaxSinksPerRegion>>(
        pw::span<std::byte>(reinterpret_cast<std::byte *>(region.base),
                            region.size));
    if (newPool != nullptr) {
      pool = newPool.get();
      sharedRegionManager.setPool(regionId, std::move(newPool));
      LOGI("Created sink metadata pool for regionId %" PRId32 " at %p",
           regionId, pool);
    }
  } else {
    LOGI("Sink metadata pool for regionId %" PRId32 " already exists at %p",
         regionId, pool);
  }
  return pool;
}

void DataFlowManager::logStateToBuffer(DebugDumpWrapper &debugDump) const {
  debugDump.print("\n--- CHRE-Sourced Data Flows ---\n");

  if (mDataFlows.empty()) {
    debugDump.print("  No active data flows\n");
    return;
  }

  for (const auto &dataFlow : mDataFlows) {
    logDataFlowProperties(debugDump, dataFlow);

    auto dumpProducer = [&](const auto &prod) {
      using T = std::decay_t<decltype(prod)>;
      if constexpr (std::is_same_v<T, std::monostate>) {
        debugDump.print("  Producer: Not initialized (monostate)\n");
      } else {
        logProducerState(debugDump, dataFlow, prod);
      }
    };

    std::visit(dumpProducer, dataFlow.producer);
  }
}

}  // namespace chre

#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED
