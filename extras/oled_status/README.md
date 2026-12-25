# OLED Status Display

Displays live Mandeye scan status on a 128×64 SSD1306 or SSD1309 OLED over hardware I2C.

## What it shows

Subscribes to the ZeroMQ status socket and redraws once a second (the drive is not scanned more often, so it does not compete with lidar writes):

| Line | Example | Content |
|------|---------|---------|
| 1 | `RECORDING` | Controller state in short form. Errors: `LIDAR INIT ERROR`, `USB DRIVE ERROR`. A stop scan shows its elapsed time. |
| 2 | `T01.23.45 R12.34 512G` | `T` time of the current or last recording (hh.mm.ss), `R` time left on the drive (hh.mm), free space (`M`, `G`, `T`). During an error: its reason, e.g. `NO DRIVE`. |
| 3 | `LAZ:1003 SS:2` | Number of the newest `lidarNNNN.laz` of this session; `SS` = saved stop scans |
| 4 | `DEC:1 PTS:1.98M` | Decimation step and point count of the last saved LAZ (`DEC:1` = every point kept). While waiting: the settings in short, e.g. `10s DEC1 CAM0.5 L2` (file length, decimation, camera interval, lidar count), with `BOTH BTNS: SETTINGS` on line 5 when that line is free, otherwise in turn on line 4. |
| 5 | `CAM_0:120/85M` | Per `CAMERA_*` and `LEPTON_*` directory: file count / total MB. Warnings such as `!LIDAR 1 DIRTY` take turns with it, 3 s each. While waiting with nothing to show here: `BOTH BTNS: SETTINGS`. |

`R` is the free space above the controller's 100 MB reserve (below it the drive counts as full) divided by the average write rate of the recording, which includes lidars, cameras and stop scans. It appears 30 s into a recording, as `R--.--` before, and stays with the last rate between recordings. Above 99 hours it shows `R>99h`.

The errors and warnings are listed in the [main README](../../README.md#errors-and-warnings).

A line holds 21 characters; longer content is cut.

The settings menu and the lidar count question are drawn by the controller and replace these lines while open; the display then follows the buttons at once. See [Recording settings](../../README.md#recording-settings-mandeye_configtxt).

## Hardware

- Display: SSD1306 128×64 OLED, or a 1.54" 128×64 OLED with the SSD1309 controller (tested, works with the same program), I2C address `0x3C` or `0x3D` (found at start)
- Bus: I2C bus 1 (default Raspberry Pi hardware I2C)
- Font: `u8g2_font_6x10_tr`

### Wiring

| OLED pin | Raspberry Pi pin |
|----------|-----------------|
| VCC | 3.3 V (pin 1) |
| GND | GND (pin 6) |
| SDA | GPIO 2 / SDA1 (pin 3) |
| SCL | GPIO 3 / SCL1 (pin 5) |

Enable hardware I2C in `/boot/firmware/config.txt`:

```
dtparam=i2c_arm=on
```

## Build

Built as part of the main CMake tree. Binary output: `oled_status`.

```bash
cmake -B build -S .
cmake --build build --target oled_status
```

## Install and start the service

```bash
sudo cp services/mandeye_oled_status.service /usr/lib/systemd/system/
sudo systemctl daemon-reload
sudo systemctl enable mandeye_oled_status
sudo systemctl start  mandeye_oled_status
```

## Check status

```bash
sudo systemctl status mandeye_oled_status
sudo journalctl -fu mandeye_oled_status
```