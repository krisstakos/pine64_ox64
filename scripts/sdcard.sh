#!/usr/bin/env bash
# SD card helpers. Run on the HOST (needs sudo for raw device / mount).
#   sdcard.sh image  <sdcard.img[.xz]> <device>   write a full image (DESTRUCTIVE)
#   sdcard.sh kernel <device>                      update Image/DTB/modules from out/kernel
#   sdcard.sh rootfs <device>                      unpack out/images/rootfs.tar onto p3
# OpenBouffalo layout: p1 = swap, p2 = boot (vfat: Image, DTBs, extlinux), p3 = rootfs (ext4)
set -euo pipefail
TOP="$(cd "$(dirname "$0")/.." && pwd)"

part() { case "$1" in *[0-9]) echo "${1}p$2" ;; *) echo "${1}$2" ;; esac; }

check_dev() {
    local dev=$1
    [ -b "$dev" ] || { echo "$dev is not a block device"; exit 1; }
    [ "$(lsblk -dno TYPE "$dev")" = disk ] || { echo "$dev is not a whole disk (use e.g. /dev/sdX, /dev/mmcblkN)"; exit 1; }
    if lsblk -no MOUNTPOINTS "$dev" 2>/dev/null | grep -qE '^/$|^/boot|^/home|^/usr|^/var'; then
        echo "REFUSING: $dev holds a system mount point"; exit 1
    fi
    lsblk -o NAME,SIZE,MODEL,TRAN,RM,MOUNTPOINTS "$dev"
    local size; size=$(lsblk -bdno SIZE "$dev")
    if [ "$size" -gt $((256*1024*1024*1024)) ]; then
        echo "REFUSING: $dev is bigger than 256 GB, does not look like an SD card"; exit 1
    fi
}

unmount_all() { for p in $(lsblk -lnpo NAME "$1" | tail -n +2); do sudo umount "$p" 2>/dev/null || true; done; }

case "${1:-}" in
  image)
    img=${2:?image}; dev=${3:?device}
    check_dev "$dev"
    read -r -p "ERASE $dev and write $img? Type the device path to confirm: " ans
    [ "$ans" = "$dev" ] || { echo "aborted"; exit 1; }
    unmount_all "$dev"
    if [[ "$img" == *.xz ]]; then xz -dc "$img" | sudo dd of="$dev" bs=4M conv=fsync status=progress
    else sudo dd if="$img" of="$dev" bs=4M conv=fsync status=progress; fi
    sync; echo "done"
    ;;
  kernel)
    dev=${2:?device}
    check_dev "$dev"
    kt=${KTREE:-linux}; K="$TOP/out/kernel${kt#linux}"   # KTREE=linux-<topic>: out/kernel-<topic>
    [ -f "$K/Image" ] || { echo "no $K/Image, run ./ox64 kernel build"; exit 1; }
    read -r -p "Update kernel on $dev (boot + rootfs partitions)? [y/N] " ans
    [ "$ans" = y ] || exit 1
    unmount_all "$dev"
    mnt=$(mktemp -d)
    sudo mount "$(part "$dev" 2)" "$mnt"
    sudo cp -v "$K/Image" "$mnt/Image"
    for d in "$K"/*.dtb; do [ -f "$d" ] && sudo cp -v "$d" "$mnt/"; done
    sudo umount "$mnt"
    if [ -d "$K/modules/lib/modules" ]; then
        sudo mount "$(part "$dev" 3)" "$mnt"
        sudo rsync -a --chown=root:root "$K/modules/lib/modules/" "$mnt/lib/modules/"
        sudo umount "$mnt"
    fi
    rmdir "$mnt"; sync; echo "kernel updated on $dev"
    ;;
  rootfs)
    # Unpack the buildroot rootfs over p3 without reformatting it: new
    # packages appear, files buildroot owns are replaced, and everything else
    # (kernel modules from sd-kernel, the boot partition with extlinux.conf)
    # is kept.
    dev=${2:?device}
    check_dev "$dev"
    tarball="$TOP/out/images/rootfs.tar"
    [ -f "$tarball" ] || { echo "no out/images/rootfs.tar, run ./ox64 buildroot"; exit 1; }
    read -r -p "Unpack $(basename "$tarball") over the rootfs (p3) of $dev? [y/N] " ans
    [ "$ans" = y ] || exit 1
    unmount_all "$dev"
    mnt=$(mktemp -d)
    sudo mount "$(part "$dev" 3)" "$mnt"
    sudo tar -xpf "$tarball" --numeric-owner -C "$mnt"
    sudo umount "$mnt"
    rmdir "$mnt"; sync; echo "rootfs updated on $dev"
    ;;
  *) echo "usage: $0 image <img> <dev> | kernel <dev> | rootfs <dev>"; exit 1 ;;
esac
