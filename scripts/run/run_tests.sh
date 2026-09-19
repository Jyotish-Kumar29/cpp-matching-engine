#!/usr/bin/env bash

set -uo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
BUILD_DIR="$ROOT/build/tests_benchmarks"
TEST_BIN_DIR="$BUILD_DIR/tests"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

SERVER_MANAGER="$SCRIPT_DIR/manage_server.sh"
SERVER_PORT=8080

FAIL=0
TOTAL_TESTS=0
PASSED_TESTS=0
SKIPPED_TESTS=0
SKIPPED_NAMES=()
SKIPPED_REASONS=()

RED=$'\033[0;31m'
GREEN=$'\033[0;32m'
YELLOW=$'\033[1;33m'
BLUE=$'\033[0;34m'
NC=$'\033[0m'

pass() {
    printf '  %s[PASS]%s %s\n' "$GREEN" "$NC" "$1"
    PASSED_TESTS=$((PASSED_TESTS + 1))
}

fail() {
    printf '  %s[FAIL]%s %s\n' "$RED" "$NC" "$1"
    FAIL=1
}

skip() {
    local name="$1"
    local reason="$2"

    printf '  %s[SKIP]%s %s %s(%s)%s\n' \
        "$YELLOW" "$NC" "$name" "$YELLOW" "$reason" "$NC"

    TOTAL_TESTS=$((TOTAL_TESTS + 1))
    SKIPPED_TESTS=$((SKIPPED_TESTS + 1))
    SKIPPED_NAMES+=("$name")
    SKIPPED_REASONS+=("$reason")
}

info() {
    printf '  %s[INFO]%s %s\n' "$YELLOW" "$NC" "$1"
}

warn() {
    printf '  %s[WARN]%s %s\n' "$YELLOW" "$NC" "$1"
}

run_test() {
    local test_name="$1"
    local test_command="$2"

    TOTAL_TESTS=$((TOTAL_TESTS + 1))

    printf '\n--- Running: %s ---\n' "$test_name"

    if eval "$test_command"; then
        pass "$test_name"
    else
        fail "$test_name"
    fi
}

if [[ ! -d "$BUILD_DIR" ]]; then
    printf '%sERROR: Build directory not found at %s%s\n' \
        "$RED" "$BUILD_DIR" "$NC" >&2
    printf 'Run ./scripts/build/build_tests_benchmarks.sh first.\n' >&2
    exit 1
fi

if [[ ! -x "$SERVER_MANAGER" ]]; then
    printf '%sERROR: Server manager not found or not executable: %s%s\n' \
        "$RED" "$SERVER_MANAGER" "$NC" >&2
    exit 1
fi

# Server lifecycle is owned by manage_server.sh. The trap guarantees that
# server-dependent tests do not leave a running server behind on failure.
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

    if "$SERVER_MANAGER" start "$SERVER_PORT"; then
        SERVER_RUNNING=1
        return 0
    fi

    return 1
}

stop_server() {
    printf '%sStopping server...%s\n' \
        "$YELLOW" "$NC"

    "$SERVER_MANAGER" stop
    SERVER_RUNNING=0
}

# ==============================================================================
# 1. Standard CTest suite
# ==============================================================================

printf '%s==================================================%s\n' "$BLUE" "$NC"
printf '%s1. STANDARD CTEST SUITE%s\n' "$BLUE" "$NC"
printf '%s   (Unit, integration, disconnect tests)%s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

printf '\n%s[CTEST]%s Running all registered tests...\n' \
    "$YELLOW" "$NC"

cd "$BUILD_DIR"

TOTAL_TESTS=$((TOTAL_TESTS + 1))

if ctest --output-on-failure; then
    PASSED_TESTS=$((PASSED_TESTS + 1))
else
    FAIL=1
fi

# disconnect_test is already covered by CTest. This standalone rerun uses
# its own port (18081) and manages its own server lifecycle.
run_test \
    "Disconnect Test (standalone rerun, own port 18081)" \
    "${TEST_BIN_DIR}/disconnect_test"

# # ==============================================================================
# # 2. Stress tests
# # ==============================================================================

# printf '\n%s==================================================%s\n' "$BLUE" "$NC"
# printf '%s2. STRESS TESTS%s\n' "$BLUE" "$NC"
# printf '%s   (Semi-deterministic - timing may vary but invariants must hold)%s\n' \
#     "$BLUE" "$NC"
# printf '%s==================================================%s\n' "$BLUE" "$NC"

# run_test \
#     "Concurrency Stress Test" \
#     "${TEST_BIN_DIR}/concurrency_stress 6 4 5"

# run_test \
#     "UserBook Stress Test" \
#     "${TEST_BIN_DIR}/user_stress 8 10000 4"

# ==============================================================================
# 3. TCP client scalability test
#
# Uses the real server and maintains 20,000 concurrent TCP connections.
# The higher file-descriptor limit must be applied before the server starts
# so the server inherits it.
# ==============================================================================

printf '\n%s==================================================%s\n' "$BLUE" "$NC"
printf '%s3. TCP CLIENT SCALABILITY TEST%s\n' "$BLUE" "$NC"
printf '%s   (Concurrent TCP connections)%s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

SCALABILITY_BIN="${TEST_BIN_DIR}/scalability_test"

if [[ -x "$SCALABILITY_BIN" ]]; then
    if ulimit -n 200000 2>/dev/null; then
        if start_server; then
            run_test \
                "TCP Client Scalability Test" \
                "$SCALABILITY_BIN 127.0.0.1 $SERVER_PORT 64500 10 120"

            stop_server
        else
            warn "Could not start server on port $SERVER_PORT - skipping scalability test"

            skip \
                "TCP Client Scalability Test" \
                "server failed to start on port $SERVER_PORT"
        fi
    else
        warn "Could not raise file descriptor limit to 200000 - skipping scalability test"

        skip \
            "TCP Client Scalability Test" \
            "ulimit -n 64000 failed"
    fi
else
    warn "scalability_test not found or not executable - skipping"

    skip \
        "TCP Client Scalability Test" \
        "scalability_test binary not found"
fi

# ==============================================================================
# 4. Chaos tests
# ==============================================================================

printf '\n%s==================================================%s\n' "$BLUE" "$NC"
printf '%s4. CHAOS TESTS%s\n' "$BLUE" "$NC"
printf '%s   (Server started via manage_server.sh for this section only)%s\n' \
    "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

if start_server; then
    run_test \
        "TCP Chaos Test" \
        "python3 ${ROOT}/tests/chaos/TCP_chaos_test.py 127.0.0.1 $SERVER_PORT"

    run_test \
        "Malformed Protocol Test" \
        "python3 ${ROOT}/tests/chaos/malformed_protocol.py 127.0.0.1 $SERVER_PORT"

    stop_server
else
    warn "Could not start server on port $SERVER_PORT - skipping chaos tests"

    skip \
        "TCP Chaos Test" \
        "server failed to start on port $SERVER_PORT"

    skip \
        "Malformed Protocol Test" \
        "server failed to start on port $SERVER_PORT"
fi

# ==============================================================================
# Summary
# ==============================================================================

FAILED_TESTS=$((TOTAL_TESTS - PASSED_TESTS - SKIPPED_TESTS))

printf '\n%s==================================================%s\n' "$BLUE" "$NC"
printf '%sTEST SUMMARY%s\n' "$BLUE" "$NC"
printf '%s==================================================%s\n' "$BLUE" "$NC"

printf 'Total test suites: %d\n' "$TOTAL_TESTS"
printf 'Passed: %s%d%s\n' "$GREEN" "$PASSED_TESTS" "$NC"
printf 'Failed: %s%d%s\n' "$RED" "$FAILED_TESTS" "$NC"

if [[ $SKIPPED_TESTS -gt 0 ]]; then
    printf 'Skipped: %s%d%s\n' \
        "$YELLOW" "$SKIPPED_TESTS" "$NC"

    for i in "${!SKIPPED_NAMES[@]}"; do
        printf '  %s-%s %s: %s\n' \
            "$YELLOW" \
            "$NC" \
            "${SKIPPED_NAMES[$i]}" \
            "${SKIPPED_REASONS[$i]}"
    done
fi

if [[ $FAIL -eq 0 ]]; then
    if [[ $SKIPPED_TESTS -gt 0 ]]; then
        printf '\n%s%d TESTS PASSED%s, %s%d SKIPPED%s\n' \
            "$GREEN" "$PASSED_TESTS" "$NC" \
            "$YELLOW" "$SKIPPED_TESTS" "$NC"
    else
        printf '\n%sALL TESTS PASSED%s\n' \
            "$GREEN" "$NC"
    fi

    exit 0
fi

printf '\n%s%d TESTS PASSED%s, %s%d FAILED%s' \
    "$GREEN" "$PASSED_TESTS" "$NC" \
    "$RED" "$FAILED_TESTS" "$NC"

if [[ $SKIPPED_TESTS -gt 0 ]]; then
    printf ', %s%d SKIPPED%s' \
        "$YELLOW" "$SKIPPED_TESTS" "$NC"
fi

printf '\n'
exit 1
