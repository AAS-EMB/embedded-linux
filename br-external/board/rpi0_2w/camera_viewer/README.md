# Raspberry Pi Zero 2 W — camera_viewer

A standalone Buildroot profile that shows a live OV5647 camera preview on the SPI ILI9488 display. Its display and camera configuration is maintained independently from the drawing tablet profile.

## Project photos

The local gallery provides photo capture, video recording, and downloads over Wi-Fi:

![WiFi Camera web gallery](../../../../docs/images/camera-viewer-web.jpg)

The OV5647 camera and ILI9488 display connected to the Raspberry Pi Zero 2 W:

![Camera-viewer hardware setup](../../../../docs/images/camera-viewer-hardware.jpg)

## Camera interface

Yes. The OV5647 sends image data to the Raspberry Pi through a two-lane MIPI CSI-2 connection. The camera sensor is configured over I²C; it does not use SPI for image frames. The Zero 2 W has a smaller CSI connector than the standard camera ribbon, so use the matching 22-pin-to-15-pin cable/adapter for the module.

This profile selects the OV5647 device-tree overlay explicitly. The Linux camera path uses the BCM2835 Unicam CSI receiver, the OV5647 sensor driver, and the Raspberry Pi VC4 libcamera pipeline.

## Display and camera preview

The panel stays on SPI0 CE0 at 480 × 320 in landscape orientation. The kernel ignores the firmware's HDMI simple framebuffer so the ILI9488 is exposed as `/dev/fb0`. The SPI device is capped at 42 MHz; this exceeds the panel's documented 40 MHz maximum, and the Raspberry Pi controller may select a different actual clock due to its discrete divider.

At boot, `S99camera-viewer` waits for the ILI9488 to appear as `/dev/fb0`, then starts `rpicam-hello` using the OV5647's full 2592 × 1944 sensor mode and scales the ISP preview to the panel's 480 × 320 framebuffer at 8 fps. Sensor resolution and display resolution are separate: the 5 MP sensor mode gives the ISP more source detail, but the panel can show at most 153,600 pixels. Each 24-bit panel frame is about 450 KiB. At 42 MHz, a full frame needs at least 88 ms on SPI (about 11.4 fps before overhead); the actual limit depends on the controller's SPI clock divider and display-update overhead.

## Wi-Fi gallery and local storage

The camera can join an existing 2.4 GHz Wi-Fi network and serve a private local gallery on port 8080. The gallery can capture full-resolution JPEG photos, start/stop 1080p H.264 recording, preview photos, download originals, and delete files. Browser access uses HTTP Basic authentication; the username is `camera`, and the first-boot password is generated locally rather than embedded in the image. The gallery server and Wi-Fi provisioning utility are C++23 applications.

After boot, configure Wi-Fi from the UART shell:

```sh
camera-wifi configure
camera-wifi status
camera-web-password
```

The first command prompts for the network name and password without echoing the password, then connects automatically on later boots. `camera-wifi status` prints the `wlan0` address. Open `http://<address>:8080` on a device on the same network and sign in with the credentials shown by `camera-web-password`.

Original media and Wi-Fi credentials are stored in `/data` on the SD card's root filesystem. The current Buildroot root filesystem partition is 512 MiB, so this first version is intended for a modest gallery and short recordings; the interface refuses new captures when less than 48 MiB remains and lets you download/delete files. Reflashing the full SD image erases this data. A later wildlife-camera version should give media its own expandable partition or use a removable storage device.

Video is saved as an H.264 elementary stream (`.h264`) at 1920 × 1080, up to 30 fps. Before enabling the encoder output, the camera pipeline runs for five seconds so startup frames and automatic exposure/white balance can settle. The stream is downloadable as an original; browser playback support varies. The SPI panel remains at its last preview frame while recording, because starting a second camera preview would compete for the sensor and add SPI bandwidth pressure.

## Build and flash

Run from the repository root:

```sh
bash scripts/build.sh rpi0_2w camera_viewer
bash scripts/flash.sh /dev/sdX rpi0_2w camera_viewer
```

Use the whole SD-card device, not a partition. The image is written to:

```text
br-external/output/rpi0_2w/camera_viewer/images/sdcard.img
```

The image includes Buildroot's `libcamera` and `libcamera-apps`, with the Raspberry Pi VC4 pipeline and DRM preview enabled.

## Runtime controls

The camera viewer starts automatically at boot. Its startup output is written to `/var/log/camera-viewer.log`. Control it over the UART console (115200 8N1):

```sh
/etc/init.d/S99camera-viewer start
/etc/init.d/S99camera-viewer stop
/etc/init.d/S99camera-viewer restart
```

Only one process can own the camera pipeline at a time. Stop the automatic preview before starting a separate `rpicam-hello`, `rpicam-still`, or `rpicam-vid` command; restart the service afterwards to restore the preview. The web controls handle this stop/start sequence automatically.

Video recording uses the Raspberry Pi V4L2 H.264 encoder (`bcm2835-codec`, normally exposed as `/dev/video11`). The module is loaded when a recording is requested. To diagnose a failed recording from the console, run:

```sh
modprobe bcm2835_codec
ls -l /dev/video11
cat /sys/class/video4linux/video11/name
tail -50 /var/log/camera-capture.log
```

After stopping the automatic viewer, run `camera-viewer` for a one-off preview. To check whether the camera is detected, run:

```sh
rpicam-hello --list-cameras
```

If the camera is not detected, power off before reseating the ribbon cable and verify that its contacts face the correct direction at both connectors.

## C++23 applications

`../../../projects/camera-viewer/src/camera-web.cpp` is the HTTP gallery and camera-control server. It serves the page and JSON API, checks HTTP Basic credentials, lists/downloads/deletes media, reports Wi-Fi and storage status, and manages photo/video processes. `cpp-httplib` handles HTTP connections; the application code handles routes and camera-specific behavior. A mutex serializes camera operations so a photo, recording start/stop, or preview restart cannot overlap another camera operation.

File downloads use a C++23 `std::generator` coroutine to yield 64 KiB chunks to the HTTP response sink. This keeps transfer memory bounded while preserving the server's synchronous I/O model.

Video startup opens `rpicam-vid` in a paused state, waits five seconds for sensor startup and automatic controls to settle, then sends `SIGUSR1` to begin writing frames. The camera stays open throughout that delay, which prevents a second initialization from reintroducing the startup frames into the saved file.

`../../../projects/camera-viewer/src/camera-wifi.cpp` implements the `camera-wifi configure|status|restart` console command. It hides password input with terminal settings, derives the WPA2 key with PBKDF2-HMAC-SHA1, and writes the SSID and key as hexadecimal values to `/data/wpa_supplicant.conf`. The crypto functions implement SHA-1, HMAC-SHA1, and the 4096-iteration PBKDF2 derivation without relying on Python's optional crypto modules.

Both applications use C++23 formatting and output (`std::format`, `std::print`, `std::println`), standard ranges for sequence processing, and `std::array`/`std::span` for fixed-size data. Raw pointers remain at POSIX API boundaries such as `posix_spawn`.

The Buildroot package in `br-external/package/camera-viewer/` cross-compiles both programs as C++23 binaries and installs them into `/usr/bin`. `cpp-httplib` supplies the small header-only HTTP server. The remaining shell scripts handle boot service control and the framebuffer preview. Buildroot still includes Python for libcamera's build/runtime dependencies; the camera viewer itself no longer runs Python scripts.

## Profile files

- `boot/config.txt` enables SPI/KMS, loads `ili9488`, and selects the `ov5647` camera overlay.
- `dts/ili9488.dtso` describes the SPI panel and GPIOs.
- `rootfs-overlay/lib/firmware/ili9488.txt` initializes the ILI9488 through `panel-mipi-dbi-spi`.
- `rootfs-overlay/usr/bin/camera-viewer` sets the capture options and enables the framebuffer preview backend.
- `../../../projects/camera-viewer/src/camera-web.cpp` implements the authenticated gallery and photo/video controls.
- `../../../projects/camera-viewer/src/camera-wifi.cpp` implements Wi-Fi provisioning and WPA2 key derivation.
- `package/camera-viewer/` cross-compiles the C++23 programs for the target.
- `rootfs-overlay/etc/init.d/S40camera-wifi` connects to the configured network during boot.
- `rootfs-overlay/etc/init.d/S98camera-web` starts the gallery service.
- `rootfs-overlay/etc/init.d/S99camera-viewer` starts the preview at boot.
- `patches/libcamera-apps/` adds the SPI framebuffer preview path to Buildroot's `rpicam-apps` package.
- `linux.fragment` enables the ILI9488, Unicam, OV5647, VC4 ISP, and CMA support.
- `../../../configs/rpi0_2w_camera_viewer_defconfig` selects the kernel and Buildroot packages.

For the touch-enabled drawing tablet, use the separate [fb_painter profile](../fb_painter/README.md).
