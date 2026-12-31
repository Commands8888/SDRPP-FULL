#!/usr/bin/env bash
set -euo pipefail
repo_root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra -Wpedantic \
    -I"$repo_root/core/src" \
    "$repo_root/tests/waterfall_transition_policy.cpp" \
    -o "$tmp/waterfall-transition-policy"

"$tmp/waterfall-transition-policy"
