include($ENV{PW_ROOT}/pw_build/pigweed.cmake)

pw_add_library(chre.test.chqts.echo_message STATIC
  HEADERS
    include/chqts/echo_message.h
  PUBLIC_INCLUDES
    include/
  PUBLIC_DEPS
    chre.core
    chre.util
  SOURCES
    echo_message.cc
  PRIVATE_DEPS
    chre.chre_api
    chre.platform.static_nanoapp_init
    chre.test.chqts.shared
  PRIVATE_DEFINES
    CHRE_NANOAPP_INTERNAL
)
