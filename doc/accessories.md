# Scanner accessories

**FakePPS** sends a pulse on each configured GPIO and an NMEA time sentence on the paired UART. Fresh activation starts the service for a nonempty `fake_pps` list. Inspect `journalctl -u mandeye_fake_pps.service -b` and check each connected head's sync. **SlavePPS** consumes an external NMEA stream and a PPS device and adjusts the Pi clock. Configure its input explicitly before enabling it. [SlavePPS guide](../extras/SlavePPS/README.md)

**Ethernet PTP** uses `linuxptp` and a hardware timestamping Ethernet interface. The package includes a UDP grandmaster configuration and units for `eth0` and `/dev/ptp0`. Verify the interface supports hardware timestamping with `ethtool -T eth0` before using them. Start both with `sudo systemctl enable --now mandeye_ptp4l-gm-eth0.service mandeye_phc2sys-gm-eth0.service`. [Packaged PTP configuration](../packing/config/gm-udp.conf)

**Cameras.** Enable the overlay for the installed camera, verify it with `rpicam-still --list-cameras`, then enable the matching service, for example `sudo systemctl enable --now mandeye_libcamera_cam0.service`. Camera 0 serves port 8004 and camera 1 serves port 8005. [Libcamera setup](../extras/libcamera/readme.md) · [Optional Picamera2 program and USB settings](../extras/picamera2/README.md)

**Other add-ons.** For an attached receiver, display or experimental IMU, select the matching unit, check its device permissions, and use `sudo systemctl enable --now <unit>`. The units are `mandeye_extra_gnss.service`, `mandeye_oled_status.service` and `mandeye_murata_uart_driver.service`. [OLED guide](../extras/oled_status/README.md) · [Extra GNSS](../extras/rtkNmea) · [Murata UART IMU](../extras/MurataUartImu)
