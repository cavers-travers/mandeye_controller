# Test build: install and check

This branch (`testy/wersja-pl-1`) is a test build for one scanner, not a release. It adds to the ARM64 field package:

- recording settings in `MANDEYE_CONFIG.txt` on the USB drive and a settings menu on the OLED,
- `LOG.txt` on the USB drive,
- errors and warnings with their reasons on the OLED and by buzzer,
- no hidden decimation; stop scans keep every point,
- a missing USB drive is signalled instead of a silent scanner,
- photos of an MJPEG (USB) camera saved as the camera sends them,
- the GPIO chip found by its label.

See [Recording settings](../README.md#recording-settings-mandeye_configtxt), [How the scanner tells you about a problem](../README.md#how-the-scanner-tells-you-about-a-problem) and [Errors and warnings](../README.md#errors-and-warnings).

Tested on: Raspberry Pi 5 (8 GB), Raspberry Pi OS Bookworm 64-bit, two Livox Mid-360 through a switch, fake PPS, SSD1306 OLED, Arducam USB camera. It should also run on a Raspberry Pi 4 and a Raspberry Pi 5 with 4 GB.

## 1. Install

Follow [Install on a Raspberry Pi 4 or 5, step by step](../README.md#install-on-a-raspberry-pi-4-or-5-step-by-step) from step 1. In step 3, open the pre-release **test-pl-1**: <https://github.com/cavers-travers/mandeye_controller/releases/tag/test-pl-1>. The SHA-256 of its `.deb` is on that page.

A scanner that already runs an earlier package: use [Update to a newer package](../README.md#update-to-a-newer-package) instead.

Check the running version: `curl -fsS localhost:8003/json/status | grep -E '"hash"|"state"'`.

## 2. Checks of the installation

- [ ] Every command of the guide worked when pasted as written; no step needed a guess. Note any step that was unclear.
- [ ] On a fresh system, `sudo mandeye-setup` ends with the yellow restart frame; after the restart, `sudo mandeye-setup` ends with the green `MANDEYE IS READY` and the right number of lidars.
- [ ] Running `sudo mandeye-setup` once more changes nothing and ends green again.
- [ ] After a power-off and on, the scanner records without any command.
- [ ] The USB drive pulled out and plugged in again while idle appears at `/media/usb` again (`findmnt /media/usb`).
- [ ] The display (if fitted) and the camera (if fitted) work without any extra command.

## 3. Checks of the new functions

Mark each line when it behaves as described. For anything else, note what happened and copy `LOG.txt` and the output of `journalctl -u mandeye_controller.service -b > journal.txt` from the scanner.

### Settings file

- [ ] With a USB drive without `MANDEYE_CONFIG.txt`, the scanner creates it after start; `LOG.txt` has the line `SETTINGS  MANDEYE_CONFIG.txt created with the default values`.
- [ ] With two lidars connected and `LIDAR COUNT: 1`, the file is changed to `2` after start (`LOG.txt`: `found 2 lidars, LIDAR COUNT 1 -> 2`).
- [ ] Change `FILE LENGTH` to `5` on a computer or phone, put the drive back, restart the scanner: continuous scanning files cover about 5 s (`lidarNNNN.laz` appear every 5 s).
- [ ] Write a value that is not allowed (e.g. `DECIMATION: 3`): the warning `SETTINGS ERROR` appears and `LOG.txt` names `DECIMATION`; the default (1) is used.
- [ ] `CAMERA INSTALLED: 1`, camera unplugged: about 2 minutes after power-on the warning `NO CAMERA`; plug the camera in: the warning clears within about a minute.
- [ ] `CAMERA INSTALLED: 0`, camera connected: the file is changed to `1` (`LOG.txt`: `camera found, CAMERA INSTALLED 0 -> 1`).
- [ ] The menu has the line `CAMERA INSTALLED:` and changes it between 0 and 1; the summary shows `NOCAM` for 0.
- [ ] `CAMERA INTERVAL [s]: 1`: photos in `CAMERA_0` about one per second; `rateMs` in `cam0_config.json` becomes `1000`.
- [ ] A recording directory holds `MANDEYE_CONFIG_from_lidarNNNN.txt`, NNNN being the first file of that recording.

### OLED and menu

- [ ] In IDLE with nothing on line 5: line 4 shows the settings summary (e.g. `10s DEC1 CAM0.5 L2`) and line 5 `BOTH BTNS: SETTINGS`, nothing alternates. With a warning on line 5, line 4 shows the summary and `BOTH BTNS: SETTINGS` in turn.
- [ ] A short press and release of one button still starts a continuous scan or a stop scan.
- [ ] Holding one button and pressing the other, then releasing both, opens the menu and starts no scan.
- [ ] Stop scan button moves `>` down; the list scrolls to `SAVE & EXIT`; continuous scanning button changes the value.
- [ ] `SAVE & EXIT` writes the values into `MANDEYE_CONFIG.txt` (check on a computer) and `LOG.txt` has `changed in the menu`.
- [ ] Both buttons in the menu, or 60 s without a press, close it without saving.
- [ ] With an OLED at address 0x3D (if available) the display works too.
- [ ] Without the OLED connected, both buttons do nothing.

### Lidar count

- [ ] `LIDAR COUNT: 2`, one lidar disconnected, with display: after up to a minute `LIDAR COUNT ERROR` / `CONFIG: 2 FOUND: 1`; any button accepts; then `!LIDARS 1 OF 2` without the buzzer; recording works with one lidar.
- [ ] The same without the display: one 1 s beep every 30 s, recording works, `LOG.txt` has `found 1 of 2`.
- [ ] No lidar connected: the question (or warning) shows `FOUND: 0`; after accepting, a recording saves photos and no LAZ files.
- [ ] After a restart with both lidars, no question and no warning.

### Recording and decimation

- [ ] `DECIMATION: 1`, `FILE LENGTH: 20`, two lidars: point count per file in the OLED line 4 about 8 M, decimation 1 (no hidden thinning).
- [ ] `DECIMATION: 4`: about a quarter of the points, `DEC:4` on the OLED.
- [ ] A stop scan with `DECIMATION: 4` still keeps every point (`DEC:1`).
- [ ] `STOP SCAN TIME: 10` and `50`: the stop scan lasts that long.
- [ ] `FILE LENGTH: 50` with two lidars: files saved without `BUFFER FULL`. If `BUFFER FULL DEC:n` appears, `LOG.txt` shows the `AUTO` lines and the step back.

### Errors and warnings

- [ ] Start without the USB drive: `USB DRIVE ERROR` / `NO DRIVE`, buzzer 1 s on and 1 s off; insert the drive: the scanner continues; `LOG.txt` has `ERROR NO DRIVE` and `CLEARED NO DRIVE`.
- [ ] Unplug one lidar while recording: `!LIDAR n NO DATA`, one 1 s beep every 30 s; `LOG.txt` has `WARNING` with the LAZ number, and `CLEARED` after plugging it back.
- [ ] Two warnings at once (e.g. one lidar unplugged and a camera unplugged while recording): both alternate on line 5, two 1 s beeps 1 s apart every 30 s, a `WARNING` line for each in `LOG.txt`.
- [ ] Two errors at once: switch off, pull the Ethernet cable out of the Pi and remove the USB drive, switch on. Expected `USB DRIVE ERROR 1/2` / `NO DRIVE` and `LIDAR INIT ERROR 2/2` / `SDK/NETWORK FAIL` in turn, 3 s each (the lidar driver could not start without the network), and in `LOG.txt` `ERROR  SDK/NETWORK FAIL (waiting behind the shown error)` once the drive is back. Insert the drive: `LIDAR INIT ERROR` / `SDK/NETWORK FAIL` shows. Pull the drive again: within 5 s `LIDAR INIT ERROR 1/2` and `USB DRIVE ERROR 2/2` in turn.
- [ ] Camera photos are saved and open normally in an image viewer.
- [ ] Each stop scan adds exactly one `.jpg` and one `.meta.json` to `CAMERA_0` in the `stopScans_NNNN` directory, also with `CAMERA INTERVAL [s]: 10` and `STOP SCAN TIME [s]: 10`. Continuous scanning afterwards still saves its photos in its own directory.
