#!/bin/bash
# Internal to boot-test.sh. This test configures a disposable systemd instance.
set -euo pipefail
test "$(< /proc/1/comm)" = systemd
test -b /dev/vda2 && test -b /dev/vdb && test -b /dev/vdc
grep -q "systemd.unit=mandeye-ci.service" /proc/cmdline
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

readback() {
    local unit=$1
    # The operator has now deliberately switched from their preserved private
    # executable to the packaged one. Keep the actual service identity, mount,
    # JSON, aliases and boot policy while simulating only the absent sensors.
    systemctl stop "$unit"
    mkdir -p "/etc/systemd/system/$unit.d"
    cat > "/etc/systemd/system/$unit.d/95-installed-program.conf" <<'UNIT'
[Service]
ExecStartPre=
ExecStart=
ExecStart=/opt/mandeye/control_program
Environment=MANDEYE_LIDAR_SDK=BUTTER_LIDAR MANDEYE_GPIO_SIM=1 MANDEYE_DISABLE_BUZZER=1
UNIT
    systemctl daemon-reload
    systemctl start "$unit"
    python3 - "$unit" <<'PYTHON'
import json, os, pwd, subprocess, sys, time
from pathlib import Path
from urllib.error import URLError
from urllib.request import urlopen

pid = int(subprocess.check_output(['systemctl', 'show', '-p', 'MainPID', '--value', sys.argv[1]]))
assert pid > 1
process = Path('/proc') / str(pid)
program = Path('/opt/mandeye/control_program')
assert (process / 'exe').resolve() == program
assert process.stat().st_uid == pwd.getpwnam('mandeye').pw_uid
for _ in range(120):
    try:
        with urlopen('http://127.0.0.1:8003/json/status', timeout=2) as response:
            status = json.load(response)
        if status['state'] == 'IDLE':
            break
    except URLError:
        pass
    time.sleep(.5)
else:
    raise AssertionError('The installed scanner did not reach IDLE')
assert status['hash'] == os.environ['GITHUB_SHA'], status['hash']
assert status['device_config_path'] == '/etc/mandeye/device.json'
assert status['device_config'] == json.loads(Path(status['device_config_path']).read_text())
assert status['lidar_sdk'] == 'BUTTER_LIDAR'
controllers = []
for exe in Path('/proc').glob('[0-9]*/exe'):
    try:
        if exe.resolve(strict=True).name == 'control_program':
            controllers.append(int(exe.parent.name))
    except (FileNotFoundError, PermissionError):
        pass
assert controllers == [pid], controllers
print('Installed service:', sys.argv[1], 'PID', pid, 'user mandeye, revision', status['hash'], flush=True)
PYTHON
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
    assert_refusal 'system disk' "${activate[@]}"
    assert_state "$vendor" UnitFileState disabled
    mount /dev/vda2 /media/usb
    chmod 0777 /media/usb
    assert_refusal 'system disk' "${activate[@]}"
    umount /media/usb
    mount -t tmpfs -o mode=0777 tmpfs /media/usb
    assert_refusal 'cannot identify a physical backing disk' "${activate[@]}"
    umount /media/usb
    mount /dev/vdb /media/usb
    chmod 0777 /media/usb
    assert_refusal '/dev/mandeye-ci-missing: missing character device' "${activate[@]}"
    assert_state "$vendor" UnitFileState disabled
    sed -i 's|/dev/mandeye-ci-missing|/dev/zero|' /etc/mandeye/device.json
    chmod 0555 /media/usb
    assert_refusal 'could not create a recording file' "${activate[@]}"
    chmod 0777 /media/usb
    printf '[Service]\nExecStartPre=/bin/false\nRestart=no\n' > "/etc/systemd/system/$vendor.d/60-fail.conf"
    systemctl daemon-reload
    assert_refusal 'returned non-zero' "${activate[@]}"
    test -e /var/lib/mandeye/awaiting-activation
    test ! -e "/etc/systemd/system/$vendor.d/10-mandeye-account.conf"
    assert_state "$fake" UnitFileState disabled
    assert_state "$fake" ActiveState inactive
    assert_state "$vendor" UnitFileState disabled
    rm "/etc/systemd/system/$vendor.d/60-fail.conf"
    systemctl daemon-reload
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
    sed -i 's|/dev/full|/dev/urandom|' /etc/mandeye/device.json
    fake_pid=$(systemctl show --property=MainPID --value "$fake")
    "${activate[@]}" --repo "$custom_repo"
    test "$fake_pid" != "$(systemctl show --property=MainPID --value "$fake")"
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
    sha256sum "/etc/systemd/system/$vendor.d/10-mandeye-account.conf" > /tmp/previous-account.sha256
    assert_refusal 'but the checked mount is' "${activate[@]}" --repo "$custom_repo"
    sha256sum -c /tmp/previous-account.sha256
    assert_state "$vendor" ActiveState inactive
    "${activate[@]}"
    pid=$(systemctl show --property=MainPID --value "$vendor")
    tr '\0' '\n' < "/proc/$pid/environ" > /tmp/mandeye-running-env
    grep -Fx "MANDEYE_REPO=$env_repo" /tmp/mandeye-running-env

    # Switching profiles retires only PPS previously started and enabled by
    # activation. An independently running SlavePPS retains its PID and policy.
    systemctl stop "$vendor"
    service_double "$slave"
    systemctl daemon-reload
    systemctl start "$slave"
    slave_pid=$(systemctl show --property=MainPID --value "$slave")
    python3 - <<'PYTHON'
import json
from pathlib import Path
p = Path('/etc/mandeye/device.json')
d = json.loads(p.read_text())
d['fake_pps'] = []
p.write_text(json.dumps(d))
PYTHON
    "${activate[@]}"
    assert_state "$fake" ActiveState inactive
    assert_state "$fake" UnitFileState disabled
    assert_state "$slave" MainPID "$slave_pid"
    assert_state "$slave" UnitFileState disabled

    systemctl stop "$vendor"
    umount /media/usb
    mkdir -p "$env_repo"
    chown mandeye:mandeye "$env_repo"
    # The controller starts without the drive and signals USB_IO_ERROR itself.
    systemctl start "$vendor"
    assert_state "$vendor" ActiveState active
    systemctl stop "$vendor"
    mount /dev/vdc /media/usb
    install -d -o mandeye -g mandeye "$env_repo"
    readback "$vendor"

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
sed -i '/"gnss": {/,/^  },/c\  "gnss": null,' /etc/mandeye/device.json
printf '\n' >> /etc/mandeye/device.json
selected=$vendor
selector=$vendor
if [[ "$scenario" == enabled ]]; then
    selector=field-scanner.service
    ln -s "$vendor" "/etc/systemd/system/$selector"
    printf '%s\n' "$selector" > /etc/mandeye/controller-unit
fi
if [[ "$scenario" == custom-masked ]]; then
    selected=my-scanner.service
    selector=custom-alias.service
    ln -s "$selected" "/etc/systemd/system/$selector"
    printf '%s\n' "$selector" > /etc/mandeye/controller-unit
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
assert_refusal "Upgrade refused: $selector is active" dpkg -i /test/new.deb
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
grep -Fx "Unit=$selector" /tmp/effective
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
mkdir -p /media/usb
chown mandeye:mandeye /media/usb
# The controller starts without the drive and signals USB_IO_ERROR itself.
systemctl start "$selected"
assert_state "$selected" ActiveState active
systemctl stop "$selected"
mount /dev/vdb /media/usb
chown mandeye:mandeye /media/usb
systemctl start "$selected"
assert_state "$selected" ActiveState active
# A second upgrade refusal now uses the new package's scripts.
assert_refusal "Upgrade refused: $selector is active" dpkg -i /test/new.deb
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
readback "$selected"
assert_state "$selected" UnitFileState "$boot"
assert_state "$selector" MainPID "$(systemctl show --property=MainPID --value "$selected")"
echo "PASS: dpkg refusal, rollback, stopped upgrade and operator restart ($scenario)"
