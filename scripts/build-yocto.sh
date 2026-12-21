#!/usr/bin/env bash
# Bootstrap pinned Yocto layers and build a board/profile with native BitBake.
#
# Usage:
#   scripts/build-yocto.sh <board> <profile> [bitbake arguments...]
#
# With no extra arguments this builds core-image-base.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT_DIR="$(cd -- "${SCRIPT_DIR}/.." && pwd)"
YOCTO_DIR="${ROOT_DIR}/yocto"
LAYERS_DIR="${YOCTO_DIR}/layers"

usage() {
    cat >&2 <<EOF
Usage: $0 <board> <profile> [bitbake arguments...]

Examples:
  $0 rpi0_2w base
  $0 rpi0_2w base -c menuconfig virtual/kernel

Run one task for a recipe:
  $0 rpi0_2w base -c fetch linux-raspberrypi
  $0 rpi0_2w base -c listtasks linux-raspberrypi

Invalidate a task stamp and rebuild that task and downstream tasks:
  $0 rpi0_2w base -C compile linux-raspberrypi

Clean a recipe or its caches:
  $0 rpi0_2w base -c clean linux-raspberrypi
  $0 rpi0_2w base -c cleansstate linux-raspberrypi
  $0 rpi0_2w base -c cleanall linux-raspberrypi

  clean        removes the recipe work directory; keeps downloads and sstate
  cleansstate  also removes that recipe's sstate; keeps downloads
  cleanall     also removes that recipe's downloaded sources

Inspect layers and recipe variables after initializing the build environment:
  source yocto/layers/openembedded-core/oe-init-build-env yocto/output/rpi0_2w/base
  bitbake-layers show-layers
  bitbake -e linux-raspberrypi | less

The parallelism defaults to two tasks and two compiler jobs. Override them with:
  YOCTO_BB_NUMBER_THREADS=1 YOCTO_PARALLEL_MAKE=1 $0 rpi0_2w base
EOF
}

if (($# < 2)); then
    usage
    exit 2
fi

BOARD="$1"
PROFILE="$2"
shift 2

PROFILE_DIR="${YOCTO_DIR}/config/${BOARD}/${PROFILE}"
PROFILE_CONF="${PROFILE_DIR}/local.conf"
if [[ ! -f "${PROFILE_CONF}" ]]; then
    echo "ERROR: no Yocto profile configuration: ${PROFILE_CONF}" >&2
    exit 2
fi

VERSIONS_FILE="${YOCTO_DIR}/versions.env"
if [[ ! -f "${VERSIONS_FILE}" ]]; then
    echo "ERROR: missing Yocto layer pins: ${VERSIONS_FILE}" >&2
    exit 1
fi
# This file is maintained in the repository and contains only shell assignments.
# shellcheck source=/dev/null
source "${VERSIONS_FILE}"

required_commands=(git python3 make gcc g++ chrpath cpio diffstat file gawk socat unzip wget xz zstd)
missing_commands=()
for command_name in "${required_commands[@]}"; do
    if ! command -v "${command_name}" >/dev/null 2>&1; then
        missing_commands+=("${command_name}")
    fi
done
if ((${#missing_commands[@]})); then
    printf 'ERROR: missing host commands: %s\n' "${missing_commands[*]}" >&2
    echo "Install the Yocto host packages listed in yocto/README.md, then retry." >&2
    exit 1
fi

ensure_clean_repo() {
    local name="$1" url="$2" ref="$3" expected_rev="$4" destination="$5"
    local current_rev origin_url fetched_rev

    mkdir -p "$(dirname -- "${destination}")"
    if [[ ! -e "${destination}" ]]; then
        git init -q "${destination}"
    elif ! git -C "${destination}" rev-parse --git-dir >/dev/null 2>&1; then
        echo "ERROR: ${destination} exists but is not a Git repository; move it aside and retry." >&2
        exit 1
    fi

    origin_url="$(git -C "${destination}" remote get-url origin 2>/dev/null || true)"
    if [[ -z "${origin_url}" ]]; then
        if [[ -n "$(git -C "${destination}" status --porcelain --untracked-files=all)" ]]; then
            echo "ERROR: ${destination} has local files and no origin; refusing to replace them." >&2
            exit 1
        fi
        git -C "${destination}" remote add origin "${url}"
    elif [[ "${origin_url}" != "${url}" ]]; then
        echo "ERROR: ${destination} origin is '${origin_url}', expected '${url}'." >&2
        echo "Review the checkout manually; this script will not replace its remote." >&2
        exit 1
    fi

    current_rev="$(git -C "${destination}" rev-parse HEAD 2>/dev/null || true)"
    if [[ "${current_rev}" == "${expected_rev}" ]]; then
        if [[ -n "$(git -C "${destination}" status --porcelain --untracked-files=all)" ]]; then
            echo "ERROR: ${name} checkout has local changes: ${destination}" >&2
            echo "Commit or move those changes before running the build." >&2
            exit 1
        fi
        echo "[yocto] ${name}: pinned revision already present"
        return
    fi

    if [[ -n "$(git -C "${destination}" status --porcelain --untracked-files=all)" ]]; then
        echo "ERROR: ${name} checkout has local changes and needs a different pinned revision:" >&2
        echo "       ${destination}" >&2
        echo "Commit or move those changes before running the build." >&2
        exit 1
    fi

    echo "[yocto] Fetching ${name} (${ref})"
    git -C "${destination}" fetch --depth=1 origin "${ref}"
    fetched_rev="$(git -C "${destination}" rev-parse 'FETCH_HEAD^{commit}')"
    if [[ "${fetched_rev}" != "${expected_rev}" ]]; then
        echo "ERROR: ${name} resolved to ${fetched_rev}; expected ${expected_rev}." >&2
        exit 1
    fi
    git -C "${destination}" -c advice.detachedHead=false checkout --detach --force "${expected_rev}"
}

ensure_clean_repo "BitBake" "${BITBAKE_URL}" "${BITBAKE_REF}" "${BITBAKE_REV}" "${LAYERS_DIR}/bitbake"
ensure_clean_repo "OpenEmbedded-Core" "${OECORE_URL}" "${OECORE_REF}" "${OECORE_REV}" "${LAYERS_DIR}/openembedded-core"
ensure_clean_repo "meta-yocto" "${META_YOCTO_URL}" "${META_YOCTO_REF}" "${META_YOCTO_REV}" "${LAYERS_DIR}/meta-yocto"
ensure_clean_repo "meta-raspberrypi" "${META_RASPBERRYPI_URL}" "${META_RASPBERRYPI_REF}" "${META_RASPBERRYPI_REV}" "${LAYERS_DIR}/meta-raspberrypi"

BB_THREADS="${YOCTO_BB_NUMBER_THREADS:-2}"
MAKE_JOBS="${YOCTO_PARALLEL_MAKE:-2}"
for setting in "${BB_THREADS}" "${MAKE_JOBS}"; do
    if [[ ! "${setting}" =~ ^[1-9][0-9]*$ ]]; then
        echo "ERROR: parallelism settings must be positive integers." >&2
        echo "       YOCTO_BB_NUMBER_THREADS=${BB_THREADS}, YOCTO_PARALLEL_MAKE=${MAKE_JOBS}" >&2
        exit 2
    fi
done

BUILD_DIR="${YOCTO_BUILD_DIR:-${YOCTO_DIR}/output/${BOARD}/${PROFILE}}"
DOWNLOADS_DIR="${YOCTO_DL_DIR:-${YOCTO_DIR}/downloads}"
SSTATE_DIR="${YOCTO_SSTATE_DIR:-${YOCTO_DIR}/sstate-cache}"
mkdir -p "${BUILD_DIR}" "${DOWNLOADS_DIR}" "${SSTATE_DIR}"

OECORE_DIR="${LAYERS_DIR}/openembedded-core"
META_POKY_DIR="${LAYERS_DIR}/meta-yocto/meta-poky"
META_RPI_DIR="${LAYERS_DIR}/meta-raspberrypi"
PROJECT_LAYER="${YOCTO_DIR}/meta-embedded-linux"

if [[ ! -f "${PROJECT_LAYER}/conf/layer.conf" ]]; then
    echo "ERROR: project layer is missing: ${PROJECT_LAYER}/conf/layer.conf" >&2
    exit 1
fi

echo "[yocto] release=${YOCTO_RELEASE} board=${BOARD} profile=${PROFILE}"
echo "[yocto] build directory: ${BUILD_DIR}"
echo "[yocto] BitBake tasks=${BB_THREADS}, compiler jobs=${MAKE_JOBS}"

(
    # shellcheck disable=SC1091
    set +u
    source "${OECORE_DIR}/oe-init-build-env" "${BUILD_DIR}"
    set -u

    cat > "${BUILDDIR}/conf/bblayers.conf" <<EOF
# Generated by scripts/build-yocto.sh. Edit the layer list in that script.
LCONF_VERSION = "7"
BBPATH = "\${TOPDIR}"
BBFILES ?= ""
BBLAYERS = " \\
  ${OECORE_DIR}/meta \\
  ${META_POKY_DIR} \\
  ${META_RPI_DIR} \\
  ${PROJECT_LAYER} \\
  "
EOF

    cat > "${BUILDDIR}/conf/local.conf" <<EOF
# Generated by scripts/build-yocto.sh. Keep profile settings in:
# ${PROFILE_CONF}
DL_DIR = "${DOWNLOADS_DIR}"
SSTATE_DIR = "${SSTATE_DIR}"
BB_HASHSERVE_DB_DIR = "\${SSTATE_DIR}"
BB_NUMBER_THREADS = "${BB_THREADS}"
PARALLEL_MAKE = "-j ${MAKE_JOBS}"
require ${PROFILE_CONF}
include conf/site.conf
EOF

    if [[ -n "${YOCTO_SSTATE_MIRROR_DIR:-}" ]]; then
        if [[ ! -d "${YOCTO_SSTATE_MIRROR_DIR}" ]]; then
            echo "ERROR: YOCTO_SSTATE_MIRROR_DIR is not a directory: ${YOCTO_SSTATE_MIRROR_DIR}" >&2
            exit 1
        fi
        cat >> "${BUILDDIR}/conf/local.conf" <<EOF
SSTATE_MIRRORS = "file://.* file://${YOCTO_SSTATE_MIRROR_DIR}/PATH"
EOF
    fi

    if (($# == 0)); then
        echo "[yocto] Building core-image-base"
        bitbake core-image-base
    else
        echo "[yocto] Running: bitbake $*"
        bitbake "$@"
    fi
)

if (($# == 0)); then
    IMAGE_DIR="${BUILD_DIR}/tmp/deploy/images/raspberrypi0-2w-64"
    shopt -s nullglob
    IMAGES=("${IMAGE_DIR}/core-image-base-raspberrypi0-2w-64.rootfs-"*.wic.bz2)
    if ((${#IMAGES[@]} == 0)); then
        echo "ERROR: build succeeded but no compressed WIC image was found in ${IMAGE_DIR}" >&2
        exit 1
    fi
    printf '[yocto] Image: %s\n' "${IMAGES[-1]}"
fi
