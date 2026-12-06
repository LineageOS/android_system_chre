#
# CHRE API Test Sensors Nanoapp Makefile
#
# Nanoapp Configuration ########################################################

NANOAPP_PATH = $(CHRE_PREFIX)/apps/test/common/chre_api_test_sensors

# Compiler Flags ###############################################################

# Defines
COMMON_CFLAGS += -DPB_FIELD_16BIT

# Includes
COMMON_CFLAGS += -I$(NANOAPP_PATH)/inc

# Source Code ##################################################################

CHRE_API_TEST_SENSORS_SRCS += $(NANOAPP_PATH)/src/chre_api_test_sensors.cc
CHRE_API_TEST_SENSORS_SRCS += $(NANOAPP_PATH)/src/chre_api_test_sensors_manager.cc

# PW RPC Proto
PW_RPC_SRCS += $(ANDROID_BUILD_TOP)/external/protobuf/src/google/protobuf/empty.proto
PW_RPC_SRCS += $(NANOAPP_PATH)/rpc/chre_api_test_sensors.proto

TEST_NANOAPP_SRCS += $(CHRE_API_TEST_SENSORS_SRCS)

