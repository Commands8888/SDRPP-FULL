#!/usr/bin/env bash
# Exercise GLFW window management against a real EWMH/ICCCM window manager.
set -euo pipefail
repo_root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "${1:-$repo_root/build}" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

if ! command -v xvfb-run >/dev/null 2>&1 ||
   ! command -v openbox >/dev/null 2>&1 ||
   ! command -v xprop >/dev/null 2>&1; then
    echo "ERROR: xvfb, openbox and x11-utils are required for the X11 WM integration test" >&2
    exit 1
fi

xvfb-run -a -s '-screen 0 1920x1080x24' bash -c '
    set -euo pipefail
    log=$1
    root=$2
    build=$3
    openbox --sm-disable >"$log/openbox.log" 2>&1 &
    wm_pid=$!
    cleanup() {
        kill "$wm_pid" 2>/dev/null || true
        wait "$wm_pid" 2>/dev/null || true
    }
    trap cleanup EXIT

    ready=0
    for _ in $(seq 1 100); do
        if xprop -root _NET_SUPPORTING_WM_CHECK 2>/dev/null | grep -q "window id"; then
            ready=1
            break
        fi
        sleep 0.1
    done
    if [ "$ready" -ne 1 ]; then
        cat "$log/openbox.log" >&2
        echo "ERROR: Openbox did not publish its EWMH supporting-WM window" >&2
        exit 1
    fi

    echo "OK: Openbox EWMH window manager detected"
    SDRPP_TEST_USE_EXISTING_X11_DISPLAY=1 \
        bash "$root/scripts/test_radio_gui_modes.sh" "$build" window x11
' _ "$tmp" "$repo_root" "$build"
