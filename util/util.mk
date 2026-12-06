#
# Util Makefile
#

# Location of various Pigweed modules  #########################################

include $(CHRE_PREFIX)/build/pigweed.mk

# Common Compiler Flags ########################################################

# Include paths.
COMMON_CFLAGS += -I$(CHRE_PREFIX)/core/include
COMMON_CFLAGS += -I$(CHRE_PREFIX)/util/include
GOOGLETEST_CFLAGS += -I$(CHRE_PREFIX)/util/tests/include

# Common Source Files ##########################################################

COMMON_SRCS += $(CHRE_PREFIX)/util/buffer_base.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/duplicate_message_detector.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/dynamic_vector_base.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/hash.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/intrusive_list_base.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/nanoapp/audio.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/nanoapp/ble.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/nanoapp/callbacks.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/nanoapp/debug.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/nanoapp/string.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/nanoapp/wifi.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/system/ble_util.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/system/error_util.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/system/event_callbacks.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/system/debug_dump.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/system/message_hub.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/system/message_router.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/message_proxy.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/message_proxy_transport.cc
COMMON_SRCS += $(CHRE_PREFIX)/util/system/service_helpers.cc

# GoogleTest Source Files ######################################################

GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/array_queue_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/atomic_spsc_queue_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/blocking_queue_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/buffer_test.cc
ifeq ($(NANOPB_INCLUDE_LIBRARY),true)
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/chre_channel_output_test.cc
endif
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/copyable_fixed_size_vector_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/debug_dump_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/default_allocator_provider_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/default_pw_allocator_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/duplicate_message_detector_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/dynamic_memory_pool_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/dynamic_vector_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/fragmentation_manager_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/fixed_size_vector_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/fixed_string_builder_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/test_util.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/heap_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/intrusive_list_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/lock_guard_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/memory_pool_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/memory_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/message_proxy_transport_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/optional_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/priority_queue_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/pw_allocator_provider_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/raw_storage_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/ref_base_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/segmented_queue_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/shared_ptr_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/singleton_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/stats_container_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/synchronized_expandable_memory_pool_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/synchronized_memory_pool_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/test_util.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/time_test.cc
GOOGLETEST_SRCS += $(CHRE_PREFIX)/util/tests/unique_ptr_test.cc

# Pigweed Source Files #########################################################

PIGWEED_UTIL_SRCS += $(CHRE_PREFIX)/util/pigweed/chre_channel_output.cc
PIGWEED_UTIL_SRCS += $(CHRE_PREFIX)/util/pigweed/permission.cc
PIGWEED_UTIL_SRCS += $(CHRE_PREFIX)/util/pigweed/rpc_client.cc
PIGWEED_UTIL_SRCS += $(CHRE_PREFIX)/util/pigweed/rpc_helper.cc
PIGWEED_UTIL_SRCS += $(CHRE_PREFIX)/util/pigweed/rpc_server.cc

PIGWEED_UTIL_SRCS += $(PIGWEED_DIR)/pw_protobuf/decoder.cc
PIGWEED_UTIL_SRCS += $(PIGWEED_DIR)/pw_protobuf/encoder.cc
PIGWEED_UTIL_SRCS += $(PIGWEED_DIR)/pw_protobuf/find.cc
PIGWEED_UTIL_SRCS += $(PIGWEED_DIR)/pw_protobuf/stream_decoder.cc
PIGWEED_UTIL_SRCS += $(PIGWEED_DIR)/pw_stream/memory_stream.cc
PIGWEED_UTIL_SRCS += $(PIGWEED_DIR)/pw_varint/varint.cc
