# OLED Status Display

Displays live Mandeye scan status on a 128×64 SSD1306 OLED over hardware I2C.

## What it shows

Subscribes to the ZeroMQ status socket and redraws once a second (the drive is not scanned more often, so it does not compete with lidar writes):

| Line | Example | Content |
|------|---------|---------|
| 1 | `RECORDING 03:12` | Controller state in short form; elapsed time while recording or during a stop scan |
| 2 | `LAZ:38 CSV:38 SS:2` | `.laz` and `.csv` files of this session's continuous scan; `SS` = saved stop scans |
| 3 | `DEC:1 PTS:1.98M` | Decimation step and point count of the last saved LAZ (`DEC:1` = every point kept) |
| 4 | `T:1796545123` | Lidar time in seconds; `NO SYNC` when it counts from the lidar's power-on (no PPS/PTP) |
| 5 | `CAM_0:120/85M` | Per `CAMERA_*` and `LEPTON_*` directory: file count / total MB |

A line holds 21 characters; longer content is cut.

## Hardware

- Display: SSD1306 128×64 OLED, I2C address `0x3C`
- Bus: I2C bus 1 (default Raspberry Pi hardware I2C)
- Font: `u8g2_font_5x7_tr`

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