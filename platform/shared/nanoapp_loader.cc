/*
 * Copyright (C) 2020 The Android Open Source Project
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

#include <dlfcn.h>
#include <cctype>
#include <cmath>
#include <cstring>

#include "chre/platform/shared/nanoapp_loader.h"

#include "chre.h"
#include "chre/platform/assert.h"
#include "chre/platform/fatal_error.h"
#include "chre/platform/shared/debug_dump.h"
#include "chre/platform/shared/memory.h"
#include "chre/platform/shared/nanoapp/tokenized_log.h"
#include "chre/platform/shared/nanoapp_memory_guard.h"
#include "chre/platform/shared/platform_cache_management.h"
#include "chre/util/dynamic_vector.h"
#include "chre/util/macros.h"

#ifdef CHREX_SYMBOL_EXTENSIONS
#include "chre/extensions/platform/symbol_list.h"
#endif

#ifndef CHRE_LOADER_ARCH
#define CHRE_LOADER_ARCH EM_ARM
#endif  // CHRE_LOADER_ARCH

namespace chre {
namespace {

using ProgramHeader = ElfW(Phdr);

struct ExportedData {
  void *data;
  const char *dataName;
};

//! If non-null, a nanoapp is currently being loaded. This allows certain C
//! functions to access the nanoapp if called during static init.
NanoappLoader *gCurrentlyLoadingNanoapp = nullptr;
//! Indicates whether a failure occurred during static initialization.
bool gStaticInitFailure = false;

void deleteOpOverride(void * /* ptr */, unsigned int size) {
  FATAL_ERROR("Nanoapp: delete(void *, unsigned int) override : sz = %u", size);
}

#ifdef __clang__
void deleteOp2Override(void *) {
  FATAL_ERROR("Nanoapp: delete(void *)");
}
#endif

int atexitInternal(struct AtExitCallback &cb) {
  if (gCurrentlyLoadingNanoapp == nullptr) {
    CHRE_ASSERT_LOG(false,
                    "atexit is only supported during static initialization.");
    return -1;
  }

  gCurrentlyLoadingNanoapp->registerAtexitFunction(cb);
  return 0;
}

// atexit is used to register functions that must be called when a binary is
// removed from the system. The call back function has an arg (void *)
int cxaAtexitOverride(void (*func)(void *), void *arg, void *dso) {
  LOGV("__cxa_atexit invoked with %p, %p, %p", func, arg, dso);
  struct AtExitCallback cb(func, arg);
  atexitInternal(cb);
  return 0;
}

// The call back function has no arg.
int atexitOverride(void (*func)(void)) {
  LOGV("atexit invoked with %p", func);
  struct AtExitCallback cb(func);
  atexitInternal(cb);
  return 0;
}

// The following functions from the cmath header need to be overridden, since
// they're overloaded functions, and we need to specify explicit types of the
// template for the compiler.
double frexpOverride(double value, int *exp) {
  return frexp(value, exp);
}

double fmaxOverride(double x, double y) {
  return fmax(x, y);
}

double fminOverride(double x, double y) {
  return fmin(x, y);
}

double floorOverride(double value) {
  return floor(value);
}

double ceilOverride(double value) {
  return ceil(value);
}

double sinOverride(double rad) {
  return sin(rad);
}

double asinOverride(double val) {
  return asin(val);
}

double atan2Override(double y, double x) {
  return atan2(y, x);
}

double cosOverride(double rad) {
  return cos(rad);
}

double sqrtOverride(double val) {
  return sqrt(val);
}

double roundOverride(double val) {
  return round(val);
}

// This function is required to be exposed to nanoapps to handle errors from
// invoking virtual functions.
void __cxa_pure_virtual(void) {
  chreAbort(CHRE_ERROR /* abortCode */);
}

// TODO(karthikmb/stange): While this array was hand-coded for simple
// "hello-world" prototyping, the list of exported symbols must be
// generated to minimize runtime errors and build breaks.
// clang-format off
// Disable deprecation warning so that deprecated symbols in the array
// can be exported for older nanoapps and tests.
CHRE_DEPRECATED_PREAMBLE
const ExportedData kExportedData[] = {
    /* libmath overrides and symbols */
    ADD_EXPORTED_SYMBOL(asinOverride, "asin"),
    ADD_EXPORTED_SYMBOL(atan2Override, "atan2"),
    ADD_EXPORTED_SYMBOL(cosOverride, "cos"),
    ADD_EXPORTED_SYMBOL(floorOverride, "floor"),
    ADD_EXPORTED_SYMBOL(ceilOverride, "ceil"),
    ADD_EXPORTED_SYMBOL(fmaxOverride, "fmax"),
    ADD_EXPORTED_SYMBOL(fminOverride, "fmin"),
    ADD_EXPORTED_SYMBOL(frexpOverride, "frexp"),
    ADD_EXPORTED_SYMBOL(roundOverride, "round"),
    ADD_EXPORTED_SYMBOL(sinOverride, "sin"),
    ADD_EXPORTED_SYMBOL(sqrtOverride, "sqrt"),
    ADD_EXPORTED_C_SYMBOL(acosf),
    ADD_EXPORTED_C_SYMBOL(asinf),
    ADD_EXPORTED_C_SYMBOL(atan2f),
    ADD_EXPORTED_C_SYMBOL(ceilf),
    ADD_EXPORTED_C_SYMBOL(cosf),
    ADD_EXPORTED_C_SYMBOL(expf),
    ADD_EXPORTED_C_SYMBOL(fabsf),
    ADD_EXPORTED_C_SYMBOL(floorf),
    ADD_EXPORTED_C_SYMBOL(fmaxf),
    ADD_EXPORTED_C_SYMBOL(fminf),
    ADD_EXPORTED_C_SYMBOL(fmodf),
    ADD_EXPORTED_C_SYMBOL(ldexpf),
    ADD_EXPORTED_C_SYMBOL(log10f),
    ADD_EXPORTED_C_SYMBOL(log1pf),
    ADD_EXPORTED_C_SYMBOL(log2f),
    ADD_EXPORTED_C_SYMBOL(logf),
    ADD_EXPORTED_C_SYMBOL(lrintf),
    ADD_EXPORTED_C_SYMBOL(lroundf),
    ADD_EXPORTED_C_SYMBOL(powf),
    ADD_EXPORTED_C_SYMBOL(remainderf),
    ADD_EXPORTED_C_SYMBOL(roundf),
    ADD_EXPORTED_C_SYMBOL(sinf),
    ADD_EXPORTED_C_SYMBOL(sqrtf),
    ADD_EXPORTED_C_SYMBOL(tanf),
    ADD_EXPORTED_C_SYMBOL(tanhf),
    /* libc overrides and symbols */
    ADD_EXPORTED_C_SYMBOL(__cxa_pure_virtual),
    ADD_EXPORTED_SYMBOL(cxaAtexitOverride, "__cxa_atexit"),
    ADD_EXPORTED_SYMBOL(atexitOverride, "atexit"),
    ADD_EXPORTED_SYMBOL(deleteOpOverride, "_ZdlPvj"),
#ifdef __clang__
    ADD_EXPORTED_SYMBOL(deleteOp2Override, "_ZdlPv"),
#endif
    ADD_EXPORTED_C_SYMBOL(dlsym),
    ADD_EXPORTED_C_SYMBOL(isgraph),
    ADD_EXPORTED_C_SYMBOL(memcmp),
    ADD_EXPORTED_C_SYMBOL(memcpy),
    ADD_EXPORTED_C_SYMBOL(memmove),
    ADD_EXPORTED_C_SYMBOL(memset),
    ADD_EXPORTED_C_SYMBOL(snprintf),
    ADD_EXPORTED_C_SYMBOL(strcmp),
    ADD_EXPORTED_C_SYMBOL(strlen),
    ADD_EXPORTED_C_SYMBOL(strncmp),
    ADD_EXPORTED_C_SYMBOL(tolower),
    /* CHRE symbols */
    ADD_EXPORTED_C_SYMBOL(chreAbort),
    ADD_EXPORTED_C_SYMBOL(chreAudioConfigureSource),
    ADD_EXPORTED_C_SYMBOL(chreAudioGetSource),
    ADD_EXPORTED_C_SYMBOL(chreBleGetCapabilities),
    ADD_EXPORTED_C_SYMBOL(chreBleGetFilterCapabilities),
    ADD_EXPORTED_C_SYMBOL(chreBleFlushAsync),
    ADD_EXPORTED_C_SYMBOL(chreBleGetScanStatus),
    ADD_EXPORTED_C_SYMBOL(chreBleReadRssiAsync),
    ADD_EXPORTED_C_SYMBOL(chreBleSocketAccept),
    ADD_EXPORTED_C_SYMBOL(chreBleSocketSend),
    ADD_EXPORTED_C_SYMBOL(chreBleStartScanAsync),
    ADD_EXPORTED_C_SYMBOL(chreBleStartScanAsyncV1_9),
    ADD_EXPORTED_C_SYMBOL(chreBleStopScanAsync),
    ADD_EXPORTED_C_SYMBOL(chreBleStopScanAsyncV1_9),
    ADD_EXPORTED_C_SYMBOL(chreConfigureDebugDumpEvent),
    ADD_EXPORTED_C_SYMBOL(chreConfigureHostSleepStateEvents),
    ADD_EXPORTED_C_SYMBOL(chreConfigureNanoappInfoEvents),
    ADD_EXPORTED_C_SYMBOL(chreDebugDumpLog),
    ADD_EXPORTED_C_SYMBOL(chreGetApiVersion),
    ADD_EXPORTED_C_SYMBOL(chreGetCapabilities),
    ADD_EXPORTED_C_SYMBOL(chreGetMessageToHostMaxSize),
    ADD_EXPORTED_C_SYMBOL(chreGetAppId),
    ADD_EXPORTED_C_SYMBOL(chreGetInstanceId),
    ADD_EXPORTED_C_SYMBOL(chreGetEstimatedHostTimeOffset),
    ADD_EXPORTED_C_SYMBOL(chreGetNanoappInfoByAppId),
    ADD_EXPORTED_C_SYMBOL(chreGetNanoappInfoByInstanceId),
    ADD_EXPORTED_C_SYMBOL(chreGetPlatformId),
    ADD_EXPORTED_C_SYMBOL(chreGetSensorInfo),
    ADD_EXPORTED_C_SYMBOL(chreGetSensorSamplingStatus),
    ADD_EXPORTED_C_SYMBOL(chreGetTime),
    ADD_EXPORTED_C_SYMBOL(chreGetVersion),
    ADD_EXPORTED_C_SYMBOL(chreGnssConfigurePassiveLocationListener),
    ADD_EXPORTED_C_SYMBOL(chreGnssGetCapabilities),
    ADD_EXPORTED_C_SYMBOL(chreGnssLocationSessionStartAsync),
    ADD_EXPORTED_C_SYMBOL(chreGnssLocationSessionStopAsync),
    ADD_EXPORTED_C_SYMBOL(chreGnssMeasurementSessionStartAsync),
    ADD_EXPORTED_C_SYMBOL(chreGnssMeasurementSessionStopAsync),
    ADD_EXPORTED_C_SYMBOL(chreHeapAlloc),
    ADD_EXPORTED_C_SYMBOL(chreHeapFree),
    ADD_EXPORTED_C_SYMBOL(chreIsHostAwake),
    ADD_EXPORTED_C_SYMBOL(chreLog),
#ifdef CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
    ADD_EXPORTED_C_SYMBOL(chreMsgConfigureEndpointReadyEvents),
    ADD_EXPORTED_C_SYMBOL(chreMsgConfigureServiceReadyEvents),
    ADD_EXPORTED_C_SYMBOL(chreMsgGetEndpointInfo),
    ADD_EXPORTED_C_SYMBOL(chreMsgPublishServices),
    ADD_EXPORTED_C_SYMBOL(chreMsgSend),
    ADD_EXPORTED_C_SYMBOL(chreMsgSessionCloseAsync),
    ADD_EXPORTED_C_SYMBOL(chreMsgSessionGetInfo),
    ADD_EXPORTED_C_SYMBOL(chreMsgSessionOpenAsync),
#endif  // CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
#ifdef CHRE_DATA_FLOW_SUPPORT_ENABLED
    ADD_EXPORTED_C_SYMBOL(chreDataFlowCreateAsync),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowDestroy),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSourceAddSinkAsync),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSourceAddSinkOverSessionAsync),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSourceConfigureSink),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSourceReserve),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSourceCommit),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSourcePush),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSourceTruncateCurVariableElement),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSourceGetSize),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSourceGetCapacity),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSinkEnable),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSinkDisable),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSinkGetState),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSinkPeek),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSinkRelease),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSinkPop),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSinkSeek),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSinkGetOffset),
    ADD_EXPORTED_C_SYMBOL(chreDataFlowSinkGetHeadVariableElementSize),
#endif  // CHRE_DATA_FLOW_SUPPORT_ENABLED
    ADD_EXPORTED_C_SYMBOL(chreSendEvent),
    ADD_EXPORTED_C_SYMBOL(chreSendMessageToHost),
    ADD_EXPORTED_C_SYMBOL(chreSendMessageToHostEndpoint),
    ADD_EXPORTED_C_SYMBOL(chreSendMessageWithPermissions),
    ADD_EXPORTED_C_SYMBOL(chreSendReliableMessageAsync),
    ADD_EXPORTED_C_SYMBOL(chreSensorConfigure),
    ADD_EXPORTED_C_SYMBOL(chreSensorConfigureBiasEvents),
    ADD_EXPORTED_C_SYMBOL(chreSensorFind),
    ADD_EXPORTED_C_SYMBOL(chreSensorFindDefault),
    ADD_EXPORTED_C_SYMBOL(chreSensorFlushAsync),
    ADD_EXPORTED_C_SYMBOL(chreSensorGetThreeAxisBias),
    ADD_EXPORTED_C_SYMBOL(chreSensorConfigureAsync),
    ADD_EXPORTED_C_SYMBOL(chreSensorGetCapabilities),
    ADD_EXPORTED_C_SYMBOL(chreTimerCancel),
    ADD_EXPORTED_C_SYMBOL(chreTimerSet),
    ADD_EXPORTED_C_SYMBOL(chreUserSettingConfigureEvents),
    ADD_EXPORTED_C_SYMBOL(chreUserSettingGetState),
    ADD_EXPORTED_C_SYMBOL(chreWifiConfigureScanMonitorAsync),
    ADD_EXPORTED_C_SYMBOL(chreWifiGetCapabilities),
    ADD_EXPORTED_C_SYMBOL(chreWifiRequestScanAsync),
    ADD_EXPORTED_C_SYMBOL(chreWifiRequestRangingAsync),
    ADD_EXPORTED_C_SYMBOL(chreWifiNanRequestRangingAsync),
    ADD_EXPORTED_C_SYMBOL(chreWifiNanSubscribe),
    ADD_EXPORTED_C_SYMBOL(chreWifiNanSubscribeCancel),
    ADD_EXPORTED_C_SYMBOL(chreWwanGetCapabilities),
    ADD_EXPORTED_C_SYMBOL(chreWwanGetCellInfoAsync),
    ADD_EXPORTED_C_SYMBOL(platform_chreDebugDumpVaLog),
#ifdef CHRE_NANOAPP_TOKENIZED_LOGGING_SUPPORT_ENABLED
    ADD_EXPORTED_C_SYMBOL(platform_chrePwTokenizedLog),
#endif // CHRE_NANOAPP_TOKENIZED_LOGGING_SUPPORT_ENABLED
    ADD_EXPORTED_C_SYMBOL(chreConfigureHostEndpointNotifications),
    ADD_EXPORTED_C_SYMBOL(chrePublishRpcServices),
    ADD_EXPORTED_C_SYMBOL(chreGetHostEndpointInfo),
};
CHRE_DEPRECATED_EPILOGUE
// clang-format on

void destroyAndFreeLoader(NanoappLoader *loader, bool isTcm) {
  // Call the destructor explicitly as memoryFree() never calls it.
  loader->~NanoappLoader();
  if (isTcm) {
    memoryFree(loader);
  } else {
    memoryFreeDram(loader);
  }
}

}  // namespace

bool NanoappLoader::MemoryMapping::construct(const ProgramHeader *first,
                                             const ProgramHeader *last,
                                             bool isInTcm, uint8_t *binary,
                                             size_t binaryLen) {
  ElfAddr alignment = first->p_align;

  // Prevent overflow on total span calculation
  if (last->p_memsz > ~static_cast<ElfAddr>(0) - last->p_vaddr) {
    LOGE("PT_LOAD segment addresses overflow");
    return false;
  }

  mStartingVa = roundDownToAlign(first->p_vaddr, alignment);

  // Prevent underflow when subtracting mStartingVa
  if (last->p_vaddr + last->p_memsz < mStartingVa) {
    LOGE("PT_LOAD segment addresses underflow");
    return false;
  }

  mMemorySpan = last->p_vaddr + last->p_memsz - mStartingVa;
  mIsInTcm = isInTcm;

  // Allocate memory.
  if (isInTcm) {
    mAddr = static_cast<uint8_t *>(nanoappBinaryAlloc(mMemorySpan, alignment));
  } else {
    mAddr =
        static_cast<uint8_t *>(nanoappBinaryDramAlloc(mMemorySpan, alignment));
  }
  if (mAddr == nullptr) {
    LOGE("Failed to allocate memory for nanoapp of size %zu", mMemorySpan);
    return false;
  }

  // Map the segments.
  for (const ProgramHeader *ph = first; ph <= last; ++ph) {
    if (ph->p_type == PT_LOAD) {
      if (ph->p_vaddr < mStartingVa) {
        LOGE("PT_LOAD segment p_vaddr (%zu) < mStartingVa (%zu)",
             static_cast<size_t>(ph->p_vaddr),
             static_cast<size_t>(mStartingVa));
        return false;
      }

      size_t offset = ph->p_vaddr - mStartingVa;
      if (offset > mMemorySpan || ph->p_memsz > mMemorySpan - offset) {
        LOGE("PT_LOAD segment memsz out of bounds");
        return false;
      }

      if (ph->p_offset > binaryLen || ph->p_filesz > binaryLen - ph->p_offset) {
        LOGE("PT_LOAD segment filesz out of bounds");
        return false;
      }

      if (ph->p_filesz > ph->p_memsz) {
        LOGE("PT_LOAD filesz > memsz");
        return false;
      }
      if (mSegments.full()) {
        LOGE("Exceeded maximum number of loadable segments");
        return false;
      }
      ElfAddr startPage = getPhyAddrOf(ph->p_vaddr);
      mSegments.emplace_back(/* pAddr= */ startPage, /* memSize= */ ph->p_memsz,
                             /* permission= */ ph->p_flags);

      // Copy the content.
      memcpy(reinterpret_cast<void *>(startPage), binary + ph->p_offset,
             ph->p_filesz);
      // If the memory size of this segment exceeds the file size fill the gap
      // with zeros.
      if (ph->p_memsz > ph->p_filesz) {
        memset(reinterpret_cast<void *>(startPage + ph->p_filesz), 0,
               ph->p_memsz - ph->p_filesz);
      }

      LOGV("vAddr: 0x%" PRIx64 ", pAddr: 0x%" PRIx64 ", memSize: 0x%" PRIx64
           ", permission: 0x%" PRIx64,
           static_cast<uint64_t>(ph->p_vaddr),
           static_cast<uint64_t>(mSegments.back().pAddr),
           static_cast<uint64_t>(mSegments.back().memSize),
           static_cast<uint64_t>(mSegments.back().permission));
    } else {
      LOGE("Non-loadable segment found between loadable segments");
      return false;
    }
  }

  LOGV("Totally %zu loadable Segments. Starting vAddr: 0x%" PRIx64
       ", memory span: %zu, binary base addr: %p",
       mSegments.size(), static_cast<uint64_t>(mStartingVa), mMemorySpan,
       mAddr);

  return true;
}

void NanoappLoader::MemoryMapping::wipeCache() const {
  wipeSystemCaches(reinterpret_cast<uintptr_t>(mAddr), mMemorySpan);
}

NanoappLoader *NanoappLoader::create(void *elfInput, size_t elfLen,
                                     bool mapIntoTcm) {
  if (elfInput == nullptr) {
    LOGE("Elf header must not be null");
    return nullptr;
  }

  NanoappLoader *loader;
  if (mapIntoTcm) {
    loader = static_cast<NanoappLoader *>(memoryAlloc(sizeof(NanoappLoader)));
  } else {
    loader =
        static_cast<NanoappLoader *>(memoryAllocDram(sizeof(NanoappLoader)));
  }
  if (loader == nullptr) {
    LOG_OOM();
    return nullptr;
  }
  new (loader) NanoappLoader(elfInput, elfLen, mapIntoTcm);

  if (loader->open()) {
    return loader;
  }

  destroyAndFreeLoader(loader, mapIntoTcm);
  return nullptr;
}

void NanoappLoader::destroy(NanoappLoader *loader) {
  loader->close();
  destroyAndFreeLoader(loader, loader->mIsTcmBinary);
}

void *NanoappLoader::findExportedSymbol(const char *name) {
  size_t nameLen = strlen(name);
  for (size_t i = 0; i < ARRAY_SIZE(kExportedData); i++) {
    if (nameLen == strlen(kExportedData[i].dataName) &&
        strncmp(name, kExportedData[i].dataName, nameLen) == 0) {
      return kExportedData[i].data;
    }
  }

#ifdef CHREX_SYMBOL_EXTENSIONS
  for (size_t i = 0; i < ARRAY_SIZE(kVendorExportedData); i++) {
    if (nameLen == strlen(kVendorExportedData[i].dataName) &&
        strncmp(name, kVendorExportedData[i].dataName, nameLen) == 0) {
      return kVendorExportedData[i].data;
    }
  }
#endif

  return nullptr;
}

bool NanoappLoader::open() {
  if (!copyAndVerifyHeaders()) {
    LOGE("Failed to copy and verify elf headers");
  } else if (!createMappings()) {
    LOGE("Failed to create mappings");
  } else if (!fixRelocations()) {
    LOGE("Failed to fix relocations");
  } else if (!resolveGot()) {
    LOGE("Failed to resolve GOT");
  } else {
    return true;
  }
  freeAllocatedData();
  return false;
}

void NanoappLoader::close() {
  {
    NanoappMemoryGuard guard(mMapping.getLoadableSegments().data(),
                             mMapping.getLoadableSegments().size());
    callAtexitFunctions();
    callTerminatorArray();
  }
  freeAllocatedData();
}

void NanoappLoader::clearBinaryPointersAndSizes() {
  if (mSectionHeadersPtr != nullptr) {
    SectionHeader *initHeader = getSectionHeader(kInitArrayName);
    if (initHeader != nullptr) {
      mInitArrayAddr = initHeader->sh_addr;
      mInitArraySize = initHeader->sh_size;
    }

    SectionHeader *finiHeader = getSectionHeader(kFiniArrayName);
    if (finiHeader != nullptr) {
      mFiniArrayAddr = finiHeader->sh_addr;
      mFiniArraySize = finiHeader->sh_size;
    }

    SectionHeader *tokenHeader = getSectionHeader(kTokenTableName);
    if (tokenHeader != nullptr) {
      mTokenDatabaseOffset = tokenHeader->sh_offset;
      mTokenDatabaseSize = tokenHeader->sh_size;
    }

    memoryFreeDram(mSectionHeadersPtr);
    mSectionHeadersPtr = nullptr;
    mNumSectionHeaders = 0;
    memoryFreeDram(mSectionNamesPtr);
    mSectionNamesPtr = nullptr;
    mSectionNamesSize = 0;
  }

  mBinary = nullptr;
  mBinaryLen = 0;
  mDynamicStringTablePtr = nullptr;
  mDynamicStringTableSize = 0;
  mDynamicSymbolTablePtr = nullptr;
  mDynamicSymbolTableSize = 0;
}

void *NanoappLoader::findSymbolByName(const char *name) {
  if (mDynamicSymbolTablePtr == nullptr) {
    return nullptr;
  }

  for (size_t offset = 0; offset < mDynamicSymbolTableSize;
       offset += sizeof(ElfSym)) {
    ElfSym *currSym =
        reinterpret_cast<ElfSym *>(mDynamicSymbolTablePtr + offset);
    const char *symbolName = getDataName(currSym);

    if (strncmp(symbolName, name, strlen(name)) == 0) {
      return getSymbolTarget(currSym);
    }
  }
  return nullptr;
}

void NanoappLoader::registerAtexitFunction(struct AtExitCallback &cb) {
  if (!mAtexitFunctions.push_back(cb)) {
    LOG_OOM();
    gStaticInitFailure = true;
  }
}

bool NanoappLoader::callInitArray() {
  // Wipe caches before calling init array to ensure initializers are not in
  // the data cache.
  mMapping.wipeCache();

  bool success = true;
  // Sets global variable used by atexit in case it's invoked as part of
  // initializing static data.
  gCurrentlyLoadingNanoapp = this;

  // TODO(b/151847750): ELF can have other sections like .init, .preinit, .fini
  // etc. Be sure to look for those if they end up being something that should
  // be supported for nanoapps.
  if (mInitArraySize > 0) {
    if (!mMapping.isValidVa(mInitArrayAddr) ||
        mInitArraySize > ~static_cast<ElfAddr>(0) - mInitArrayAddr ||
        !mMapping.isValidVa(mInitArrayAddr + mInitArraySize - 1)) {
      LOGE("init_array is out of bounds");
      success = false;
    } else {
      LOGV("Parsing %zu init functions",
           static_cast<size_t>(mInitArraySize) / sizeof(uintptr_t));
      auto initArray = mMapping.getPhyAddrOf(mInitArrayAddr);
      uintptr_t offset = 0;
      while (offset < mInitArraySize) {
        auto *funcPtr = reinterpret_cast<ElfAddr *>(initArray + offset);
        auto initFunction = static_cast<uintptr_t>(*funcPtr);
        LOGV("Invoking init function at 0x%p", funcPtr);
        ((void (*)())initFunction)();
        offset += sizeof(initFunction);
        if (gStaticInitFailure) {
          success = false;
          break;
        }
      }
    }
  }

  //! Reset global state so it doesn't leak into the next load.
  gCurrentlyLoadingNanoapp = nullptr;
  gStaticInitFailure = false;
  return success;
}

uintptr_t NanoappLoader::roundDownToAlign(uintptr_t virtualAddr,
                                          size_t alignment) {
  return alignment == 0 ? virtualAddr : virtualAddr & -alignment;
}

void NanoappLoader::freeAllocatedData() {
  memoryFreeDram(mSectionHeadersPtr);
  mSectionHeadersPtr = nullptr;
  memoryFreeDram(mSectionNamesPtr);
  mSectionNamesPtr = nullptr;
  mDynamicSymbolTablePtr = nullptr;
  mDynamicSymbolTableSize = 0;
}

bool NanoappLoader::verifyElfHeader() {
  if (mBinaryLen < sizeof(ElfHeader)) {
    LOGE("Binary is too small to contain an ELF header");
    return false;
  }
  ElfHeader *elfHeader = getElfHeader();
  if (elfHeader != nullptr && (elfHeader->e_ident[EI_MAG0] == ELFMAG0) &&
      (elfHeader->e_ident[EI_MAG1] == ELFMAG1) &&
      (elfHeader->e_ident[EI_MAG2] == ELFMAG2) &&
      (elfHeader->e_ident[EI_MAG3] == ELFMAG3) &&
      (elfHeader->e_ehsize == sizeof(ElfHeader)) &&
      (elfHeader->e_phentsize == sizeof(ProgramHeader)) &&
      (elfHeader->e_shentsize == sizeof(SectionHeader)) &&
      (elfHeader->e_shstrndx < elfHeader->e_shnum) &&
      (elfHeader->e_version == EV_CURRENT) &&
      (elfHeader->e_machine == CHRE_LOADER_ARCH) &&
      (elfHeader->e_type == ET_DYN)) {
    return true;
  }
  return false;
}

bool NanoappLoader::verifyProgramHeaders() {
  // This is a minimal check for now -
  // there should be at least one load segment.
  for (size_t i = 0; i < getProgramHeaderArraySize(); ++i) {
    if (getProgramHeaderArray()[i].p_type == PT_LOAD) {
      return true;
    }
  }
  LOGE("No load segment found");
  return false;
}

const char *NanoappLoader::getSectionHeaderName(size_t headerOffset) {
  if (headerOffset == 0 || headerOffset >= mSectionNamesSize) {
    return "";
  }

  return &mSectionNamesPtr[headerOffset];
}

NanoappLoader::SectionHeader *NanoappLoader::getSectionHeader(
    const char *headerName) {
  SectionHeader *rv = nullptr;
  for (size_t i = 0; i < mNumSectionHeaders; ++i) {
    const char *name = getSectionHeaderName(mSectionHeadersPtr[i].sh_name);
    if (strncmp(name, headerName, strlen(headerName)) == 0) {
      rv = &mSectionHeadersPtr[i];
      break;
    }
  }
  return rv;
}

ProgramHeader *NanoappLoader::getProgramHeaderArray() {
  return reinterpret_cast<ProgramHeader *>(mBinary + getElfHeader()->e_phoff);
}

size_t NanoappLoader::getProgramHeaderArraySize() {
  return getElfHeader()->e_phnum;
}

bool NanoappLoader::verifyDynamicTables() {
  SectionHeader *dynamicStringTablePtr = getSectionHeader(kDynstrTableName);
  if (dynamicStringTablePtr == nullptr) {
    LOGE("Failed to find table %s", kDynstrTableName);
    return false;
  }
  if (dynamicStringTablePtr->sh_offset > mBinaryLen ||
      dynamicStringTablePtr->sh_size >
          mBinaryLen - dynamicStringTablePtr->sh_offset) {
    LOGE("Dynamic string table is out of bounds");
    return false;
  }
  mDynamicStringTablePtr =
      reinterpret_cast<char *>(mBinary + dynamicStringTablePtr->sh_offset);
  mDynamicStringTableSize = dynamicStringTablePtr->sh_size;

  SectionHeader *dynamicSymbolTablePtr = getSectionHeader(kDynsymTableName);
  if (dynamicSymbolTablePtr == nullptr) {
    LOGE("Failed to find table %s", kDynsymTableName);
    return false;
  }
  if (dynamicSymbolTablePtr->sh_offset > mBinaryLen ||
      dynamicSymbolTablePtr->sh_size >
          mBinaryLen - dynamicSymbolTablePtr->sh_offset) {
    LOGE("Dynamic symbol table is out of bounds");
    return false;
  }
  mDynamicSymbolTablePtr = (mBinary + dynamicSymbolTablePtr->sh_offset);
  mDynamicSymbolTableSize = dynamicSymbolTablePtr->sh_size;

  return true;
}

bool NanoappLoader::copyAndVerifyHeaders() {
  // Verify the ELF Header
  if (!verifyElfHeader()) {
    LOGE("ELF header is invalid");
    return false;
  }

  ElfHeader *elfHeader = getElfHeader();

  // Verify Program Headers
  if (elfHeader->e_phoff > mBinaryLen ||
      (elfHeader->e_phnum * sizeof(ProgramHeader)) >
          mBinaryLen - elfHeader->e_phoff) {
    LOGE("Program headers are out of bounds");
    return false;
  }
  if (!verifyProgramHeaders()) {
    LOGE("Program headers are invalid");
    return false;
  }

  // Load Section Headers
  if (elfHeader->e_shoff > mBinaryLen ||
      (elfHeader->e_shnum * sizeof(SectionHeader)) >
          mBinaryLen - elfHeader->e_shoff) {
    LOGE("Section headers are out of bounds");
    return false;
  }
  size_t sectionHeaderSizeBytes = sizeof(SectionHeader) * elfHeader->e_shnum;
  mSectionHeadersPtr =
      static_cast<SectionHeader *>(memoryAllocDram(sectionHeaderSizeBytes));
  if (mSectionHeadersPtr == nullptr) {
    LOG_OOM();
    return false;
  }
  memcpy(mSectionHeadersPtr, (mBinary + elfHeader->e_shoff),
         sectionHeaderSizeBytes);
  mNumSectionHeaders = elfHeader->e_shnum;

  // Load section header names
  SectionHeader &stringSection = mSectionHeadersPtr[elfHeader->e_shstrndx];
  size_t sectionSize = stringSection.sh_size;
  if (stringSection.sh_offset > mBinaryLen ||
      sectionSize > mBinaryLen - stringSection.sh_offset) {
    LOGE("Section string table is out of bounds");
    return false;
  }
  mSectionNamesSize = sectionSize;
  mSectionNamesPtr = static_cast<char *>(memoryAllocDram(sectionSize));
  if (mSectionNamesPtr == nullptr) {
    LOG_OOM();
    return false;
  }
  memcpy(mSectionNamesPtr, mBinary + stringSection.sh_offset, sectionSize);

  // Verify dynamic symbol table
  if (!verifyDynamicTables()) {
    LOGE("Failed to verify dynamic tables");
    return false;
  }

  return true;
}

bool NanoappLoader::createMappings() {
  // ELF needs pt_load segments to be in contiguous ascending order of
  // virtual addresses. So the first and last segs can be used to
  // calculate the entire address span of the image.
  ProgramHeader *programHeaderArray = getProgramHeaderArray();
  size_t numProgramHeaders = getProgramHeaderArraySize();
  const ProgramHeader *first = &programHeaderArray[0];
  const ProgramHeader *last = &programHeaderArray[numProgramHeaders - 1];

  // Find first load segment
  while (first->p_type != PT_LOAD && first <= last) {
    ++first;
  }
  if (first->p_type != PT_LOAD) {
    LOGE("Unable to find any load segments in the binary");
    return false;
  }

  // Verify that the first load segment has a program header
  // first byte of a valid load segment can't be greater than the
  // program header offset
  bool valid =
      (first->p_offset < getElfHeader()->e_phoff) &&
      (first->p_filesz >=
       (getElfHeader()->e_phoff + (numProgramHeaders * sizeof(ProgramHeader))));
  if (!valid) {
    LOGE("Load segment program header validation failed");
    return false;
  }

  // Get the last load segment
  while (last > first && last->p_type != PT_LOAD) --last;

  return mMapping.construct(first, last, mIsTcmBinary, mBinary, mBinaryLen);
}

NanoappLoader::ElfSym *NanoappLoader::getDynamicSymbol(
    size_t posInSymbolTable) {
  size_t numElements = mDynamicSymbolTableSize / sizeof(ElfSym);
  CHRE_ASSERT(posInSymbolTable < numElements);
  if (posInSymbolTable < numElements) {
    return reinterpret_cast<ElfSym *>(
        &mDynamicSymbolTablePtr[posInSymbolTable * sizeof(ElfSym)]);
  }
  LOGE("Symbol index %zu is out of bound %zu", posInSymbolTable, numElements);
  return nullptr;
}

const char *NanoappLoader::getDataName(const ElfSym *symbol) {
  if (mDynamicStringTablePtr == nullptr || symbol == nullptr ||
      symbol->st_name >= mDynamicStringTableSize) {
    return nullptr;
  }
  return &mDynamicStringTablePtr[symbol->st_name];
}

void *NanoappLoader::getSymbolTarget(const ElfSym *symbol) {
  if (symbol == nullptr || symbol->st_shndx == SHN_UNDEF) {
    return nullptr;
  }
  return reinterpret_cast<void *>(mMapping.getPhyAddrOf(symbol->st_value));
}

void *NanoappLoader::resolveData(size_t posInSymbolTable) {
  const ElfSym *symbol = getDynamicSymbol(posInSymbolTable);
  const char *dataName = getDataName(symbol);
  if (dataName == nullptr) {
    LOGV("Resolving %s failed", dataName);
    return nullptr;
  }
  void *target = findExportedSymbol(dataName);
  if (target == nullptr) {
    target = getSymbolTarget(symbol);
  }
  if (target == nullptr) {
    LOGE("Unable to find symbol %s", dataName);
  } else {
    LOGV("Symbol %s is found at 0x%p", dataName, target);
  }
  return target;
}

NanoappLoader::DynamicHeader *NanoappLoader::getDynamicHeader() {
  DynamicHeader *dyn = nullptr;
  ProgramHeader *programHeaders = getProgramHeaderArray();
  for (size_t i = 0; i < getProgramHeaderArraySize(); ++i) {
    if (programHeaders[i].p_type == PT_DYNAMIC) {
      dyn = reinterpret_cast<DynamicHeader *>(programHeaders[i].p_offset +
                                              mBinary);
      break;
    }
  }
  return dyn;
}

NanoappLoader::ProgramHeader *NanoappLoader::getFirstRoSegHeader() {
  // return the first read only segment found
  ProgramHeader *ro = nullptr;
  ProgramHeader *programHeaders = getProgramHeaderArray();
  for (size_t i = 0; i < getProgramHeaderArraySize(); ++i) {
    if (!(programHeaders[i].p_flags & PF_W)) {
      ro = &programHeaders[i];
      break;
    }
  }
  return ro;
}

NanoappLoader::ElfWord NanoappLoader::getDynEntry(DynamicHeader *dyn,
                                                  int field) {
  ElfWord rv = 0;
  if (dyn == nullptr) {
    return rv;
  }

  size_t dynCount = 0;
  ProgramHeader *programHeaders = getProgramHeaderArray();
  for (size_t i = 0; i < getProgramHeaderArraySize(); ++i) {
    if (programHeaders[i].p_type == PT_DYNAMIC) {
      dynCount = programHeaders[i].p_filesz / sizeof(DynamicHeader);
      break;
    }
  }

  for (size_t i = 0; i < dynCount && dyn->d_tag != DT_NULL; ++i) {
    if (dyn->d_tag == field) {
      rv = dyn->d_un.d_val;
      break;
    }
    ++dyn;
  }

  return rv;
}

bool NanoappLoader::fixRelocations() {
  DynamicHeader *dyn = getDynamicHeader();
  if (dyn == nullptr) {
    LOGE("Dynamic headers are missing from shared object");
  }
  if (relocateTable(dyn, DT_RELA) && relocateTable(dyn, DT_REL)) {
    return true;
  }
  LOGE("Unable to resolve all symbols in the binary");
  return false;
}

void NanoappLoader::callAtexitFunctions() {
  while (!mAtexitFunctions.empty()) {
    struct AtExitCallback cb = mAtexitFunctions.back();
    if (cb.arg.has_value()) {
      LOGV("Calling __cxa_atexit at %p, arg %p", cb.func1, cb.arg.value());
      cb.func1(cb.arg.value());
    } else {
      LOGV("Calling atexit at %p", cb.func0);
      cb.func0();
    }
    mAtexitFunctions.pop_back();
  }
}

void NanoappLoader::callTerminatorArray() {
  if (mFiniArraySize > 0) {
    if (!mMapping.isValidVa(mFiniArrayAddr) ||
        mFiniArraySize > ~static_cast<ElfAddr>(0) - mFiniArrayAddr ||
        !mMapping.isValidVa(mFiniArrayAddr + mFiniArraySize - 1)) {
      LOGE("fini_array is out of bounds");
    } else {
      LOGV("Parsing %zu fini_array functions",
           static_cast<size_t>(mFiniArraySize));
      auto finiArray = mMapping.getPhyAddrOf(mFiniArrayAddr);
      uintptr_t offset = 0;
      while (offset < mFiniArraySize) {
        auto *funcPtr = reinterpret_cast<ElfAddr *>(finiArray + offset);
        auto finiFunction = static_cast<uintptr_t>(*funcPtr);
        LOGV("Invoking fini function at 0x%p", funcPtr);
        ((void (*)())finiFunction)();
        offset += sizeof(finiFunction);
      }
    }
  }
}

void NanoappLoader::getTokenDatabaseSectionInfo(uint32_t *offset,
                                                size_t *size) {
  if (mTokenDatabaseSize != 0) {
    *size = mTokenDatabaseSize;
    *offset = mTokenDatabaseOffset;
  } else {
    *size = 0;
    *offset = 0;
  }
}

}  // namespace chre
