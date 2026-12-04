#!/bin/bash
set -euo pipefail

bash .github/ci/bookworm-camera-archive.sh
apt-get install -y --no-install-recommends build-essential cmake file git pkg-config \
    libserial-dev libgpiod-dev libzmq3-dev libboost-all-dev libpistache-dev rapidjson-dev \
    nlohmann-json3-dev cppzmq-dev libcamera-dev libopencv-dev pps-tools
git config --global --add safe.directory /src
test "$(git rev-parse HEAD)" = "$GITHUB_SHA"
cmake -S . -B /tmp/build -DCMAKE_BUILD_TYPE=Release -DMANDEYE_USE_LIBCAMERA=ON
cmake --build /tmp/build --parallel "$(nproc)"
ctest --test-dir /tmp/build --output-on-failure
# Give uploads of the same Git revision distinct Debian revisions. Local
# CPack builds keep their source-derived version.
release="${GITHUB_RUN_ID:?}.${GITHUB_RUN_ATTEMPT:?}"
cpack --config /tmp/build/CPackConfig.cmake -G DEB -B /packages \
    -D "CPACK_PACKAGE_FILE_NAME=${PACKAGE%.deb}" -D "CPACK_DEBIAN_PACKAGE_RELEASE=$release"
version=$(dpkg-deb -f "/packages/$PACKAGE" Version)
test "${version##*-}" = "$release"
dpkg-deb -f "/packages/$PACKAGE" Package Version Architecture Depends Recommends
test "$(dpkg-deb -f "/packages/$PACKAGE" Package)" = mandeye-multisensor
test "$(dpkg-deb -f "/packages/$PACKAGE" Architecture)" = arm64
test "$(dpkg-deb -f "/packages/$PACKAGE" Recommends)" = linuxptp

if [[ ! -s /packages/legacy.deb ]]; then
    cd /src/legacy
    git config --global --add safe.directory /src/legacy
    test "$(git rev-parse HEAD)" = "$LEGACY_SHA"
    cmake -S . -B /tmp/old-build -DCMAKE_BUILD_TYPE=Release \
        -DMANDEYE_HARDWARE_HEADER=mandeye-pro-cm4-bookworm.h -DMANDEYE_USE_LIBCAMERA=ON
    cmake --build /tmp/old-build --parallel "$(nproc)"
    cpack --config /tmp/old-build/CPackConfig.cmake -G DEB -B /packages -D CPACK_PACKAGE_FILE_NAME=legacy \
        -D CPACK_DEBIAN_PACKAGE_SHLIBDEPS=ON -D CPACK_DEBIAN_PACKAGE_DEPENDS=systemd \
        -D CPACK_DEBIAN_PACKAGE_RECOMMENDS=linuxptp
fi
