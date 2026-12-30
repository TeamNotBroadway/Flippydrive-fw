#!/bin/bash
# Source from a Linux/WSL shell for the matching tools and individual make targets.
# Login scripts often export DEVKITPRO=/opt/devkitpro. Prefer the project's
# tools, unless the caller explicitly selects its own environment.
fd_tools=$HOME/fd-build/toolchain
if [[ ${FD_USE_ENV:-0} != 1 ]]; then
    if [[ -x $fd_tools/arm/bin/arm-none-eabi-gcc ]]; then
        PICO_TOOLCHAIN_PATH=$fd_tools/arm
        unset FD_CC OBJDUMP
    fi
    if [[ -f $fd_tools/pico-sdk/pico_sdk_init.cmake ]]; then
        PICO_SDK_PATH=$fd_tools/pico-sdk
        unset PICO_TINYUSB_PATH
    fi
    if [[ -x $fd_tools/devkitpro/devkitPPC/bin/powerpc-eabi-gcc ]]; then
        DEVKITPRO=$fd_tools/devkitpro
    fi
fi
export PICO_SDK_PATH=${PICO_SDK_PATH:-$fd_tools/pico-sdk}
export PICO_TOOLCHAIN_PATH=${PICO_TOOLCHAIN_PATH:-$fd_tools/arm}
export DEVKITPRO=${DEVKITPRO:-$fd_tools/devkitpro}
export DEVKITPPC=$DEVKITPRO/devkitPPC
export OGC_BUILD=${OGC_BUILD:-$HOME/fd-build/libogc2-70f80d8}
export OGC=${OGC:-$OGC_BUILD}
export LIBOGC2=${LIBOGC2:-$OGC_BUILD}
export FD_CC=${FD_CC:-$PICO_TOOLCHAIN_PATH/bin/arm-none-eabi-gcc}
export OBJDUMP=${OBJDUMP:-$PICO_TOOLCHAIN_PATH/bin/arm-none-eabi-objdump}
export LD_LIBRARY_PATH=$PICO_TOOLCHAIN_PATH/hostlib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}
export PATH=$PICO_TOOLCHAIN_PATH/bin:$DEVKITPPC/bin:$DEVKITPRO/tools/bin:$PATH
unset fd_tools

fd_check_build_tools() {
    local tool
    # Keep the original WSL installations as a fallback for existing checkouts.
    if ! command -v cmake >/dev/null || ! command -v ninja >/dev/null; then
        export PATH="$PATH:/mnt/c/Tools/cmake-3.31.8-linux-x86_64/bin:/mnt/c/Tools/ninja-linux-1.12.1"
    fi
    for tool in cmake ninja; do
        if ! command -v "$tool" >/dev/null; then
            echo "Missing $tool. Install the host packages listed in docs/BUILD.md." >&2
            return 1
        fi
    done
}

# Fail before rebuilding GameCube programs if CMake would reject this tree
# or silently keep a different compiler from an older configuration.
fd_check_arm_build() {
    local src=$1 cache=$HOME/fd-build/$2/CMakeCache.txt name path want
    fd_check_build_tools || return 1
    if [[ -f $cache ]]; then
        while IFS='=' read -r name path; do
            case "$name" in
                CMAKE_HOME_DIRECTORY:*) want=$src ;;
                CMAKE_C_COMPILER:*) want=$PICO_TOOLCHAIN_PATH/bin/arm-none-eabi-gcc ;;
                PICO_SDK_PATH:*) want=$PICO_SDK_PATH ;;
                *) continue ;;
            esac
            if [[ ! $path -ef $want ]]; then
                echo "$cache selects $path, expected $want. Use a separate HOME as in docs/BUILD.md." >&2
                return 1
            fi
        done < "$cache"
    fi
    python3 -IB "$(dirname "${BASH_SOURCE[0]}")/setup_arm.py" --check-installed
}
