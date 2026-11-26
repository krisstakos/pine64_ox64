#!/usr/bin/env bash
# OpenBouffalo buildroot build. Runs inside the container.
#   buildroot.sh build [defconfig]   configure (if needed) + full build, copy images to out/images
#   buildroot.sh make <args>         raw make in the buildroot tree
set -euo pipefail
BR=/work/src/buildroot
EXT=/work/src/buildroot_bouffalo
OUT=/work/out/buildroot          # buildroot O= directory (keeps src/buildroot clean)
[ -d "$BR" ] && [ -d "$EXT" ] || /work/scripts/fetch.sh buildroot
mkdir -p "$BR2_DL_DIR" "$OUT"

brmake() { make -C "$BR" O="$OUT" BR2_EXTERNAL="$EXT" "$@"; }

case "${1:-build}" in
  build)
    defconfig="${2:-pine64_ox64_defconfig}"
    if [ ! -f "$OUT/.config" ] || [ "$(cat "$OUT/.ox64_defconfig" 2>/dev/null)" != "$defconfig" ]; then
        brmake "$defconfig"
        echo "$defconfig" > "$OUT/.ox64_defconfig"
    fi
    brmake -j"$(nproc)"
    mkdir -p /work/out/images
    cp -v "$OUT"/images/{Image,*.dtb,fw_jump.bin,u-boot.bin,bl808-firmware.bin,sdcard.img,boot.scr,rootfs.ext4} \
        /work/out/images/ 2>/dev/null || true
    echo ">> images in out/images (sdcard.img, bl808-firmware.bin, ...)"
    ;;
  make)
    shift; brmake "$@" ;;
  *) echo "usage: $0 build [defconfig] | make <args>"; exit 1 ;;
esac
