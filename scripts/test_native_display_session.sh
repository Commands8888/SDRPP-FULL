#!/usr/bin/env bash
# Run the display integration smoke tests inside the user's current desktop session.
set -euo pipefail
repo_root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "${1:-$repo_root/build}" && pwd)
session=${XDG_SESSION_TYPE:-}

case "$session" in
    wayland)
        if [ -z "${WAYLAND_DISPLAY:-}" ] || [ -z "${XDG_RUNTIME_DIR:-}" ]; then
            echo "ERROR: the active Wayland session is missing WAYLAND_DISPLAY or XDG_RUNTIME_DIR" >&2
            exit 2
        fi
        echo "Running native Wayland checks in the active desktop session."
        bash "$repo_root/scripts/test_radio_gui_modes.sh" "$build" normal wayland
        bash "$repo_root/scripts/test_radio_gui_modes.sh" "$build" window wayland
        ;;
    x11)
        if [ -z "${DISPLAY:-}" ]; then
            echo "ERROR: the active X11 session is missing DISPLAY" >&2
            exit 2
        fi
        echo "Running X11 checks against the active window manager."
        SDRPP_TEST_USE_EXISTING_X11_DISPLAY=1 \
            bash "$repo_root/scripts/test_radio_gui_modes.sh" "$build" normal x11
        SDRPP_TEST_USE_EXISTING_X11_DISPLAY=1 \
            bash "$repo_root/scripts/test_radio_gui_modes.sh" "$build" window x11
        ;;
    *)
        echo "ERROR: XDG_SESSION_TYPE must identify an active wayland or x11 session (got: '$session')" >&2
        exit 2
        ;;
esac

echo "OK: active desktop session integration checks completed"
