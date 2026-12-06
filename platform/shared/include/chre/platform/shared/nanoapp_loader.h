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

#ifndef CHRE_PLATFORM_SHARED_NANOAPP_LOADER_H_
#define CHRE_PLATFORM_SHARED_NANOAPP_LOADER_H_

#include <cinttypes>

#include "chre/platform/shared/loader_util.h"
#include "chre/platform/shared/memory.h"
#include "chre/util/dynamic_vector.h"
#include "chre/util/fixed_size_vector.h"
#include "chre/util/optional.h"
#include "chre/variant/config.h"

namespace chre {

/**
 * @struct:
 *   AtExitCallback
 *
 * @description:
 *   Store callback information for both atexit and __cxa_atexit.
 *
 * @fields:
 *   func0 ::
 *     Callback function for atexit (no arg).
 *
 *   func1 ::
 *     Callback function for __cxa_atexit (one arg).
 *
 *   arg ::
 *     Optional arg for __cxa_atexit only.
 */
struct AtExitCallback {
  union {
    void (*func0)(void);
    void (*func1)(void *);
  };
  Optional<void *> arg;

  AtExitCallback(void (*func)(void)) {
    func0 = func;
  }

  AtExitCallback(void (*func)(void *), void *a) {
    func1 = func;
    arg = a;
  }
};

/**
 * Provides dynamic loading support for nanoapps on FreeRTOS-based platforms.
 * At a high level, this class is responsible for mapping the provided binary
 * into CHRE's address space, relocating and resolving symbols, and initializing
 * and freeing static data.
 */
class NanoappLoader {
 public:
  using DynamicHeader = ElfW(Dyn);
  using ElfAddr = ElfW(Addr);
  using ElfHeader = ElfW(Ehdr);
  using ElfRel = ElfW(Rel);  // Relocation table entry,
  // in section of type SHT_REL
  using ElfRela = ElfW(Rela);
  using ElfSym = ElfW(Sym);
  using ElfWord = ElfW(Word);
  using ElfOff = ElfW(Off);
  using ProgramHeader = ElfW(Phdr);
  using SectionHeader = ElfW(Shdr);

  /**
   * A struct representing a loadable segment in the ELF binary.
   */
  struct LoadableSegment {
    /** The physical address of the segment mapped into the memory. */
    ElfAddr pAddr;

    /** The memory size of the segment. */
    ElfWord memSize;

    /**
     * The permissions of the segment, a bitwise combination of read (4), write
     * (2), and execute (1).
     */
    ElfWord permission;

    LoadableSegment(ElfAddr addr, ElfWord size, ElfWord perms)
        : pAddr(addr), memSize(size), permission(perms) {}
  };

  /** The maximum number of loadable segments. */
  static constexpr size_t kMaxLoadableSegments = NANOAPP_MAX_LOADABLE_SEGMENTS;

  NanoappLoader() = delete;

  /**
   * Factory method to create a NanoappLoader Instance after loading
   * the buffer containing the ELF binary.
   *
   * @param elfInput Buffer containing the elf file
   * @param mapIntoTcm Indicates whether the elfBinary should be mapped into
   *     tightly coupled memory.
   * @return Class instance on successful load and verification,
   *     nullptr otherwise.
   */
  static NanoappLoader *create(void *elfInput, size_t elfLen, bool mapIntoTcm);

  /**
   * Closes and destroys the NanoappLoader instance.
   *
   * @param loader A non-null pointer to the loader that must be destroyed.
   */
  static void destroy(NanoappLoader *loader);

  /**
   * Attempts to locate the exported symbol specified by the given function
   * name.
   *
   * @param name A null-terminated char array that is the name of the function
   *     to be found.
   * @return The address of the function. nullptr if not found.
   */
  static void *findExportedSymbol(const char *name);

  /**
   * Method for pointer lookup by symbol name. Only function pointers
   * are currently supported.
   *
   * @return function pointer on successful lookup, nullptr otherwise
   */
  void *findSymbolByName(const char *name);

  /**
   * Registers a function provided through atexit during static initialization
   * that should be called prior to unloading a nanoapp.
   *
   * @param callback Callback info that should be invoked prior to unloading a
   *     nanoapp.
   */
  void registerAtexitFunction(struct AtExitCallback &cb);

  /**
   * Rounds the given address down to the closest alignment boundary.
   *
   * The alignment follows ELF's p_align semantics:
   *
   * [p_align] holds the value to which the segments are aligned in memory and
   * in the file. Loadable process segments must have congruent values for
   * p_vaddr and p_offset, modulo the page size. Values of zero and one mean no
   * alignment is required. Otherwise, p_align should be a positive, integral
   * power of two, and p_vaddr should equal p_offset, modulo p_align.
   *
   * @param virtualAddr The address to be rounded.
   * @param alignment Alignment to which the address is rounded to.
   * @return An address that is a multiple of the platform's alignment and is
   *     less than or equal to virtualAddr.
   */
  static uintptr_t roundDownToAlign(uintptr_t virtualAddr, size_t alignment);

  /**
   * Find if a token database exists in the nanoapp ELF binary and pass the
   * database offset and database size to the caller.
   *
   * @param offset Pointer to the size offset of the token database from the
   * start of the address of the ELF binary in bytes.
   * @param size Pointer to the size of the token database section in the ELF
   * binary in bytes.
   */
  void getTokenDatabaseSectionInfo(uint32_t *offset, size_t *size);

  const FixedSizeVector<LoadableSegment, kMaxLoadableSegments> &
  getLoadableSegments() {
    return mMapping.getLoadableSegments();
  }

  /**
   * Invokes all initialization functions in .init_array segment.
   *
   * @return true if static initialization succeeded.
   */
  bool callInitArray();

  /**
   * Clears pointers to the nanoapp binary and frees memory allocated for
   * section headers and names.
   *
   * This is explicitly called by the platform after the loadable segments
   * have been copied to execution memory, but before the original ELF buffer
   * is destroyed. It caches necessary metadata (e.g. .init_array), then
   * aggressively frees the section header and name arrays to save memory.
   */
  void clearBinaryPointersAndSizes();

 private:
  /**
   * A class that handles the allocation, mapping, and management of memory
   * segments for a nanoapp.
   */
  class MemoryMapping {
   public:
    MemoryMapping() = default;

    ~MemoryMapping() {
      LOGV("Freeing nanoapp memory mapping for size: %zu", mMemorySpan);
      if (mIsInTcm) {
        nanoappBinaryFree(mAddr);
      } else {
        nanoappBinaryDramFree(mAddr);
      }
    }

    /**
     * Gets the physical address corresponding to a virtual address.
     *
     * @param vAddr The virtual address to translate.
     * @return The corresponding physical address, or 0 if the virtual address
     * is not found.
     */
    [[nodiscard]] ElfAddr getPhyAddrOf(ElfAddr vAddr) const {
      return reinterpret_cast<ElfAddr>(mAddr) - mStartingVa + vAddr;
    }

    /**
     * Replaces the value at a given virtual address.
     *
     * @param vAddr The virtual address to modify.
     * @param value The new value to write.
     */
    void replace(ElfAddr vAddr, ElfAddr value) const {
      auto phyAddr = reinterpret_cast<ElfAddr *>(getPhyAddrOf(vAddr));
      *phyAddr = value;
    }

    /** Gets a const reference to the vector of loadable segments. */
    const FixedSizeVector<LoadableSegment, kMaxLoadableSegments> &
    getLoadableSegments() {
      return mSegments;
    }

    /**
     * Returns true if the virtual address is within the valid range, false
     * otherwise.
     */
    [[nodiscard]] bool isValidVa(ElfAddr vAddr) const {
      return vAddr >= mStartingVa && vAddr < mStartingVa + mMemorySpan;
    }

    /**
     * Constructs the memory mapping from program headers.
     *
     * Allocates memory and copies loadable segments from the ELF binary.
     *
     * @param first Pointer to the first program header.
     * @param last Pointer to the last program header.
     * @param isInTcm True if the binary should be mapped into TCM, false
     *     otherwise.
     * @param binary Pointer to the start of the ELF binary.
     * @return True on success, false otherwise.
     */
    bool construct(const ProgramHeader *first, const ProgramHeader *last,
                   bool isInTcm, uint8_t *binary, size_t binaryLen);

    /** Wipes the system caches for the mapped memory. */
    void wipeCache() const;

   private:
    /** Vector of loadable segments. */
    FixedSizeVector<LoadableSegment, kMaxLoadableSegments> mSegments{};

    /** Pointer to the allocated memory. */
    uint8_t *mAddr = nullptr;

    /** The virtual address of the first loadable segment's starting page
     * boundary. */
    ElfAddr mStartingVa = 0;

    /** The total memory span of the mapped memory. */
    size_t mMemorySpan = 0;

    /** True if the binary is mapped into TCM, false otherwise. */
    bool mIsInTcm = false;
  };

  explicit NanoappLoader(void *elfInput, size_t elfLen, bool mapIntoTcm) {
    mBinary = static_cast<uint8_t *>(elfInput);
    mBinaryLen = elfLen;
    mIsTcmBinary = mapIntoTcm;
  }

  /**
   * Opens the ELF binary. This maps the binary into memory, resolves symbols,
   * and invokes any static initializers.
   *
   * <p>This function must be called before any symbol-finding functions.
   *
   * @return true if all required opening steps were completed.
   */
  bool open();

  /**
   * Closes the loader, freeing any state associated with the loaded ELF binary
   * and unmapping it from memory. Prior to unmapping from memory, any static
   * termination functions will be invoked.
   */
  void close();

  /** Name of various segments in the ELF that need to be looked up. */
  static constexpr const char *kDynsymTableName = ".dynsym";
  static constexpr const char *kDynstrTableName = ".dynstr";
  static constexpr const char *kInitArrayName = ".init_array";
  static constexpr const char *kFiniArrayName = ".fini_array";
  static constexpr const char *kTokenTableName = ".pw_tokenizer.entries";

  /** Pointer to the table of all the section names. */
  char *mSectionNamesPtr = nullptr;

  /** Size of the section names table. */
  size_t mSectionNamesSize = 0;

  /** Pointer to the table of dynamic symbol names for defined symbols. */
  char *mDynamicStringTablePtr = nullptr;

  /** Size of the dynamic string table. */
  size_t mDynamicStringTableSize = 0;

  /** Pointer to the table of dynamic symbol information for defined symbols. */
  uint8_t *mDynamicSymbolTablePtr = nullptr;

  /** Pointer to the array of section header entries. */
  SectionHeader *mSectionHeadersPtr = nullptr;

  /** Number of SectionHeaders pointed to by mSectionHeadersPtr. */
  size_t mNumSectionHeaders = 0;

  /** Size of the data pointed to by mDynamicSymbolTablePtr. */
  size_t mDynamicSymbolTableSize = 0;

  /** The ELF that is being mapped into the system which will be invalid after
   * open returns. */
  uint8_t *mBinary = nullptr;

  /** The length of the ELF binary */
  size_t mBinaryLen = 0;

  /** Loadable segments that are mapped into the memory. */
  MemoryMapping mMapping;

  /**
   * Dynamic vector containing functions that should be invoked prior to
   * unloading this nanoapp. Note that functions are stored in the order they
   * were added and should be called in reverse.
   */
  DynamicVector<AtExitCallback> mAtexitFunctions;

  /** Whether this loader instance is managing a TCM nanoapp binary. */
  bool mIsTcmBinary = false;

  /** Cache of the .init_array properties */
  size_t mInitArrayAddr = 0;
  size_t mInitArraySize = 0;

  /** Cache of the .fini_array properties */
  size_t mFiniArrayAddr = 0;
  size_t mFiniArraySize = 0;

  /** Cache of the token database properties */
  uint32_t mTokenDatabaseOffset = 0;
  size_t mTokenDatabaseSize = 0;

  /**
   * Invokes all functions registered via atexit during static initialization.
   */
  void callAtexitFunctions();

  /**
   * Invokes all termination functions in the .fini_array segment.
   */
  void callTerminatorArray();

  /**
   * Allocates memory for all load segments that need to be mapped into virtual
   * memory and copies the load segments into the newly allocated memory.
   *
   * @return true if the memory for mapping was allocated and the load segments
   *     were formatted correctly.
   */
  bool createMappings();

  /**
   * Copies various sections and headers from the ELF while verifying that they
   * match the ELF format specification.
   *
   * @return true if all data was copied and verified.
   */
  bool copyAndVerifyHeaders();

  /**
   * Resolves all relocated symbols located in the DT_REL table.
   *
   * @return true if all relocated symbols were resolved.
   */
  bool fixRelocations();

  /**
   * Resolves entries in the Global Offset Table (GOT) to facility the ELF's
   * compiled using position independent code (PIC).
   *
   * @return true if all symbols were resolved.
   */
  bool resolveGot();

  /**
   * Verifies the ELF header has correct values based on the ELF spec.
   *
   * @return true if the header passed verification.
   */
  bool verifyElfHeader();

  /**
   * Verifies basic information about program headers.
   *
   * @return true if the headers passed verification.
   */
  bool verifyProgramHeaders();

  /**
   * Verifies basic information about section headers.
   *
   * @return true if the headers passed verification.
   */
  bool verifySectionHeaders();

  /**
   * Retrieves the symbol at the given position in the symbol table.
   *
   * @param posInSymbolTable The position in the symbol table where information
   *     about the symbol can be found.
   * @return The symbol or nullptr if not found.
   */
  ElfSym *getDynamicSymbol(size_t posInSymbolTable);

  /**
   * Retrieves the symbol name.
   *
   * @param symbol A pointer to the symbol.
   * @return The symbol's name or nullptr if not found.
   */
  const char *getDataName(const ElfSym *symbol);

  /**
   * Retrieves the target address of the symbol.
   *
   * @param symbol A pointer to the symbol.
   * @return The target address or nullptr if the symbol is not defined.
   */
  void *getSymbolTarget(const ElfSym *symbol);

  /**
   * Retrieves the name of the section header located at the given offset in
   * the section name table.
   *
   * @param headerOffset The offset in the section names table where the
   * header is located.
   * @return The section's name or the empty string if the offset is 0.
   */
  const char *getSectionHeaderName(size_t headerOffset);

  /**
   * Frees any data that was allocated as part of loading the ELF into memory.
   */
  void freeAllocatedData();

  /**
   * Resolves the address of an undefined symbol located at the given position
   * in the symbol table. This symbol must be defined and exposed by the given
   * platform in order for it to be resolved successfully.
   *
   * @param posInSymbolTable The position of the undefined symbol in the symbol
   *     table.
   * @return The address of the resolved symbol. nullptr if not found.
   */
  void *resolveData(size_t posInSymbolTable);

  /**
   * @return The address for the dynamic segment. nullptr if not found.
   */
  DynamicHeader *getDynamicHeader();

  /**
   * @return The address of the first read-only segment. nullptr if not found.
   */
  ProgramHeader *getFirstRoSegHeader();

  /**
   * Retrieves the section header with the given name.
   *
   * @param headerName The name of the section header to find.
   * @return The address of the section. nullptr if not found.
   */
  SectionHeader *getSectionHeader(const char *headerName);

  /**
   * @return The ELF header for the binary being loaded. nullptr if it doesn't
   *    exist or no binary is being loaded.
   */
  ElfHeader *getElfHeader() {
    return reinterpret_cast<ElfHeader *>(mBinary);
  }

  /**
   * @return The array of program headers for the binary being loaded. nullptr
   *    if it doesn't exist or no binary is being loaded.
   */
  ProgramHeader *getProgramHeaderArray();

  /**
   * @return The size of the array of program headers for the binary being
   *    loaded. 0 if it doesn't exist or no binary is being loaded.
   */
  size_t getProgramHeaderArraySize();

  /**
   * Verifies dynamic tables that must exist in the ELF header.
   *
   * @return true if all the required tables exist, otherwise false.
   */
  bool verifyDynamicTables();

  /**
   * Returns the first entry in the dynamic header that has a tag that matches
   * the given field.
   *
   * @param dyn The dynamic header for the binary.
   * @param field The field to be searched for.
   * @return The value found at the entry. 0 if the entry isn't found.
   */
  ElfWord getDynEntry(DynamicHeader *dyn, int field);

  /**
   * Handle relocation for entries in the specified table.
   *
   * <p> this function must return true if the table is not required or is
   * empty. If the entry is present when not expected, it must return false.
   *
   * @param dyn The dynamic header for the binary.
   * @param tableTag The dynamic tag (DT_x) of the relocation table.
   * @return True if success or unsupported, false if failure.
   */
  bool relocateTable(DynamicHeader *dyn, int tableTag);
};

}  // namespace chre

#endif  // CHRE_PLATFORM_SHARED_NANOAPP_LOADER_H_
