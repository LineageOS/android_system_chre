include($ENV{PW_ROOT}/pw_build/pigweed.cmake)

pw_add_library(chre.test.common.shared.audio_validation STATIC
  HEADERS
    inc/audio_validation.h
  PUBLIC_INCLUDES
    inc/
  SOURCES
    src/audio_validation.cc
)
