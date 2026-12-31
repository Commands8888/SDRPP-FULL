#!/bin/bash
# Exercise GLFW window-management, clipboard and fullscreen APIs on native X11
# (with a real lightweight WM), Weston headless, or an active Wayland desktop session.
set -euo pipefail

repo_root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "${1:-$repo_root/build}" && pwd)
backend=${2:-x11}
glfw_include="$repo_root/deps/build-default-Release/destdir/usr/local/include"
binary="$build/window_system_integration"

if [[ ! -f "$glfw_include/GLFW/glfw3.h" ]]; then
    echo "ERROR: bundled GLFW headers not found" >&2
    exit 1
fi
if [[ ! -f "$build/libsdrpp_full_core.so" ]]; then
    echo "ERROR: libsdrpp_full_core.so not found in $build" >&2
    exit 1
fi

c++ -std=c++17 -O2 -I"$glfw_include" -I"$repo_root/core/backends/glfw" \
    "$repo_root/tests/window_system_integration.cpp" \
    -L"$build" -lsdrpp_full_core -lvolk -lX11 -pthread \
    -Wl,-rpath,"$build" -o "$binary"

case "$backend" in
    x11)
        for tool in xvfb-run openbox xprop; do
            command -v "$tool" >/dev/null 2>&1 || {
                echo "ERROR: $tool is required for the X11 window-manager test" >&2
                exit 1
            }
        done
        tmp=$(mktemp -d)
        trap 'rm -rf "$tmp"' EXIT

        # Reproduce the GLFW 3.5.1 hang with a WM that accepts SubstructureRedirect
        # but deliberately never maps the client's visible window.
        cc -std=c11 -Wall -Wextra -Werror "$repo_root/tests/x11_unmapped_wm.c" \
            -lX11 -o "$tmp/x11_unmapped_wm"
        echo "Running bounded GLFW X11 no-map regression test"
        timeout --signal=TERM --kill-after=5 10s xvfb-run -a -s '-screen 0 1280x720x24' \
            bash -c '
                set -euo pipefail
                wm=$1
                binary=$2
                log=$3
                "$wm" >"$log" 2>&1 &
                wm_pid=$!
                cleanup() {
                    kill "$wm_pid" 2>/dev/null || true
                    wait "$wm_pid" 2>/dev/null || true
                }
                trap cleanup EXIT
                ready=0
                for _ in $(seq 1 100); do
                    if grep -q "^READY$" "$log"; then
                        ready=1
                        break
                    fi
                    if ! kill -0 "$wm_pid" 2>/dev/null; then
                        break
                    fi
                    sleep 0.05
                done
                if [ "$ready" -ne 1 ]; then
                    cat "$log" >&2
                    echo "ERROR: non-mapping X11 test WM did not become ready" >&2
                    exit 1
                fi
                timeout --signal=TERM --kill-after=2 4s \
                    stdbuf -oL -eL env -u WAYLAND_DISPLAY XDG_SESSION_TYPE=x11 \
                    "$binary" x11-unmapped
            ' _ "$tmp/x11_unmapped_wm" "$binary" "$tmp/unmapped_wm.log"

        echo "Running native X11 window-system integration test (90-second hard timeout)"
        timeout --signal=TERM --kill-after=5 90s xvfb-run -a -s '-screen 0 1280x720x24' bash -c '
            set -euo pipefail
            tmp=$1
            binary=$2
            openbox --sm-disable >"$tmp/openbox.log" 2>&1 &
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
                sleep 0.05
            done
            if [ "$ready" -ne 1 ]; then
                cat "$tmp/openbox.log" >&2
                echo "ERROR: Openbox did not publish its EWMH root-window identity" >&2
                exit 1
            fi
            stdbuf -oL -eL env -u WAYLAND_DISPLAY XDG_SESSION_TYPE=x11 "$binary" x11
        ' _ "$tmp" "$binary"
        echo "OK: native X11 window-system integration test completed"
        ;;
    wayland)
        command -v weston >/dev/null 2>&1 || {
            echo "ERROR: weston is required for the Wayland window-system test" >&2
            exit 1
        }
        tmp=$(mktemp -d)
        runtime_dir="$tmp/runtime"
        socket="wayland-sdrpp-window-test"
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
        export WAYLAND_DISPLAY="$socket"
        export XDG_SESSION_TYPE=wayland
        env -u DISPLAY -u WAYLAND_DISPLAY XDG_RUNTIME_DIR="$XDG_RUNTIME_DIR" \
            LIBGL_ALWAYS_SOFTWARE=1 weston --backend=headless --renderer=gl \
            --socket="$socket" --idle-time=0 --width=2560 --height=1440 \
            --scale=2 --no-config --log="$tmp/weston.log" \
            >"$tmp/weston.stdout" 2>&1 &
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
            [ ! -f "$tmp/weston.log" ] || cat "$tmp/weston.log" >&2
            [ ! -f "$tmp/weston.stdout" ] || cat "$tmp/weston.stdout" >&2
            echo "ERROR: Weston did not start" >&2
            exit 1
        fi
        echo "Running native Wayland window-system integration test (40-second application timeout)"
        env -u DISPLAY LIBGL_ALWAYS_SOFTWARE=1 timeout --signal=TERM --kill-after=5 40s stdbuf -oL -eL "$binary" wayland
        ;;
    wayland-session)
        if [[ "${XDG_SESSION_TYPE:-}" != "wayland" || -z "${WAYLAND_DISPLAY:-}" ]]; then
            echo "ERROR: wayland-session must be run inside an active native Wayland desktop session" >&2
            exit 1
        fi
        timeout --signal=TERM --kill-after=5 90s "$binary" wayland interactive
        ;;
    *)
        echo "Usage: $0 [build-directory] x11|wayland|wayland-session" >&2
        exit 2
        ;;
esac
