include($ENV{PW_ROOT}/pw_build/pigweed.cmake)

pw_add_library(chre.test.chqts.do_nothing STATIC
  HEADERS
    include/chqts/do_nothing.h
  PUBLIC_INCLUDES
    include/
  PUBLIC_DEPS
    chre.core
    chre.util
  SOURCES
    do_nothing.cc
  PRIVATE_DEPS
    chre.chre_api
    chre.platform.static_nanoapp_init
  PRIVATE_DEFINES
    CHRE_NANOAPP_INTERNAL
)
