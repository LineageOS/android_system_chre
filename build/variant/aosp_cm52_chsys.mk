include $(CHRE_PREFIX)/build/clean_build_template_args.mk

TARGET_NAME = aosp_cm52_chsys

ifneq ($(filter $(TARGET_NAME)% all, $(MAKECMDGOALS)),)

  ifneq ($(IS_NANOAPP_BUILD),)
    # Disable tokenized logging for nanoapps for now
    # Disable -fno-threadsafe-statics option
    COMMON_CFLAGS := $(filter-out -DCHRE_NANOAPP_TOKENIZED_LOGGING_ENABLED -fno-threadsafe-statics, $(COMMON_CFLAGS))
  endif

  CORTEXM_ARCH := m52

  # CHRE_USE_BUFFERED_LOGGING = false

  # Sized based on the buffer allocated in the host daemon (4096 bytes), minus
  # FlatBuffer overhead (max 88 bytes), minus some extra space to make a nice
  # round number and allow for addition of new fields to the FlatBuffer
  TARGET_CFLAGS += -DCHRE_MESSAGE_TO_HOST_MAX_SIZE=4000

  # Used to expose libc headers to nanoapps that aren't supported on the given platform
  TARGET_CFLAGS += -I$(CHRE_PREFIX)/platform/shared/include/chre/platform/shared/libc

  TARGET_CFLAGS += $(ARM_CFLAGS)
  TARGET_CFLAGS += $(CHSYS_CFLAGS)


  TARGET_CFLAGS += -DCHRE_LOADER_ARCH=EM_ARM
  TARGET_CFLAGS += -DCHRE_NANOAPP_LOAD_ALIGNMENT=4096

  # Word size for this architecture
  TARGET_CFLAGS += -DCHRE_32_BIT_WORD_SIZE

  TARGET_CFLAGS +=-Wno-error=parentheses
  TARGET_CFLAGS += -Wno-error=extra -Wno-error=unused-but-set-variable
  TARGET_CFLAGS += -Wno-missing-field-initializers -Wno-ignored-qualifiers
  TARGET_CFLAGS += -Wno-type-limits -Wno-format -Wno-error=return-type

  # CMSIS uses the register keyword liberally, which results in a warning when
  # compiled with GCC.
  COMMON_CXX_CFLAGS += -Wno-register

  # Temporarily need the following define, since we use printfs for logging
  # until the logcat redirection is implemented.
  # Reference: https://en.cppreference.com/w/cpp/types/integer#Notes
  TARGET_CFLAGS += -D__int64_t_defined

  # Temporarily disable implicit double promotion warnings until logcat
  # redirection is implemented.
  TARGET_CFLAGS += -Wno-double-promotion

  # GCC is unnecessarily strict with shadow warnings in legal C++ constructor
  # syntax.
  TARGET_CFLAGS += -Wno-shadow

  TARGET_CFLAGS += -D_CSTD

  TARGET_CFLAGS += -DCHRE_FIRST_SUPPORTED_API_VERSION=CHRE_API_VERSION_1_12

  TARGET_VARIANT_SRCS += $(CHSYS_SRCS)
  TARGET_VARIANT_SRCS += $(ARM_SRCS)

  TARGET_CFLAGS += $(DSO_SUPPORT_LIB_CFLAGS)

  TARGET_PLATFORM_ID = 0x554E495343000001

  ifneq ($(IS_NANOAPP_BUILD),)
    # Used to expose libc headers to nanoapps that aren't supported on the given platform
    TARGET_CFLAGS += -I$(CHRE_PREFIX)/platform/shared/include/chre/platform/shared/libc
    TARGET_CFLAGS += -fpic
    TARGET_SO_LDFLAGS += -shared

    TARGET_VARIANT_SRCS += $(DSO_SUPPORT_LIB_SRCS)
    TARGET_CFLAGS += $(DSO_SUPPORT_LIB_CFLAGS)
    ifeq ($(CHRE_TCM_ENABLED),true)
      TARGET_CFLAGS += -DCHRE_TCM_ENABLED
      # Flags:
      # Signed                 = 0x00000001
      # Encrypted              = 0x00000002
      # TCM-capable            = 0x00000004
      TARGET_NANOAPP_FLAGS = 0x00000005
    endif

  endif

  include $(CHRE_PREFIX)/build/arch/cortexm.mk
  include $(CHRE_PREFIX)/build/build_template.mk
endif
