#
# CHRE API Test Nanoapp Makefile
#

# Nanoapp Configuration ########################################################

CHRE_API_TEST_PATH = $(CHRE_PREFIX)/apps/test/common/chre_api_test
CHRE_API_TEST_PATH2 = $(CHRE_PREFIX)/apps/test/common/chre_api_test2

# Source Code ##################################################################

CHRE_API_TEST_SRCS += $(CHRE_API_TEST_PATH)/src/chre_api_test_manager.cc
CHRE_API_TEST_SRCS += $(CHRE_API_TEST_PATH)/src/chre_api_test_service.cc
CHRE_API_TEST_SRCS += $(CHRE_API_TEST_PATH)/src/chre_api_test.cc

# PW RPC protos ################################################################

PW_RPC_SRCS += $(CHRE_API_TEST_PATH)/rpc/chre_api_test.proto
PW_RPC_SRCS += $(ANDROID_BUILD_TOP)/external/protobuf/src/google/protobuf/empty.proto

# Compiler Flags ###############################################################

# Includes
COMMON_CFLAGS += -I$(CHRE_API_TEST_PATH)/inc

TEST_NANOAPP_SRCS += $(CHRE_API_TEST_SRCS)
TEST_NANOAPP_SRCS += $(CHRE_API_TEST_PATH2)/src/chre_api_test2.cc

