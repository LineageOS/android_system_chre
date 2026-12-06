#
# Chre Cross Validator Sensor Makefile
#

# Nanoapp Configuration ########################################################

CHRE_CROSS_VALIDATOR_SENSOR_PATH = $(CHRE_PREFIX)/apps/test/common/chre_cross_validator_sensor

# Source Code ##################################################################

TEST_NANOAPP_SRCS += $(CHRE_CROSS_VALIDATOR_SENSOR_PATH)/src/chre_cross_validator_sensor.cc
TEST_NANOAPP_SRCS += $(CHRE_CROSS_VALIDATOR_SENSOR_PATH)/src/chre_cross_validator_sensor_manager.cc

# Includes
COMMON_CFLAGS += -I$(CHRE_CROSS_VALIDATOR_SENSOR_PATH)/inc

# Protobuf Sources #############################################################

NANOPB_EXTENSION = nanopb

NANOPB_SRCS += $(CHRE_CROSS_VALIDATOR_SENSOR_PATH)/../proto/chre_cross_validation_sensor.proto
NANOPB_SRCS += $(CHRE_CROSS_VALIDATOR_SENSOR_PATH)/../proto/chre_test_common.proto
NANOPB_INCLUDES = $(CHRE_CROSS_VALIDATOR_SENSOR_PATH)/../proto
