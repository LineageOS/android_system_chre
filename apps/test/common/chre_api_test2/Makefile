#
# CHRE API Test Nanoapp Makefile
#

# Makefile Includes ############################################################

include ../chre_api_test/chre_api_test.mk

# Nanoapp Configuration ########################################################

NANOAPP_NAME = chre_api_test2
NANOAPP_ID = 0x476f6f675400000e
NANOAPP_NAME_STRING = \"CHRE\ API\ Test\ 2\"
NANOAPP_VERSION = 0x00000001

# Compiler Flags ###############################################################

# Defines
COMMON_CFLAGS += -DLOG_TAG=\"[ChreApiTest2]\"
COMMON_CFLAGS += -DNANOAPP_MINIMUM_LOG_LEVEL=CHRE_LOG_LEVEL_DEBUG
COMMON_CFLAGS += -DCHRE_ASSERTIONS_ENABLED
COMMON_CFLAGS += -DPB_FIELD_16BIT

# Permission declarations
CHRE_NANOAPP_USES_BLE = true
CHRE_NANOAPP_USES_AUDIO = true
CHRE_NANOAPP_USES_WIFI = true
CHRE_NANOAPP_USES_GNSS = true

COMMON_SRCS += $(TEST_NANOAPP_SRCS)

# Utilities
COMMON_SRCS += $(CHRE_PREFIX)/util/nanoapp/ble.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/nanoapp/string.cc

# Makefile Includes ############################################################

include $(CHRE_PREFIX)/build/nanoapp/app.mk
