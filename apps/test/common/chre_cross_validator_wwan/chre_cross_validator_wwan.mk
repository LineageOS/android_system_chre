#
# Chre Cross Validator WWAN Makefile
#

# Nanoapp Configuration ########################################################

CROSS_VALIDATOR_WWAN_PATH = $(CHRE_PREFIX)/apps/test/common/chre_cross_validator_wwan
TEST_SHARED_PATH = $(CHRE_PREFIX)/apps/test/common/shared

# Source Code ##################################################################

TEST_NANOAPP_SRCS += $(CROSS_VALIDATOR_WWAN_PATH)/src/chre_cross_validator_wwan.cc
TEST_NANOAPP_SRCS += $(CROSS_VALIDATOR_WWAN_PATH)/src/chre_cross_validator_wwan_manager.cc
TEST_NANOAPP_SRCS += $(TEST_SHARED_PATH)/src/send_message.cc
TEST_NANOAPP_SRCS += $(CHRE_PREFIX)/util/nanoapp/callbacks.cc

# Includes #####################################################################

COMMON_CFLAGS += -I$(CROSS_VALIDATOR_WWAN_PATH)/inc
COMMON_CFLAGS += -I$(TEST_SHARED_PATH)/inc

# Protobuf Sources #############################################################

NANOPB_EXTENSION = nanopb

NANOPB_SRCS += $(CROSS_VALIDATOR_WWAN_PATH)/../proto/chre_cross_validation_wwan.proto
NANOPB_SRCS += $(CROSS_VALIDATOR_WWAN_PATH)/../proto/chre_test_common.proto
NANOPB_INCLUDES = $(CROSS_VALIDATOR_WWAN_PATH)/../proto