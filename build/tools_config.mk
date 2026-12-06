#
# Common global compiler configuration
#

# Common Compiler Flags ########################################################

# CHRE requires C++20 and C11 support.
COMMON_CXX_CFLAGS += -std=c++20
COMMON_C_CFLAGS += -x c
COMMON_C_CFLAGS += -std=c11

# Configure 'all' and 'extra' warnings and promote warnings to errors.
COMMON_CFLAGS += -Wall
COMMON_CFLAGS += -Wextra
COMMON_CFLAGS += -Werror

# Disabled warnings. You better have a good reason to add more here.
COMMON_CFLAGS += -Wno-unused-parameter

# Additional warnings. Even more! :]
COMMON_CFLAGS += -Wshadow
COMMON_CFLAGS += -Wdouble-promotion

# Disable exceptions and RTTI.
COMMON_CXX_CFLAGS += -fno-exceptions
COMMON_CXX_CFLAGS += -fno-rtti

# Enable the linker to garbage collect unused code and variables.
COMMON_CFLAGS += -fdata-sections
COMMON_CFLAGS += -ffunction-sections

# Enable debugging symbols for debug builds.
COMMON_DEBUG_CFLAGS += -g

# Dependency Resolution
DEP_CFLAGS = -MMD -MP -MF $$(@:.o=.d)

# Compile with hidden visibility by default.
COMMON_CFLAGS += -fvisibility=hidden

# Common Archive Flags #########################################################

COMMON_ARFLAGS += rsc

# Variable Tracking ############################################################

# The CHRE build system automatically tracks the values of all template arguments
# (e.g. TARGET_CFLAGS, TARGET_VARIANT_SRCS) passed to BUILD_TEMPLATE.
# If an environment variable is used to modify these template arguments, the
# build system will implicitly detect the change and trigger a rebuild.
#
# For example, if OPT_LEVEL is changed, it modifies TARGET_CFLAGS in arch/*.mk.
# Since TARGET_CFLAGS is passed to BUILD_TEMPLATE, the change is automatically
# detected and requires no explicit tracking.
#
# However, if an environment variable modifies build behavior *without* altering
# a template argument, it must be explicitly tracked here.
#
# Example: CHRE_VARIANT_MK_INCLUDES directly dictates which Makefile is included
# to define the build variant. While the included file *might* change template
# arguments, the inclusion itself is a structural change to the build system
# that must be explicitly tracked to guarantee a rebuild when switching targets.
#
# Add variables to this list only if their changes are not captured by the
# automatic template argument tracking.
CHRE_TRACKED_VARS += CHRE_VARIANT_MK_INCLUDES
CHRE_TRACKED_VARS += CHRE_TARGET_EXTENSION
# ANDROID_BUILD_TOP is also explicitly tracked as it may be used by external
# shell scripts or custom recipes that don't funnel into BUILD_TEMPLATE.
CHRE_TRACKED_VARS += ANDROID_BUILD_TOP

# Create a string of tracked variable values.
# Use $(sort) to ensure consistent ordering and remove duplicates.
CHRE_TRACKED_VAR_VALUES = $(foreach v,$(sort $(CHRE_TRACKED_VARS)),$(v)=$($(v)))
