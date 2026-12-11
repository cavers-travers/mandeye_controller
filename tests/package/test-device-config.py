"""Run against the installed package in a clean Bookworm test system."""

import json
import os
from pathlib import Path
import subprocess
import tempfile


DEVICE = Path("/etc/mandeye/device.json")
EXAMPLE = Path("/usr/share/mandeye/examples/pro-cm4-bookworm.json")
PROGRAMS = [
    "/opt/mandeye/control_program",
    "/opt/mandeye/led_demo",
    "/opt/mandeye/button_demo",
    "/opt/mandeye/extras/mandeye_fake_pps",
    "/opt/mandeye/extras/slave_pps",
]
SLAVE = PROGRAMS[-1]
PORT = "SLAVE_PPS_UART_PORT"
RATE = "SLAVE_PPS_UART_BAUD_RATE"
PPS = "SLAVE_PPS_DEVICE"


def run(args, overrides=None, error=None):
    env = {k: v for k, v in os.environ.items() if k not in (PORT, RATE, PPS)}
    proc = subprocess.run(
        args, env=env | (overrides or {}), text=True, capture_output=True, timeout=5
    )
    if error is not None:
        assert proc.returncode == 1 and error in proc.stderr, (args, proc)
        return
    assert proc.returncode == 0, (args, proc)
    return json.loads(proc.stdout)


def check_startup_errors(device):
    # All five programs must report a bad field even on a host without GPIO or UART.
    invalid = device | {"fake_pps": [{"gpio": 3}]}
    with DEVICE.open("x") as active:
        json.dump(invalid, active)
    try:
        for program in PROGRAMS:
            run([program], error="/fake_pps/0/uart: missing required field")
    finally:
        DEVICE.unlink()


def check_optional_gpio(device, path):
    config = device | {"leds": dict.fromkeys(device["leds"]), "buttons": dict.fromkeys(device["buttons"])}
    path.write_text(json.dumps(config))
    assert run([PROGRAMS[0], "--validate-config", path]) == config
    for field in ("leds", "buttons"):
        del config[field]["stationary"]
        path.write_text(json.dumps(config))
        run([PROGRAMS[0], "--validate-config", path], error=f"/{field}/stationary: missing required field")
        config[field]["stationary"] = None


def check_gpiochip(device, path):
    # A chip label survives kernel renumbering of /dev/gpiochipN; a device path still works.
    cmd = [PROGRAMS[0], "--validate-config", path]
    for chip in ("pinctrl-rp1", "pinctrl-bcm2711", "/dev/gpiochip0"):
        config = device | {"gpiochip": chip}
        path.write_text(json.dumps(config))
        assert run(cmd) == config
    path.write_text(json.dumps(device | {"gpiochip": "pinctrl rp1"}))
    run(cmd, error="/gpiochip: expected a /dev/gpiochipN path or a GPIO chip label")


def check_slave_pps(device, path):
    cmd = [SLAVE, "--validate-config", path]
    path.write_text(json.dumps(device))
    run(cmd, error="/slave_pps: configure")
    # Each partial legacy override retains the old fallback for the omitted fields.
    fallback = {"uart": "/dev/ttyAMA2", "baud": 9600, "device": "/dev/pps0"}
    for env, expected in [
        ({PORT: "/dev/ttyS1"}, {"uart": "/dev/ttyS1"}),
        ({RATE: "38400"}, {"baud": 38400}),
        ({PPS: "/dev/pps1"}, {"device": "/dev/pps1"}),
        (
            {PORT: "/dev/ttyS2", RATE: "4800", PPS: "/dev/pps2"},
            {"uart": "/dev/ttyS2", "baud": 4800, "device": "/dev/pps2"},
        ),
    ]:
        assert run(cmd, env) == fallback | expected
    run(cmd, {RATE: "9600oops"}, error=RATE)
    run(cmd, {PPS: "pps2"}, error=PPS)

    explicit = {"uart": "/dev/serial0", "baud": 115200, "device": "/dev/pps2"}
    path.write_text(json.dumps(device | {"slave_pps": explicit, "fake_pps": []}))
    assert run(cmd) == explicit
    assert run(cmd, {RATE: "19200"}) == explicit | {"baud": 19200}

    path.write_text(json.dumps(device | {"fake_pps": []}))
    assert run(cmd, {RATE: "19200"}) == fallback | {"uart": "/dev/ttyAMA1", "baud": 19200}


if __name__ == "__main__":
    device = json.loads(EXAMPLE.read_text())
    check_startup_errors(device)
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp) / "device.json"
        check_optional_gpio(device, path)
        check_gpiochip(device, path)
        check_slave_pps(device, path)
    print("All five consumers rejected an invalid device before I/O; SlavePPS overrides passed.")
