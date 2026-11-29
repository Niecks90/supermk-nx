#!/usr/bin/env bash
set -euo pipefail

export DEVKITPRO="${DEVKITPRO:-/opt/devkitpro}"
if [ ! -f "$DEVKITPRO/cmake/Switch.cmake" ]; then
    echo "Error: DEVKITPRO Switch.cmake not found at $DEVKITPRO/cmake/Switch.cmake" >&2
    exit 1
fi

BUILD_DIR="${1:-build}"
cmake -S . -B "$BUILD_DIR" \
    -DCMAKE_TOOLCHAIN_FILE="$DEVKITPRO/cmake/Switch.cmake" \
    -DCMAKE_BUILD_TYPE=Release

cmake --build "$BUILD_DIR" -j"$(nproc)"
echo "Built: $BUILD_DIR/smk-nx.nro"
