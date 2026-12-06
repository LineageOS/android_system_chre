include($ENV{PW_ROOT}/pw_build/pigweed.cmake)

pw_add_library(chre.test.chqts.shared STATIC
  HEADERS
    abort.h
    array_length.h
    chunk_allocator.h
    macros.h
    nano_endian.h
    nano_string.h
    send_message.h
    test_success_marker.h
    time_util.h
  PUBLIC_INCLUDES
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/..
  SOURCES
    chunk_allocator.cc
    nano_endian.cc
    nano_string.cc
    send_message.cc
    test_success_marker.cc
  PRIVATE_DEPS
    chre.util
)
