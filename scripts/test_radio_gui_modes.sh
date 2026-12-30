#!/bin/bash
# Run the application with a test-only synthetic IQ source under X11 or Wayland.
set -euo pipefail
repo_root=$(cd "$(dirname "$0")/.." && pwd)
build=$(cd "${1:-$repo_root/build}" && pwd)
# The application core owns the single bundled GLFW instance. Reuse its headers
# and exported API here; linking a second GLFW copy would split global/context
# state between the test module and the running application.
glfw_include="$repo_root/deps/build-default-Release/destdir/usr/local/include"
if [[ ! -f "$glfw_include/GLFW/glfw3.h" ]]; then
    echo "ERROR: bundled GLFW headers not found at $glfw_include/GLFW/glfw3.h" >&2
    exit 1
fi
variant=${2:-normal}
display_backend=${3:-x11}
case "$variant" in normal|nr|continuity|window) ;; *) exit 2 ;; esac
if [ "$variant" = window ]; then export SDRPP_TEST_WINDOW_INTERACTIONS=1; fi
case "$display_backend" in x11|wayland) ;; *) echo "ERROR: display backend must be x11 or wayland" >&2; exit 2 ;; esac
if [ "$variant" = continuity ]; then export SDRPP_TEST_CONTINUITY=1; fi
if [ "$display_backend" = wayland ] && { [ -z "${WAYLAND_DISPLAY:-}" ] || [ -z "${XDG_RUNTIME_DIR:-}" ]; }; then
    echo "ERROR: WAYLAND_DISPLAY and XDG_RUNTIME_DIR are required for the Wayland test" >&2
    exit 2
fi
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/modules" "$tmp/config"
c++ -std=c++17 -O2 -fPIC -shared -I"$repo_root/core/src" -I"$repo_root/core/src/imgui" -I"$glfw_include" \
    "$repo_root/tests/radio_mode_integration.cpp" -L"$build" -lsdrpp_full_core -lvolk -pthread \
    -Wl,-rpath,"$build" -o "$tmp/modules/mode_integration.so"
ln -s "$build/decoder_modules/radio/radio.so" "$tmp/modules/radio.so"
if [ "$variant" = nr ] || [ "$variant" = continuity ]; then
    ln -s "$build/misc_modules/noise_reduction_logmmse/noise_reduction_logmmse.so" "$tmp/modules/noise_reduction_logmmse.so"
fi
cat > "$tmp/config/config.json" <<EOF
{
  "modulesDirectory": "$tmp/modules",
  "resourcesDirectory": "$repo_root/root/res",
  "modules": [],
  "moduleInstances": {
    "Radio": {"module": "radio", "enabled": true},
    "Test controller": {"module": "mode_integration", "enabled": true}
  },
  "source": "Mode test IQ",
  "menuElements": [{"name": "Radio", "open": true}],
  "windowSize": {"w": 1280, "h": 720}
}
EOF
if [ "$variant" = nr ] || [ "$variant" = continuity ]; then
    python3 - "$tmp/config/config.json" <<'PY'
import json,sys
path=sys.argv[1]
with open(path) as f: config=json.load(f)
config['moduleInstances']['Noise Reduction']={'module':'noise_reduction_logmmse','enabled':True}
with open(path,'w') as f: json.dump(config,f)
PY
    printf '%s\n' '{"IFNR": true, "DisableCpuDeactivation": true, "AF_NR2_Radio": true, "AF_NR2_Temporary radio": true}' > "$tmp/config/noise_reduction_logmmse_config.json"
    export SDRPP_TEST_NR=1
fi
cat > "$tmp/config/radio_config.json" <<'EOF'
{"Radio": {"selectedDemodId": 0, "FM": {"highPass": true}, "AM": {"highPass": true}, "CW": {"tone": 800}, "CW-R": {"tone": 900}}}
EOF
status=0
if [ "$display_backend" = wayland ]; then
    env -u APPDIR -u DISPLAY LD_LIBRARY_PATH="$build:${LD_LIBRARY_PATH:-}" LIBGL_ALWAYS_SOFTWARE=1 \
        timeout --signal=TERM --kill-after=5 180s \
        stdbuf -oL "$build/sdrpp-full" --root "$tmp/config" > "$tmp/gui.log" 2>&1 || status=$?
elif [ "${SDRPP_TEST_USE_EXISTING_X11_DISPLAY:-0}" = "1" ]; then
    env -u APPDIR -u WAYLAND_DISPLAY LD_LIBRARY_PATH="$build:${LD_LIBRARY_PATH:-}" LIBGL_ALWAYS_SOFTWARE=1 \
        timeout --signal=TERM --kill-after=5 180s \
        stdbuf -oL "$build/sdrpp-full" --root "$tmp/config" > "$tmp/gui.log" 2>&1 || status=$?
else
    env -u APPDIR -u WAYLAND_DISPLAY LD_LIBRARY_PATH="$build:${LD_LIBRARY_PATH:-}" LIBGL_ALWAYS_SOFTWARE=1 \
        timeout --signal=TERM --kill-after=5 180s xvfb-run -e /dev/stderr -a -s '-screen 0 1280x720x24' \
        stdbuf -oL "$build/sdrpp-full" --root "$tmp/config" > "$tmp/gui.log" 2>&1 || status=$?
fi
expected_platform='GLFW platform selected: X11'
if [ "$display_backend" = wayland ]; then expected_platform='GLFW platform selected: Wayland'; fi
expected='OK: GUI RadioModule all 110 directed pairs'
if [ "$variant" = continuity ]; then expected='OK: GUI continuity checked nine analog modes'; fi
if [ "$variant" = window ]; then expected='OK: window integration resize, maximize/restore, fullscreen/restore, decorations and clipboard'; fi
scale_check=0
if [ -n "${SDRPP_EXPECT_CONTENT_SCALE:-}" ] || [ -n "${SDRPP_EXPECT_FRAMEBUFFER_SCALE:-}" ]; then
    python3 - "$tmp/gui.log" "${SDRPP_EXPECT_CONTENT_SCALE:-}" "${SDRPP_EXPECT_LAYOUT_SCALE:-}" \
        "${SDRPP_EXPECT_FONT_RASTER_SCALE:-}" "${SDRPP_EXPECT_FRAMEBUFFER_SCALE:-}" <<'PY' || scale_check=1
import math
import re
import sys

path, expected_detected, expected_layout, expected_font, expected_framebuffer = sys.argv[1:]
with open(path, encoding="utf-8", errors="replace") as stream:
    log = stream.read()

def near(actual, expected):
    return abs(float(actual) - float(expected)) <= 0.01

if expected_detected:
    records = re.findall(
        r"Effective DPI scales: detected=([0-9.]+), layout=([0-9.]+), "
        r"font-raster=([0-9.]+), user-factor=([0-9.]+), logical-window-coordinates=(true|false)",
        log,
    )
    valid = any(
        near(detected, expected_detected)
        and near(layout, expected_layout)
        and near(font, expected_font)
        and near(user_factor, 1.0)
        and logical == "true"
        for detected, layout, font, user_factor, logical in records
    )
    if not valid:
        print("ERROR: Wayland DPI scale values did not match expectations.")
        print("Expected detected/layout/font-raster/user-factor/logical: "
              f"{expected_detected}/{expected_layout}/{expected_font}/1.0/true")
        print("Observed effective scale records:", records)
        sys.exit(1)

if expected_framebuffer:
    records = re.findall(r"GLFW framebuffer scale: x=([0-9.]+), y=([0-9.]+)", log)
    if not any(near(x, expected_framebuffer) and near(y, expected_framebuffer) for x, y in records):
        print(f"ERROR: framebuffer scale {expected_framebuffer}x was not observed.")
        print("Observed framebuffer scales:", records)
        sys.exit(1)
PY
fi
unsupported_wayland_api=0
if [ "$display_backend" = wayland ] &&
   grep -Eq 'Wayland: The platform does not support setting the (window icon|cursor position)' "$tmp/gui.log"; then
    unsupported_wayland_api=1
    echo "ERROR: unsupported GLFW Wayland operation was attempted" >&2
fi
if [ "$status" -ne 0 ] || [ "$scale_check" -ne 0 ] || [ "$unsupported_wayland_api" -ne 0 ] ||
   ! grep -qF "$expected" "$tmp/gui.log" || ! grep -qF "$expected_platform" "$tmp/gui.log"; then
    tail -n 90 "$tmp/gui.log" >&2
    echo "---- GLFW / display / DPI diagnostics ----" >&2
    grep -Ei 'GLFW|Wayland|X11|content scale|framebuffer scale|UI scale|DPI|display|platform' "$tmp/gui.log" | tail -n 60 >&2 || true
    echo "---- end diagnostics ----" >&2
    if { [ "$status" -eq 139 ] || [ "$status" -eq 134 ]; } && command -v gdb >/dev/null; then
        if [ "$display_backend" = wayland ]; then
            env -u APPDIR -u DISPLAY LD_LIBRARY_PATH="$build:${LD_LIBRARY_PATH:-}" LIBGL_ALWAYS_SOFTWARE=1 \
                timeout --signal=TERM --kill-after=5 180s \
                gdb --batch --return-child-result -ex 'set print thread-events off' \
                -ex run -ex 'thread apply all bt' --args "$build/sdrpp-full" --root "$tmp/config" >&2 || true
        else
            env -u APPDIR -u WAYLAND_DISPLAY LD_LIBRARY_PATH="$build:${LD_LIBRARY_PATH:-}" LIBGL_ALWAYS_SOFTWARE=1 \
                timeout --signal=TERM --kill-after=5 180s xvfb-run -a -s '-screen 0 1280x720x24' \
                gdb --batch --return-child-result -ex 'set print thread-events off' \
                -ex run -ex 'thread apply all bt' --args "$build/sdrpp-full" --root "$tmp/config" >&2 || true
        fi
    fi
    echo "ERROR: GUI mode test failed (status $status)" >&2
    exit 1
fi
grep -F "$expected_platform" "$tmp/gui.log"
if [ "$display_backend" = wayland ]; then
    grep -F 'GLFW window content scale:' "$tmp/gui.log"
    grep -F 'GLFW framebuffer scale:' "$tmp/gui.log"
    grep -F 'UI scale:' "$tmp/gui.log"
fi
if [ "$variant" = window ]; then
    grep -F "$expected" "$tmp/gui.log"
elif [ "$variant" = continuity ]; then
    grep -E 'GUI continuity mode=|OK: GUI continuity' "$tmp/gui.log"
else
    grep -F 'OK: GUI RadioModule' "$tmp/gui.log"
    grep -F 'OK: GUI workload' "$tmp/gui.log"
    grep -F 'OK: real-time audio sink consumed' "$tmp/gui.log"
fi
grep -F 'OK: active source stopped before controller teardown' "$tmp/gui.log"
grep -F 'OK: GUI Radio and controller instances destroyed' "$tmp/gui.log"
if [ "$variant" = nr ]; then
    grep -F 'OK: NR detached from deleted radios' "$tmp/gui.log"
    grep -F 'OK: RTL-style GUI controls during NR/mode changes' "$tmp/gui.log"
fi
# Existing CW controls must survive the full round trip through every mode.
python3 - "$tmp/config/radio_config.json" <<'PY'
import json,sys
with open(sys.argv[1]) as f: radio=json.load(f)['Radio']
assert radio['CW']['tone'] == 800
assert radio['CW-R']['tone'] == 900
assert radio['FM']['highPass'] is True
assert radio['AM']['highPass'] is True
print('OK: CW/CW-R tone and FM/AM high-pass settings preserved')
PY
