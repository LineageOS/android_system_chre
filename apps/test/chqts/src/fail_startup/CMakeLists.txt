include($ENV{PW_ROOT}/pw_build/pigweed.cmake)

pw_add_library(chre.test.chqts.fail_startup STATIC
  HEADERS
    include/chqts/fail_startup.h
  PUBLIC_INCLUDES
    include/
  PUBLIC_DEPS
    chre.core
    chre.util
  SOURCES
    fail_startup.cc
  PRIVATE_DEPS
    chre.chre_api
    chre.platform.static_nanoapp_init
    chre.test.chqts.shared
  PRIVATE_DEFINES
    CHRE_NANOAPP_INTERNAL
)
