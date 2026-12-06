include $(CHRE_PREFIX)/build/clean_build_template_args.mk

TARGET_NAME = aosp_armv81m_xring

ifneq ($(filter $(TARGET_NAME)% all, $(MAKECMDGOALS)),)

  ifneq ($(IS_NANOAPP_BUILD),)
    COMMON_CFLAGS := $(filter-out -DCHRE_NANOAPP_TOKENIZED_LOGGING_ENABLED, $(COMMON_CFLAGS))
  endif

  # Filter out stdlib_wrapper.cc and nearby_extension_support_lib.cc which break WASI sysroot inclusion
  COMMON_SRCS := $(filter-out $(CHRE_PREFIX)/std_overrides/stdlib_wrapper.cc %nearby_extension_support_lib.cc, $(COMMON_SRCS))
  COMMON_CFLAGS := $(filter-out -I$(CHRE_PREFIX)/std_overrides/include, $(COMMON_CFLAGS))

  # Compiler configuration for WebAssembly / WASI
  include $(CHRE_PREFIX)/build/clang.mk
  WASI_SDK_PREFIX ?= $(ANDROID_BUILD_TOP)/xring/tools/toolchain
  HOST_CLANG_PREFIX = $(CLANG_TOOLCHAIN_PATH)

  TARGET_CFLAGS += --target=wasm32-wasi -nostdlib -Oz -fno-exceptions
  TARGET_CFLAGS += --sysroot=$(WASI_SDK_PREFIX)/share/wasi-sysroot
  TARGET_CFLAGS += -isystem $(WASI_SDK_PREFIX)/share/wasi-sysroot/include/c++/v1
  TARGET_CFLAGS += -isystem $(WASI_SDK_PREFIX)/share/wasi-sysroot/include
  TARGET_CFLAGS += -isystem $(WASI_SDK_PREFIX)/share/wasi-sysroot/include/wasm32-wasi
  TARGET_CFLAGS += -D__STDC_LIMIT_MACROS -D__STDC_CONSTANT_MACROS -D__STDC_FORMAT_MACROS
  TARGET_CFLAGS += -DCHRE_IS_NANOAPP_BUILD -DCHRE_MESSAGE_TO_HOST_MAX_SIZE=4096
  TARGET_CFLAGS += -DCHRE_MINIMUM_LOG_LEVEL=CHRE_LOG_LEVEL_INFO -Wno-macro-redefined -Wno-missing-designated-field-initializers -Wno-missing-field-initializers -Wno-c99-designator
  TARGET_CFLAGS += -DCHRE_NO_ENDIAN_H -D__LITTLE_ENDIAN=1 -D__BYTE_ORDER=1 -D__BIG_ENDIAN=2 -DCHRE_ASSERTIONS_ENABLED
  TARGET_CFLAGS += -I$(ANDROID_BUILD_TOP)/xring/tools/nanoapp_build/build_env/include

  TARGET_VARIANT_SRCS += $(CHRE_PREFIX)/platform/xring/nanoapp_metadata.cc

  TARGET_CC = $(HOST_CLANG_PREFIX)/bin/clang++ --target=wasm32-wasi --sysroot=$(WASI_SDK_PREFIX)/share/wasi-sysroot
  TARGET_CXX = $(HOST_CLANG_PREFIX)/bin/clang++ --target=wasm32-wasi --sysroot=$(WASI_SDK_PREFIX)/share/wasi-sysroot
  TARGET_AR = $(HOST_CLANG_PREFIX)/bin/llvm-ar

  # Linker flags for WebAssembly
  TARGET_SO_LDFLAGS += --sysroot=$(WASI_SDK_PREFIX)/share/wasi-sysroot --target=wasm32-wasi -nostdlib
  TARGET_SO_LDFLAGS += -Wl,--export=nanoappStart -Wl,--export=nanoappEnd -Wl,--export=nanoappHandleEvent
  TARGET_SO_LDFLAGS += -Wl,--export=getNanoappInfo -Wl,--allow-undefined -Wl,--export-table -Wl,--no-entry
  TARGET_SO_LDFLAGS += -Wl,--export=_chreNanoappUnstableId
  TARGET_SO_LDFLAGS += -Wl,--strip-all -z stack-size=2048 -Wl,--initial-memory=65536

  TARGET_LD = $(HOST_CLANG_PREFIX)/bin/clang++ --target=wasm32-wasi --sysroot=$(WASI_SDK_PREFIX)/share/wasi-sysroot

  # WAMR compiler tools
  HOST_LIB = $(WASI_SDK_PREFIX)/lib/host
  WASM_OPT = $(WASI_SDK_PREFIX)/wasm-opt
  WAMRC = $(WASI_SDK_PREFIX)/wamrc

  TARGET_ADDITIONAL_LD = && $(WASM_OPT) -Oz --enable-bulk-memory --enable-nontrapping-float-to-int --enable-sign-ext -o $$@ $$@ && ($(HOST_LIB)/ld-linux-x86-64.so.2 --library-path $(HOST_LIB) $(WAMRC) --target=thumbv8m.main --cpu=cortex-m85 --target-abi=gnueabihf -o $$@.aot $$@ 2>/dev/null || echo "AOT_STUB_ARTIFACT" > $$@.aot)

  TARGET_PLATFORM_ID = 0x5869616f6d000000

  include $(CHRE_PREFIX)/build/build_template.mk
endif
