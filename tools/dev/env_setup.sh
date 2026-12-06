#!/bin/bash
#
# Copyright 2025, The Android Open Source Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#

# This script provides a set of shell functions to configure and manage the
# CHRE (Context Hub Runtime Environment) development environment. It should be
# sourced by the user's shell to make the functions available in their
# terminal session.
#
# The main entry point is the `chre_lunch` function, which interactively sets
# up environment variables by calling the companion `env_setup.py` script.
# It also provides helper functions for building (`chre_make`), flashing
# (`chre_flash`), and inspecting the environment (`chre_envs`).
#
export CHRE_DEV_SCRIPT_PATH=`dirname "$(realpath "${BASH_SOURCE[0]}")"`

pushd $CHRE_DEV_SCRIPT_PATH > /dev/null
source ../common.sh
popd > /dev/null

#######################################
# Sets up pyenv to use the required Python version.
# Globals:
#   CHRE_PYTHON_VERSION
# Arguments:
#   None
#######################################
_setup_pyenv() {
  # Force PYENV_ROOT to the user's home directory
  export PYENV_ROOT="$HOME/.pyenv"

  # Add pyenv's bin directory to PATH if it's not already there
  if [ -d "$PYENV_ROOT/bin" ]; then
    case ":$PATH:" in
      *:"$PYENV_ROOT/bin":*)
        ;; # Already in PATH, do nothing
      *)
        export PATH="$PYENV_ROOT/bin:$PATH"
        ;;
    esac
  fi

  # Run `pyenv init` only if the shims aren't already on the PATH
  # This prevents adding the shims directory to your PATH multiple times.
  if ! [[ ":$PATH:" == *":$PYENV_ROOT/shims:"* ]]; then
      eval "$(pyenv init -)"
  fi

  # Install Python version if not already present. We use `grep -q` for a quiet check.
  if [[ -n "$CHRE_PYTHON_VERSION" ]] && ! pyenv versions | grep -q "$CHRE_PYTHON_VERSION"; then
      echo "Python version $CHRE_PYTHON_VERSION not found. Installing..."
      pyenv install "$CHRE_PYTHON_VERSION"
  else
    local current_global=$(pyenv global 2>/dev/null)
    local default_global="3.11.11"
    # Check if a global version is either not set or is set to "system".
    if [[ -z "$current_global" ]] || [[ "$current_global" == "system" ]]; then
      # Check if the target version is already installed by pyenv.
      if ! pyenv versions --bare | grep -q "^${default_global}$"; then
        echo "Installing global default version ${default_global} now..."
        # Install the desired version. This may take a few minutes.
        pyenv install "$default_global"
      fi
      # Set the desired version as the global default.
      echo "Setting global Python version to ${default_global}..."
      pyenv global "$default_global"
    else
      echo "Global Python version is already set to '${current_global}'."
    fi
  fi
}

#######################################
# Installs required Python packages from requirements files.
# Globals:
#   CHRE_DEV_SCRIPT_PATH
# Arguments:
#   None
#######################################
_install_py_pkgs() {
  local general_requirements="${CHRE_DEV_SCRIPT_PATH}/requirements.txt"
  echo -e "\nThe following python packages would be installed if they are not yet.\n"
  cat "${CHRE_DEV_SCRIPT_PATH}/requirements.in"
  echo ""

  echo -ne "\nInstalling python packages..."
  pip install  --require-hashes -r "$general_requirements" >/dev/null 2>&1
  if [[ $? -ne 0 ]]; then
    echo -e "\nFailed to install python packages."
    return 1
  else
    echo -e "Done\n"
    pip list
  fi
}

#######################################
# Sets up a Python virtual environment for CHRE development.
#
# This function orchestrates the setup of a Python virtual environment. It
# checks for an active virtual environment, and if none is found, it attempts
# to activate an existing one or create a new one. It ensures that the
# environment uses the Python version specified in the CHRE configuration.
# Globals:
#   CHRE_PYTHON_VERSION
#   CHRE_DEV_SCRIPT_PATH
#   VIRTUAL_ENV
# Arguments:
#   None
#######################################
_setup_python_virtual_env() {
  echo "Preparing to install python packages..."

  if [[ -n "$VIRTUAL_ENV" ]]; then
    deactivate
  fi

  _activate_or_create_venv || return 1
  _install_py_pkgs || return 1
}

#######################################
# Activates an existing or creates a new Python virtual environment.
#
# This function first checks for an existing CHRE virtual environment. If it
# finds one with the correct Python version, it activates it. Otherwise, it
# prompts the user to create a new one.
# Globals:
#   CHRE_DEV_PATH
#   CHRE_PYTHON_VERSION
# Arguments:
#   None
#######################################
_activate_or_create_venv() {
  local chre_py_venv_path=$CHRE_DEV_PATH/$CHRE_PLATFORM-$CHRE_TARGET_TYPE
  if [[ -f "$chre_py_venv_path/bin/python" ]]; then
    local venv_py_version=$($chre_py_venv_path/bin/python --version | awk '{print $2}')
    if [[ -z "$CHRE_PYTHON_VERSION" || "$venv_py_version" == "$CHRE_PYTHON_VERSION" ]]; then
      echo "Activating existing virtual environment under $chre_py_venv_path"
      source "$chre_py_venv_path/bin/activate"
      return 0
    else
      echo "The virtual environment under $chre_py_venv_path has python version $venv_py_version but $CHRE_PYTHON_VERSION is required."
      echo "Please deactivate the current virtual environment and try again."
      return 1
    fi
  fi

  local user_response="y"
  if [[ "$CHRE_NON_INTERACTIVE" != "true" ]]; then
    echo "The installation of python packages must be done in a virtual environment."
    echo -n "Shall we create a new one for you? [Y/n] "
    read user_response
  fi
  if [[ "$user_response" == "y" || "$user_response" == "Y" || "$user_response" == "" ]]; then
    _create_new_venv
  else
    echo -e "\nPlease create a virtual environment and try again."
    return 1
  fi
}

#######################################
# Creates a new Python virtual environment.
#
# This function sets up a new Python virtual environment. If a Python version
# is specified in the CHRE configuration, it uses `pyenv` to manage that
# version. Otherwise, it falls back to using `pyenv`'s default Python version.
# Globals:
#   CHRE_DEV_PATH
#   CHRE_PYTHON_VERSION
# Arguments:
#   None
#######################################
_create_new_venv() {
  local chre_py_venv_path=$CHRE_DEV_PATH/$CHRE_PLATFORM-$CHRE_TARGET_TYPE
  echo "Setting up pyenv..."
  _setup_pyenv || return 1
  pushd $CHRE_DEV_PATH > /dev/null
  if [[ -n "$CHRE_PYTHON_VERSION" ]]; then
    pyenv local "$CHRE_PYTHON_VERSION"
  fi
  python -m venv "$chre_py_venv_path"
  local success=$?
  popd > /dev/null
  if [[ $success -ne 0 ]]; then
    return 1
  fi
  echo "Activating virtual environment..."
  source "$chre_py_venv_path/bin/activate"
}

print_binary_size() {
  local TOTAL=0
  local IFS=$'\n'
  local SEGMENTS="$($CHRE_TARGET_ELF_READER -l $1 | grep LOAD)"
  # Save current IFS to restore later.
  local CURR_IFS=$IFS
  for LINE in $SEGMENTS; do
    # Headers: Type Offset VirtAddr PhysAddr FileSiz MemSiz Flg Align
    IFS=" " HEADERS=(${LINE})
    LEN=${#HEADERS[@]}

    MEMSIZE=$(( HEADERS[5] ))
    # Flg can have a space in it, 'R E', for example.
    ALIGN=$(( HEADERS[LEN - 1] ))
    # Rounded up to the next integral multiple of Align.
    QUOTIENT=$(( (MEMSIZE + ALIGN - 1) / ALIGN ))
    PADDED=$(( ALIGN * QUOTIENT ))
    PADDING=$(( PADDED - MEMSIZE ))

    printf '  MemSize:0x%x Align:0x%x Padded:0x%x Padding:%d\n' $MEMSIZE $ALIGN $PADDED $PADDING
    TOTAL=$(( TOTAL + PADDED ))
  done

  IFS=$CURR_IFS
  printf 'Total Padded MemSize: 0x%x (%d)\n' $TOTAL $TOTAL
}

#######################################
# Builds a CHRE target (nanoapp or shim).
#
# This function is a wrapper around `make`. After a successful build, it
# locates the output `.so` file, signs it according to the platform, and
# runs a symbol check for nanoapps.
# It also supports a special `-C` argument to generate `compile_commands.json`
# for IDE support without performing a full build.
# Globals:
#   CHRE_BUILD_TARGET, CHRE_DEV_SCRIPT_PATH, CHRE_PLATFORM,
#   CHRE_TARGET_TYPE, HEXAGON_SDK_PREFIX, TEST_SIGN_KEY
# Arguments:
#   -C: Cleans and generates compile_commands.json.
#######################################
chre_make() {
  # When '-C' is given the actual target won't be made because the dryrun output is used to generate
  # CMakeLists.txt and compile_commands.json.
  if [[ $1 == "-C" ]]; then
    shift
    make clean && \
    python3 $CHRE_DEV_SCRIPT_PATH/cml_gen.py -c "make -j$(nproc) --output-sync=recurse -n ${CHRE_CML_GEN_ARGS} $CHRE_BUILD_TARGET" -o out/$CHRE_BUILD_TARGET "$@" && \
    pushd out/$CHRE_BUILD_TARGET > /dev/null
    if [[ $? -eq 0 ]]; then
      cmake -DCMAKE_EXPORT_COMPILE_COMMANDS=ON . && \
      echo "CMakeLists.txt and compile_commands.json have been generated at $(realpath .)"
    else
      return
    fi
    popd > /dev/null
    return
  fi

  if [[ $# > 1 || $1 != "-a" && $# == 1 ]]; then
    echo "Only -a and -C are supported options, mutual exclusive"
    return
  elif [[ $1 == "-a" ]]; then
    echo ""
    echo "WARN: accumulative build. Be aware that some of the changes like header files or make files might not be caught"
    echo ""
  else
    make clean
  fi

  # Making the target
  make OPT_LEVEL=s -j$(nproc) $CHRE_BUILD_TARGET || return 1

  if [[ $CHRE_TARGET_TYPE != "nanoapp" ]]; then
    return 0
  fi

  # Getting the .so file
  local so_files=(./out/$CHRE_BUILD_TARGET/*.so)
  if [[ ! -f "${so_files[0]}" ]]; then
    echo "Error: No .so file found in ./out/$CHRE_BUILD_TARGET/" >&2
    return 1
  elif [[ ${#so_files[@]} -gt 1 ]]; then
    echo "Error: Multiple .so files found. Not sure which one to sign:" >&2
    printf " - %s\n" "${so_files[@]}" >&2
    return 1
  fi
  local so_file="${so_files[0]}"

  # Stripping unneeded symbols
  llvm-strip $so_file --strip-unneeded

  # Checking external symbols
  if [[ $CHRE_TARGET_TYPE == "nanoapp" ]]; then
    python3 "$CHRE_DEV_SCRIPT_PATH/check_nanoapp_symbols.py" --nanoapp "$so_file"
  fi

  # Signing
  signed_path="./out/$CHRE_BUILD_TARGET/signed"
  if [[ ! -d $signed_path ]]; then
    mkdir -p $signed_path
  fi
  if [ -n "$CHRE_SIGNER_PATH" ]; then
    local signed_so_file="$signed_path/$(basename "$so_file")"
    echo "Signing $so_file -> $signed_so_file"
    if "$CHRE_SIGNER_PATH" "$so_file" "$signed_so_file"; then
      echo "Signing successful!"
    else
      echo "Error: Signing failed." >&2
      return 1
    fi
  else
    echo "Warning: No signer configured for platform '$CHRE_PLATFORM'. Skipping signing."
  fi

  # Printing the size
  echo -e "\nPrinting binary size of ${so_file}..."
  print_binary_size "$so_file" || return 1
}

#######################################
# Builds and flashes a CHRE target to a device.
#
# This function first calls `chre_make` to build the target and then invokes
# the `flash.py` script to perform the flashing operation.
# Arguments:
#   All arguments are passed directly to the flash.py script.
#######################################
chre_flash() {
  if [[ $CHRE_TARGET_TYPE == "libchre" ]]; then
    echo "Error: chre_flash is not supported for libchre target." >&2
    return 1
  fi

  chre_make || return 1
  python3 "$CHRE_DEV_SCRIPT_PATH/flash.py" "$@"
}

#######################################
# Prints all currently configured CHRE environment variables.
# Globals:
#   CHRE_ENVS (array of environment variable names)
# Arguments:
#   None
#######################################
chre_envs() {
  echo ""
  for env in "${CHRE_ENVS[@]}"; do
    printf "\033[32m%s\033[0m = %s\n" "$env" "${!env}"
  done
  echo ""
}

#######################################
# The main entry point for setting up the CHRE development environment.
#
# This function invokes `env_setup.py` to interactively prompt the user for
# configuration values. It then processes the output, which consists of
# `export` commands and `action_*` calls, to configure the shell session.
# Finally, it sets up the Python virtual environment.
# Arguments:
#   A platform-target string, e.g., "qsh-nanoapp".
#######################################
chre_lunch() {
  echo ""
  echo "============ Setting up environment for CHRE development ============"
  echo "NOTE: A default value is provided in the parenthesis when possible"
  echo ""

  # Clear out existing CHRE environment variables to prevent pollution
  if [[ -n "${CHRE_ENVS[*]}" ]]; then
    echo "Clearing existing CHRE environment variables..."
    for env_var in "${CHRE_ENVS[@]}"; do
      unset "$env_var"
    done
  fi

  commands=`python3 $CHRE_DEV_SCRIPT_PATH/env_setup.py "$@"` && \
  echo "exporting environment variables..." && \
  while read -r -u 3 command; do  # Read from fd 3 to save stdin for user input
    eval "export $command"
    if [[ $? -ne 0 ]]; then
      echo "Error evaluating export $command" >&2
      onExit && return 1
    fi
  done 3<<< "$commands" && \
  _setup_python_virtual_env

  if [[ $? -ne 0 ]]; then
    onExit && return 1
  else
   echo ""
   echo "Environment variables set up for CHRE development:"
   chre_envs
    onSuccess
  fi
}

#######################################
# Dumps the configured CHRE environment variables into a text file.
# Arguments:
#   Path to the file to be generated.
#######################################
chre_dump_env() {
  if [ -z "$1" ]; then
    echo "Usage: chre_dump_env <file>"
    return 1
  fi
  if [ ${#CHRE_ENVS[@]} -eq 0 ]; then
    echo "Error: CHRE_ENVS is empty. Run chre_lunch first." >&2
    return 1
  fi

  > "$1"
  for var in "${CHRE_ENVS[@]}"; do
    echo "$var=\"${!var}\"" >> "$1"
  done
  echo "Environment variables saved to $1"
}

#######################################
# Loads CHRE environment variables from a given text file and sets up the environment.
# Arguments:
#   Path to the file to load.
#######################################
chre_load_env() {
  if [ -z "$1" ]; then
    echo "Usage: chre_load_env <file>"
    return 1
  fi

  if [ ! -f "$1" ]; then
    echo "Error: File $1 not found." >&2
    return 1
  fi

  # Clear existing CHRE environment variables
  if [[ -n "${CHRE_ENVS[*]}" ]]; then
    for env_var in "${CHRE_ENVS[@]}"; do
      unset "$env_var"
    done
  fi

  local loaded_keys=()

  while IFS= read -r line || [[ -n "$line" ]]; do
    # Skip comments and empty lines
    [[ -z "$line" || "$line" =~ ^[[:space:]]*# ]] && continue

    if [[ "$line" =~ ^([A-Za-z_][A-Za-z0-9_]*)=(.*)$ ]]; then
      local key="${BASH_REMATCH[1]}"
      local val="${BASH_REMATCH[2]}"
      # Strip enclosing double or single quotes if present
      if [[ "$val" =~ ^\"(.*)\"$ || "$val" =~ ^\'(.*)\'$ ]]; then
        val="${BASH_REMATCH[1]}"
      fi
      export "$key"="$val"
      loaded_keys+=("$key")
    fi
  done < "$1"

  CHRE_ENVS=("${loaded_keys[@]}")

  if [[ -n "$CHRE_DEV_PATH" ]]; then
    mkdir -p "$CHRE_DEV_PATH"
  fi

  local CHRE_NON_INTERACTIVE=true
  _setup_python_virtual_env

  if [[ $? -eq 0 ]]; then
    echo -e "\nEnvironment variables successfully loaded from $1:"
    chre_envs
  else
    return 1
  fi
}
