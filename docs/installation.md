---
title: Installation
nav_order: 2
---

# Installation

## Supported Devices

- Xteink X4 Pro
- Xteink X4 Classic (untested: it builds, but we have not run it on this device)
- Seeed Studio Sticky (untested: it builds, but we have not run it on this device)

The ESP32-C3 Xteink X3 and X4 are not supported. For those, use [CrossInk](https://github.com/uxjulia/CrossInk).

Don't have a device yet? Get one directly from [Xteink](https://go.sjv.io/X4RGBb) or [Seeed Studio](https://www.seeedstudio.com/reTerminal-Sticky-p-6861.html?sensecap_affiliate=1Nxo3Gw&referring_service=link).

Note: Your purchases using the above affiliate links support the development of CrossInk, which CrossDink is built on.

## Download

Get the `firmware-*.bin` file for your device from the [releases page](https://github.com/prokrypt/CrossDink/releases):
`firmware-x4-pro`, `firmware-x4-classic` or `firmware-sticky`.

## SD Card Firmware Update

#### For readers that already run CrossInk or CrossDink. Works on USB locked devices.

1. Put the downloaded `firmware-*.bin` file anywhere on your SD card.
2. Go to `Settings > System > SD Card Firmware Update`, pick the file and update.

## Update over Wi-Fi

On a reader that runs CrossDink, `Settings > System > Check for Updates` downloads and installs the latest release.

## USB Locked Devices

If your device has USB data transfer disabled, install CrossInk first with [Inky](https://inky.crossink.dev/#flash-tools)
(check the box for "I have a locked device"), then install CrossDink with SD Card Firmware Update. Inky installs
CrossInk, not CrossDink.

## USB Drive

On X4 Pro and X4 Classic, choose `Home > File Transfer > USB Drive` to expose the SD card to
your computer. Eject the drive from the computer before disconnecting it; the
reader restarts to Home when the drive is safely ejected or the cable is
removed.

## Command Line

These instructions are for macOS and Linux. On Windows, use `COM` port names, or the SD card steps above.

Install `esptool`:

```sh
pip3 install esptool
```

Download the firmware file, then connect your device with USB-C.

Find the device port:

```sh
# Linux
dmesg | grep tty

# macOS
ls /dev/cu.*
```

Flash the firmware:

```sh
# Linux
esptool.py --chip esp32s3 --port /dev/ttyACM0 --baud 921600 write_flash 0x10000 /path/to/firmware.bin

# macOS
esptool.py --chip esp32s3 --port /dev/cu.usbmodem2101 --baud 921600 write_flash 0x10000 /path/to/firmware.bin
```

Replace the port and firmware path with your actual values.
