#!/usr/bin/env bash

set -euo pipefail

DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

"$DIR/build_server.sh"
"$DIR/build_tests_benchmarks.sh"
"$DIR/build_asan.sh"
"$DIR/build_tsan.sh"

echo -e "\033[0;32mAll builds completed successfully!\033[0m"