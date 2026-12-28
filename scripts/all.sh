#!/usr/bin/env bash
# Build everything for the board: ./ox64 all. Runs on the HOST and starts each
# step in the container. Every step is incremental, so a second run is short.
#   RADIO=0         skip the Bluetooth and the Wi-Fi + Bluetooth firmware
#   KTREE           kernel tree (default: local/ktree or linux)
#   CONSOLE_BAUD    Linux console speed in the DTB (default 115200, which the
#                   boot configuration on the image also uses)
#   LINUX_SHALLOW=1 fetch only the mainline commit we need
set -euo pipefail
TOP="$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)"
export KTREE=${KTREE:-$(cat "$TOP/local/ktree" 2>/dev/null || echo linux)}
export CONSOLE_BAUD=${CONSOLE_BAUD:-115200}
ox() { "$TOP/ox64" "$@"; }
step() { echo; echo "=== $* ==="; }
src=$TOP/src

step "sources"
[ -d "$src/buildroot/.git" ] && [ -d "$src/buildroot_bouffalo/.git" ] || ox fetch buildroot
[ -d "$src/OBLFR/.git" ] && [ -d "$src/bl_mcu_sdk/.git" ] || ox fetch lowload
[ -f "$src/ext/blwnet_xram/fw/bl808-m0-fh.bin" ] || ox fetch wifi-fw
[ -e "$src/$KTREE/.git" ] || [ "$KTREE" != linux ] || ox fetch linux
[ -e "$src/$KTREE/.git" ] || { echo "!! no src/$KTREE"; exit 1; }

git -C "$src/$KTREE" rev-parse -q --verify refs/heads/ox64/integration >/dev/null \
    || { echo "!! no ox64/integration branch: run ./ox64 fetch linux"; exit 1; }
git -C "$src/$KTREE" merge-base --is-ancestor ox64/integration HEAD \
    || echo "!! src/$KTREE is on $(git -C "$src/$KTREE" branch --show-current), which lacks part of ox64/integration: not every driver will be in the image"

step "boot firmware (M0, D0)"
ox lowload

if [ "${RADIO:-1}" != 0 ]; then
    step "radio firmware: Bluetooth"
    ox run scripts/bt-fw.sh all
    step "radio firmware: Wi-Fi + Bluetooth"
    ox run scripts/radio-coex-fw.sh net
fi

step "kernel (src/$KTREE)"
ox kernel config
ox kernel build

step "root filesystem and SD card image"
ox buildroot

step "done"
cd "$TOP/out"
(cd images && sha256sum sdcard.img > sdcard.img.sha256)
ls -lh images/sdcard.img images/bl808-firmware.bin firmware/*.bin
if [ -d "$TOP/local/rootfs-overlay" ]; then
    echo "The image contains your files from local/rootfs-overlay (passwords, keys): don't share it."
fi
echo "Next:  ./ox64 flash <port>                             (boot firmware, hold BOOT at power-on)"
echo "       ./ox64 sdcard out/images/sdcard.img /dev/sdX    (erases the card)"
