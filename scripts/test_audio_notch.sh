#!/usr/bin/env bash
set -euo pipefail
repo_root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

c++ -std=c++17 -O2 -Wall -Wextra -Wpedantic \
    -I"$repo_root/core/src" \
    -I"$repo_root/decoder_modules/radio/src" \
    "$repo_root/tests/audio_notch.cpp" -pthread -o "$tmp/audio_notch"

"$tmp/audio_notch"
