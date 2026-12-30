#!/bin/bash
# Configure and build a CMake project under WSL with the firmware's toolchain.
# Usage (inside WSL): tools/wsl_build.sh SOURCE_DIR BUILD_NAME
# The build tree goes in ~/fd-build/BUILD_NAME (WSL's own filesystem; /mnt is slow).
set -e
SRC=$(realpath "$1"); B=~/fd-build/$2
source "$(dirname "$0")/env.sh"
fd_check_arm_build "$SRC" "$2"
# __DATE__ in the originals is "Jun  6 2025"; gcc takes it from SOURCE_DATE_EPOCH.
export SOURCE_DATE_EPOCH=1749211200
# Fall back to the original WSL install only when the host lacks a tool.
export PATH="$PATH:/mnt/c/Tools/cmake-3.31.8-linux-x86_64/bin:/mnt/c/Tools/ninja-linux-1.12.1"
if [[ -n ${JOBS:-} ]]; then
    export CMAKE_BUILD_PARALLEL_LEVEL="$JOBS"
fi
cmake -S "$SRC" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release -DPICO_BOARD=pico "${@:3}"
cmake --build "$B"
