#
# Endpoint Echo Test Initiator Nanoapp Makefile
#

# Nanoapp Configuration ########################################################

ENDPOINT_ECHO_TEST_INITIATOR_PATH = $(CHRE_PREFIX)/apps/test/common/endpoint_echo_test_initiator

# Source Code ##################################################################

ENDPOINT_ECHO_TEST_INITIATOR_SRCS += $(ENDPOINT_ECHO_TEST_INITIATOR_PATH)/src/endpoint_echo_test_initiator_manager.cc
ENDPOINT_ECHO_TEST_INITIATOR_SRCS += $(ENDPOINT_ECHO_TEST_INITIATOR_PATH)/src/endpoint_echo_test_initiator.cc

# Compiler Flags ###############################################################

# Includes
COMMON_CFLAGS += -I$(ENDPOINT_ECHO_TEST_INITIATOR_PATH)/inc

# PW RPC protos ################################################################

PW_RPC_SRCS += $(ENDPOINT_ECHO_TEST_INITIATOR_PATH)/rpc/endpoint_echo_test_initiator.proto
PW_RPC_SRCS += $(ANDROID_BUILD_TOP)/external/protobuf/src/google/protobuf/empty.proto

TEST_NANOAPP_SRCS += $(ENDPOINT_ECHO_TEST_INITIATOR_SRCS)

