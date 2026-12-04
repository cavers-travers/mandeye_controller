#!/bin/bash
set -euo pipefail

apt-get update -o APT::Update::Error-Mode=any -qq
apt-get install -y --no-install-recommends ca-certificates curl
keyring=/usr/share/keyrings/mandeye-raspberrypi.asc
curl --fail --silent --show-error --location --retry 3 \
    https://archive.raspberrypi.com/debian/raspberrypi.gpg.key --output "$keyring"
fingerprint=CF8A1AF502A2AA2D763BAE7E82B129927FA3303E
printf '%s\n' "deb [signed-by=$keyring,$fingerprint] https://archive.raspberrypi.com/debian/ bookworm main" \
    > /etc/apt/sources.list.d/raspberrypi.list
cat > /etc/apt/preferences.d/raspberrypi-camera <<'PREFERENCES'
Package: libcamera* libpisp*
Pin: origin archive.raspberrypi.com
Pin-Priority: 900

Package: *
Pin: origin archive.raspberrypi.com
Pin-Priority: -1
PREFERENCES
apt-get update -o APT::Update::Error-Mode=any -qq
