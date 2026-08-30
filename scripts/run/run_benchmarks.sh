#!/usr/bin/env bash

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

BENCH_DIR="$ROOT/build/tests_benchmarks/benchmarks"
FILTER="${1:-}"

SERVER_MANAGER="$SCRIPT_DIR/manage_server.sh"
SERVER_PORT=8080

# cold_server_latency configuration.
COLD_MAX_TIER=4
COLD_RNG_SEED=42
COLD_PROGRESS_EVERY=50000
COLD_CONNECTIONS=16

RED=$'\033[0;31m'
GREEN=$'\033[0;32m'
YELLOW=$'\033[1;33m'
BLUE=$'\033[0;34m'
NC=$'\033[0m'

if [[ ! -d "$BENCH_DIR" ]]; then
    printf '%sERROR: Benchmarks not built at %s%s\n' \
        "$RED" "$BENCH_DIR" "$NC" >&2
    printf 'Run ./scripts/build/build_tests_benchmarks.sh first.\n' >&2
    exit 1
fi

if [[ ! -x "$SERVER_MANAGER" ]]; then
    printf '%sERROR: Server manager not found or not executable: %s%s\n' \
        "$RED" "$SERVER_MANAGER" "$NC" >&2
    exit 1
fi

cd "$ROOT"

# Server-dependent benchmarks always start and stop their own server instance.
# This prevents one benchmark configuration from leaking state into the next.
SERVER_RUNNING=0

cleanup_server() {
    if [[ $SERVER_RUNNING -eq 1 ]]; then
        printf '%sStopping server (cleanup)...%s\n' \
            "$YELLOW" "$NC"
        "$SERVER_MANAGER" stop || true
        SERVER_RUNNING=0
    fi
}

trap cleanup_server EXIT

start_server() {
    printf '%sStarting server on port %s...%s\n' \
        "$YELLOW" "$SERVER_PORT" "$NC"

    "$SERVER_MANAGER" start "$SERVER_PORT"
    SERVER_RUNNING=1
}

stop_server() {
    printf '%sStopping server...%s\n' \
        "$YELLOW" "$NC"

    "$SERVER_MANAGER" stop
    SERVER_RUNNING=0
}

printf '%sRunning benchmarks (filter: %s)...%s\n' \
    "$BLUE" "${FILTER:-none}" "$NC"

# ==============================================================================
# 1. Google Benchmark suite
# ==============================================================================

printf '\n%s==================================================%s\n' "$BLUE" "$NC"
printf '%s1. GOOGLE BENCHMARK SUITE%s\n' "$BLUE" "$NC"
printf '%s   (In-process microbenchmarks, no server needed)%s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

for bench in "$BENCH_DIR"/bench_*; do
    if [[ -x "$bench" ]]; then
        printf '\n%sRunning: %s%s\n' \
            "$YELLOW" "$(basename "$bench")" "$NC"

        if [[ -n "$FILTER" ]]; then
            "$bench" --benchmark_filter="$FILTER"
        else
            "$bench"
        fi
    fi
done

# ==============================================================================
# 2. In-process order-processing latency
# ==============================================================================

printf '\n%s==================================================%s\n' "$BLUE" "$NC"
printf '%s2. IN-PROCESS ORDER-PROCESSING LATENCY%s\n' "$BLUE" "$NC"
printf '%s   (No server needed)%s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

ORDER_LATENCY_BIN="$BENCH_DIR/order_processing_latency"

if [[ -x "$ORDER_LATENCY_BIN" ]]; then
    printf '\n%sRunning: order_processing_latency%s\n' \
        "$YELLOW" "$NC"
    "$ORDER_LATENCY_BIN"
else
    printf '%sWarning: order_processing_latency not found or not executable - skipping%s\n' \
        "$YELLOW" "$NC"
fi

# ==============================================================================
# 3. Whole-server latency
#
# Each workload configuration runs against a fresh server instance so that
# state from one configuration cannot affect the next.
# ==============================================================================

printf '\n%s==================================================%s\n' "$BLUE" "$NC"
printf '%s3. WHOLE-SERVER LATENCY BENCHMARKS%s\n' "$BLUE" "$NC"
printf '%s   Each workload is run against a fresh server%s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

COLD_LATENCY_BIN="$BENCH_DIR/cold_server_latency"

if [[ -x "$COLD_LATENCY_BIN" ]]; then
    printf '\n%sRunning: cold_server_latency (default workload, target 1,000,000 orders, %s connections)%s\n' \
        "$YELLOW" "$COLD_CONNECTIONS" "$NC"

    start_server
    "$COLD_LATENCY_BIN"
    stop_server

    # Workload:
    # NEW_BUY=25%
    # NEW_SELL=25%
    # CANCEL=15%
    # GET_ORDER=25%
    # GET_TRADE=10%
    # GET_MY_ORDERS=0%
    # GET_MY_TRADES=0%

    printf '\n%sRunning: cold_server_latency (large-response commands disabled)%s\n' \
        "$YELLOW" "$NC"

    start_server
    "$COLD_LATENCY_BIN" 25 25 15 25 10 0 0
    stop_server
else
    printf '%sWarning: cold_server_latency not found or not executable - skipping%s\n' \
        "$YELLOW" "$NC"
fi

STEADY_LATENCY_BIN="$BENCH_DIR/steady_server_latency"

if [[ -x "$STEADY_LATENCY_BIN" ]]; then
    printf '\n%sRunning: steady_server_latency (default workload)%s\n' \
        "$YELLOW" "$NC"

    start_server
    "$STEADY_LATENCY_BIN"
    stop_server

    # Workload:
    # NEW_BUY=25%
    # NEW_SELL=25%
    # CANCEL=15%
    # GET_ORDER=25%
    # GET_TRADE=10%
    # GET_MY_ORDERS=0%
    # GET_MY_TRADES=0%

    printf '\n%sRunning: steady_server_latency (large-response commands disabled)%s\n' \
        "$YELLOW" "$NC"

    start_server
    "$STEADY_LATENCY_BIN" 25 25 15 25 10 0 0
    stop_server
else
    printf '%sWarning: steady_server_latency not found or not executable - skipping%s\n' \
        "$YELLOW" "$NC"
fi

printf '\n%sAll whole-server latency benchmarks completed.%s\n' \
    "$GREEN" "$NC"