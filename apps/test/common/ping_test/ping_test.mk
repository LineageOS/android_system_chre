#
# Ping Test Makefile
#

# Nanoapp Configuration ########################################################

PING_TEST_PATH = $(CHRE_PREFIX)/apps/test/common/ping_test
TEST_SHARED_PATH = $(CHRE_PREFIX)/apps/test/common/shared

# Protobuf Sources #############################################################

NANOPB_EXTENSION = nanopb

NANOPB_SRCS += $(PING_TEST_PATH)/../proto/ping_test.proto
NANOPB_SRCS += $(PING_TEST_PATH)/../proto/chre_test_common.proto
NANOPB_INCLUDES = $(PING_TEST_PATH)/../proto

# Source Code ##################################################################

TEST_NANOAPP_SRCS += $(PING_TEST_PATH)/src/ping_test.cc
TEST_NANOAPP_SRCS += $(TEST_SHARED_PATH)/src/send_message.cc
TEST_NANOAPP_SRCS += $(CHRE_PREFIX)/util/nanoapp/callbacks.cc

# Includes #####################################################################

COMMON_CFLAGS += -I$(TEST_SHARED_PATH)/inc
