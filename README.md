# Embedded Linux portfolio

Buildroot and Yocto Linux images for embedded boards. Raspberry Pi Zero 2 W is the first target; the repository layout is intended to accommodate additional boards such as BeagleBone.

Buildroot profiles currently provide a base console system, an ILI9488 drawing tablet, and a camera viewer for the SPI display. The first Yocto profile is a base console image.

## Profiles

| Profile | Purpose | Documentation |
| --- | --- | --- |
| `rpi0_2w/base` | Console base image | [Buildroot profile](br-external/board/rpi0_2w/base/README.md), [Yocto instructions](yocto/README.md) |
| `rpi0_2w/fb_painter` | ILI9488 + ADS7846 drawing tablet | [fb_painter profile](br-external/board/rpi0_2w/fb_painter/README.md) |
| `rpi0_2w/camera_viewer` | OV5647 CSI camera preview on the SPI display | [Camera viewer profile](br-external/board/rpi0_2w/camera_viewer/README.md) |

## Quick start

Build a Buildroot profile image from the repository root:

```sh
bash scripts/build.sh rpi0_2w base
bash scripts/build.sh rpi0_2w fb_painter
bash scripts/build.sh rpi0_2w camera_viewer
```

Images are written to `br-external/output/rpi0_2w/<profile>/images/sdcard.img`. See the profile documentation for instructions on writing the image to an SD card and starting the system.

Build the Yocto Wrynose 6.0.5 base image without kas:

```sh
bash scripts/build-yocto.sh rpi0_2w base
```

Buildroot images are written to `br-external/output/rpi0_2w/<profile>/images/sdcard.img`. The Yocto image and setup instructions are documented in [yocto/README.md](yocto/README.md).

## Repository layout

- `br-external/board/<board>/<profile>/` — Buildroot-only board and profile configuration.
- `br-external/configs/` — Buildroot configurations.
- `br-external/package/` — additional Buildroot packages.
- `br-external/projects/` — local Buildroot project sources (a later shared-source migration is documented in `yocto/README.md`).
- `scripts/` — build, flash, and firmware utilities.
- `yocto/` — Yocto configs, pinned layers, and build outputs; fetched layers and outputs are ignored by Git.
