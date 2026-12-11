# Raspberry Pi Zero 2 W — fb_painter

A drawing tablet built with a Raspberry Pi Zero 2 W, a 3.5-inch SPI ILI9488 display, and an ADS7846 resistive touchscreen. The painter and calibration utility are native C++23 applications that draw directly to the Linux framebuffer.

## Project photo

![fb_painter running on a Raspberry Pi Zero 2 W with an ILI9488 touchscreen](../../../../docs/images/fb-painter-result.jpg)

The prototype has been brought up on a Raspberry Pi Zero 2 W with the ILI9488/ADS7846 module connected over SPI0. The display runs in landscape orientation, touch calibration completes, and stylus drawing works with the color palette, brush sizes, undo, redo, and clear controls. The current setup is a breadboard prototype.

## Display and touch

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

The panel is 480 × 320 in landscape orientation. Check the pin labels on your specific module before wiring it. SPI, GPIO, panel dimensions, and ADS7846 settings are defined in [ili9488.dtso](dts/ili9488.dtso). The standard Linux `panel-mipi-dbi-spi` driver handles the display; this profile does not add a custom panel driver.

## Build and flash

Run from the repository root:

```sh
bash scripts/build.sh rpi0_2w fb_painter
bash scripts/flash.sh /dev/sdX rpi0_2w fb_painter
```

Use the whole SD-card device, not a partition. The image is written to:

```text
br-external/output/rpi0_2w/fb_painter/images/sdcard.img
```

In WSL, get the Windows path to the image with:

```sh
wslpath -w br-external/output/rpi0_2w/fb_painter/images/sdcard.img
```

## First boot and calibration

Open the device console over UART (115200 8N1), then run:

```sh
fb-painter-calibrate
```

Touch the red center of each target in the 3 × 3 grid, hold the stylus steady, then release it. After all nine points are captured, the utility checks the nonlinear fit and reports its accuracy. A successful calibration is saved to `/etc/fb-painter/touch.json`, and the painter service starts automatically.

The painter starts at boot after a calibration file exists. Control it over the UART console:

```sh
/etc/init.d/S99fb-painter start
/etc/init.d/S99fb-painter stop
/etc/init.d/S99fb-painter restart
```

Calibration reads touch events from `/dev/input/event0`. The painter looks for the 480 × 320 panel among `/dev/fb0` through `/dev/fb3`.

## Painter controls

Draw on the white canvas with the stylus. The toolbar provides eight ink colors, three brush sizes, undo, redo, and clear. Touch input is calibrated to the panel, filtered at contact edges, and smoothed while drawing to reduce stray marks.

## C++23 applications

`src/fb-painter.cpp` implements the painter, canvas, toolbar, and touch event loop. `std::generator` exposes touch reports as a coroutine stream, so the drawing loop can process each calibrated point as it arrives. Standard ranges and views handle pixel iteration, coordinate filtering, and palette/brush selection; `std::format`, `std::print`, and `std::println` provide messages and diagnostics.

`src/calibrate.cpp` displays and captures the nine calibration targets. The shared `src/calibrate.hpp` code fits and validates the nonlinear touch mapping, then stores it in `/etc/fb-painter/touch.json`. `src/framebuffer.hpp` provides the framebuffer access used by both applications.

The Buildroot package in `br-external/package/fb-painter/` cross-compiles both programs as C++23 binaries and installs them into `/usr/bin`. The painter itself does not depend on Python or NumPy. The panel initialization text is converted to binary firmware during the build.

## Profile files

- `boot/config.txt` enables SPI, DRM/KMS, and the display overlay.
- `dts/ili9488.dtso` describes the ILI9488, ADS7846, GPIO assignments, and 480 × 320 timing.
- `linux.fragment` enables SPI, DRM/framebuffer support, and backlight support.
- `rootfs-overlay/lib/firmware/ili9488.txt` contains the panel initialization sequence; `scripts/mipi-dbi-cmd.py` converts it to binary firmware during the build.
- `rootfs-overlay/etc/init.d/S99fb-painter` manages painter startup and skips startup until calibration exists.
- `../../../projects/fb-painter/` contains the painter and calibration sources.
- `package/fb-painter/` cross-compiles and installs the C++23 applications.
- `../../../configs/rpi0_2w_fb_painter_defconfig` selects Buildroot packages and kernel settings.

For the camera preview and Wi-Fi gallery, see the separate [camera_viewer profile](../camera_viewer/README.md).
