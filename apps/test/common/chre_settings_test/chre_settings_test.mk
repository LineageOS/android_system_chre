#
# Chre Settings Test Makefile
#

# Nanoapp Configuration ########################################################

CHRE_SETTINGS_TEST_PATH = $(CHRE_PREFIX)/apps/test/common/chre_settings_test

# Protobuf Sources #############################################################

NANOPB_EXTENSION = nanopb

NANOPB_SRCS += $(CHRE_SETTINGS_TEST_PATH)/../proto/chre_settings_test.proto
NANOPB_SRCS += $(CHRE_SETTINGS_TEST_PATH)/../proto/chre_test_common.proto
NANOPB_INCLUDES = $(CHRE_SETTINGS_TEST_PATH)/../proto

# Source Code ##################################################################

TEST_NANOAPP_SRCS += $(CHRE_SETTINGS_TEST_PATH)/src/chre_settings_test.cc
TEST_NANOAPP_SRCS += $(CHRE_SETTINGS_TEST_PATH)/src/chre_settings_test_manager.cc

# Includes
COMMON_CFLAGS += -I$(CHRE_SETTINGS_TEST_PATH)/inc
