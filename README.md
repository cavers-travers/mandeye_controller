# Mandeye controller

Mandeye is an open-hardware handheld scanner for [HDMapping](https://github.com/MapsHD/HDMapping). Each scanner keeps its own wiring in `/etc/mandeye/device.json`.

**Recommended hardware: Raspberry Pi 5 with at least 4 GB of RAM.** This version has been tested only on a Raspberry Pi 5 (the 8 GB model). The package also contains wiring examples for Raspberry Pi 4, Pro CM4 Bookworm and CM5 Direct, but it has not been tested on them.

- [I am installing on a Raspberry Pi 4 or 5 (step by step, no Linux experience needed)](#install-on-a-raspberry-pi-4-or-5-step-by-step)
- [I am installing on another board or with custom wiring](#manual-installation-other-boards-and-custom-wiring)
- [I am updating a scanner installed with mandeye-setup](#update-to-a-newer-package)
- [I am updating a scanner installed by hand](#update-a-working-scanner)

## Install on a Raspberry Pi 4 or 5, step by step

This guide needs no Linux experience. Do the steps in order and copy each command exactly. The same package and the same setup program work on a Raspberry Pi 4 and a Raspberry Pi 5; the setup recognizes the board itself. The only difference is one choice in step 1.

**You need:**

- the scanner: Raspberry Pi 5 with at least 4 GB of RAM (recommended; a Raspberry Pi 4 is supported by the setup but not tested) wired as in [Standard wiring](#standard-wiring), lidar(s) connected to the Pi's Ethernet socket (directly or through a switch), power for the Pi and the lidars,
- a microSD card of at least 16 GB (everything on it will be erased),
- a USB drive for the recordings, formatted as **exFAT** or **FAT32** (on Windows: right-click the drive → Properties → File system),
- a monitor, keyboard and mouse for the Pi,
- a Wi-Fi network with internet: the Ethernet socket belongs to the lidars,
- a computer with an SD card reader for step 1.

**Two habits for the Terminal (the window where you type commands):**

- To paste a command, press **Ctrl + Shift + V** (Ctrl + V alone does not work there), then press **Enter**.
- When `sudo` asks for a password, type the password from step 1 and press Enter. The characters are not shown while you type; that is normal.

### Step 1. Write the system to the SD card (on your computer)

1. Install **Raspberry Pi Imager** from <https://www.raspberrypi.com/software/> and start it.
2. **Raspberry Pi Device:**
   - If your scanner has a **Raspberry Pi 5**, choose **Raspberry Pi 5**.
   - If your scanner has a **Raspberry Pi 4**, choose **Raspberry Pi 4**.
3. **Operating System:** choose **Raspberry Pi OS (other)**, then **Raspberry Pi OS (Legacy, 64-bit)**: the item whose description says it comes **with security updates and desktop environment**, without the extra applications. Its description must also contain the word **Bookworm**. Do not choose:
   - the first item of the list: it is a newer system (Trixie) on which the package does not install,
   - **Raspberry Pi OS (Legacy, 64-bit) Lite**: it has no desktop, so this guide does not fit,
   - **Raspberry Pi OS (Legacy, 64-bit) Full**: it works, but installs many applications the scanner does not need.
4. **Storage:** choose the SD card. Check its size so you do not erase another drive.
5. When Imager offers to customise the system (OS customisation), fill in:
   - hostname: `mandeye`,
   - username and password: choose them and **write them down**,
   - Wi-Fi: the name and password of your network, and your country,
   - time zone and keyboard layout: yours.
6. Write the card. Wait for the message that the write finished, then take the card out.

### Step 2. First start of the Pi

1. Put the SD card into the Pi. Connect the monitor, keyboard, mouse, the lidars (to the Ethernet socket) and the **USB drive for recordings**. Switch on the lidars.
2. Switch on the Pi. The first start takes a few minutes and the Pi may restart once by itself.
3. When the desktop appears and a window about the inserted USB drive opens, close that window.
4. Check the Wi-Fi icon in the top right corner. If it shows no connection, click it and choose your network.

### Step 3. Download the package (on the Pi)

1. Open the web browser on the Pi (the globe icon in the top bar).
2. Open <https://github.com/cavers-travers/mandeye_controller/releases/latest> (or the page with the package you were given). Click the file whose name begins with `mandeye-multisensor` and ends with `.deb`. The browser saves it in the **Downloads** folder. If the browser asks whether to keep the file, choose **Keep**.
3. Keep that page open: you need the **SHA-256** shown next to the file in the next point.
4. Open the **Terminal**: the black icon with `>_` in the top bar, or press **Ctrl + Alt + T**. Paste this command:

   ```bash
   sha256sum "$(ls -t "$(xdg-user-dir DOWNLOAD)"/mandeye-multisensor*.deb | head -n 1)"
   ```

   The command prints a long code and the file name.

   - If the code is **the same** as the SHA-256 on the page (compare the first 6 and the last 6 characters), go to step 4.
   - If the code **is different**, the download is damaged: delete the file from the Downloads folder and repeat this step.
   - If you see `No such file or directory`, the download did not finish or went elsewhere: repeat point 2 of this step.

### Step 4. Install and set up (one command)

Paste this command into the Terminal:

```bash
sudo apt update && sudo apt install -y "$(ls -t "$(xdg-user-dir DOWNLOAD)"/mandeye-multisensor*.deb | head -n 1)" && sudo mandeye-setup
```

It installs the newest downloaded package and starts **mandeye-setup**, which does the rest by itself (see [What mandeye-setup does](#what-mandeye-setup-does)). It takes 2 to 10 minutes. Many lines scroll by; a line beginning with `N: Download is performed unsandboxed as root` is normal.

The setup asks a question only in these cases:

| The setup shows | What to do |
|---|---|
| `Several USB drives are connected` and a numbered list | Type the number of the drive for recordings and press Enter. |
| `No USB drive found` | Plug in the USB drive for recordings, wait 5 seconds and press Enter. |
| `The drive is in use` | Close every window that shows the drive's files (file manager, text editor) and press Enter. |
| `the internet now goes through the Ethernet socket` | Type `n` and press Enter. Connect the Pi to Wi-Fi (step 2, point 4), then paste: `sudo mandeye-setup` |

The setup ends in one of two ways:

- **A yellow frame `THE PI MUST RESTART ONCE`** (always on the first installation): press Enter. The Pi restarts. Go to step 5.
- **A green frame `MANDEYE IS READY`**: go to step 6.

### Step 5. After the restart

Open the Terminal again and paste:

```bash
sudo mandeye-setup
```

The setup checks what it has done, starts the scanner program and waits for it for 1 to 2 minutes. It ends with the green frame **MANDEYE IS READY**. If it shows the yellow restart frame a second time, take a photo of the screen and report it.

### Step 6. Check the result

Read the line `Lidars found:` in the green frame.

- If the number equals the number of lidars on your scanner, the installation is complete. Go to [Record and open your first scan](#record-and-open-your-first-scan).
- If it is lower (or `0`), check the lidar power, the Ethernet cable and the switch, then paste `sudo mandeye-setup` again.

If the scanner has a display and it shows `LIDAR COUNT ERROR`, press any button: the scanner then works with the lidars it found until it is switched off. See [Fewer lidars than LIDAR COUNT](#fewer-lidars-than-lidar-count).

The scanner program now starts by itself at every power-on. Nothing in the Terminal is needed for recording.

### If the setup stops

The setup prints `SETUP STOPPED:` and the reason in red. Nothing is broken: fix the cause and paste `sudo mandeye-setup` again; it continues where it stopped.

| Reason contains | What to do |
|---|---|
| `The package needs Raspberry Pi OS Bookworm 64-bit` | The wrong system is on the card. Repeat step 1 and choose **Raspberry Pi OS (Legacy, 64-bit)** with security updates and desktop environment. |
| `The setup covers Raspberry Pi 4 and Raspberry Pi 5` | This board needs the [manual installation](#manual-installation-other-boards-and-custom-wiring). |
| `uses ntfs` (or another file system) | Copy your files off the USB drive, format it as **exFAT** on a computer (Windows: right-click the drive → Format → File system: exFAT), plug it back into the Pi and run the setup again. |
| `the scanner is recording` | Stop the recording, wait until the write LED goes out, run the setup again. |
| anything else | Take a photo of the screen and report it. |

If the `sudo apt` part of the command fails (red lines beginning with `E:`), check the Wi-Fi connection and paste the whole command from step 4 again.

### Another USB drive

The setup remembers **one** USB drive. To record onto a different drive: plug it in, open the Terminal and paste `sudo mandeye-setup`. The setup asks which drive to use if several are connected.

### Update to a newer package

1. Finish any recording and wait until the write LED goes out.
2. Download the new package (step 3).
3. Paste this command. It stops the scanner program, installs the newest downloaded package and runs the setup, which keeps your settings and starts the program again:

   ```bash
   sudo systemctl stop mandeye_controller && sudo apt update && sudo apt install -y "$(ls -t "$(xdg-user-dir DOWNLOAD)"/mandeye-multisensor*.deb | head -n 1)" && sudo mandeye-setup
   ```

### What mandeye-setup does

You do not need this to install; it lists what changes on the Pi. Every step is checked again when the setup runs again, so repeating it is safe.

1. Checks the system (Raspberry Pi OS Bookworm, 64-bit) and the board (Raspberry Pi 4 or 5). Stops the scanner program if it runs and is not recording.
2. Writes the standard wiring of the board to `/etc/mandeye/device.json`. An existing file is kept, so your own changes survive.
3. Pi 5: turns on the serial port for the lidar time sync (`dtoverlay=uart1-pi5` in `/boot/firmware/config.txt`). Turns on I2C for the display. Gives the account access to the pins, serial ports, I2C and camera. These need one restart.
4. Creates the lidar network `mandeye-livox` on the Ethernet socket with the address `192.168.1.5`. Home Wi-Fi networks often use `192.168.1.x` too, so the connection keeps the router and the internet on Wi-Fi and sends only the scanner program's lidar traffic (from `192.168.1.5`) to the Ethernet socket.
5. Sets the USB drive to open at `/media/usb` at every start and whenever it is plugged in (`/etc/fstab` and `/etc/udev/rules.d/99-mandeye-usb.rules`). The first change of each system file keeps a copy of the original (`/etc/fstab.before-mandeye`, `/boot/firmware/config.txt.before-mandeye`).
6. Runs `mandeye-activate`, which checks everything once more and starts the scanner program at every power-on. Turns on the display service when a display answers at I2C address 0x3C or 0x3D. Turns on the first camera service always (it waits for a camera, so the scanner can tell whether one is there) and a second one when two cameras are found.
7. Waits for the scanner program and shows its state and the lidars found.

### Standard wiring

The setup uses this wiring. Pin numbers are the physical pins of the 40-pin header; GPIO numbers are in brackets. For other wiring, change `/etc/mandeye/device.json` afterwards (see the [manual installation](#manual-installation-other-boards-and-custom-wiring), step 4), then run `sudo mandeye-setup` again.

| Part | Raspberry Pi 5 | Raspberry Pi 4 |
|---|---|---|
| Stationary scan LED | pin 37 (GPIO 26) | pin 37 (GPIO 26) |
| Write LED | pin 35 (GPIO 19) | pin 35 (GPIO 19) |
| Continuous scan LED | pin 33 (GPIO 13) | pin 33 (GPIO 13) |
| Buzzer | pin 32 (GPIO 12) | pin 32 (GPIO 12) |
| Stationary (stop scan) button, to GND | pin 29 (GPIO 5) | pin 29 (GPIO 5) |
| Continuous scanning button, to GND | pin 31 (GPIO 6) | pin 31 (GPIO 6) |
| Lidar time sync (fake PPS): pulse | pin 11 (GPIO 17) | not used |
| Lidar time sync (fake PPS): time text (UART1 TX) | pin 27 (GPIO 0) | not used |
| OLED display (SSD1306 or SSD1309, I2C) | SDA pin 3, SCL pin 5, 3.3 V pin 1, GND pin 6 | the same |

The display is a 128×64 OLED with an I2C connection. An SSD1306 display and a 1.54" display with the SSD1309 controller have been tested; both work with the same wiring and need no settings. The tested 1.54" display is sold in Poland as ARD-OLED154-4Y; elsewhere, look for a 1.54" 128×64 SSD1309 OLED in the **I2C** version (not SPI).

On the Raspberry Pi 4 example, the continuous scanning button ends a recording after **three** presses; on the Pi 5 after one (`stop_presses` in `/etc/mandeye/device.json`).

## Download and verify the field package

Use **64-bit Raspberry Pi OS Bookworm**. On the Pi, `dpkg --print-architecture` should print `arm64` and `/etc/os-release` should contain `VERSION_CODENAME=bookworm`.

Get the **.deb**, its **SHA-256** and the **source revision** from the same build.

- For a pull request, use the package comment in **that pull request**. It links the current download and the installation guide for that revision.
- For a manual build, open **Actions → Test packages (Bookworm ARM64)** in the repository that produced it. Select the successful run for your branch or tag and open its summary. The summary links the tested file and the matching guide.
- When a maintainer distributes a release, use the package and checksum supplied with that release.

Sign in to GitHub for Actions downloads. If an artifact has expired, use the new filename and checksum from a successful rebuild. For several scanners, use the same file on each. Keep the published revision and checksum with your installation notes.

On the Pi, open a shell in the download directory and paste the **exact filename** and **SHA-256** from the build. Continue in this shell only if verification prints `OK`.

```bash
read -r -p 'Downloaded .deb filename: ' package
read -r -p 'Published SHA-256: ' sha256
printf '%s  %s\n' "$sha256" "./$package" | sha256sum --check
dpkg-deb -f "./$package" Package Version Architecture
```

The package identifies itself as `mandeye-multisensor`, architecture `arm64`. Record its Debian version as well as the checksum. After installation, compare it with `dpkg-query -W mandeye-multisensor`.

## Manual installation (other boards and custom wiring)

On a Raspberry Pi 4 or 5 with the standard wiring, [mandeye-setup](#install-on-a-raspberry-pi-4-or-5-step-by-step) does all of this. Use these steps for Compute Module carriers, other wiring or an existing system you want to keep under your own control.

1. Log in using the existing account that will operate the scanner. Install the verified file. The controller waits for configuration.

   ```bash
   sudo apt update
   sudo apt install "./$package"
   ```

2. Connect the Pi and the Livox head(s) on their dedicated Ethernet network. The controller's default listening address is `192.168.1.5`. For a new NetworkManager profile on that interface, run the commands below from a local console or over Wi-Fi. On an existing scanner, inspect the current profile first.

   ```bash
   nmcli connection show --active
   sudo nmcli connection add type ethernet ifname eth0 con-name mandeye-livox \
     ipv4.method manual ipv4.addresses 192.168.1.5/24 ipv4.never-default yes
   sudo nmcli connection up mandeye-livox
   ip -4 address show dev eth0
   ```

3. Prepare the recording drive. Use `lsblk -o NAME,TRAN,FSTYPE,UUID,MOUNTPOINTS` to identify the USB partition. Configure a persistent mount at `/media/usb`, or keep the scanner's existing mount and `MANDEYE_REPO`. For example, for an existing **exFAT** partition, create the mount point with `sudo install -d /media/usb`, then use `sudoedit /etc/fstab` to add the following line. Replace the three placeholders with the actual USB UUID, `id -u` and `id -g` of the service account.

   ```fstab
   UUID=<USB-UUID> /media/usb exfat defaults,nofail,uid=<UID>,gid=<GID>,umask=0022 0 0
   ```

   Run `sudo systemctl daemon-reload`, `sudo mount /media/usb` and `findmnt -T /media/usb -o TARGET,SOURCE,FSTYPE`. For ext4 use its ordinary ownership and mode on the mounted filesystem. Check that the source matches the USB partition and the operator can create a file there. When exchanging disks, update a UUID-based mount to point to the replacement.

4. Select the closest wiring example. The package supplies `rpi4.json`, `rpi5.json`, `pro-cm4-bookworm.json` and `cm5-direct.json`. For example:

   ```bash
   sudo cp /usr/share/mandeye/examples/pro-cm4-bookworm.json /etc/mandeye/device.json
   sudoedit /etc/mandeye/device.json
   ```

   The examples name the GPIO chip by its label (`pinctrl-rp1` on Pi 5 and CM5, `pinctrl-bcm2711` on Pi 4 and CM4) because kernel updates renumber `/dev/gpiochipN`. A device path still works. Check the chip label and line offsets on this Pi (`gpiodetect` and `gpioinfo` from the `gpiod` package). Match each LED, buzzer and button role to its wire and button pull. For an unwired role, keep its key and set its value to `null` (for example `"buzzer": null` or `"stationary": null` inside `buttons`). Enable the UARTs used by the chosen carrier in `/boot/firmware/config.txt`. Use `dtoverlay -h <overlay-name>` for that board's pin choices. Disable the serial login console on any UART used by the scanner. Reboot after changing overlays, then check the device paths in `/dev`. In particular the historical Pi 4 example specifies `/dev/S0` for GNSS. Enter the actual UART or set `gnss` to `null` if absent. [Raspberry Pi UART configuration](https://www.raspberrypi.com/documentation/computers/configuration.html#configure-uarts)

   **Two-head wiring example.** CaveTronic's scanner uses the Pro CM4 example and the Linux account `mandeye`. Set `gnss` to `null` and `operation.benchmark_usb` to `true`. Verify stationary/write/continuous LEDs on GPIO **20/16/21**, buzzer **24**, and stationary/continuous buttons **25/8**, both pull-down. Keep both FakePPS pairs, **3 → /dev/ttyAMA2** and **2 → /dev/ttyAMA5**. Check `gpiochip` against this unit.

5. With the drive mounted and the lidars connected, run one activation command from the operator account:

   ```bash
   sudo mandeye-activate
   ```

   For a different recording mount, pass its absolute path with `sudo mandeye-activate --repo /path/to/recordings`. Check the reported mount source, service account and executable. The controller starts without the drive. While the directory is not a writable drive separate from the system disk, it reports `USB_IO_ERROR` with the reason `NO DRIVE` (write LED and buzzer, 1 s on and 1 s off). It resumes by itself when the drive is mounted, also after the drive is pulled while idle.

   Activation starts the controller, enables it at boot and starts the configured PPS services. If it reports a device permission error, use `id` and `ls -l` on the named device to check group access. For devices owned by `gpio` or `dialout`, an administrator can grant the operator access with `sudo usermod -aG <group> "$(id -un)"` from that account. Log in again before the wiring demos. After correcting an error, repeat activation. Continue with [your first scan](#record-and-open-your-first-scan).

## Update a working scanner

For a scanner installed with `mandeye-setup`, use [Update to a newer package](#update-to-a-newer-package) instead.

1. Identify the service actually running the controller. Check its account, executable, local overrides and boot policy. Use its real name throughout.

   ```bash
   unit=mandeye_controller.service
   systemctl show "$unit" -p FragmentPath -p DropInPaths -p User -p ExecStart
   systemctl is-enabled "$unit"
   systemctl cat "$unit"
   ```

   For a custom name, set e.g. `unit=my_scanner.service` **before** the checks above. Register that unit before the first package upgrade:

   ```bash
   sudo install -d /etc/mandeye
   printf '%s\n' "$unit" | sudo tee /etc/mandeye/controller-unit
   ```

2. Finish acquisition before stopping the service. In the web panel choose **Stop Record** for continuous recording, or let a stationary measurement finish. **StopScan starts a stationary measurement.** Wait for the write LED to go out, confirm the final LAZ, IMU and status files and check that the panel shows `IDLE`. The HTTP response to Stop Record arrives before the final write. Stopping systemd during a write can lose buffered samples.

   **First migration from the old CM5 Direct build:** its autostart begins another recording after Stop Record. Plan a maintenance boot **before a field session**, with the controller suppressed from power-on. On a powered-off Pi, edit the boot partition's existing single-line `cmdline.txt` and append `systemd.mask=mandeye_controller.service` (use the actual unit name). Boot with this temporary mask and confirm the controller is inactive. Remove only the added argument before the next normal boot. Read and verify any existing field data before maintenance.

3. Stop the effective controller and stop FakePPS/SlavePPS if they are running so you can restart them with the new configuration. Record which auxiliaries were running. Leave the existing enable/disable/mask policy in place.

   ```bash
   sudo systemctl stop "$unit"
   systemctl is-active "$unit"            # expect inactive
   sudo apt install "./$package"
   /usr/sbin/mandeye-activate --status
   ```

   Compare `dpkg-query -W mandeye-multisensor` with the Debian version from the downloaded file. The package refuses an upgrade while the selected controller is active. Continue only after a safe stop. On a first migration, copy an example as in step 4 above and map **every** pin, pull, UART, PPS pair and operating setting from the scanner's previous header. Later package upgrades retain the local JSON. Inspect existing SlavePPS overrides with `systemctl cat mandeye_slave_pps.service`. [SlavePPS inputs and migration](extras/SlavePPS/README.md)

4. Check the effective `User` and `ExecStart`. Existing local units and drop-ins can point to a home-directory build. To switch such a unit deliberately, use `sudo systemctl edit "$unit"`:

   ```ini
   [Service]
   ExecStart=
   ExecStart=/opt/mandeye/control_program
   ```

   If you maintain your own controller unit, do not set `RequiresMountsFor` for the recording path: the controller waits for the drive itself and signals its absence. Check `/opt/mandeye/control_program --validate-config`, the mount and service account permissions. Start the intended PPS services and controller yourself (`sudo systemctl start "$unit"`), respecting any deliberate mask. For a maintenance boot, first remove the boot argument and reboot under the original policy. A disabled unit can be started for the test without enabling it. Check the running revision below and [record a scan](#record-and-open-your-first-scan).

## Record and open your first scan

1. Open `http://<Pi-address>:8003/` on the scanner network. Allow for the systemd startup delay and lidar discovery. Inspect `http://<Pi-address>:8003/json/status` or run `curl -fsS localhost:8003/json/status | python3 -m json.tool` on the Pi. Compare `hash` with the published source revision (the test merge for a PR build). Check `device_config`, `lidar_sdk`, the Livox serial numbers and data flow. Check synchronization when your scanner uses PPS or PTP.
2. In `IDLE`, choose **Start Record**, confirm `SCANNING`, and collect at least ten seconds. With `operation.autostart_recording` enabled, the controller starts the first recording itself after it becomes ready. Systemd boot enablement controls the service separately.
3. Choose **Stop Record**. Wait for the controller to finish writing, the write LED to go out and `IDLE` to persist. On success, `lastLazStatus.filename` identifies the final chunk from this recording. On `USB_IO_ERROR`, the panel shows the file that failed to save. The same diagnostic is available in `lastSaveError` and the service journal. Check the drive before beginning another scan. Open that **lidarNNNN.laz** from the USB drive in CloudCompare. Check its points, the sample rows below the header in **imuNNNN.csv**, and the matching **statusNNNN.json** in the same **continousScanning_NNNN** directory. A short final chunk is normal. After a successful stop, **Start Record** should work again.
4. Record the package SHA-256, installed version, running hash, unit/account, actual mount source and final filenames for this scanner. Reboot and repeat the scan under the chosen boot policy. Test each fitted LED, buzzer and button. When USB benchmarking is enabled, check both speeds in `fs_benchmark`. On a multi-head scanner such as CaveTronic’s, check each lidar by serial number. With one head connected at power-on, match its label to `lidar.multi.LivoxLidarInfo[].sn`, check that the point and IMU counters increase and `lidar.is_synced` becomes true. Record and open a chunk. Repeat for the other head, then run both together and confirm that both serial numbers appear. Save the two-head status and `lidarNNNN.sn` alongside the LAZ and IMU.

## Local settings and diagnostics

The controller reads two files at startup. The local `/etc/mandeye/device.json` selects wiring, PPS and operation. The USB file `mandeye_config.json` in `MANDEYE_REPO` (default `/media/usb/`) carries acquisition settings. A USB `lidar_sdk` takes precedence over `MANDEYE_LIDAR_SDK`, followed by the default `LIVOX_SDK2`. Preserve any `picamera` section for the optional Picamera2 application. The field package includes Livox SDK2 and the `BUTTER_LIDAR` simulator.

Change the local `operation` settings independently of the wiring. To change PPS wiring on a scanner configured with `mandeye-activate`, finish the scan, verify its files, stop the controller and repeat activation. It restarts its PPS services when their parameters change and disables the ones it previously enabled if their configuration is removed. For PPS services enabled manually or by an older installer, check their boot policy yourself after removing a PPS configuration.

| Setting | Effect |
|---|---|
| `benchmark_usb` | Measure 10 MB and 1 MB writes at startup and report both speeds under `fs_benchmark`. |
| `wait_for_lidar_sync` | Require reported lidar synchronization before the scanner becomes ready. |
| `autostart_recording` | Start one continuous recording when ready. An operator stop returns to `IDLE`. |
| `stop_presses` | Set the continuous button to one press or three presses to end a recording. The web panel uses one Stop Record command. |
| `beep_on_laz` | Sound the buzzer after a successful LAZ write. |
| `restart_on_usb_error` | Exit on the third observation of `USB_IO_ERROR`, allowing the controller's systemd restart policy to take effect. |

### Recording settings: MANDEYE_CONFIG.txt

The recording settings live in one plain text file on the USB drive, `MANDEYE_CONFIG.txt`, next to the recording directories. It is plain text on purpose: anyone can change it in Notepad or even on a phone. When the file is missing, the controller writes it with the default values, with a comment under each setting listing the allowed values. The drive is the only place the settings are kept, so a scanner takes its settings from whichever drive is inserted.

| Setting | Allowed values | Default | Effect |
|---|---|---|---|
| `FILE LENGTH [s]` | 1, 2, 5, 10, 20, 50 | 10 | Time covered by one continuous scanning file (`lidarNNNN.laz`, `imuNNNN.csv`, …). One file holds the points of all lidars, told apart by `laser_id` and `lidarNNNN.sn`. |
| `STOP SCAN TIME [s]` | 10, 20, 30, 50 | 30 | Duration of a stop scan. |
| `DECIMATION` | 1, 2, 4, 6, 8, 10 | 1 | Every n-th point of continuous scanning is saved; 1 keeps every point. Stop scans always keep every point. There is no other thinning. |
| `CAMERA INSTALLED` | 0, 1 | 0 | Whether the scanner has a camera. With 1 and no camera found, the warning `NO CAMERA`. With 0 and a camera found, the value is changed to 1 in the file. The summary on the display shows `NOCAM` for 0. |
| `CAMERA INTERVAL [s]` | 0.2, 0.3, 0.5, 1, 1.5, 2, 5, 10 | 0.5 | Time between photos of continuous scanning. A stop scan gets one photo per camera at its start, in `CAMERA_n` of the stop scan directory. The setting overrides `rateMs` in `camN_config.json`, which the controller sets to match. |
| `LIDAR COUNT` | 1, 2 | 1 | Lidars the scanner should find. When more are found, the value is corrected in the file. |

A line is `NAME [unit]: value`; lines starting with `#` are comments. A decimal comma (`0,5`) is accepted. A missing or not allowed value falls back to its default, with the `SETTINGS ERROR` warning and a line in `LOG.txt`. Settings are read when the drive is mounted and take effect at the next recording. At the start of each continuous recording the file is copied into the recording directory as `MANDEYE_CONFIG_from_lidarNNNN.txt`, NNNN being the first file of that recording.

#### Settings menu on the OLED

When an OLED display answers on I2C (address 0x3C or 0x3D) and the scanner is `IDLE`, line 4 of the display shows the settings summary (e.g. `10s DEC1 CAM0.5 L2`) and line 5 `BOTH BTNS: SETTINGS`. When line 5 is taken by warnings or camera counts, line 4 shows the two in turn, 3 s each. Without a display both buttons do nothing, so nobody can enter a menu they cannot see.

- Hold one button and press the other, then release both: the menu opens.
- **Stop scan** button: next line. **Continuous scanning** button: next value of that line.
- `SAVE & EXIT` with the continuous scanning button: the settings are written to `MANDEYE_CONFIG.txt` and used from the next recording.
- Both buttons again, or 60 s without a press: the menu closes without saving.

While the scanner is `IDLE` a button acts when it is released, so that both buttons can be recognized. While recording a button acts as soon as it is pressed, as before.

#### Fewer lidars than LIDAR COUNT

After power-on the controller waits up to 60 s for the lidars, as they take a while to start.

- **More lidars than `LIDAR COUNT`:** recording uses all of them and the file is corrected. Nothing is reported as wrong.
- **Fewer lidars, with a display:** the display shows `LIDAR COUNT ERROR`, the configured and found counts and `PRESS ANY BUTTON`. A press accepts recording with the lidars found until power off; the file is not changed, because the usual cause is a loose cable that should not go unnoticed the next day. After the press `LIDARS n OF m` stays on the display without the buzzer.
- **Fewer lidars, without a display:** the warning `LIDARS n OF m` (one 1 s beep every 30 s, more when there are other warnings). Recording works with the lidars found. The warning cannot be silenced with a button: connect the missing lidar or change `LIDAR COUNT` in the file.
- **No lidar at all** is handled the same way, so the scanner can be used for development without one. Recording then saves photos only, no LAZ files.

#### Automatic reduction when saving falls behind

Each file is saved while the next one is being recorded. If saving a file takes longer than 90 % of `FILE LENGTH`, or less than 400 MB of RAM is free, the waiting data would grow until the computer fails. The controller then raises `DECIMATION` and `CAMERA INTERVAL` one allowed step for the following files, and shows the warning `BUFFER FULL DEC:n`. After three files in a row saved within 45 % of `FILE LENGTH` it goes back one step, towards the values in the file; the problem may be brief. Each change is written to `LOG.txt` with the file number. The reduction ends with the recording.

### How the scanner tells you about a problem

| | Display | Buzzer and LEDs | LOG.txt |
|---|---|---|---|
| Error: the scanner cannot record | Line 1 `LIDAR INIT ERROR` or `USB DRIVE ERROR`, line 2 the reason; two errors in turn, 3 s each, marked `1/2` and `2/2` | Buzzer and LEDs 1 s on, 1 s off, continuously | `ERROR` line, `CLEARED` when it is over |
| Warning: recording goes on | Line 5 `!` and the warning; several warnings in turn, 3 s each, with the cameras | Every 30 s one 1 s beep per warning, 1 s apart (two warnings: two beeps) | `WARNING` line for each, `CLEARED` when it is over |
| Accepted on the display | Line 5 `!` and the warning | Silent | `LIDARS` line |

An error comes first: while there is one, its continuous signal replaces the warning beeps, and the warnings still show on the display. When there are two errors at once (for example no drive and no lidar), the display shows them in turn, 3 s each, with `1/2` and `2/2` at the end of line 1, and `LOG.txt` names both. The scanner deals with error 1/2 first: after you remove its cause, the other one remains.

A warning cannot be silenced with a button: remove its cause. The display shows the reason of every error and warning. **Without a display**, 1-second beeps every 30 seconds mean warnings, one beep for each: check the lidars (all connected and powered, windows clean, not hot), the space left on the USB drive, the cameras and the temperature of the Raspberry Pi. `LOG.txt` on the drive tells which problem it was.

#### LOG.txt

The controller appends a line to `LOG.txt` on the USB drive for each recording start and stop (with its settings), each error and warning and its end, each automatic reduction and each settings change:

```text
2026-12-06 14:32:05  continousScanning_0007  LAZ 0012  START  continuous scanning, 10s DEC1 CAM0.5 L2
2026-12-06 14:35:41  continousScanning_0007  LAZ 0034  WARNING  LIDAR 1 DIRTY
2026-12-06 14:36:10  continousScanning_0007  LAZ 0037  AUTO  saving falls behind, DEC 1->2, CAM 0.5s->1s
2026-12-06 14:36:55  continousScanning_0007  LAZ 0041  AUTO  keeping up again, DEC 2->1, CAM 1s->0.5s
2026-12-06 14:40:02  continousScanning_0007  LAZ 0058  CLEARED  LIDAR 1 DIRTY
2026-12-06 14:41:00  continousScanning_0007  LAZ 0063  STOP  continuous scanning
```

`LAZ` is the number of the file being recorded when it happened. Rely on it rather than on the time: a Raspberry Pi without network or a clock battery does not know the real time. Lines raised while the drive is missing wait in memory and are written once it is back.

### Errors and warnings

An error stops the scanner. Its LEDs and the buzzer go 1 s on, 1 s off, for as long as it lasts. `/json/status` and the OLED give the reason in `errorReason`. A second error at the same time is in `nextErrorReason` (the OLED shows both in turn).

| State | `errorReason` | Cause |
|---|---|---|
| `LIDAR_ERROR` | `SDK/NETWORK FAIL` | The lidar driver could not start, e.g. the listen IP is not on this computer. |
| `LIDAR_ERROR` | `NO LIDAR DATA` | Lidars were found but sent no point data within 60 s of startup. No lidar at all is not an error, see [Fewer lidars than LIDAR COUNT](#fewer-lidars-than-lidar-count). |
| `LIDAR_ERROR` | `NO TIME SYNC` | `wait_for_lidar_sync` is set and the lidars did not report synchronization within 60 s. |
| `USB_IO_ERROR` | `NO DRIVE` | No recording drive is mounted. Clears when one is. |
| `USB_IO_ERROR` | `READ ONLY` | The drive is mounted but not writable. |
| `USB_IO_ERROR` | `DRIVE FULL` | Less than 100 MB is free, so the next file may not fit. A recording stops there in an orderly way, with its last file whole. Clears when a drive with space is mounted. |
| `USB_IO_ERROR` | `CANNOT WRITE`, `WRITE FAILED` | The session directories could not be created, or a file could not be written. Check the drive and restart. |

A warning does not stop recording. While warnings last, the buzzer sounds every 30 s one 1 s beep per warning, with 1 s between them, except during an error and the startup lidar check. `/json/status` lists them in `warnings`; lidars are numbered as in `lidarNNNN.sn`.

| Warning | Cause |
|---|---|
| `LIDAR n NO DATA` | The lidar sent no point packets for 5 s. |
| `LIDAR n DATA LOW` | For 10 s the lidar's packet rate stayed below 70 % of its usual rate. A lidar sends packets at a fixed rate whatever it sees, so this means lost data: a cable, the switch or an overloaded computer. |
| `LIDAR n DIRTY` | The lidar reports a dirty window (Livox health code 0x0104). Clean it. |
| `LIDAR n HOT` | The lidar reports a high temperature (Livox health codes 0x0102, 0x0103, 0x0111, 0x0112, 0x0114, 0x0115). |
| `LIDAR n FAULT xxxx` | The lidar reports another error or fatal health code. See the [Mid-360 health codes](https://livox-wiki-en.readthedocs.io/en/latest/tutorials/new_product/mid360/hms_code_mid360.html). |
| `LIDARS NOT SYNCED` | For 5 s the clocks of two lidars differed by more than 50 ms. Synchronized lidars differ by about a millisecond; check the PPS or PTP source. |
| `DRIVE LOW` | At the write rate of the current or last recording, less than 15 minutes of recording are left before `DRIVE FULL`. |
| `CAM n STOPPED` | During a recording, `CAMERA_n` received no file for 15 s after it had started saving photos. |
| `BUFFER FULL DEC:n` | Saving fell behind the lidars, so decimation n and a longer camera interval are used for now. See [Automatic reduction](#automatic-reduction-when-saving-falls-behind). |
| `LIDARS n OF m` | n lidars found, `LIDAR COUNT` is m. Silent once accepted on the display. |
| `NO CAMERA` | `CAMERA INSTALLED` is 1, but the camera program has not started a camera for 15 s (checked from 90 s after power-on). Check the camera cable; `systemctl status mandeye_libcamera_cam0` tells more. |
| `SETTINGS ERROR` | `MANDEYE_CONFIG.txt` has a value that is not allowed; its default is used. `LOG.txt` says which. |
| `PI HOT` | The Raspberry Pi CPU is at 80 °C or more; clears below 75 °C. |

All health codes a Livox lidar reports, including those that raise no warning, are listed under `lidar.multi.hms` in `/json/status`.

```bash
systemctl status mandeye_controller.service
journalctl -u mandeye_controller.service -b
/usr/sbin/mandeye-activate --status
source /opt/mandeye/helpers.sh
```

For a custom unit use `systemctl status "$unit"` and `journalctl -u "$unit" -b`. To test wiring, finish the scan and stop the controller and any other process holding the lines. Run `/opt/mandeye/led_demo` and `/opt/mandeye/button_demo` **one at a time** as the service account. Exit each demo before starting another or resuming services.

[PTP, PPS, cameras and optional services](doc/accessories.md) · [Developer build](doc/build.md) · [Bill of materials](doc/BIM.md) · [Wiring](doc/wiring/wiring.md) · [Assembly video](https://youtu.be/BXBbuSJMFEo)
