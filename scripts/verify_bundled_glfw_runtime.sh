#!/bin/bash
# Verify that the core embeds GLFW and has no dynamic dependency on host GLFW.
set -euo pipefail

root=${1:?Usage: verify_bundled_glfw_runtime.sh STAGING_ROOT}
core="${root}/usr/lib/libsdrpp_full_core.so"

if [ ! -s "$core" ]; then
    echo "ERROR: SDRPP-FULL core library not found at $core" >&2
    exit 1
fi

if ! command -v readelf >/dev/null 2>&1; then
    echo "ERROR: readelf is required to validate the bundled GLFW runtime" >&2
    exit 1
fi

if readelf -d "$core" | grep -Eq 'NEEDED.*libglfw(3)?\.so'; then
    echo "ERROR: sdrpp_core still has a dynamic dependency on host GLFW" >&2
    exit 1
fi

shared_glfw=$(find "$root/usr" -type f \( -name 'libglfw.so*' -o -name 'libglfw3.so*' \) -print -quit)
if [ -n "$shared_glfw" ]; then
    echo "ERROR: unexpected shared GLFW library was packaged: $shared_glfw" >&2
    exit 1
fi

echo "OK: GLFW is embedded in sdrpp_core; no host libglfw.so dependency"
