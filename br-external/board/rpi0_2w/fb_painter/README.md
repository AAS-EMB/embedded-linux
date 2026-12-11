# Raspberry Pi Zero 2 W — fb_painter

A drawing tablet built with a Raspberry Pi Zero 2 W, a 3.5-inch SPI ILI9488 display, an ADS7846 resistive touchscreen, and a drawing application that writes directly to the Linux framebuffer.

## Features

- Native C++23 painter and calibration utility; the image does not need the Python runtime or NumPy.
- 480 × 320 landscape display with orientation configured through ILI9488 commands.
- Stylus drawing, an eight-color palette, and three brush sizes.
- Undo, redo, and clear canvas controls.
- Nine-point nonlinear touchscreen calibration with a fit-quality report, saved to `/etc/fb-painter/touch.json`.
- Contact-edge filtering and adaptive coordinate smoothing to reduce stray stroke marks.
- Automatic application startup after calibration.

## Display and touch wiring

The display and touchscreen share SPI0 and use separate chip-select lines:

| Signal | Raspberry Pi pin | Purpose |
| --- | --- | --- |
| SPI0 SCLK / MOSI | GPIO11 / GPIO10 | Shared SPI lines |
| Display CS | GPIO8 (CE0) | ILI9488, up to 32 MHz |
| Touch CS | GPIO7 (CE1) | ADS7846, 2 MHz |
| D/C / RESET | GPIO24 / GPIO25 | Display control |
| Touch IRQ | GPIO17 | Touch interrupt |
| Backlight | GPIO18 | Backlight control |
| Power | 3.3 V and GND | Follow the module's pin labels |

Check the pin labels on your specific module before wiring it. SPI, GPIO, panel dimensions, and ADS7846 settings are defined in [ili9488.dtso](dts/ili9488.dtso).

## Build and flash the SD card

Run these commands from the repository root:

```sh
bash scripts/build.sh rpi0_2w fb_painter
bash scripts/flash.sh /dev/sdX rpi0_2w fb_painter
```

Pass the whole SD card device, not an individual partition. The resulting image is:

```text
br-external/output/rpi0_2w/fb_painter/images/sdcard.img
```

In WSL, get the Windows path to the image with:

```sh
wslpath -w br-external/output/rpi0_2w/fb_painter/images/sdcard.img
```

## First boot and calibration

Open the device console over UART (115200 8N1) or log in, then run:

```sh
fb-painter-calibrate
```

Touch each red target in the 3 × 3 grid, hold the stylus steady, then release it. After all nine points are captured, the calibration fit is checked and saved. The painter service starts after calibration completes.

Control the application service with:

```sh
/etc/init.d/S99fb-painter start
/etc/init.d/S99fb-painter stop
/etc/init.d/S99fb-painter restart
```

The service skips startup until `/etc/fb-painter/touch.json` exists. The painter scans `/dev/fb0` through `/dev/fb3` for the 480 × 320 panel and reads touch events from `/dev/input/event0`.

## Hardware result

![fb_painter running on a Raspberry Pi Zero 2 W with an ILI9488 touchscreen](../../../../docs/images/fb-painter-result.jpg)

The prototype has been brought up on a Raspberry Pi Zero 2 W with the ILI9488/ADS7846 module connected over SPI0. The display runs in landscape orientation, touch calibration completes, and stylus drawing works with the color palette, brush sizes, undo, redo, and clear controls. The current setup is a breadboard prototype.

## Profile components

- `boot/config.txt` enables SPI, DRM/KMS, and the display overlay.
- `dts/ili9488.dtso` describes the ILI9488, ADS7846, GPIO assignments, and 480 × 320 timing.
- `linux.fragment` enables SPI, DRM/framebuffer support, and backlight support.
- `rootfs-overlay/lib/firmware/ili9488.txt` contains the panel initialization sequence. `scripts/mipi-dbi-cmd.py` converts it to binary firmware during the build.
- `rootfs-overlay/etc/init.d/S99fb-painter` manages application startup.
- `../../../projects/fb-painter/` contains the drawing application and calibration utility.
- `../../../configs/rpi0_2w_fb_painter_defconfig` selects Buildroot packages and kernel settings.

The display uses the standard Linux `panel-mipi-dbi-spi` driver; the project does not add a custom panel driver.
