# Yocto builds

This repository builds Yocto Project Wrynose 6.0.5 with native BitBake setup; kas is not used. The first Yocto target is `br-external/board/rpi0_2w/base`, which builds `core-image-base` for Raspberry Pi Zero 2 W. Buildroot profile behavior and files remain managed by Buildroot.

## Host requirements

Use a supported Linux build host. The [Yocto 6.0.5 system requirements](https://docs.yoctoproject.org/6.0.5/ref-manual/system-requirements.html) list 32 GiB RAM and 140 GiB free disk space for general builds. The script defaults to two BitBake tasks and two compiler jobs to reduce peak memory use; lower parallelism can make a build much slower, and a host with less memory may still run out of memory.

On Ubuntu or Debian, install the documented build-host packages:

```sh
sudo apt-get update
sudo apt-get install build-essential chrpath cpio debianutils diffstat file gawk gcc git iputils-ping libacl1 libcrypt-dev locales python3 python3-git python3-jinja2 python3-pexpect python3-pip python3-subunit socat texinfo unzip wget xz-utils zstd
```

Ensure the `en_US.UTF-8` locale is enabled. The build script checks for its essential host commands and reports any missing commands. It does not install Python packages or require kas.

## GitHub Actions

`.github/workflows/yocto.yml` runs on pushes and can also be started manually. It requires an online self-hosted Linux x86_64 runner with the `yocto` label, the host packages listed above, and at least 140 GiB of free disk space. This avoids trying to fit the full Yocto build into a standard GitHub-hosted runner. The runner's workspace retains `yocto/downloads/` and `yocto/sstate-cache/` between builds. Successful runs upload the compressed WIC image as the `rpi0-2w-yocto-base` artifact for 14 days.

## Build Raspberry Pi Zero 2 W base

From the repository root:

```sh
bash scripts/build-yocto.sh rpi0_2w base
```

On the first run, the script fetches pinned BitBake, OpenEmbedded-Core, meta-yocto, and meta-raspberrypi revisions into `yocto/layers/`, initializes the build directory with `oe-init-build-env`, writes BitBake configuration, and builds `core-image-base`. It stops rather than replacing a layer checkout with local modifications.

The profile-specific Yocto settings are in `yocto/config/rpi0_2w/base/local.conf`. Layer pins are in `yocto/versions.env`. The small project layer lives in `yocto/meta-embedded-linux/` and is a home for future Yocto recipes and image changes. `br-external/` remains dedicated to Buildroot.

Build outputs go to `yocto/output/rpi0_2w/base/`. The compressed SD-card image is expected at:

```text
yocto/output/rpi0_2w/base/tmp/deploy/images/raspberrypi0-2w-64/core-image-base-raspberrypi0-2w-64.rootfs-<timestamp>.wic.bz2
```

Downloads and shared-state cache are kept separately in `yocto/downloads/` and `yocto/sstate-cache/`. Override build paths and parallelism with environment variables, for example:

```sh
YOCTO_BB_NUMBER_THREADS=1 YOCTO_PARALLEL_MAKE=1 bash scripts/build-yocto.sh rpi0_2w base
```

`YOCTO_BUILD_DIR`, `YOCTO_DL_DIR`, and `YOCTO_SSTATE_DIR` can also override the output, downloads, and cache directories. To reuse an existing Yocto sstate directory as a read-only mirror, set `YOCTO_SSTATE_MIRROR_DIR`; for example, use `/home/antoh/yocto-wrynose/build-rpi02w/sstate-cache` if that reference checkout is available. Per-host BitBake overrides can be placed in `yocto/output/rpi0_2w/base/conf/site.conf`; the script includes that file after its generated and profile configuration.

## Direct BitBake commands

The build script accepts extra arguments and passes them to BitBake:

```sh
bash scripts/build-yocto.sh rpi0_2w base -c menuconfig virtual/kernel
```

To run other BitBake commands, initialize the same environment manually:

```sh
source yocto/layers/openembedded-core/oe-init-build-env yocto/output/rpi0_2w/base
bitbake-layers show-layers
bitbake -s
bitbake -c devshell <recipe>
bitbake -c cleansstate <recipe>
```

Use `cleansstate` for a specific recipe only when its work or shared-state output is known to be invalid; it removes that recipe's cached build output and may force it to rebuild.

## Adding boards and projects

Keep Buildroot files under `br-external/board/<board>/<profile>/`. Add Yocto profile settings under `yocto/config/<board>/<profile>/local.conf`; the generic build script derives the configuration and output paths from the board and profile arguments. Add board support layers to the layer setup and `bblayers.conf` generation when a board requires them.

Keep `br-external/projects/` in place while the first Yocto profile is established. A later migration can move shared project sources to a repository-root `projects/` directory, then update Buildroot package paths and Yocto recipes together so both build systems consume the same source tree.

## Layer revisions

`yocto/versions.env` pins BitBake, OpenEmbedded-Core, and meta-yocto to their `yocto-6.0.5` release tags and meta-raspberrypi to the Wrynose revision used by the reference build in `/home/antoh/yocto-wrynose`. The script verifies each fetched revision against its recorded commit before using it.
