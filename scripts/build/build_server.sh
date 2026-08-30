#!/usr/bin/env bash

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="$ROOT/build/server"

if ! command -v cmake &>/dev/null; then
    printf '\033[0;31mERROR: cmake is not installed or not in PATH\033[0m\n' >&2
    exit 1
fi

printf '\033[0;34m=== Building optimized server only ===\033[0m\n'

mkdir -p "$BUILD_DIR"
cd "$BUILD_DIR"

cmake "$ROOT" \
    -DCMAKE_BUILD_TYPE=Release \
    -DENABLE_LTO=ON \
    -DENABLE_NATIVE=ON \
    -DBUILD_TESTS=OFF \
    -DBUILD_BENCHMARKS=OFF

cmake --build . -j"$(nproc)"

printf '\033[0;32m✓ Server built: %s/matching-engine\033[0m\n' "$BUILD_DIR"