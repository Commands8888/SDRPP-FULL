#!/bin/bash
# Run in the distro build container; all package dependencies are present.
set -euo pipefail
package=${1:?Usage: smoke_test_deb.sh PACKAGE}
repo_root=$(cd "$(dirname "$0")/.." && pwd)
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
dpkg-deb --extract "$package" "$stage"
bash "$repo_root/scripts/verify_bundled_glfw_runtime.sh" "$stage"

depends=$(dpkg-deb -f "$package" Depends)
for runtime_package in libegl1 libglx0 libwayland-client0 libwayland-cursor0 libwayland-egl1 libx11-6 libxkbcommon0; do
    if ! grep -Eq "(^|[,[:space:]])${runtime_package}([,[:space:]]|$)" <<< "$depends"; then
        echo "ERROR: Debian package is missing required GLFW runtime dependency: ${runtime_package}" >&2
        exit 1
    fi
done

recommends=$(dpkg-deb -f "$package" Recommends)
for optional_package in libdecor-0-0 libxcursor1 libxi6 libxinerama1 libxrandr2 libxext6 libxrender1 libx11-xcb1 libxxf86vm1; do
    if ! grep -Eq "(^|[,[:space:]])${optional_package}([,[:space:]]|$)" <<< "$recommends"; then
        echo "ERROR: Debian package is missing recommended desktop integration package: ${optional_package}" >&2
        exit 1
    fi
done
module=$(find "$stage" -name rtl_sdr_source.so -print -quit)
test -n "$module"
bash "$repo_root/scripts/verify_private_rtlsdr.sh" "$module" "$stage"
if dpkg-deb -f "$package" Depends | grep -q 'librtlsdr'; then
    echo 'ERROR: Debian package still depends on system librtlsdr' >&2
    exit 1
fi
test -s "$stage/usr/share/sdrpp-full/bandplans/Geral.json"
test -s "$stage/usr/share/sdrpp-full/icons/sdrpp.png"
echo 'OK: Debian package contents and runtime dependency isolation'

bash "$repo_root/scripts/smoke_test_rtl_runtime.sh" "$stage"
