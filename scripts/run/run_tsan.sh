#!/usr/bin/env bash

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="$ROOT/build/tsan"
BENCH_DIR="$BUILD_DIR/benchmarks"

if [[ ! -d "$BUILD_DIR" ]]; then
    printf '\033[0;31mERROR: TSan build not found at %s\033[0m\n' \
        "$BUILD_DIR" >&2
    printf 'Run ./scripts/build/build_tsan.sh first.\n' >&2
    exit 1
fi

printf '\033[0;34mRunning tests with ThreadSanitizer...\033[0m\n'

cd "$BUILD_DIR"
ctest --output-on-failure

printf '\n\033[0;34mRunning benchmarks with ThreadSanitizer...\033[0m\n'

if [[ -d "$BENCH_DIR" ]]; then
    for bench in "$BENCH_DIR"/bench_*; do
        if [[ -x "$bench" ]]; then
            printf '\n\033[1;33mRunning: %s\033[0m\n' \
                "$(basename "$bench")"
            "$bench"
        fi
    done

    # order_processing_latency is a standalone latency executable rather
    # than a Google Benchmark binary, so it is run separately.
    if [[ -x "$BENCH_DIR/order_processing_latency" ]]; then
        printf '\n\033[1;33mRunning: order_processing_latency\033[0m\n'
        "$BENCH_DIR/order_processing_latency"
    fi
else
    printf '\033[1;33mWarning: benchmark directory not found - skipping benchmarks\033[0m\n'
fi