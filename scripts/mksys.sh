#!/usr/bin/env bash
set -x

#mkdir -p configs/sysroot/lib/apk/db configs/sysroot/var/cache/apk
#touch configs/sysroot/lib/apk/db/installed configs/sysroot/lib/apk/db/world configs/sysroot/etc/apk/world

apk --no-logfile --usermode --root configs/sysroot/ --initdb --update-cache --allow-untrusted -X https://dl-cdn.alpinelinux.org/alpine/edge/main -X https://dl-cdn.alpinelinux.org/alpine/edge/community add busybox

apk --no-logfile --usermode --root configs/sysroot/ --initdb --update-cache --allow-untrusted -X https://dl-cdn.alpinelinux.org/alpine/edge/main -X https://dl-cdn.alpinelinux.org/alpine/edge/community add \
  libevdev xorg-server xf86-video-fbdev xf86-input-libinput \
  xf86-input-evdev xinit xeyes xterm st dwm i3wm xrandr xrdb xset xwininfo \
  xprop xmodmap xev xinput xkill xauth xkbcomp xkeyboard-config fontconfig \
  font-dejavu font-terminus libxcursor

mkdir -p configs/sysroot/root/.i3

cat << 'EOF' > configs/sysroot/root/.i3/config
set $mod Mod1
font pango:monospace 10
bindsym $mod+Return exec /usr/bin/st
bindsym $mod+Shift+q kill
exec --no-startup-id /usr/bin/xterm
EOF
