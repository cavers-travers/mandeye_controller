"""Exercise the installed Picamera2 startup up to camera capture, without hardware."""
import json
from pathlib import Path
import runpy
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch


class CameraStarted(Exception):
    pass


class Camera:
    sensor_resolution = (640, 480)
    camera_controls = {"ExposureValue": (-8.0, 8.0, 0.0), "OptionalLimit": (None, 1, 0)}

    def __init__(self):
        self.controls = {}

    def create_still_configuration(self, main):
        return main

    def configure(self, config):
        pass

    def set_controls(self, controls):
        self.controls.update(controls)

    def start(self):
        raise CameraStarted


def check(program):
    camera = Camera()
    modules = {"picamera2": SimpleNamespace(Picamera2=lambda: camera), "zmq": SimpleNamespace()}
    with tempfile.TemporaryDirectory() as repo:
        config = Path(repo, "mandeye_config.json")
        original = {"lidar_sdk": "LIVOX_SDK2", "picamera": {"ExposureValue": -2.0}}
        config.write_text(json.dumps(original))
        with patch.dict("os.environ", MANDEYE_REPO=repo), patch.dict(sys.modules, modules):
            try:
                runpy.run_path(program, run_name="__main__")
            except CameraStarted:
                pass
        assert camera.controls == original["picamera"], camera.controls
        assert json.loads(config.read_text()) == original
        assert json.loads(Path(str(config) + ".default").read_text())["picamera"]["ExposureValue"] == 0.0


if __name__ == "__main__":
    check(sys.argv[1] if len(sys.argv) > 1 else "/opt/mandeye/extras/picamera2/camera.py")
    print("Picamera2 used the recording volume and preserved the shared acquisition settings.")
