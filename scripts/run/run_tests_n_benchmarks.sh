#!/usr/bin/env bash

set -uo pipefail

# Orchestration only: test execution belongs to run_tests.sh,
# benchmark execution belongs to run_benchmarks.sh, and server
# lifecycle is handled by manage_server.sh through those scripts.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

TESTS_SCRIPT="$SCRIPT_DIR/run_tests.sh"
BENCH_SCRIPT="$SCRIPT_DIR/run_benchmarks.sh"

RED=$'\033[0;31m'
GREEN=$'\033[0;32m'
BLUE=$'\033[0;34m'
NC=$'\033[0m'

FAIL=0

if [[ ! -x "$TESTS_SCRIPT" ]]; then
    printf '%sERROR: run_tests.sh not found or not executable: %s%s\n' \
        "$RED" "$TESTS_SCRIPT" "$NC" >&2
    exit 1
fi

if [[ ! -x "$BENCH_SCRIPT" ]]; then
    printf '%sERROR: run_benchmarks.sh not found or not executable: %s%s\n' \
        "$RED" "$BENCH_SCRIPT" "$NC" >&2
    exit 1
fi

printf '%s==================================================%s\n' "$BLUE" "$NC"
printf '%sRUNNING: run_tests.sh%s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

if "$TESTS_SCRIPT"; then
    printf '%srun_tests.sh completed successfully%s\n' \
        "$GREEN" "$NC"
else
    printf '%srun_tests.sh reported failures%s\n' \
        "$RED" "$NC"
    FAIL=1
fi

printf '\n%s==================================================%s\n' "$BLUE" "$NC"
printf '%sRUNNING: run_benchmarks.sh%s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

if "$BENCH_SCRIPT"; then
    printf '%srun_benchmarks.sh completed successfully%s\n' \
        "$GREEN" "$NC"
else
    printf '%srun_benchmarks.sh reported failures%s\n' \
        "$RED" "$NC"
    FAIL=1
fi

printf '\n%s==================================================%s\n' "$BLUE" "$NC"
printf '%sCOMBINED SUMMARY%s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

if [[ $FAIL -eq 0 ]]; then
    printf '%sALL TESTS AND BENCHMARKS PASSED%s\n' \
        "$GREEN" "$NC"
    exit 0
fi

printf '%sSOME TESTS OR BENCHMARKS FAILED%s\n' \
    "$RED" "$NC"
exit 1