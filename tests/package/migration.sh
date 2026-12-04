#!/bin/bash
# Internal to boot-test.sh. This test configures a disposable systemd instance.
set -euo pipefail
test "$(< /proc/1/comm)" = systemd
test -e /.dockerenv
cd /test
vendor=mandeye_controller.service
fake=mandeye_fake_pps.service
slave=mandeye_slave_pps.service
package=mandeye-multisensor
assert_state() {
    local actual
    actual=$(systemctl -p "$2" --value show "$1")
    if [[ "$actual" != "$3" ]]; then
        echo "Expected $1 $2=$3, got $actual" >&2
        exit 1
    fi
}
assert_refusal() {
    local diagnostic=$1
    shift
    if "$@" > /tmp/mandeye-refusal.log 2>&1; then
        echo "Unexpected success: $*" >&2
        exit 1
    fi
    cat /tmp/mandeye-refusal.log
    grep -F "$diagnostic" /tmp/mandeye-refusal.log
}
service_double() {
    # Never open devices in a packaging test. Preserve unit selection, account,
    # environment, systemd startup and apt/dpkg behavior.
    local directory=/etc/systemd/system/"$1".d
    mkdir -p "$directory"
    cat > "$directory/50-test-executable.conf" <<'UNIT'
[Service]
ExecStartPre=
ExecStart=
ExecStart=/usr/bin/sleep infinity
UNIT
}

if getent passwd pi; then exit 1; fi
useradd -m mandeye
scenario=$1
if [[ "$scenario" == fresh ]]; then
    apt-get install --no-install-recommends -y /test/new.deb
    test ! -e /etc/mandeye/device.json
    test -e /var/lib/mandeye/awaiting-activation
    assert_state "$vendor" UnitFileState disabled
    systemctl start "$vendor"
    assert_state "$vendor" ActiveState inactive
    for profile in rpi4 rpi5 pro-cm4-bookworm cm5-direct; do
        /opt/mandeye/control_program --validate-config "/usr/share/mandeye/examples/$profile.json"
    done
    for program in control_program led_demo button_demo extras/mandeye_libcamera; do
        test -x "/opt/mandeye/$program"
        ldd "/opt/mandeye/$program" > /tmp/mandeye-libraries
        if grep 'not found' /tmp/mandeye-libraries; then exit 1; fi
    done
    cp /usr/share/mandeye/examples/pro-cm4-bookworm.json /etc/mandeye/device.json
    # CaveTronic wiring with character devices standing in for its two heads.
    python3 - <<'PY'
import json
from pathlib import Path
p = Path('/etc/mandeye/device.json')
d = json.loads(p.read_text())
d['name'] = 'CaveTronic'
d['gnss'] = None
d['gpiochip'] = '/dev/mandeye-ci-missing'
d['fake_pps'][0]['uart'] = '/dev/null'
d['fake_pps'][1]['uart'] = '/dev/full'
d['operation']['benchmark_usb'] = True
p.write_text(json.dumps(d) + '\n')
PY
    service_double "$vendor"
    service_double "$fake"
    systemctl daemon-reload
    printf 'mandeye ALL=(root) NOPASSWD: /usr/sbin/mandeye-activate\n' >/etc/sudoers.d/mandeye-test
    activate=(runuser -u mandeye -- sudo -n /usr/sbin/mandeye-activate)
    mkdir -p /media/usb
    chown mandeye:mandeye /media/usb
    assert_refusal 'system filesystem' "${activate[@]}"
    assert_state "$vendor" UnitFileState disabled
    mount -t tmpfs -o mode=0777 tmpfs /media/usb
    assert_refusal '/dev/mandeye-ci-missing: missing character device' "${activate[@]}"
    assert_state "$vendor" UnitFileState disabled
    sed -i 's|/dev/mandeye-ci-missing|/dev/zero|' /etc/mandeye/device.json
    chmod 0555 /media/usb
    assert_refusal 'could not create a recording file' "${activate[@]}"
    chmod 0777 /media/usb
    "${activate[@]}"
    for u in "$vendor" mandeye_libcamera_cam{0,1}.service mandeye_extra_gnss.service \
            mandeye_oled_status.service mandeye_murata_uart_driver.service; do
        assert_state "$u" User mandeye
    done
    for u in "$vendor" "$fake"; do
        assert_state "$u" ActiveState active
        assert_state "$u" UnitFileState enabled
    done
    assert_state "$fake" User root
    assert_state "$slave" ActiveState inactive
    assert_state "$slave" UnitFileState disabled
    # Preserve a custom recording directory across a later activation without arguments.
    # Check the value in the running process, including systemd quoting and percent escapes.
    custom_repo='/media/usb/field "drive" 100%/'
    install -d -o mandeye -g mandeye "$custom_repo"
    systemctl stop "$vendor"
    "${activate[@]}" --repo "$custom_repo"
    systemctl stop "$vendor"
    "${activate[@]}"
    pid=$(systemctl show --property=MainPID --value "$vendor")
    tr '\0' '\n' < "/proc/$pid/environ" > /tmp/mandeye-running-env
    grep -Fx "MANDEYE_REPO=$custom_repo" /tmp/mandeye-running-env

    # EnvironmentFile overrides Environment assignments. Check the directory that
    # the service really receives before allowing it to start.
    env_repo='/media/usb/from environment/'
    install -d -o mandeye -g mandeye "$env_repo"
    printf "MANDEYE_REPO='%s'\n" "$env_repo" > /etc/mandeye/recording.env
    printf '[Service]\nEnvironmentFile=/etc/mandeye/recording.env\n' > "/etc/systemd/system/$vendor.d/owner.conf"
    systemctl daemon-reload
    systemctl stop "$vendor"
    assert_refusal 'but the checked mount is' "${activate[@]}" --repo "$custom_repo"
    assert_state "$vendor" ActiveState inactive
    "${activate[@]}"
    pid=$(systemctl show --property=MainPID --value "$vendor")
    tr '\0' '\n' < "/proc/$pid/environ" > /tmp/mandeye-running-env
    grep -Fx "MANDEYE_REPO=$env_repo" /tmp/mandeye-running-env

    # A session with the previous helper aliases can reload the installed file.
    bash -O expand_aliases -ec '
        alias mandeye_start=false mandeye_stop=false mandeye_status=false mandeye_log=false
        alias GPIO_BUZZER_ON=false GPIO_BUZZER_OFF=false
        source /opt/mandeye/helpers.sh
        test "$(type -t mandeye_start)" = function
        ! alias GPIO_BUZZER_ON
        ! alias GPIO_BUZZER_OFF
    '
    echo "PASS: clean install and activation by mandeye, permissions, mount and retry checks"
    exit 0
fi

apt-get install --no-install-recommends -y /test/legacy.deb
old_version=$(dpkg-query -W -f='${Version}' "$package")
old_postinst=$(dpkg-query --control-path "$package" postinst)
test ! -f "/var/lib/dpkg/info/$package.prerm"
test "$(sha256sum "$old_postinst" | cut -d' ' -f1)" = d5b5657277c18394e458aed777e01ca474007043a9884a8ff9634c5a0e4bf4a4
sha256sum /opt/mandeye/control_program "$old_postinst" > /tmp/mandeye-legacy.sha256
install -d /etc/mandeye
# A scanner owner explicitly maps their historical build to a local JSON.
dpkg-deb --fsys-tarfile new.deb | tar -xO ./usr/share/mandeye/examples/pro-cm4-bookworm.json >/etc/mandeye/device.json
printf '\n' >> /etc/mandeye/device.json
selected=$vendor
if [[ "$scenario" == custom-masked ]]; then
    selected=my-scanner.service
    printf '%s\n' "$selected" > /etc/mandeye/controller-unit
    systemctl mask "$vendor"
fi
mkdir -p "/etc/systemd/system/$selected.d" "/etc/systemd/system/$slave.d"
# Preserve both a complete local unit and a drop-in; its home-directory
# executable lets the operator recognize an old private binary after upgrade.
cat > "/etc/systemd/system/$selected" <<'UNIT'
[Unit]
Description=Local scanner
[Service]
User=mandeye
ExecStart=/home/mandeye/control_program
[Install]
WantedBy=multi-user.target
UNIT
printf '#!/bin/sh\nexec /usr/bin/sleep infinity\n' >/home/mandeye/control_program
chmod 0755 /home/mandeye/control_program
printf '[Service]\nEnvironment=MANDEYE_LIDAR_SDK=BUTTER_LIDAR\n' >"/etc/systemd/system/$selected.d/owner.conf"
printf '[Service]\nEnvironment=SLAVE_PPS_UART_PORT=/dev/ttyCI SLAVE_PPS_UART_BAUD_RATE=115200 SLAVE_PPS_DEVICE=/dev/pps7\n' \
    >"/etc/systemd/system/$slave.d/owner.conf"
systemctl daemon-reload
if [[ "$scenario" == disabled ]]; then
    systemctl disable "$selected"
    boot=disabled
else
    systemctl enable "$selected"
    boot=enabled
fi
assert_state "$selected" UnitFileState "$boot"
sha256sum /etc/mandeye/device.json "/etc/systemd/system/$selected" \
    "/etc/systemd/system/$selected.d/owner.conf" "/etc/systemd/system/$slave.d/owner.conf" > /tmp/mandeye-local.sha256

systemctl start "$selected"
pid=$(systemctl show --property=MainPID --value "$selected")
assert_refusal "Upgrade refused: $selected is active" dpkg -i /test/new.deb
test "$(dpkg-query -W -f='${Status} ${Version}' "$package")" = "install ok installed $old_version"
sha256sum -c /tmp/mandeye-legacy.sha256
sha256sum -c /tmp/mandeye-local.sha256
test ! -e "$old_postinst.mandeye-before-unwind"
assert_state "$selected" MainPID "$pid"
assert_state "$selected" UnitFileState "$boot"
if [[ "$scenario" == custom-masked ]]; then assert_state "$vendor" LoadState masked; fi

systemctl stop "$selected"
dpkg -i /test/new.deb
test "$(dpkg-query -W -f='${Status} ${Version}' "$package")" = "install ok installed $(dpkg-deb -f new.deb Version)"
sha256sum -c /tmp/mandeye-local.sha256
assert_state "$selected" ActiveState inactive
assert_state "$selected" UnitFileState "$boot"
assert_state "$selected" User mandeye
/usr/sbin/mandeye-activate --status | tee /tmp/effective
grep -Fx "Unit=$selected" /tmp/effective
grep -Fx 'User=mandeye' /tmp/effective
grep -F '/home/mandeye/control_program' /tmp/effective
# Check the actual SlavePPS parser under systemd with the preserved drop-in.
mkdir -p "/etc/systemd/system/$slave.d"
cat > "/etc/systemd/system/$slave.d/90-check-input.conf" <<'UNIT'
[Service]
Type=oneshot
Restart=no
ExecStartPre=
ExecStart=
ExecStart=/opt/mandeye/extras/slave_pps --validate-config
StandardOutput=file:/tmp/slave-effective
UNIT
systemctl daemon-reload
systemctl start "$slave"
python3 - <<'PY'
import json
from pathlib import Path
assert json.loads(Path('/tmp/slave-effective').read_text()) == dict(uart='/dev/ttyCI', baud=115200, device='/dev/pps7')
PY
systemctl start "$selected"
assert_state "$selected" ActiveState active
# A second upgrade refusal now uses the new package's scripts.
assert_refusal "Upgrade refused: $selected is active" dpkg -i /test/new.deb
assert_state "$selected" UnitFileState "$boot"
if [[ "$scenario" == custom-masked ]]; then
    assert_state "$vendor" LoadState masked
    # Also exercise a complete, unmasked local vendor unit on the same scanner.
    systemctl unmask "$vendor"
    cp "/etc/systemd/system/$selected" "/etc/systemd/system/$vendor"
    systemctl daemon-reload
    systemctl start "$vendor"
    assert_state "$vendor" ActiveState inactive
    assert_state "$selected" ActiveState active
    # A local vendor alias of the selected unit names the very same process.
    systemctl stop "$selected"
    rm "/etc/systemd/system/$vendor"
    ln -s "$selected" "/etc/systemd/system/$vendor"
    systemctl daemon-reload
    systemctl start "$selected"
    assert_state "$selected" ActiveState active
    assert_state "$vendor" MainPID "$(systemctl show --property=MainPID --value "$selected")"
fi
echo "PASS: dpkg refusal, rollback, stopped upgrade and operator restart ($scenario)"
