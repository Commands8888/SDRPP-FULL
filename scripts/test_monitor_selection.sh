#!/usr/bin/env bash
set -euo pipefail
repo_root=$(cd "$(dirname "$0")/.." && pwd)
binary=$(mktemp)
trap 'rm -f "$binary"' EXIT
c++ -std=c++17 -Wall -Wextra -Werror \
    "$repo_root/tests/monitor_selection.cpp" -o "$binary"
"$binary"
