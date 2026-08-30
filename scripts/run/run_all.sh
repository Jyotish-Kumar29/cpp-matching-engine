#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
RUN_DIR="$ROOT/scripts/run"

BLUE=$'\033[0;34m'
GREEN=$'\033[0;32m'
NC=$'\033[0m'

printf '%s==================================================%s\n' "$BLUE" "$NC"
printf '%s    RUNNING ALL TESTS AND BENCHMARKS (NORMAL)     %s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

"$RUN_DIR/run_tests.sh"
"$RUN_DIR/run_benchmarks.sh"

printf '\n%s==================================================%s\n' "$BLUE" "$NC"
printf '%s RUNNING ALL TESTS AND BENCHMARKS (ASan + UBSan)  %s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

"$RUN_DIR/run_asan.sh"

printf '\n%s==================================================%s\n' "$BLUE" "$NC"
printf '%s RUNNING ALL TESTS AND BENCHMARKS (TSan)          %s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

"$RUN_DIR/run_tsan.sh"

printf '\n%sAll test and benchmark runs completed successfully!%s\n' "$GREEN" "$NC"