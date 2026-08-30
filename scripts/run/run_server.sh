#!/usr/bin/env bash

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
SERVER="$ROOT/build/server/matching-engine"
PORT="${1:-8080}"

if [[ ! -x "$SERVER" ]]; then
    printf '\033[0;31mERROR: Server binary not found at %s\033[0m\n' \
        "$SERVER" >&2
    printf 'Run ./scripts/build/build_server.sh first.\n' >&2
    exit 1
fi

printf '\033[0;34mStarting server on port %s...\033[0m\n' "$PORT"

exec "$SERVER" "$PORT"