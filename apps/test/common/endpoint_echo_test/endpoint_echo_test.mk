#
# Endpoint Echo Test Nanoapp Makefile
#

# Nanoapp Configuration ########################################################

ENDPOINT_ECHO_TEST_PATH = $(CHRE_PREFIX)/apps/test/common/endpoint_echo_test

# Source Code ##################################################################

ENDPOINT_ECHO_TEST_SRCS += $(ENDPOINT_ECHO_TEST_PATH)/src/endpoint_echo_test_manager.cc
ENDPOINT_ECHO_TEST_SRCS += $(ENDPOINT_ECHO_TEST_PATH)/src/endpoint_echo_test.cc

# Utilities
ENDPOINT_ECHO_TEST_SRCS += $(CHRE_PREFIX)/util/nanoapp/data_flow_manager.cc
ENDPOINT_ECHO_TEST_SRCS += $(CHRE_PREFIX)/util/nanoapp/data_flow_sink.cc
ENDPOINT_ECHO_TEST_SRCS += $(CHRE_PREFIX)/util/nanoapp/data_flow_source.cc

# Compiler Flags ###############################################################

# Includes
COMMON_CFLAGS += -I$(ENDPOINT_ECHO_TEST_PATH)/inc

# PW RPC protos ################################################################

PW_RPC_SRCS += $(ENDPOINT_ECHO_TEST_PATH)/rpc/endpoint_echo_test.proto
PW_RPC_SRCS += $(ANDROID_BUILD_TOP)/external/protobuf/src/google/protobuf/empty.proto

TEST_NANOAPP_SRCS += $(ENDPOINT_ECHO_TEST_SRCS)
