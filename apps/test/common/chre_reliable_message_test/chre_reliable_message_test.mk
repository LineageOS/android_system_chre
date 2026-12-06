#
# Chre Reliable Message Test Makefile
#

# Nanoapp Configuration ########################################################

RELIABLE_MESSAGE_PATH = $(CHRE_PREFIX)/apps/test/common/chre_reliable_message_test

# Protobuf Sources #############################################################

NANOPB_EXTENSION = nanopb

NANOPB_SRCS += $(RELIABLE_MESSAGE_PATH)/../proto/chre_test_common.proto
NANOPB_SRCS += $(RELIABLE_MESSAGE_PATH)/../proto/chre_reliable_message_test.proto
NANOPB_INCLUDES = $(RELIABLE_MESSAGE_PATH)/../proto

# Source Code ##################################################################

TEST_NANOAPP_SRCS += $(RELIABLE_MESSAGE_PATH)/src/chre_reliable_message_test.cc
TEST_NANOAPP_SRCS += $(RELIABLE_MESSAGE_PATH)/src/chre_reliable_message_test_manager.cc

# Includes
COMMON_CFLAGS += -I$(RELIABLE_MESSAGE_PATH)/inc
