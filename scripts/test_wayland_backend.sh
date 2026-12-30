#!/bin/bash
# Run the real SDRPP-FULL GUI integration test on a headless native Wayland compositor.
set -euo pipefail

repo_root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "${1:-$repo_root/build}" && pwd)

if ! command -v weston >/dev/null 2>&1; then
    echo "ERROR: weston is required for the native Wayland integration test" >&2
    exit 1
fi

tmp=$(mktemp -d)
runtime_dir="$tmp/runtime"
wayland_display="wayland-sdrpp-ci"
weston_pid=""

cleanup() {
    if [ -n "$weston_pid" ] && kill -0 "$weston_pid" 2>/dev/null; then
        kill "$weston_pid" 2>/dev/null || true
        wait "$weston_pid" 2>/dev/null || true
    fi
    rm -rf "$tmp"
}
trap cleanup EXIT

mkdir -m 700 -p "$runtime_dir"
export XDG_RUNTIME_DIR="$runtime_dir"
export WAYLAND_DISPLAY="$wayland_display"
# GLFW 3.5.1 uses XDG_SESSION_TYPE to prioritize the active desktop backend
# when GLFW_ANY_PLATFORM is requested. The test compositor is a native
# Wayland session, so describe it explicitly instead of inheriting runner data.
export XDG_SESSION_TYPE=wayland

# A scale-2 headless output exercises the high-DPI Wayland path without
# requiring a physical GPU, display server, or desktop session.
env -u DISPLAY -u WAYLAND_DISPLAY XDG_RUNTIME_DIR="$XDG_RUNTIME_DIR" \
    LIBGL_ALWAYS_SOFTWARE=1 weston \
    --backend=headless \
    --renderer=gl \
    --socket="$wayland_display" \
    --idle-time=0 \
    --width=2560 \
    --height=1440 \
    --scale=2 \
    --no-config \
    --log="$tmp/weston.log" >"$tmp/weston.stdout" 2>&1 &
weston_pid=$!

ready=0
for _ in $(seq 1 100); do
    if [ -S "$XDG_RUNTIME_DIR/$WAYLAND_DISPLAY" ]; then
        ready=1
        break
    fi
    if ! kill -0 "$weston_pid" 2>/dev/null; then
        break
    fi
    sleep 0.1
done

if [ "$ready" -ne 1 ] || ! kill -0 "$weston_pid" 2>/dev/null; then
    echo "ERROR: Weston did not create and keep its Wayland socket" >&2
    [ ! -f "$tmp/weston.log" ] || cat "$tmp/weston.log" >&2
    [ ! -f "$tmp/weston.stdout" ] || cat "$tmp/weston.stdout" >&2
    exit 1
fi

SDRPP_EXPECT_CONTENT_SCALE=2.00 \
SDRPP_EXPECT_LAYOUT_SCALE=1.00 \
SDRPP_EXPECT_FONT_RASTER_SCALE=2.00 \
SDRPP_EXPECT_FRAMEBUFFER_SCALE=2.00 \
    bash "$repo_root/scripts/test_radio_gui_modes.sh" "$build" normal wayland
SDRPP_EXPECT_CONTENT_SCALE=2.00 \
SDRPP_EXPECT_LAYOUT_SCALE=1.00 \
SDRPP_EXPECT_FONT_RASTER_SCALE=2.00 \
SDRPP_EXPECT_FRAMEBUFFER_SCALE=2.00 \
    bash "$repo_root/scripts/test_radio_gui_modes.sh" "$build" window wayland
