#
# CLI World Makefile
#

# Common Compiler Flags ########################################################

# Include paths.
COMMON_CFLAGS += -Iapps/cli_world/include

# Common Source Files ##########################################################

COMMON_SRCS += apps/cli_world/cli_world.cc
COMMON_SRCS += apps/cli_world/streaming_manager.cc
COMMON_SRCS += apps/cli_world/handshake_manager.cc
COMMON_SRCS += apps/cli_world/rpc_manager.cc
