# Raspberry Pi Zero 2 W — base

A minimal Buildroot profile for a bootable Raspberry Pi Zero 2 W SD card. It is intended for validating the base system and UART console without a graphical interface or attached display.

## Build and flash

Run these commands from the repository root:

```sh
bash scripts/build.sh rpi0_2w base
bash scripts/flash.sh /dev/sdX rpi0_2w base
```

Replace `/dev/sdX` with the whole SD card device, for example `/dev/sdb`, not a partition such as `/dev/sdb1`. The flash script erases all data on the selected device.

The resulting image is:

```text
br-external/output/rpi0_2w/base/images/sdcard.img
```

## Boot and console

The image contains a FAT `boot` partition and an ext4 `rootfs` partition. The serial console uses UART0 at **115200 baud, 8N1**: TX is GPIO14 (pin 8), RX is GPIO15 (pin 10), and GND is pin 6.

The profile sets the hostname to `rpi-embedded` and keeps one system console instead of additional virtual TTYs.

## Profile files

- `boot/config.txt` — Raspberry Pi bootloader settings.
- `boot/cmdline.txt` — root partition and kernel consoles.
- `genimage.cfg` — SD image partition layout.
- `post-build.sh` — common root filesystem settings and boot-file preparation.
- `post-image.sh` — packages the boot files and root filesystem into `sdcard.img`.
- `../../../configs/rpi0_2w_base_defconfig` — Buildroot configuration for this profile.

For an image with a display and drawing application, see the [fb_painter profile](../fb_painter/README.md).
