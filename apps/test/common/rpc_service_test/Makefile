#
# RPC Service Test Nanoapp Makefile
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

include rpc_service_test.mk

# Nanoapp Configuration ########################################################

NANOAPP_NAME = rpc_service_test
NANOAPP_ID = 0x476f6f675400000b
NANOAPP_NAME_STRING = \"RPC\ Service\ Test\"
NANOAPP_VERSION = 0x00000001

# Compiler Flags ###############################################################

# Defines
COMMON_CFLAGS += -DLOG_TAG=\"[RpcServiceTest]\"
COMMON_CFLAGS += -DNANOAPP_MINIMUM_LOG_LEVEL=CHRE_LOG_LEVEL_INFO
COMMON_CFLAGS += -DCHRE_ASSERTIONS_ENABLED

COMMON_SRCS += $(TEST_NANOAPP_SRCS)

# Makefile Includes ############################################################

include $(CHRE_PREFIX)/build/nanoapp/app.mk
