#!/usr/bin/env bash
set -euo pipefail

PRESET="${1:-default}"
BUILD_DIR="build"
if [[ "$PRESET" == "asan" ]]; then
    BUILD_DIR="build-asan"
elif [[ "$PRESET" == "debug" ]]; then
    BUILD_DIR="build-debug"
fi

cmake --preset "$PRESET"
cmake --build "$BUILD_DIR"
