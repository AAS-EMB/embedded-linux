# Embedded Linux on Raspberry Pi Zero 2 W

A set of Buildroot profiles for Raspberry Pi Zero 2 W. Each profile produces a separate image: a base console system, an ILI9488 drawing tablet, or a live camera viewer for the SPI display.

## Profiles

| Profile | Purpose | Documentation |
| --- | --- | --- |
| `base` | Minimal Buildroot image with a UART console | [Base profile](br-external/board/rpi0_2w/base/README.md) |
| `fb_painter` | ILI9488 + ADS7846 drawing tablet | [fb_painter profile](br-external/board/rpi0_2w/fb_painter/README.md) |
| `camera_viewer` | OV5647 CSI camera preview on ILI9488 | [Camera viewer profile](br-external/board/rpi0_2w/camera_viewer/README.md) |

## Quick start

Build a profile image from the repository root:

```sh
bash scripts/build.sh rpi0_2w base
bash scripts/build.sh rpi0_2w fb_painter
bash scripts/build.sh rpi0_2w camera_viewer
```

Images are written to `br-external/output/rpi0_2w/<profile>/images/sdcard.img`. See the profile documentation for instructions on writing the image to an SD card and starting the system.

## Repository layout

- `br-external/board/rpi0_2w/` — board and profile configuration.
- `br-external/configs/` — Buildroot configurations.
- `br-external/package/` — additional Buildroot packages.
- `br-external/projects/` — local projects included in the images.
- `scripts/` — build, flash, and firmware utilities.
- `yocto/` — notes on a possible port; the current profiles use Buildroot.
