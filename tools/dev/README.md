# CHRE Development Tools

This directory provides the essential tools and configuration files for
establishing a development environment for the Context Hub Runtime Environment
(CHRE). The [Usage](#usage) section details the operational procedures, while
the [Configuration](#configuration) section explains the setup of shell
environment variables via `env_config.json`. Several [Python scripts](#public)
are designed for standalone use to support specific development tasks.

## Quick start

To begin, ensure the `system/chre` project is checked out, for instance, at
`~/main/system/chre`. Then, execute `source
~/main/system/chre/tools/dev/env_setup.sh && chre_lunch <platform-target>`. This
initial step requires a one-time configuration of the necessary environment
variables, after which the development environment will be ready. When needed
`chre_lunch` also supports customized config file: `chre_lunch -c
<path-to-config> <platform-target>`.

```bash
# To build a target, run chre_make from the folder where the target's makefile is located
chre_make
```

```bash
# Generate CMakeLists.txt and compile_commands.json
chre_make -C
```

```bash
# Flash the target onto the device
chre_flash
```

```bash
# List all the CHRE configured environment variables
chre_envs
```

### IDE integration

#### CLion

the `CMakelist.txt` generated can be opened directly by `clion`. Use `Tools ->
CMake -> Change Project Root` to specify the real source path.

#### VSCode

Install `clangd` extension to make use of the `compile_commands.json` so that
vscode can provide indexing, code jumping, etc. To configure that, add below
arguments to `Clangd: arguments`:

```
"clangd.arguments": [
    "-background-index",
    "-compile-commands-dir=PATH-TO-compile_commands.json"
]
```

## Usage

### Set up the environment

To set up the CHRE development environment, run `source env_setup.sh` to
initiate shell commands, which will enable commands like `chre_lunch`, etc. Here
is a list of commands available after sourcing the `env_setup.sh` script.

-   `chre_envs`: Prints all the environment variables set up for CHRE
    development.
-   `chre_lunch [-c <config_file>] [-i|--interactive] <platform-target>`: Sets
    up the environment for specific platform and target combination.
    -   `-c <config_file>`: specifying an alternative configuration file instead
        of the default `env_config.json`.
    -   `-i` or `--interactive`: By default, if a default value is provided in
        the config file for an environment variable it will be used directly
        without asking the user to specify. This option allows the user to
        manually enter a value for each environment variable regardless.
-   `chre_make [-C] [-s <src_path>]`: Builds the CHRE target. `-s` option allows
    the user to specify a separate source path. `-C` option generates
    `CMakeLists.txt` and `compile_commands.json`.
-   `chre_flash [-R]`: Build the target and flash the device with a signed
    binary. Reboot the device if `-R` is provided.

Now running `chre_lunch <platform-target>` will set up environment for a
specific platform and target combination. For example, to start development of
nanoapp on tinysys platform, run `chre_lunch tinysys-nanoapp`. This step is
required to enable `chre_make` and `chre_flash` to work.

Note that a list of command-line tools are required. For example, `pyenv` is
needed to set up python virtual environment, `cmake` is needed to generate
`compile_commands.json` from a CMake_lists.txt. When running `chre_lunch`, it
will list out all the missing command-line tools that are required. The user
will get an option to have them installed via `sudo apt install ...`.

### Build a target

After setting up the environment for a specific platform and target combination,
a CHRE target (e.g., `nanoapp` or `libchre`) can be built by running `chre_make`
from the folder where the target Makefile is defined.

The command will also sign the binary and check if there are any external
symbols that are unresolvable.

#### Use `-C` option to generate `CMakeLists.txt` and `compile_commands.json`

When `-C` option is provided, `chre_make`can generate `CMakeLists.txt` and
`compile_commands.json`. An additional source path can be provided using `-s`,
which fits for the project that the build folder is separated from the src
folder. For example:

```
chre_make -C -s ../../src/source_files_path
```

Note that `chre_make` will only generate above two files when `-C` is provided.
This is because the dryrun output of making the target is used extract source
files, include directories, compiler flags, and macro definitions. Therefore, to
generate the target binary please do not add `-C`. if `chre_make -C` requires
additional arguments for `make`, define a shell environment variable named
`CHRE_CML_GEN_ARGS` of type `list[key_value]` in `env_variables` for that target.

#### Use `-a` for accumulative build

`chre_make -a` does accumulative build, which means it won't run `make clean`
before compiling the code. The reason that `make clean` is always done by
default is because it's known that some of the changes like header files and
macro definitions in the makefiles might be overlooked during the accumulative
build. Therefore, option `-a` is discouraged.

### Flash the target onto the device

After building the target, it can be flashed onto the device by running
`chre_flash`. The location that the binary is copied to is determined by the
setting of "install_location" in the `env_config.json`.

Typically, to effectively load the target binary additional on-device action is
needed. By default, if `quick_flash_command` (see
[Target Configuration Fields](#target-configuration-fields) for details) is set
it will be executed. If it's not set but `contexthub_cli` exists under
/vendor/bin while the target type is `nanoapp`, it will be used to unload and
load the nanoapp. When `-R` option is provided, the above options will be
skipped and the device will always be rebooted.

## Configuration

The configuration of the environment is done through the `env_config.json` file.
It allows for specifying different build targets, environment variables, and
Python versions for various hardware and software platforms.

### Top-Level Structure

The file consists of a JSON array, where each object in the array represents a
single platform configuration.

```json
[
  {
    "platform": "...",
    ...
  },
  {
    "platform": "...",
    ...
  }
]
```

### Platform Configuration Fields

Each platform configuration object has the following fields:

-   `platform` (string, required): A unique name identifying the platform (e.g.,
    "qsh", "tinysys").
-   `signer` (string, optional): Once signer is configured, `chre_make` will
    incur the signer script to sign the binary. All the signer scripts will be
    provided two arguments: input_file and output_file. Two examples are
    included in this folder for tinysys and qsh: `sign_tinysys.sh` and
    `sign_qsh.sh`.
-   `python_version` (string, optional): The required Python version for
    development on this platform, if not specified, the default python version
    will be used.
-   `common_env_variables` (array, optional): An array of objects where each
    defines a shell environment variables that are common to all targets within
    this platform.
-   `targets` (array, required): An array of target-specific configuration
    objects.

### Target Configuration Fields

Each object within the `targets` array defines a specific build target and has
the following fields:

-   `name` (string, required): A descriptive name for the target (e.g.,
    "nanoapp", "shim").
-   `build_target` (string, required): The identifier for the build system
    (e.g., "aosp_hexagonv66_qsh").
-   `install_location` (string, optional): The path where the output binary of
    the build will be installed on the connected physical device. If this is not
    specified, the output binary will not be installed.
-   `quick_flash_command` (string, optional): A command that can be used to
    quickly load the target after copying the files onto the device.
-   `env_variables` (array, optional): An array of objects where each defines a
    shell environment variables that are specific to this target.

### Environment Variable Fields

The environment variable objects, found in both `common_env_variables` and a
target's `env_variables`, are *exported* shell variables defined in the current
shell and will exist in spawned child shell sessions. Each environment variable
object has the following structure:

-   `name` (string, required): The name of the environment variable (e.g.,
    "ANDROID_BUILD_TOP").
-   `description` (string, required): A brief description of the variable's
    purpose and the expected value.
-   `type` (string, required): The type of the variable, which can be:
    -   `path`: Represents a file system path.
    -   `value`: A simple string value. At this moment only `-` and characters
        from `[a-zA-Z0-9_]` are allowed.
    -   `file`: Represents a path to a file.
    -   `key_value`: A string value formatted as `KEY=VALUE`.
    -   `list[<type>]`: Represents a list of values of the specified type,
        separated by spaces (e.g., `list[file]` or `list[key_value]`).
-   `default` (string or array, optional): The default value for the environment
    variable. This can be a static string, an array of strings (for `list`
    types), or can reference other environment variables using the `$` syntax
    (e.g., `$ANDROID_BUILD_TOP/external/nanopb-c`).
    Note that although using an environment variable to define another is
    supported, the variable on the right side must be defined prior to the variable
    on the left side.
    `common_env_variables` fields are parsed before target-specific
    `env_variables` fields.
-   `default_action` (array, optional): An array of strings defining an action
    to be executed to obtain the default value if it's not already set. The
    first element is the action name, followed by its parameters.

### Actions

Actions are compound operations that are not easy to fulfil with simple shell
commands. Predefined actions listed below are supported. Behind the scene they
are executed though dedicated python functions defined in `env_setup.py`.

-   `action_clone_repo`: Clones a git repository. The parameters are:

    -   Repository URL (string, required): The URL of the git repository to
        clone.
    -   Branch (string, required): The branch to clone.
    -   Destination Path (string, required): The path where the repository will
        be cloned. For example,

        ```json
        "default_action": [
        "action_clone_repo",
        "https://a-link.to.your.qsh.branch",
        "$QSH_BRANCH",
        "$CHRE_DEV_PATH/mirror-qsh-$QSH_BRANCH"
        ]
        ```

        the above action will clone the qsh repository from the branch specified
        by the environment variable `QSH_BRANCH` into the directory
        `$CHRE_DEV_PATH/mirror-qsh-$QSH_BRANCH`.

## File Structure

The CHRE development environment maintains a structured file system to ensure
consistency and isolation between different platform-target configurations. This
organization is centered around the `CHRE_DEV_PATH` environment variable.

### `CHRE_DEV_PATH`

This is the root directory for all development files related to a specific
platform-target combination. It is automatically set to
`~/.chre_dev/<platform_name>-<target_name>` when you run `chre_lunch`. For
example, if you run `chre_lunch tinysys-nanoapp`, `CHRE_DEV_PATH` will be set to
`~/.chre_dev/tinysys-nanoapp`.

### Python Virtual Environment

To maintain dependency isolation, a Python virtual environment is created within
the `CHRE_DEV_PATH`. Specifically, it is located at `$CHRE_DEV_PATH/venv`. This
ensures that each platform-target combination has its own set of Python
packages, preventing version conflicts.

### `env_vars.txt`

To streamline the setup process, the environment variables you provide during
the `chre_lunch` are saved to a file named `env_vars.txt` inside the
`CHRE_DEV_PATH`. The next time you run `chre_lunch` for the same
platform-target, the script will detect this file and ask if you want to reuse
the saved settings. This feature saves you from re-entering the same information
repeatedly.

## Python Scripts

### Internal

Scripts listed here are used internally by the shell commands. Using them
directly is not supported.

-   `env_setup.py`: A helper script used to set up the CHRE development
    environment. It is used internally by the shell script `env_setup.sh`.
-   `flash.py`: A tool to flash the device with a signed binary.
-   `shell_util.py`: A utility library for shell scripts.

### public

Scripts listed here can be used as a stand-alone tool to facilitate special
needs. Run them with `-h` or `--help` to see the instructions.

-   `cml_gen.py`: Generates `CMakeLists.txt` and `compile commands.json` files
    for the corresponding CHRE target.
-   `check_nanoapp_symbols.py`: Checks dynamic symbols and find out if any of
    them is unresolvable.
-   `tinsys_nanoapp_signer.py`: A tool to sign nanoapps for tinysys.
-   `napp_xray.py`: A tool that can print out mem size and metadata of nanoapp
    binaries.

## Python Packages

The required packages are specified in `requirements.in` and the installation is
done via `requirements.txt` that enforcing hashes of the packages.
