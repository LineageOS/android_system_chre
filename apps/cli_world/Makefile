#
# CLI World Nanoapp Makefile
#

# Environment Checks ###########################################################

ifeq ($(CHRE_PREFIX),)
ifneq ($(ANDROID_BUILD_TOP),)
CHRE_PREFIX = $(ANDROID_BUILD_TOP)/system/chre
else
$(error "You must run 'lunch' to setup ANDROID_BUILD_TOP, or explicitly define \
         the CHRE_PREFIX environment variable to point to the CHRE root \
	 directory.")
endif
endif

# Nanoapp Configuration ########################################################

NANOAPP_NAME = cli_world
NANOAPP_ID = 0x0123456789000017
NANOAPP_VERSION = 0x00000001

NANOAPP_NAME_STRING = \"CLI\ World\"

NANOAPP_PATH = $(CHRE_PREFIX)/apps/cli_world

# Common Compiler Flags ########################################################

COMMON_CFLAGS += -I.
COMMON_CFLAGS += -Iinclude
COMMON_CFLAGS += -DNANOAPP_MINIMUM_LOG_LEVEL=CHRE_LOG_LEVEL_DEBUG
COMMON_CFLAGS += -DCHRE_ASSERTIONS_ENABLED

# Common Source Files ##########################################################

COMMON_SRCS += cli_world.cc
COMMON_SRCS += streaming_manager.cc
COMMON_SRCS += handshake_manager.cc
COMMON_SRCS += rpc_manager.cc

# PW RPC protos ################################################################

PW_RPC_SRCS = $(NANOAPP_PATH)/rpc/cli_world.proto
PW_RPC_SRCS += $(NANOAPP_PATH)/rpc/cli_world_commands.proto

# Makefile Includes ############################################################

include $(CHRE_PREFIX)/build/nanoapp/app.mk
