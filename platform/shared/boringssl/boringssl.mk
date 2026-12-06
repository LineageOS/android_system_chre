#
# Makefile for the BoringSSL ML-DSA module
#

# Environment Checks
ifeq ($(ANDROID_BUILD_TOP),)
$(error "You should supply an ANDROID_BUILD_TOP environment variable \
         containing a path to the Android source tree. This is typically \
         provided by initializing the Android build environment.")
endif

BORINGSSL_EXT_DIR = $(ANDROID_BUILD_TOP)/system/chre/platform/shared/boringssl
BORINGSSL_DIR = $(ANDROID_BUILD_TOP)/external/boringssl

# Include paths.
BORINGSSL_CFLAGS += -I$(BORINGSSL_DIR)/src/include
BORINGSSL_CFLAGS += -I$(BORINGSSL_DIR)/src/crypto
BORINGSSL_CFLAGS += -I$(BORINGSSL_DIR)

# Compilation Flags
BORINGSSL_CFLAGS += -DOPENSSL_NO_THREADS_CORRUPT_MEMORY_AND_LEAK_SECRETS_IF_THREADED

# Source files.
# We compile the minimal set of files needed for ML-DSA-44 verification.
BORINGSSL_SRCS += $(BORINGSSL_EXT_DIR)/mldsa.cc
BORINGSSL_SRCS += $(BORINGSSL_DIR)/src/crypto/bytestring/cbs.cc
BORINGSSL_SRCS += $(BORINGSSL_DIR)/src/crypto/bytestring/cbb.cc
BORINGSSL_SRCS += $(BORINGSSL_DIR)/src/crypto/mldsa/mldsa.cc
