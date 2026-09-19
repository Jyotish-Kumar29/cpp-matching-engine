#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
RUN_DIR="$ROOT/scripts/run"

# ---- automatic logging -------------------------------------------------------
LOG_DIR="$ROOT/docs/tests_logs"
TIMESTAMP="$(date +%Y%m%d_%H%M%S)"
LOG_FILE="$LOG_DIR/all_tests_results_${TIMESTAMP}.log"
mkdir -p "$LOG_DIR"

# Runs on any exit (success, failure, Ctrl-C): strip ANSI colour codes from the
# saved log so it is plain text, then tell the user where it is.
finalize_log() {
    sed -i -E 's/\x1B\[[0-9;]*[A-Za-z]//g' "$LOG_FILE" 2>/dev/null || true
    printf 'Log saved to: %s\n' "${LOG_FILE#"$ROOT"/}"
}
trap finalize_log EXIT

BLUE=$'\033[0;34m'
GREEN=$'\033[0;32m'
NC=$'\033[0m'

run_everything() {
    set -euo pipefail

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
}

# Show output live AND write it to the log. Capture the exit status of the
# run itself (not of tee) so failures still fail the script.
set +e
run_everything 2>&1 | tee "$LOG_FILE"
STATUS=${PIPESTATUS[0]}
set -e

exit "$STATUS"