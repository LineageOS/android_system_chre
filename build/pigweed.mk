#
# Pigweed integration for CHRE
#

PIGWEED_DIR = $(ANDROID_BUILD_TOP)/external/pigweed
PIGWEED_CHRE_DIR = $(CHRE_PREFIX)/external/pigweed

# Include paths
COMMON_CFLAGS += -I$(PIGWEED_CHRE_DIR)/pw_log_nanoapp/public_overrides
COMMON_CFLAGS += -I$(PIGWEED_CHRE_DIR)/pw_assert_nanoapp/public_overrides
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_allocator/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_allocator/block/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_assert/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_bytes/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_containers/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_function/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_intrusive_ptr/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_log/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_memory/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_multibuf/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_multibuf/v1/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_multibuf/v1/public_overrides
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_multibuf/v1_adapter/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_multibuf/v2/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_numeric/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_polyfill/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_preprocessor/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_protobuf/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_result/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_span/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_status/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_stream/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_toolchain/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/pw_varint/public
COMMON_CFLAGS += -I$(PIGWEED_DIR)/third_party/fuchsia/repo/sdk/lib/fit/include
COMMON_CFLAGS += -I$(PIGWEED_DIR)/third_party/fuchsia/repo/sdk/lib/stdcompat/include

# Source files
COMMON_SRCS += $(PIGWEED_DIR)/pw_allocator/allocator.cc
COMMON_SRCS += $(PIGWEED_DIR)/pw_allocator/block_allocator.cc
COMMON_SRCS += $(PIGWEED_DIR)/pw_containers/intrusive_item.cc
COMMON_SRCS += $(PIGWEED_DIR)/pw_allocator/block/basic.cc
COMMON_SRCS += $(PIGWEED_DIR)/pw_allocator/fragmentation.cc
COMMON_SRCS += $(PIGWEED_DIR)/pw_allocator/managed_ptr.cc
COMMON_SRCS += $(PIGWEED_DIR)/pw_bytes/alignment.cc

# libc_allocator.c is used by system/chre/util/tests/message_proxy_transport_test.cc
GOOGLETEST_COMMON_SRCS += $(ANDROID_BUILD_TOP)/external/pigweed/pw_allocator/libc_allocator.cc