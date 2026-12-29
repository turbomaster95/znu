#!/bin/sh
# usage: scripts/x11-sysroot.sh <sysroot-dir>
set -e

SYSROOT="$1"
if [ -z "$SYSROOT" ] || [ ! -d "$SYSROOT" ]; then
    echo "usage: $0 <sysroot-dir>" >&2
    exit 1
fi

if [ -e "$SYSROOT/bin/busybox" ]; then
    ln -sf /bin/busybox "$SYSROOT/bin/sh"
    for applet in grep sed cat cp mv echo mkdir rm ln chmod ps kill head \
                  tail wc awk cut tr printf sleep test env uname dirname \
                  basename xargs find; do
        if [ ! -e "$SYSROOT/usr/bin/$applet" ] || [ -L "$SYSROOT/usr/bin/$applet" ]; then
            mkdir -p "$SYSROOT/usr/bin"
            ln -sf /bin/busybox "$SYSROOT/usr/bin/$applet"
        fi
    done
fi

mkdir -p "$SYSROOT/sys/class/graphics/fb0/device" "$SYSROOT/sys/bus/platform"
ln -sf ../../../bus/platform "$SYSROOT/sys/class/graphics/fb0/device/subsystem"

mkdir -p "$SYSROOT/tmp/.X11-unix"
chmod 1777 "$SYSROOT/tmp/.X11-unix" 2>/dev/null || true

echo "x11 sysroot links done in $SYSROOT"
