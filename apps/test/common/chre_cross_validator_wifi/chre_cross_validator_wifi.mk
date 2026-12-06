#
# Chre Cross Validator Wifi Makefile
#

# Nanoapp Configuration ########################################################

CROSS_VALIDATOR_WIFI_PATH = $(CHRE_PREFIX)/apps/test/common/chre_cross_validator_wifi

# Source Code ##################################################################

TEST_NANOAPP_SRCS += $(CROSS_VALIDATOR_WIFI_PATH)/src/chre_cross_validator_wifi.cc
TEST_NANOAPP_SRCS += $(CROSS_VALIDATOR_WIFI_PATH)/src/chre_cross_validator_wifi_manager.cc
TEST_NANOAPP_SRCS += $(CROSS_VALIDATOR_WIFI_PATH)/src/wifi_scan_result.cc

# Includes
COMMON_CFLAGS += -I$(CROSS_VALIDATOR_WIFI_PATH)/inc

# Protobuf Sources #############################################################

NANOPB_EXTENSION = nanopb

NANOPB_SRCS += $(CROSS_VALIDATOR_WIFI_PATH)/../proto/chre_cross_validation_wifi.proto
NANOPB_SRCS += $(CROSS_VALIDATOR_WIFI_PATH)/../proto/chre_test_common.proto
NANOPB_INCLUDES = $(CROSS_VALIDATOR_WIFI_PATH)/../proto
