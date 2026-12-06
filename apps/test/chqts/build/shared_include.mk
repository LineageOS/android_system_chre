# Common Compiler Flags and Source Files ########################################################

# Include paths.
 COMMON_CFLAGS += -I$(CHRE_PREFIX)/apps/test/chqts/src
 COMMON_CFLAGS += -I$(CHRE_PREFIX)/apps/test/common/shared/inc

COMMON_CFLAGS += -DCHRE_NO_ENDIAN_H \
  -D__LITTLE_ENDIAN=1 \
  -D__BYTE_ORDER=1 \
  -D__BIG_ENDIAN=2 \
  -DCHRE_ASSERTIONS_ENABLED

# Common Source Files ##########################################################
TEST_NANOAPP_SRCS += apps/test/chqts/src/shared/test_success_marker.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/shared/send_message.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/shared/chunk_allocator.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/shared/nano_string.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/shared/abort.cc

# General Test Source Files ##########################################################
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/app.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/basic_audio_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/basic_ble_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/basic_flush_async_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/basic_gnss_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/basic_sensor_test_base.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/basic_sensor_tests.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/basic_wifi_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/cell_info_base.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/cell_info_cdma.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/cell_info_gsm.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/cell_info_lte.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/cell_info_nr.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/cell_info_tdscdma.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/cell_info_wcdma.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/estimated_host_time_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/event_between_apps_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/get_time_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/gnss_capabilities_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/heap_alloc_stress_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/heap_exhaustion_stability_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/hello_world_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/host_awake_suspend_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/logging_consistency_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/nanoapp_info.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/nanoapp_info_by_app_id_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/nanoapp_info_by_instance_id_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/nanoapp_info_events_test_observer.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/nanoapp_info_events_test_performer.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/running_info.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/send_event_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/send_event_stress_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/send_message_to_host_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/sensor_info_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/simple_heap_alloc_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/timer_cancel_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/timer_set_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/timer_stress_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/version_consistency_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/wifi_capabilities_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/wwan_capabilities_test.cc
TEST_NANOAPP_SRCS += apps/test/chqts/src/general_test/wwan_cell_info_test.cc
TEST_NANOAPP_SRCS += apps/test/common/shared/src/audio_validation.cc
