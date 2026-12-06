#
# Test Shared Common Makefile
#

# Nanoapp Configuration ########################################################

COMMON_PATH = $(CHRE_PREFIX)/apps/test/common/
TEST_SHARED_PATH = $(CHRE_PREFIX)/apps/test/common/shared

# Source Code ##################################################################

TEST_NANOAPP_SRCS += $(TEST_SHARED_PATH)/src/send_message.cc

# Compiler Flags ###############################################################

# Includes
COMMON_CFLAGS += -I$(TEST_SHARED_PATH)/inc
