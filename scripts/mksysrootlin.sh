#!/usr/bin/env bash
set -euo pipefail
set -x

usage() {
        echo "Usage: $0 [-X11] <project_root> <sysroot_dir>" >&2
        exit 1
}

ENABLE_X11=0
POSITIONAL=()

while [[ $# -gt 0 ]]; do
        case "$1" in
                -X11)
                        ENABLE_X11=1
                        shift
                        ;;
                -h|--help)
                        usage
                        ;;
                -*)
                        echo "Unknown option: $1" >&2
                        usage
                        ;;
                *)
                        POSITIONAL+=("$1")
                        shift
                        ;;
        esac
done

if [[ "${#POSITIONAL[@]}" -ne 2 ]]; then
        usage
fi

PROJECT_ROOT="${POSITIONAL[0]}"
SYSROOT_DIR="${POSITIONAL[1]}"

HOST_ARCH="$(uname -m)"
case "$HOST_ARCH" in
        x86_64|amd64) APK_ARCH="x86_64" ;;
        aarch64|arm64) APK_ARCH="aarch64" ;;
        armv7l|armv7) APK_ARCH="armv7" ;;
        *)
                echo "Unsupported host architecture: $HOST_ARCH" >&2
                exit 1
                ;;
esac

if [[ -L "${SYSROOT_DIR}/bin" ]]; then
        echo "Error: ${SYSROOT_DIR}/bin is a symlink; expected a normal directory." >&2
        exit 1
fi

IS_TERMUX=0
if [[ -n "${TERMUX_VERSION:-}" || "${PREFIX:-}" == *"/com.termux/"* ]]; then
        IS_TERMUX=1
fi

ALPINE_BRANCH="v3.21"
ALPINE_MIRROR="http://dl-cdn.alpinelinux.org/alpine/${ALPINE_BRANCH}"
CACHE_DIR="${PROJECT_ROOT}/.cache/alpine-sysroot/${APK_ARCH}"

if [[ "$IS_TERMUX" -eq 1 ]]; then
	mkdir -p "${CACHE_DIR}"
        REL_BASE="${ALPINE_MIRROR}/releases/${APK_ARCH}"
        TARBALL_NAME="$(curl -fsSL "${REL_BASE}/latest-releases.yaml" \
                | awk '/file: alpine-minirootfs-.*\.tar\.gz$/ {print $2; exit}')"
        if [[ -z "$TARBALL_NAME" ]]; then
                echo "Error: could not resolve minirootfs tarball from ${REL_BASE}/latest-releases.yaml" >&2
                exit 1
        fi

        TARBALL_PATH="${CACHE_DIR}/${TARBALL_NAME}"
        if [[ ! -s "$TARBALL_PATH" ]]; then
                curl -fsSL "${REL_BASE}/${TARBALL_NAME}" -o "${TARBALL_PATH}.tmp"
                mv -f "${TARBALL_PATH}.tmp" "$TARBALL_PATH"
        fi

        EXTRACT_RUNNER=()
        if command -v proot >/dev/null 2>&1; then
                EXTRACT_RUNNER=(proot -0)
        fi

        "${EXTRACT_RUNNER[@]}" tar -xzf "$TARBALL_PATH" -C "$SYSROOT_DIR" --no-same-owner 2>/dev/null \
                || "${EXTRACT_RUNNER[@]}" tar -xzf "$TARBALL_PATH" -C "$SYSROOT_DIR"


        if [[ "$ENABLE_X11" -eq 1 ]]; then
                echo "Note: -X11 packages (xorg-server, xf86-input-evdev, xf86-video-fbdev, xeyes) were not installed via apk.static on Termux; install them inside proot-distro alpine and copy over." >&2
        fi
else
        APK_PATH="${CACHE_DIR}/apk.static"
        APK_VERSION="v2.14.6"
        APK_URI="https://gitlab.alpinelinux.org/api/v4/projects/5/packages/generic/${APK_VERSION}/${APK_ARCH}/apk.static"

        if [[ ! -x "$APK_PATH" ]]; then
                curl -fsSL "$APK_URI" -o "${APK_PATH}.tmp"
                chmod +x "${APK_PATH}.tmp"
                mv -f "${APK_PATH}.tmp" "$APK_PATH"
        fi

        PACKAGES=(alpine-base busybox bash)
        if [[ "$ENABLE_X11" -eq 1 ]]; then
                PACKAGES+=(xorg-server xf86-input-evdev xf86-video-fbdev xeyes)
        fi

        sudo "$APK_PATH" \
                --arch "$APK_ARCH" \
                -X "${ALPINE_MIRROR}/main/" \
                -U \
                --allow-untrusted \
                --root "$SYSROOT_DIR" \
                --initdb \
                add "${PACKAGES[@]}"
fi

rm -rf "${SYSROOT_DIR}/root/.cache"
rm -f "${SYSROOT_DIR}/bin/sh"
ln -s /bin/bash "${SYSROOT_DIR}/bin/sh"

