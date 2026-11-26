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
