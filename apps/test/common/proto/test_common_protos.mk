# Protobuf Sources #############################################################

TEST_COMMON_PROTO_PATH = $(CHRE_PREFIX)/apps/test/common/proto
NANOPB_EXTENSION = nanopb

#Includes
NANOPB_INCLUDES += $(TEST_COMMON_PROTO_PATH)

NANOPB_SRCS += $(TEST_COMMON_PROTO_PATH)/chre_audio_concurrency_test.proto
NANOPB_SRCS += $(TEST_COMMON_PROTO_PATH)/chre_cross_validation_sensor.proto
NANOPB_SRCS += $(TEST_COMMON_PROTO_PATH)/chre_cross_validation_wifi.proto
NANOPB_SRCS += $(TEST_COMMON_PROTO_PATH)/chre_cross_validation_wwan.proto
NANOPB_SRCS += $(TEST_COMMON_PROTO_PATH)/chre_reliable_message_test.proto
NANOPB_SRCS += $(TEST_COMMON_PROTO_PATH)/chre_settings_test.proto
NANOPB_SRCS += $(TEST_COMMON_PROTO_PATH)/permission_test.proto
NANOPB_SRCS += $(TEST_COMMON_PROTO_PATH)/ping_test.proto
NANOPB_SRCS += $(TEST_COMMON_PROTO_PATH)/chre_test_common.proto