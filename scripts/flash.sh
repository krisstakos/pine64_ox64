#!/usr/bin/env bash
# Flash the Ox64 SPI NOR. Runs on the HOST (needs the serial port).
#
# Flash layout (OpenBouffalo):
#   0x000000  m0_lowload_bl808_m0.bin   M0 (E907): forwards IRQs to D0
#   0x100000  d0_lowload_bl808_d0.bin   D0 (C906): loads OpenSBI/U-Boot/DTB to RAM
#   0x800000  bl808-firmware.bin        OpenSBI + U-Boot + U-Boot DTB (mergebin.py)
# The lowload .bin files already carry boot headers (bflb_fw_post_proc), so all
# three are written raw at those offsets.
#
# Put the board in bootloader mode first: hold BOOT, plug in / reset, release.
# Flashing UART is GPIO14 (TX, pin 1) / GPIO15 (RX, pin 2).
#
# Usage: flash.sh <port> [what]   what = all (default) | lowload | firmware
# Env:   FLASHER=blflash|blisp  (default blflash = Bouffalo BLFlashCommand from the SDK)
#        BAUD=2000000
set -euo pipefail
TOP="$(cd "$(dirname "$0")/.." && pwd)"
PORT=${1:-/dev/ttyUSB0}
WHAT=${2:-all}
BAUD=${BAUD:-2000000}
FLASHER=${FLASHER:-blflash}

pick() { for f in "$@"; do [ -f "$f" ] && { echo "$f"; return 0; }; done; return 1; }
PRE="$TOP/out/prebuilt"
M0=$(pick "$TOP/out/firmware/m0_lowload_bl808_m0.bin" "$PRE"/*/m0_lowload_bl808_m0.bin) || M0=
D0=$(pick "$TOP/out/firmware/d0_lowload_bl808_d0.bin" "$PRE"/*/d0_lowload_bl808_d0.bin) || D0=
FW=$(pick "$TOP/out/images/bl808-firmware.bin" "$PRE"/*/bl808-firmware.bin) || FW=

files=()
case "$WHAT" in
  all)      files=("m0 0x000000 $M0" "d0 0x100000 $D0" "fw 0x800000 $FW") ;;
  lowload)  files=("m0 0x000000 $M0" "d0 0x100000 $D0") ;;
  firmware) files=("fw 0x800000 $FW") ;;
  *) echo "what = all | lowload | firmware"; exit 1 ;;
esac
for e in "${files[@]}"; do
    read -r name addr f <<<"$e"
    [ -n "$f" ] || { echo "missing $name image: run ./ox64 lowload / ./ox64 buildroot, or ./ox64 prebuilt"; exit 1; }
    echo "  $addr  $f"
done
[ -e "$PORT" ] || { echo "serial port $PORT not found"; exit 1; }
[ -r "$PORT" ] && [ -w "$PORT" ] || { echo "no access to $PORT (add yourself to group dialout)"; exit 1; }

case "$FLASHER" in
  blflash)
    TOOL="$TOP/src/bl_mcu_sdk/tools/bflb_tools/bouffalo_flash_cube/BLFlashCommand"
    [ -x "$TOOL" ] || { echo "missing $TOOL (./ox64 fetch lowload)"; exit 1; }
    mkdir -p "$TOP/out/flash"
    cfg="$TOP/out/flash/flash_prog_cfg.ini"
    {
        echo "[cfg]"
        echo "erase = 1"
        echo "skip_mode = 0x0, 0x0"
        echo "boot2_isp_mode = 0"
        for e in "${files[@]}"; do
            read -r name addr f <<<"$e"
            printf '\n[%s]\nfiledir = %s\naddress = %s\n' "$name" "$f" "$addr"
        done
    } > "$cfg"
    # BLFlashCommand looks for its chips/ dir relative to itself
    cd "$(dirname "$TOOL")"
    ./BLFlashCommand --interface=uart --baudrate="$BAUD" --port="$PORT" \
        --chipname=bl808 --cpu_id=m0 --config="$cfg"
    ;;
  blisp)
    BLISP=$(command -v blisp || echo "$TOP/tools/bin/blisp")
    [ -x "$BLISP" ] || { echo "no blisp: run ./ox64 tools"; exit 1; }
    for e in "${files[@]}"; do
        read -r name addr f <<<"$e"
        echo ">> $name -> $addr"
        "$BLISP" iot -c bl808 -p "$PORT" -b "$BAUD" -s "$f" -l "$addr"
        echo "   re-enter bootloader mode (hold BOOT + reset) before the next file if it fails to handshake"
    done
    ;;
  *) echo "FLASHER must be blflash or blisp"; exit 1 ;;
esac
echo ">> done. Reset the board without BOOT held; Linux console is GPIO16/17 @ 2000000"
