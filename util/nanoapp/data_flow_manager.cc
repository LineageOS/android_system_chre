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

#include "chre/util/nanoapp/data_flow_manager.h"

#include "chre/util/nanoapp/data_flow_sink.h"
#include "chre/util/nanoapp/data_flow_source.h"
#include "chre/util/status.h"
#include "chre_api/chre/data_flow.h"

namespace chre {

DataFlowManager::~DataFlowManager() {
  // The lists must be empty before destruction. It is not an error to have
  // leftover source or sink instances so we don't log here.
  mSources.clear();
  mSinks.clear();
}

bool DataFlowManager::handleDataFlowEvent(uint16_t eventType,
                                          const void *eventData) {
  switch (eventType) {
    case CHRE_EVENT_DATA_FLOW_CREATED: {
      auto *info = static_cast<const chreDataFlowCreatedInfo *>(eventData);
      if (auto *source = findSource(info->dataFlowId); source) {
        source->callback().onSourceCreated(*source, toPwStatus(info->status));
      }
      return true;
    }
    case CHRE_EVENT_DATA_FLOW_SINK_CONFIGURE_DONE: {
      auto *info =
          static_cast<const chreDataFlowSinkConfigureInfo *>(eventData);
      if (auto *source = findSource(info->dataFlowId); source) {
        source->callback().onSinkConfigured(
            *source, info->hubId, info->endpointId, toPwStatus(info->status));
      }
      return true;
    }
    case CHRE_EVENT_DATA_FLOW_SINK_STOPPED: {
      auto *info = static_cast<const chreDataFlowSinkInfo *>(eventData);
      if (auto *source = findSource(info->dataFlowId); source) {
        source->callback().onSinkStopped(*source, info->hubId,
                                         info->endpointId);
      }
      return true;
    }
    case CHRE_EVENT_DATA_FLOW_SINK_CREATED: {
      auto *info = static_cast<const chreDataFlowSinkInfo *>(eventData);
      mCallback.onDataFlowSinkRegistered(*info);
      return true;
    }
    case CHRE_EVENT_DATA_FLOW_INVALIDATED: {
      // TODO(b/538256628): Implement this.
      return true;
    }
    case CHRE_EVENT_DATA_FLOW_STOPPED: {
      auto *info = static_cast<const chreDataFlowStoppedInfo *>(eventData);
      if (auto *sink = findSink(info->hubId, info->dataFlowId); sink) {
        sink->callback().onSourceStopped(*sink);
      }
      return true;
    }
    case CHRE_EVENT_DATA_FLOW_ALERT: {
      auto *alert = static_cast<const chreDataFlowNewDataAlert *>(eventData);
      if (auto *sink = findSink(alert->hubId, alert->dataFlowId); sink) {
        sink->callback().onDataAlert(*sink);
      } else if (auto *source = findSource(alert->dataFlowId); source) {
        source->callback().onDataAlert(*source);
      }
      return true;
    }
    default:
      break;
  }
  return false;
}

void DataFlowManager::addSource(DataFlowSourceBase &source) {
  mSources.push_back(source);
}

DataFlowSourceBase *DataFlowManager::findSource(uint32_t dataFlowId) {
  for (DataFlowSourceBase &source : mSources) {
    if (source.dataFlowId() == dataFlowId) {
      return &source;
    }
  }
  return nullptr;
}

void DataFlowManager::addSink(DataFlowSinkBase &sink) {
  mSinks.push_back(sink);
}

DataFlowSinkBase *DataFlowManager::findSink(uint64_t hubId,
                                            uint32_t dataFlowId) {
  for (DataFlowSinkBase &sink : mSinks) {
    if (sink.hubId() == hubId && sink.dataFlowId() == dataFlowId) {
      return &sink;
    }
  }
  return nullptr;
}

}  // namespace chre
