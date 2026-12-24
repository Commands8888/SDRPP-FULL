#!/usr/bin/env bash
set -euo pipefail
repo_root=$(cd "$(dirname "$0")/.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

c++ -std=c++17 -O2 -Wall -Wextra -Wpedantic \
    -I"$repo_root/core/src" \
    -I"$repo_root/decoder_modules/radio/src" \
    "$repo_root/tests/audio_equalizer.cpp" -pthread -lvolk -o "$tmp/audio_equalizer"

"$tmp/audio_equalizer"
