#!/bin/sh
# Buildroot post-build hook (BR2_ROOTFS_POST_BUILD_SCRIPT): install the M0
# firmware images built or fetched outside buildroot.
#   $1 = target dir
set -e
TARGET=$1
FW=$TARGET/lib/firmware
mkdir -p "$FW"

# Wi-Fi firmware (closed, from blwnet_xram)
wifi=/work/src/ext/blwnet_xram/fw/bl808-m0-fh.bin
if [ -f "$wifi" ]; then install -m 644 "$wifi" "$FW/"; else echo "!! $wifi missing: no Wi-Fi firmware"; fi

# Bluetooth firmware (./ox64 run scripts/bt-fw.sh) and its smoke test
bt=/work/out/bt-fw/bl808-m0-bt.bin
if [ -f "$bt" ]; then install -m 644 "$bt" "$FW/"; else echo "!! $bt missing: run scripts/bt-fw.sh for Bluetooth"; fi
t=/work/firmware/bt-shm/hci-test.py
[ -f "$t" ] && install -m 755 "$t" "$TARGET/usr/bin/hci-test" || true
