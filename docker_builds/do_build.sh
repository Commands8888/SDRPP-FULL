#!/bin/bash
set -e
cd /root

# VOLK_PACKAGE: volk library package name (libvolk2-dev or libvolk-dev)
# EXTRA_APT: space-separated extra apt packages (e.g. ca-certificates)
# CURL_SOURCE: 'system' uses the distro libcurl; 'bundled' forces deps to
# build libcurl from source (needs libssl-dev for the OpenSSL backend).
VOLK_PACKAGE=${VOLK_PACKAGE:-libvolk2-dev}
CURL_SOURCE=${CURL_SOURCE:-system}

CURL_DEP_ARG=""
# System build links the distro libcurl; bundled builds it from source (needs
# libssl-dev) so the distro -dev headers are dead weight there.
CURL_APT="libcurl4-openssl-dev"
DSD_APT=""
DSD_CMAKE_ARG=""
MODE_TEST_APT=""
if [ "${BUILD_DSD:-false}" = "true" ]; then
    DSD_APT="libitpp-dev"
    DSD_CMAKE_ARG="-DOPT_BUILD_DSD=ON"
fi
if [ "${RUN_DSD_TESTS:-false}" = "true" ]; then
    MODE_TEST_APT="xvfb xauth libgl1-mesa-dri python3 gdb"
fi
if [ "$CURL_SOURCE" = "bundled" ]; then
    EXTRA_APT="${EXTRA_APT:-} libssl-dev"
    CURL_DEP_ARG="-DSDRPP_DEP_FORCE_BUNDLED=libcurl"
    CURL_APT=""
fi

# Bullseye security packages moved to the Debian archive after LTS ended.
# Its old package indexes still exist on deb.debian.org, but the referenced
# .debs are gone there; use the preserved archive for this build container.
if [ -f /etc/os-release ] && ( . /etc/os-release; [ "$ID:$VERSION_CODENAME" = debian:bullseye ] ); then
    for source in /etc/apt/sources.list /etc/apt/sources.list.d/*.list /etc/apt/sources.list.d/*.sources; do
        [ -f "$source" ] || continue
        sed -i \
            -e 's|http://deb.debian.org/debian-security|http://archive.debian.org/debian-security|g' \
            -e 's|https://deb.debian.org/debian-security|https://archive.debian.org/debian-security|g' \
            "$source"
    done
    printf 'Acquire::Check-Valid-Until "false";\n' > /etc/apt/apt.conf.d/99bullseye-archive
fi

# apt-get update immediately before install is not enough: when the archive is
# mid-publish, the index can still reference a package revision whose .deb was
# already pruned from the pool, and the install 404s (Acquire::Retries only
# retries transient errors, not 404). Wipe the lists and retry the whole
# update+install cycle so the second attempt sees the post-publish index.
apt_install_with_refresh() {
    local attempt
    for attempt in 1 2 3; do
        rm -rf /var/lib/apt/lists/*
        if apt-get -o Acquire::Retries=3 update && \
           apt-get -o Acquire::Retries=3 install -y "$@"; then
            return 0
        fi
        echo "APT install failed (attempt ${attempt}/3), likely an archive sync race; retrying with a fresh index..." >&2
        sleep $((attempt * 20))
    done
    return 1
}

# Install dependencies and tools
apt_install_with_refresh build-essential cmake git pkg-config libfftw3-dev libglfw3-dev ${VOLK_PACKAGE} liborc-0.4-dev libzstd-dev ${CURL_APT} libairspy-dev libairspyhf-dev \
    libiio-dev libad9361-dev librtaudio-dev libhackrf-dev libusb-1.0-0-dev libbladerf-dev liblimesuite-dev p7zip-full wget portaudio19-dev \
    libcodec2-dev libflac-dev libopus-dev libogg-dev zlib1g-dev ${DSD_APT} ${MODE_TEST_APT} autoconf libtool xxd libspdlog-dev ${EXTRA_APT}

# Older base images (Debian bullseye, Ubuntu focal) ship a cmake too old for
# the --preset CLI (3.19+) and CMakePresets v3 (3.21+) that deps/ relies on.
# Pull a current cmake from PyPI when apt's is too old. PEP 668 isn't enforced
# on these distros so a plain `pip install` is fine.
CMAKE_VER=$(cmake --version 2>/dev/null | head -n1 | awk '{print $3}')
if [ -n "$CMAKE_VER" ]; then
    CMAKE_MAJOR=$(echo "$CMAKE_VER" | cut -d. -f1)
    CMAKE_MINOR=$(echo "$CMAKE_VER" | cut -d. -f2)
    if [ "$CMAKE_MAJOR" -lt 3 ] || { [ "$CMAKE_MAJOR" -eq 3 ] && [ "$CMAKE_MINOR" -lt 21 ]; }; then
        echo "apt cmake $CMAKE_VER is too old for deps/ presets; upgrading via pip"
        apt_install_with_refresh --no-install-recommends python3-pip
        python3 -m pip install --no-cache-dir cmake
        hash -r
    fi
fi

# Allow git commands on the volume-mounted repo (git ≥ 2.35.2 safe.directory check)
git config --global --add safe.directory /root/SDRPlusPlus

cd SDRPlusPlus
cmake --preset ci-linux-deb -DOPT_BUILD_TESTS=ON ${CURL_DEP_ARG} ${DSD_CMAKE_ARG}
bash scripts/test_rtl_async_teardown.sh \
    deps/build-default-Release/dep_librtlsdr-prefix/src/dep_librtlsdr
cd build
make VERBOSE=1 -j"$(nproc)"
# Run the offline regression suites for the remote spectrum, OpenWebRX+ and UberSDR paths.
ctest --test-dir . --output-on-failure -R '^(spectrum_frame_tests|ubersdr_spectrum_tests|ubersdr_session_tests|owrx_client_tests|owrx_session_tests)'
# Standalone DSP checks for the Radio five-band audio equalizer.
bash ../scripts/test_audio_equalizer.sh
if [ "${RUN_DSD_TESTS:-false}" = "true" ]; then
    # Run while this build container is alive, before packaging/upload.
    bash ../scripts/test_radio_gui_modes.sh "$PWD"
    bash ../scripts/test_radio_gui_modes.sh "$PWD" nr
    bash ../scripts/test_radio_gui_modes.sh "$PWD" continuity
    bash ../scripts/test_noise_reduction.sh "$PWD"
    bash ../scripts/test_audio_flow.sh "$PWD" memory
    ASAN_OPTIONS=detect_leaks=0:quarantine_size_mb=32 \
        bash ../scripts/test_dsd_modes.sh "$PWD" memory
    bash ../scripts/test_runtime_audit.sh "$PWD" memory
fi
cpack

bash ../scripts/smoke_test_deb.sh SDRPP-FULL-v*.deb
if [ "${RUN_DSD_TESTS:-false}" = "true" ]; then
    bash ../scripts/test_package_startup.sh "$PWD" SDRPP-FULL-v*.deb
fi

cd ..
mv build/SDRPP-FULL-v*.deb sdrpp_full_pkg.deb

# Standalone DSP checks for the Radio five-band audio equalizer.
bash ../scripts/test_audio_equalizer.sh
if [ "${RUN_DSD_TESTS:-false}" = "true" ]; then
    # Run while this build container is alive, before packaging/upload.
    bash ../scripts/test_radio_gui_modes.sh "$PWD"
    bash ../scripts/test_radio_gui_modes.sh "$PWD" nr
    bash ../scripts/test_radio_gui_modes.sh "$PWD" continuity
    bash ../scripts/test_noise_reduction.sh "$PWD"
    bash ../scripts/test_audio_flow.sh "$PWD" memory
    ASAN_OPTIONS=detect_leaks=0:quarantine_size_mb=32 \
        bash ../scripts/test_dsd_modes.sh "$PWD" memory
    bash ../scripts/test_runtime_audit.sh "$PWD" memory
fi
cpack

bash ../scripts/smoke_test_deb.sh SDRPP-FULL-v*.deb
if [ "${RUN_DSD_TESTS:-false}" = "true" ]; then
    bash ../scripts/test_package_startup.sh "$PWD" SDRPP-FULL-v*.deb
fi

cd ..
mv build/SDRPP-FULL-v*.deb sdrpp_full_pkg.deb
