# Mandeye Pro CM4 carrier

Start with the packaged `pro-cm4-bookworm.json` example. The example uses GPIO 3 and 2 for the two FakePPS pulse outputs, `/dev/ttyAMA2` and `/dev/ttyAMA5` for their NMEA streams, and `/dev/ttyAMA3` for a built-in GNSS. Check the carrier wiring and device nodes on the running kernel. A scanner assembled without the built-in receiver uses `"gnss": null`. [Installation and CaveTronic wiring](../../README.md#manual-installation-other-boards-and-custom-wiring)

The CM4 can expose additional UARTs through the `uart2`, `uart3`, `uart4` and `uart5` overlays. Use `dtoverlay -h` for the chosen overlay, enable the ones required by the carrier in `/boot/firmware/config.txt`, and reboot before checking the ports. Use the packaged FakePPS service for the output pairs. [PPS and other services](../../doc/accessories.md)

For a fitted u-blox receiver, the repository contains settings for firmware 24.02, EXTCore 1.00 8d3640. [Receiver configuration](mandeye_pro.ucf) · [u-center](https://www.u-blox.com/en/u-center-2)
