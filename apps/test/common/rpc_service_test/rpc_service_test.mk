#
# RPC Service Test Makefile
#

# Nanoapp Configuration ########################################################

RPC_SERVICE_TEST_PATH = $(CHRE_PREFIX)/apps/test/common/rpc_service_test

# Source Code ##################################################################

TEST_NANOAPP_SRCS += $(RPC_SERVICE_TEST_PATH)/src/rpc_service_test.cc
TEST_NANOAPP_SRCS += $(RPC_SERVICE_TEST_PATH)/src/rpc_service_manager.cc

# Includes #####################################################################

COMMON_CFLAGS += -I$(RPC_SERVICE_TEST_PATH)/inc

PW_RPC_SRCS += $(ANDROID_BUILD_TOP)/external/pigweed/pw_rpc/echo.proto