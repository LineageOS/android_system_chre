#
# Permission Test Nanoapp Makefile
#
# Environment Checks ###########################################################
ifeq ($(CHRE_PREFIX),)
  ifneq ($(ANDROID_BUILD_TOP),)
    CHRE_PREFIX = $(ANDROID_BUILD_TOP)/system/chre
  else
    $(error "You must run 'lunch' to setup ANDROID_BUILD_TOP, or explicitly \
    define the CHRE_PREFIX environment variable to point to the CHRE root \
    directory.")
  endif
endif

# Makefile Includes ############################################################

include permission_test.mk

# Nanoapp Configuration ########################################################

NANOAPP_NAME = permission_test
NANOAPP_ID = 0x476f6f6754000009
NANOAPP_NAME_STRING = \"Permission\ Test\"
NANOAPP_VERSION = 0x00000001

# Compiler Flags ###############################################################

# Defines
COMMON_CFLAGS += -DLOG_TAG=\"[PermissionTest]\"
COMMON_CFLAGS += -DNANOAPP_MINIMUM_LOG_LEVEL=CHRE_LOG_LEVEL_INFO
COMMON_CFLAGS += -DCHRE_ASSERTIONS_ENABLED

# DO NOT USE. This macro is only meant to be used in this test nanoapp and
# should never be used in production nanoapps. Please use the
# CHRE_NANOAPP_USES_X macros there instead to ensure the right permissions are
# declared.
COMMON_CFLAGS += -DCHRE_TEST_NANOAPP_PERMS=0

COMMON_SRCS += $(TEST_NANOAPP_SRCS)

# Permission declarations ######################################################

CHRE_NANOAPP_USES_AUDIO = true
CHRE_NANOAPP_USES_GNSS = true
CHRE_NANOAPP_USES_WIFI = true
CHRE_NANOAPP_USES_WWAN = true

# Makefile Includes ############################################################

include $(CHRE_PREFIX)/build/nanoapp/app.mk
