#
# Simulator-Specific CHRE Makefile
#

# Version String ###############################################################

COMMIT_HASH_COMMAND = git describe --always --long --dirty

VERSION_STRING = chre=$(shell $(COMMIT_HASH_COMMAND))

COMMON_CFLAGS += -DCHRE_VERSION_STRING='"$(VERSION_STRING)"'
COMMON_CFLAGS += -Ivariant/simulator/include

# Common Compiler Flags ########################################################

# Supply a symbol to indicate that the build variant supplies the static
# nanoapp list.
COMMON_CFLAGS += -DCHRE_VARIANT_SUPPLIES_STATIC_NANOAPP_LIST
COMMON_CFLAGS += -Iplatform/shared/fbs/include
COMMON_CFLAGS += $(FLATBUFFERS_CFLAGS)

# Enable exceptions for TCLAP.
GOOGLE_X86_LINUX_CFLAGS += -fexceptions

# Optional Features ############################################################

CHRE_AUDIO_SUPPORT_ENABLED = true
CHRE_BLE_SUPPORT_ENABLED = true
CHRE_GNSS_SUPPORT_ENABLED = true
CHRE_SENSORS_SUPPORT_ENABLED = true
CHRE_WIFI_SUPPORT_ENABLED = true
CHRE_WIFI_NAN_SUPPORT_ENABLED = true
CHRE_WWAN_SUPPORT_ENABLED = true
CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED = true

ifeq ($(CHRE_MESSAGE_ROUTER_SUPPORT_ENABLED), true)
COMMON_CFLAGS += -DCHRE_MESSAGE_ROUTER_SUPPORT_ENABLED
COMMON_CFLAGS += -DCHRE_MESSAGE_ROUTER_MAX_HOST_HUBS=2
COMMON_CFLAGS += -DCHRE_MESSAGE_ROUTER_MAX_HOST_ENDPOINTS=8
COMMON_CFLAGS += -DCHRE_MESSAGE_ROUTER_MAX_MESSAGE_HUBS=6
COMMON_CFLAGS += -DCHRE_MESSAGE_ROUTER_MAX_SESSIONS=16
COMMON_CFLAGS += -DCHRE_MESSAGE_ROUTER_RESERVED_SESSION_ID=0x8000
endif

# Common Source Files ##########################################################

COMMON_SRCS += variant/simulator/static_nanoapps.cc

