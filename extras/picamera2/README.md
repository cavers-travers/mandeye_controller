# Picamera2 driver

The optional Picamera2 service listens for the controller's recording commands and saves photos alongside each continuous scan. Use one camera driver per physical camera.

## Enable the camera

The field package installs the driver and its systemd unit. On Raspberry Pi OS Bookworm, install the camera's Python dependencies, configure the camera overlay and check that the camera is visible:

```bash
sudo apt install python3-picamera2 python3-zmq
rpicam-still --list-cameras
systemctl show mandeye_picamera.service -p User -p Environment -p ExecStart
```

On a fresh installation, scanner activation configures the service account and recording directory. On an existing installation, check the effective values against the controller. If an old local unit points into a home directory, review it with `systemctl cat mandeye_picamera.service`. The packaged script is `/opt/mandeye/extras/picamera2/camera.py`. Use `sudo systemctl edit mandeye_picamera.service` to change `User`, `MANDEYE_REPO` or `ExecStart` for that installation. When replacing `ExecStart`, clear it with an empty `ExecStart=` before entering the new command.

With the recording drive mounted, start the service and inspect its journal:

```bash
sudo systemctl enable --now mandeye_picamera.service
journalctl -u mandeye_picamera.service -b
```

## Settings on the recording drive

Add a `picamera` object to the existing `mandeye_config.json` in the recording directory. With the default mount, the path is `/media/usb/mandeye_config.json`. Keep other acquisition settings such as `lidar_sdk` in the same file.

```json
{
  "lidar_sdk": "LIVOX_SDK2",
  "picamera": {
    "ExposureValue": -2,
    "AnalogueGain": 2
  }
}
```

At startup the driver copies the file to `/tmp/camera/mandeye_config.json` and applies controls supported by the camera. It writes the camera's default values and supported ranges to `mandeye_config.json.default` next to the file on the drive. Restart the camera service to apply changes made on the drive.

## Optional FTP configuration service

For an installation that uses the separate FTP configuration tool, its working directory is `/tmp/camera`. Uploading a changed working copy triggers a test photo. Save the settings to the recording drive to reuse them on the next boot. The camera driver works independently of this tool. [Server](ftp_config_server.py) · [Service definition](services/mandeye_picamera_ftp.service)
