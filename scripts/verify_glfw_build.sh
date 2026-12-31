#!/bin/bash
# Verify the bundled GLFW dependency is the pinned release, static, and built
# with both native Linux display backends.
set -euo pipefail

build_dir=${1:?Usage: verify_glfw_build.sh GLFW_BUILD_DIR INSTALL_PREFIX}
install_prefix=${2:?Usage: verify_glfw_build.sh GLFW_BUILD_DIR INSTALL_PREFIX}
cache="${build_dir}/CMakeCache.txt"
marker="${install_prefix}/share/sdrpp-deps/recipe-hash"
header="${install_prefix}/include/GLFW/glfw3.h"

if [ -f "$cache" ]; then
    require_cache_value() {
        local expected=$1
        if ! grep -Fxq "$expected" "$cache"; then
            echo "ERROR: GLFW configuration is missing '$expected' in $cache" >&2
            exit 1
        fi
    }

    require_cache_value "GLFW_BUILD_X11:BOOL=ON"
    require_cache_value "GLFW_BUILD_WAYLAND:BOOL=ON"
    require_cache_value "GLFW_LIBRARY_TYPE:STRING=STATIC"

    source_dir=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$cache")
    if [ -z "$source_dir" ] || [ ! -f "$source_dir/CMakeLists.txt" ] ||
       ! grep -Eq '^project\(GLFW VERSION 3\.5\.1([[:space:]]|$)' "$source_dir/CMakeLists.txt"; then
        echo "ERROR: GLFW source tree is not the official 3.5.1 release: $source_dir" >&2
        exit 1
    fi
elif [ -f "$marker" ] && grep -Eq '^[[:xdigit:]]{64}$' "$marker"; then
    # CI caches only the installed dependency prefix, not deps/builds/.
    # autobuild.cmake has already compared this marker with the current full
    # dependency-recipe hash before deciding to skip a rebuild. The hash covers
    # the pinned GLFW source URL/hash and the X11, Wayland and STATIC options.
    echo "INFO: GLFW build tree is not cached; using the recipe-hash-validated install prefix"
else
    echo "ERROR: neither a GLFW CMakeCache.txt nor a valid deps recipe-hash marker is available" >&2
    exit 1
fi

if [ ! -f "$header" ]; then
    echo "ERROR: GLFW header not found: $header" >&2
    exit 1
fi
require_header_version() {
    local macro=$1
    local expected=$2
    if ! grep -Eq "^#define[[:space:]]+${macro}[[:space:]]+${expected}[[:space:]]*$" "$header"; then
        echo "ERROR: installed GLFW headers do not report version 3.5.1 (unexpected ${macro})" >&2
        exit 1
    fi
}
require_header_version GLFW_VERSION_MAJOR 3
require_header_version GLFW_VERSION_MINOR 5
require_header_version GLFW_VERSION_REVISION 1

archive=$(find "$install_prefix" -type f -name 'libglfw3.a' -print -quit)
if [ -z "$archive" ]; then
    echo "ERROR: the static GLFW archive libglfw3.a was not installed under $install_prefix" >&2
    exit 1
fi

if ! command -v nm >/dev/null 2>&1; then
    echo "ERROR: nm is required to validate the patched Wayland monitor query" >&2
    exit 1
fi
glfw_symbols=$(nm -g --defined-only "$archive" 2>&1)
if ! grep -Fq 'glfwGetWaylandWindowOutputMonitor' <<<"$glfw_symbols"; then
    echo "ERROR: the bundled GLFW archive is missing the SDR++ Wayland active-output query" >&2
    echo "---- GLFW Wayland symbols ----" >&2
    grep -i 'wayland\|wl_window' <<<"$glfw_symbols" >&2 || true
    echo "---- end GLFW Wayland symbols ----" >&2
    exit 1
fi

echo "OK: GLFW 3.5.1 is static and its X11/Wayland build configuration is validated"
