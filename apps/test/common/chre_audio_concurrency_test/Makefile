#
# CHRE Audio Concurrency Test Nanoapp Makefile
#

# Environment Checks ###########################################################
ifeq ($(CHRE_PREFIX),)
  ifneq ($(ANDROID_BUILD_TOP),)
    CHRE_PREFIX = $(ANDROID_BUILD_TOP)/system/chre
  else
    $(error "You must run 'lunch' to setup ANDROID_BUILD_TOP, or explicitly \
    define the CHRE_PREFIX environment variable to point to the CHRE root \
    directory.")
  endif
endif

# Makefile Includes ############################################################

include chre_audio_concurrency_test.mk

# Nanoapp Configuration ########################################################

NANOAPP_NAME = chre_audio_concurrency_test
NANOAPP_ID = 0x476f6f6754000004
NANOAPP_NAME_STRING = \"Chre\ Audio\ Concurrency\ Test\"
NANOAPP_VERSION = 0x00000002

TEST_SHARED_PATH = $(CHRE_PREFIX)/apps/test/common/shared

# Source Code ##################################################################

COMMON_SRCS += $(TEST_NANOAPP_SRCS)
COMMON_SRCS += $(TEST_SHARED_PATH)/src/audio_validation.cc
COMMON_SRCS += $(TEST_SHARED_PATH)/src/send_message.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/nanoapp/callbacks.cc

# Compiler Flags ###############################################################

# Defines
COMMON_CFLAGS += -DLOG_TAG=\"[ChreAudioConcurrencyTest]\"
COMMON_CFLAGS += -DNANOAPP_MINIMUM_LOG_LEVEL=CHRE_LOG_LEVEL_INFO
COMMON_CFLAGS += -DCHRE_ASSERTIONS_ENABLED

# Includes
COMMON_CFLAGS += -I$(TEST_SHARED_PATH)/inc

# Permission declarations ######################################################

CHRE_NANOAPP_USES_AUDIO = true

# Makefile Includes ############################################################

include $(CHRE_PREFIX)/build/nanoapp/app.mk
