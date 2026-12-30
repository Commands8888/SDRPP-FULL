#!/bin/bash
set -euo pipefail

repo_root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "${1:-$repo_root/build}" && pwd)
rtl_include="$repo_root/deps/build-default-Release/destdir/usr/local/include"

if [[ ! -f "$rtl_include/rtl-sdr.h" ]]; then
    echo "ERROR: bundled RTL-SDR headers not found at $rtl_include/rtl-sdr.h" >&2
    exit 1
fi
if [[ ! -f "$build/libsdrpp_full_core.so" ]]; then
    echo "ERROR: SDR++ core library not found in $build" >&2
    exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

"${CXX:-c++}" -std=c++17 -O2 -Wall -Wextra \
    -I"$repo_root/core/src" \
    -I"$repo_root/core/src/imgui" \
    -I"$rtl_include" \
    "$repo_root/tests/rtl_source_backend.cpp" \
    -L"$build" -lsdrpp_full_core -lvolk -pthread \
    -Wl,-rpath,"$build" \
    -o "$tmp/rtl-source-backend-test"

LD_LIBRARY_PATH="$build${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    timeout --signal=TERM --kill-after=5 30s "$tmp/rtl-source-backend-test"
