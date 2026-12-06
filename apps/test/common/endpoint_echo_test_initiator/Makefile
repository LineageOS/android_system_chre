#
# Endpoint Echo Test Initiator Nanoapp Makefile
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

include endpoint_echo_test_initiator.mk

# Nanoapp Configuration ########################################################

NANOAPP_NAME = endpoint_echo_test_initiator
NANOAPP_ID = 0x476f6f6754000014
NANOAPP_NAME_STRING = \"Endpoint\ Echo\ Test\ Initiator\"
NANOAPP_VERSION = 0x00000001

# Compiler Flags ###############################################################

# Defines
COMMON_CFLAGS += -DLOG_TAG=\"[EndpointEchoTestInitiator]\"
COMMON_CFLAGS += -DNANOAPP_MINIMUM_LOG_LEVEL=CHRE_LOG_LEVEL_DEBUG
COMMON_CFLAGS += -DCHRE_ASSERTIONS_ENABLED

COMMON_SRCS += $(TEST_NANOAPP_SRCS)

# Makefile Includes ############################################################

include $(CHRE_PREFIX)/build/nanoapp/app.mk
