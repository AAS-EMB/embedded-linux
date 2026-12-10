#!/usr/bin/env bash
# Using:
#   bash scripts/build.sh <board> <project> [make-target]
#
# Examples:
#   bash scripts/build.sh rpi0_2w base
#   bash scripts/build.sh rpi0_2w fb_painter
#   bash scripts/build.sh rpi0_2w fb_painter menuconfig
#   bash scripts/build.sh rpi0_2w fb_painter linux-menuconfig
#   bash scripts/build.sh rpi0_2w fb_painter python-fb-painter-rebuild
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT_DIR="${SCRIPT_DIR}/.."

source "${SCRIPT_DIR}/versions.env"

BOARD="${1:-}"
PROJECT="${2:-}"
MAKE_TARGET="${3:-}"

if [ -z "${BOARD}" ] || [ -z "${PROJECT}" ]; then
    echo "Usage: $0 <board> <project> [make-target]"
    echo ""
    echo "  Boards:   rpi0_2w"
    echo "  Projects: base, fb_painter, camera_viewer"
    echo ""
    echo "  Examples:"
    echo "    $0 rpi0_2w base"
    echo "    $0 rpi0_2w fb_painter"
    echo "    $0 rpi0_2w camera_viewer"
    echo "    $0 rpi0_2w fb_painter menuconfig"
    echo "    $0 rpi0_2w fb_painter python-fb-painter-rebuild"
    exit 1
fi

DEFCONFIG="${BOARD}_${PROJECT}_defconfig"
BR_DIR="${ROOT_DIR}/buildroot-${BR_VERSION}"
EXT_DIR="${ROOT_DIR}/br-external"
PROFILE_DIR="${EXT_DIR}/board/${BOARD}/${PROJECT}"
OUT_DIR="${EXT_DIR}/output/${BOARD}/${PROJECT}"
DL_DIR="${ROOT_DIR}/dl"

bash "${SCRIPT_DIR}/fetch-buildroot.sh"

#
# Configure Buildroot
#
echo "[build] Applying: ${DEFCONFIG}"
make -C "${BR_DIR}" \
    BR2_EXTERNAL="${EXT_DIR}" \
    BR2_DL_DIR="${DL_DIR}" \
    O="${OUT_DIR}" \
    "${DEFCONFIG}"

#
# Generate firmware blobs (ili9488.bin etc.)
#
if [ -f "${PROFILE_DIR}/rootfs-overlay/lib/firmware/ili9488.txt" ]; then
    echo "[build] Generating firmware blobs"
    python3 "${SCRIPT_DIR}/mipi-dbi-cmd.py" \
        "${PROFILE_DIR}/rootfs-overlay/lib/firmware/ili9488.bin" \
        "${PROFILE_DIR}/rootfs-overlay/lib/firmware/ili9488.txt"
        
fi

#
# Ensure Linux source tree exists
#
echo "[build] Preparing Linux source tree"

make -C "${BR_DIR}" \
    BR2_EXTERNAL="${EXT_DIR}" \
    BR2_DL_DIR="${DL_DIR}" \
    O="${OUT_DIR}" \
    linux-patch

#
# Locate Linux build dir
#
LINUX_BUILD_DIR=""
for candidate in "${OUT_DIR}/build"/linux-*; do
    [ -d "${candidate}" ] || continue
    # linux-patch extracts and patches the source, but linux-configure has not
    # run yet, so a .config file is not expected at this point.
    if [ -f "${candidate}/Makefile" ] && [ -d "${candidate}/arch" ]; then
        LINUX_BUILD_DIR="${candidate}"
        break
    fi
done

if [ -z "${LINUX_BUILD_DIR}" ]; then
    echo "[build] ERROR: Linux build directory not found"
    exit 1
fi

echo "[build] Linux build dir:"
echo "  ${LINUX_BUILD_DIR}"

# Build profile overlays from their source before the post-image hook runs.
# Buildroot's linux-dtbs target may not notice edits to board-local .dtso files.
if compgen -G "${PROFILE_DIR}/dts/*.dtso" > /dev/null; then
    DTC="${OUT_DIR}/host/bin/dtc"
    if [ ! -x "${DTC}" ]; then
        echo "[build] Building host dtc"
        make -C "${BR_DIR}" \
            BR2_EXTERNAL="${EXT_DIR}" \
            BR2_DL_DIR="${DL_DIR}" \
            O="${OUT_DIR}" \
            host-dtc
    fi
    mkdir -p "${OUT_DIR}/images"
    for overlay in "${PROFILE_DIR}/dts/"*.dtso; do
        overlay_name="$(basename "${overlay%.dtso}")"
        preprocessed="${OUT_DIR}/build/${overlay_name}.pre.dts"
        cpp -nostdinc -I "${LINUX_BUILD_DIR}/include" -undef -x assembler-with-cpp \
            "${overlay}" > "${preprocessed}"
        "${DTC}" -@ -I dts -O dtb \
            -o "${OUT_DIR}/images/${overlay_name}.dtbo" "${preprocessed}"
    done
fi

#
# Install firmware into kernel firmware dir
#
if compgen -G "${PROFILE_DIR}/rootfs-overlay/lib/firmware/*.bin" > /dev/null; then
    echo "[build] Installing firmware blobs into kernel tree"

    mkdir -p "${LINUX_BUILD_DIR}/firmware"

    firmware_changed=0
    for firmware in "${PROFILE_DIR}/rootfs-overlay/lib/firmware/"*.bin; do
        target_firmware="${LINUX_BUILD_DIR}/firmware/$(basename "${firmware}")"
        if ! cmp -s "${firmware}" "${target_firmware}"; then
            cp "${firmware}" "${target_firmware}"
            firmware_changed=1
        fi
    done

    if [ "${firmware_changed}" -eq 1 ]; then
        rm -f "${LINUX_BUILD_DIR}/.stamp_built"
    fi
fi

#
# Main build
#
if [ "${PROJECT}" = "fb_painter" ] && \
   { [ -z "${MAKE_TARGET}" ] || [ "${MAKE_TARGET}" = "all" ]; }; then
    echo "[build] Refreshing local Python painter package"
    make -C "${BR_DIR}" \
        BR2_EXTERNAL="${EXT_DIR}" \
        BR2_DL_DIR="${DL_DIR}" \
        O="${OUT_DIR}" \
        python-fb-painter-rebuild
fi

echo "[build] board=${BOARD} project=${PROJECT} target=${MAKE_TARGET:-all}"
make -C "${BR_DIR}" \
    BR2_EXTERNAL="${EXT_DIR}" \
    BR2_DL_DIR="${DL_DIR}" \
    O="${OUT_DIR}" \
    ${MAKE_TARGET}

#
# Artifacts
#
echo ""
echo "[build] Artifacts:"
ls -lh "${OUT_DIR}/images/" 2>/dev/null || echo "  (no images yet)"
