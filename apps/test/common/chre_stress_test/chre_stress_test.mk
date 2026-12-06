#
# CHRE Stress Test Makefile
#

# Nanoapp Configuration ########################################################

STRESS_TEST_PATH = $(CHRE_PREFIX)/apps/test/common/chre_stress_test

# Protobuf Sources #############################################################

NANOPB_EXTENSION = nanopb

NANOPB_SRCS += $(STRESS_TEST_PATH)/../proto/chre_test_common.proto
NANOPB_SRCS += $(STRESS_TEST_PATH)/../proto/chre_stress_test.proto
NANOPB_INCLUDES = $(STRESS_TEST_PATH)/../proto

# Source Code ##################################################################

TEST_NANOAPP_SRCS += $(STRESS_TEST_PATH)/src/chre_stress_test.cc
TEST_NANOAPP_SRCS += $(STRESS_TEST_PATH)/src/chre_stress_test_manager.cc

# Includes
COMMON_CFLAGS += -I$(STRESS_TEST_PATH)/inc
