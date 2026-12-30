#!/bin/bash
# Verify the bundled GLFW dependency is the pinned release, static, and built
# with both native Linux display backends.
set -euo pipefail

build_dir=${1:?Usage: verify_glfw_build.sh GLFW_BUILD_DIR INSTALL_PREFIX}
install_prefix=${2:?Usage: verify_glfw_build.sh GLFW_BUILD_DIR INSTALL_PREFIX}
cache="${build_dir}/CMakeCache.txt"

if [ ! -f "$cache" ]; then
    echo "ERROR: GLFW CMakeCache.txt not found: $cache" >&2
    exit 1
fi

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

archive=$(find "$install_prefix" -type f -name 'libglfw3.a' -print -quit)
if [ -z "$archive" ]; then
    echo "ERROR: the static GLFW archive libglfw3.a was not installed under $install_prefix" >&2
    exit 1
fi

echo "OK: GLFW 3.5.1 is static and includes both X11 and Wayland backends"
