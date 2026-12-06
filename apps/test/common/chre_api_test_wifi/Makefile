#
# CHRE API Test Wi-Fi Nanoapp Makefile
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

# Nanoapp Configuration ########################################################

NANOAPP_NAME = chre_api_test_wifi
NANOAPP_ID = 0x476f6f6754000016
NANOAPP_NAME_STRING = \"CHRE\ API\ Test\ Wi-Fi\"
NANOAPP_VERSION = 0x00000001

NANOAPP_PATH = $(CHRE_PREFIX)/apps/test/common/chre_api_test_wifi

# Source Code ##################################################################

COMMON_SRCS += $(NANOAPP_PATH)/src/chre_api_test_wifi.cc

# Compiler Flags ###############################################################

# Defines
COMMON_CFLAGS += -DNANOAPP_MINIMUM_LOG_LEVEL=CHRE_LOG_LEVEL_INFO

# Makefile Includes ############################################################

include $(CHRE_PREFIX)/build/nanoapp/app.mk
