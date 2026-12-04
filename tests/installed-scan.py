"""Exercise the installed package in a disposable, idle Bookworm test system."""

import copy
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
from urllib.error import URLError
from urllib.request import urlopen

import laspy


PROGRAM = "/opt/mandeye/control_program"
EXAMPLES = Path("/usr/share/mandeye/examples")
DEVICE = Path("/etc/mandeye/device.json")
PANEL = "http://127.0.0.1:8003"


def validate(path, error_field=None):
    result = subprocess.run(
        [PROGRAM, "--validate-config", str(path)], capture_output=True, text=True
    )
    if error_field is None:
        assert result.returncode == 0, result.stderr
    else:
        assert result.returncode != 0, f"accepted invalid {error_field}"
        assert error_field in result.stderr, result.stderr


def verify_configs(directory):
    expected = {"rpi4", "rpi5", "pro-cm4-bookworm", "cm5-direct"}
    assert {path.stem for path in EXAMPLES.glob("*.json")} == expected
    for name in sorted(expected):
        path = EXAMPLES / f"{name}.json"
        validate(path)
        doc = json.loads(path.read_text())
        assert doc["operation"]["stop_presses"] == (3 if name in {"rpi4", "pro-cm4-bookworm"} else 1)

    cave = json.loads((EXAMPLES / "pro-cm4-bookworm.json").read_text())
    cave["name"] = "CaveTronic"
    cave["gnss"] = None
    cave["operation"]["benchmark_usb"] = True
    assert cave["leds"] == dict(stationary=20, write=16, continuous=21, buzzer=24)
    assert cave["buttons"] == dict(stationary=dict(gpio=25, pull="down"), continuous=dict(gpio=8, pull="down"))
    assert cave["fake_pps"] == [dict(gpio=3, uart="/dev/ttyAMA2"), dict(gpio=2, uart="/dev/ttyAMA5")]
    path = directory / "candidate.json"
    path.write_text(json.dumps(cave))
    validate(path)
    for field in ("benchmark_usb", "buzzer", "uart"):
        invalid = copy.deepcopy(cave)
        if field == "benchmark_usb":
            invalid["operation"][field] = "true"
        elif field == "buzzer":
            invalid["leds"][field] = invalid["leds"]["write"]
        else:
            del invalid["fake_pps"][0][field]
        path.write_text(json.dumps(invalid))
        validate(path, field)
    print("Validated four installed examples, CaveTronic wiring, and three invalid configurations.", flush=True)
    return cave


def request(path):
    with urlopen(PANEL + path, timeout=3) as response:
        return response.read()


def wait_for_state(controller, wanted, timeout=35):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        assert controller.poll() is None, f"controller exited with {controller.returncode}"
        try:
            last = json.loads(request("/json/status"))
        except URLError:
            time.sleep(0.1)
            continue
        if last["state"] == wanted:
            return last
        time.sleep(0.1)
    raise AssertionError(f"waiting for {wanted}, last status {last}")


def finish_scan(controller, repo, config):
    # Collect samples for the final partial chunk, then use the same endpoint as Stop Record.
    time.sleep(1)
    request("/trig/stop_bag")
    status = wait_for_state(controller, "IDLE")
    assert status["device_config"] == config and status["device_config_path"] == str(DEVICE)
    assert status["lastSaveError"] == ""
    assert status["lidar_sdk"] == "BUTTER_LIDAR"
    git_sha = os.environ.get("GITHUB_SHA")
    if git_sha:
        assert git_sha == status["hash"], status["hash"]
    final_file = Path(status["lastLazStatus"]["filename"])
    assert final_file.parent.parent == repo and final_file.parent.match("continousScanning_[0-9][0-9][0-9][0-9]")
    assert final_file == max(final_file.parent.glob("lidar*.laz"))
    chunk = final_file.stem.removeprefix("lidar")
    cloud = laspy.read(final_file)
    assert cloud.header.are_points_compressed
    assert len(cloud.points) == status["lastLazStatus"]["points_count"] > 0
    assert all(abs(values - expected).max() < 0.0002 for values, expected in zip((cloud.x, cloud.y, cloud.z), (1, 2, 3)))
    imu = (final_file.parent / f"imu{chunk}.csv").read_text().splitlines()
    assert imu[0].split()[:4] == ["timestamp", "gyroX", "gyroY", "gyroZ"]
    assert len(imu) > 1
    for row in imu[1:]:
        timestamp, *axes, sensor, epoch = row.split()
        assert int(timestamp) > 0 and list(map(float, axes)) == [.01, .02, .03, .1, .2, .3]
        assert int(sensor) == 0 and int(epoch) > 0
    saved = json.loads((final_file.parent / f"status{chunk}.json").read_text())
    assert saved["state"] == "STOPPING" and saved["hash"] == status["hash"]
    assert saved["lastLazStatus"] == status["lastLazStatus"]
    print(f"{final_file.name}: {len(cloud.points)} points, {len(imu)-1} IMU rows, final status {saved['state']}", flush=True)
    return final_file


def scan(repo, config, usb):
    env = dict(os.environ, MANDEYE_REPO=str(repo), MANDEYE_GPIO_SIM="1", MANDEYE_DISABLE_BUZZER="1",
               MANDEYE_LIDAR_SDK="LIVOX_SDK2" if usb else "BUTTER_LIDAR")
    acquisition = {"picamera": {"resolution": [640, 480]}, "operation": {"autostart_recording": False}}
    if usb:
        acquisition["lidar_sdk"] = "BUTTER_LIDAR"
    repo.mkdir()
    (repo / "mandeye_config.json").write_text(json.dumps(acquisition))
    with tempfile.TemporaryFile(mode="w+") as log:
        proc = subprocess.Popen([PROGRAM], stdin=subprocess.PIPE, stdout=log, stderr=subprocess.STDOUT, env=env)
        try:
            wait_for_state(proc, "SCANNING")
            assert b"Start Record" in request("/")
            first = finish_scan(proc, repo, config)
            # Original CM5 policy re-entered SCANNING on the very next IDLE iteration.
            for _ in range(10):
                time.sleep(.15)
                assert json.loads(request("/json/status"))["state"] == "IDLE"
            request("/trig/start_bag")
            wait_for_state(proc, "SCANNING")
            assert finish_scan(proc, repo, config) != first
            proc.communicate(input=b"q\n", timeout=12)
            assert proc.returncode == 0
        except BaseException:
            proc.kill()
            proc.wait()
            log.seek(0)
            print(log.read()[-6000:], flush=True)
            raise


def check_failed_save(directory, mode):
    repo = directory / f"failed-{mode}"
    repo.mkdir()
    env = dict(os.environ, MANDEYE_REPO=str(repo), MANDEYE_GPIO_SIM="1",
               MANDEYE_LIDAR_SDK="BUTTER_LIDAR")
    with tempfile.TemporaryFile(mode="w+") as log:
        proc = subprocess.Popen([PROGRAM], stdin=subprocess.PIPE, stdout=log,
                                stderr=subprocess.STDOUT, env=env)
        try:
            status = wait_for_state(proc, "SCANNING")
            if mode in ("final", "laz-full"):
                first = finish_scan(proc, repo, status["device_config"])
                request("/trig/start_bag")
                wait_for_state(proc, "SCANNING")
                target = first.with_name(f"lidar{int(first.stem[5:]) + 1:04d}.laz")
                if mode == "final":
                    # Reject opening the LAZ path even when CI runs as root.
                    target.mkdir()
                else:
                    target.symlink_to("/dev/full")
                request("/trig/stop_bag")
            elif mode == "periodic":
                target = next(repo.glob("continousScanning_*")) / "imu0000.csv"
                target.symlink_to("/dev/full")
            else:
                first = finish_scan(proc, repo, status["device_config"])
                target = next(repo.glob("stopScans_*")) / f"status{int(first.stem[5:]) + 1:04d}.json"
                target.symlink_to("/dev/full")
                request("/trig/stopscan")
            status = wait_for_state(proc, "USB_IO_ERROR", timeout=50)
            assert str(target) in status["lastSaveError"], status
            assert status["lastLazStatus"]["filename"] == "", status
            request("/trig/start_bag")
            assert json.loads(request("/json/status"))["state"] == "USB_IO_ERROR"
            print(f"{mode} save reported USB_IO_ERROR for {target.name}.", flush=True)
        finally:
            proc.kill()
            proc.wait()


def check_disconnected_gpio(directory, config):
    config = copy.deepcopy(config)
    config["leds"].update(continuous=None, buzzer=None)
    config["buttons"]["continuous"] = None
    DEVICE.write_text(json.dumps(config))
    repo = directory / "disconnected-gpio"
    repo.mkdir()
    env = dict(os.environ, MANDEYE_REPO=str(repo), MANDEYE_GPIO_SIM="1",
               MANDEYE_LIDAR_SDK="BUTTER_LIDAR")
    with tempfile.TemporaryFile() as log:
        proc = subprocess.Popen([PROGRAM], stdin=subprocess.PIPE, stdout=log,
                                stderr=subprocess.STDOUT, env=env)
        try:
            status = wait_for_state(proc, "SCANNING")
            assert status["device_config"] == config and status["buzzer"] is False
            assert status["gpio"]["leds"] == dict(LED_GPIO_STOP_SCAN=False, LED_GPIO_COPY_DATA=False,
                                                  LED_GPIO_CONTINOUS_SCANNING="NA", BUZZER="NA")
            assert status["gpio"]["buttons"] == dict(BUTTON_STOP_SCAN=False, BUTTON_CONTINOUS_SCANNING="NA")
            finish_scan(proc, repo, config)
        finally:
            proc.kill()
            proc.wait()


def check_default_sdk(directory):
    repo = directory / "default-sdk"
    repo.mkdir()
    # With no USB JSON and no environment selection, load the packaged Livox
    # driver on loopback. No scanner is attached to this disposable machine.
    env = dict(os.environ, MANDEYE_REPO=str(repo), MANDEYE_GPIO_SIM="1",
               MANDEYE_DISABLE_BUZZER="1", MANDEYE_LIVOX_LISTEN_IP="127.0.0.1")
    env.pop("MANDEYE_LIDAR_SDK", None)
    proc = subprocess.Popen([PROGRAM], cwd=directory, env=env, stdout=subprocess.DEVNULL)
    try:
        status = wait_for_state(proc, "WAIT_FOR_RESOURCES")
        assert status["lidar_sdk"] == "LIVOX_SDK2" and "init_success" in status["lidar"]
        print("Loaded the packaged Livox driver with no USB or environment SDK selection.", flush=True)
    finally:
        proc.terminate()
        proc.wait(timeout=5)


def check_usb_restart(directory):
    cm5 = json.loads((EXAMPLES / "cm5-direct.json").read_text())
    assert all(cm5["operation"][name] for name in
               ("benchmark_usb", "wait_for_lidar_sync", "autostart_recording",
                "beep_on_laz", "restart_on_usb_error"))
    DEVICE.write_text(json.dumps(cm5))
    env = dict(os.environ, MANDEYE_REPO=str(directory / "missing-drive"),
               MANDEYE_LIDAR_SDK="BUTTER_LIDAR", MANDEYE_GPIO_SIM="1", MANDEYE_DISABLE_BUZZER="1")
    result = subprocess.run([PROGRAM], stdin=subprocess.DEVNULL, env=env,
                            capture_output=True, text=True, timeout=25)
    assert result.returncode == 1, (result.returncode, result.stderr)
    assert "USB_IO_ERROR on three observations" in result.stderr, result.stderr
    assert result.stdout.count("app_state == States::USB_IO_ERROR") == 2, result.stdout
    print("CM5 Direct exited on its third USB error observation.", flush=True)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        directory = Path(tmp)
        cave = verify_configs(directory)
        cave["operation"]["autostart_recording"] = True
        with DEVICE.open("x") as active:  # Refuse to overwrite any operator configuration.
            json.dump(cave, active)
        try:
            scan(directory / "usb-sdk", cave, usb=True)
            scan(directory / "environment-sdk", cave, usb=False)
            for mode in ("final", "laz-full", "periodic", "stationary"):
                check_failed_save(directory, mode)
            check_disconnected_gpio(directory, cave)
            check_default_sdk(directory)
            check_usb_restart(directory)
        finally:
            DEVICE.unlink()
