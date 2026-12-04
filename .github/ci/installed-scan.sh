#!/bin/bash
set -euo pipefail

bash .github/ci/bookworm-camera-archive.sh
apt-get install -y --no-install-recommends "/packages/$PACKAGE" python3-venv
for path in /opt/mandeye/{control_program,extras/mandeye_libcamera,led_demo,button_demo}; do
    test -x "$path"
done
for unit in mandeye_libcamera_cam{0,1}.service; do
    test -f "/usr/lib/systemd/system/$unit"
done
test -z "$(getent passwd pi)"
python3 tests/package/test-device-config.py
python3 tests/package/test-picamera-config.py
python3 -m venv /tmp/scan-venv
/tmp/scan-venv/bin/pip install --disable-pip-version-check 'laspy[lazrs]==2.6.1'
/tmp/scan-venv/bin/python tests/installed-scan.py
