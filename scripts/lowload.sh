#!/usr/bin/env bash
# Build OBLFR lowload firmware for the M0 (E907) and D0 (C906) cores.
#  m0_lowload: forwards peripheral interrupts to D0, runs on M0
#  d0_lowload: tiny bootloader, loads OpenSBI + U-Boot + DTB into RAM
# Runs inside the container.
set -euo pipefail
[ -d /work/src/OBLFR ] && [ -d /work/src/bl_mcu_sdk ] || /work/scripts/fetch.sh lowload
export BL_SDK_BASE=/work/src/bl_mcu_sdk
export CROSS_COMPILE=riscv64-unknown-elf-
unset ARCH
mkdir -p /work/out/firmware

# Local patches from scripts/lowload-patches/<repo>/, applied once (a
# patch that already reverse-applies is skipped). The source checkouts
# then have local changes, which fetch.sh leaves alone.
#
# OBLFR 0001: d0_lowload copies OpenSBI to 0x3efc0000 instead of
# 0x3ef80000, which is the NPU's working SRAM. It must match the OpenSBI
# FW_TEXT_START (scripts/buildroot-patches/global/opensbi).
for repo in OBLFR; do
    for p in /work/scripts/lowload-patches/$repo/*.patch; do
        [ -f "$p" ] || continue
        if git -C /work/src/$repo apply -R --check "$p" 2>/dev/null; then
            echo ">> $repo: $(basename "$p") already applied"
        else
            echo ">> $repo: applying $(basename "$p")"
            git -C /work/src/$repo apply "$p"
        fi
    done
done

rm -f /work/out/firmware/opensbi-addr   # written again once both are built
for core in m0 d0; do
    app=/work/src/OBLFR/apps/${core}_lowload
    echo ">> building ${core}_lowload"
    # drop a build dir configured with another compiler
    grep -q "CMAKE_C_COMPILER:INTERNAL=${CROSS_COMPILE}gcc" "$app/build/CMakeCache.txt" 2>/dev/null || rm -rf "$app/build"
    make -C "$app" BOARD=ox64 CHIP=bl808 CPU_ID="$core" -j"$(nproc)"
    bin=$(find "$app/build/build_out" -name "*${core}*.bin" | head -1)
    cp -v "$bin" "/work/out/firmware/${core}_lowload_bl808_${core}.bin"
done
echo ">> firmware in out/firmware"
# Where this d0_lowload puts OpenSBI. buildroot.sh writes the address OpenSBI
# is linked for next to bl808-firmware.bin, and flash.sh compares the two.
awk '$2 == "OPENSBI_DST_ADDR" { print tolower($3) }' /work/src/OBLFR/apps/d0_lowload/src/main.c \
    > /work/out/firmware/opensbi-addr
