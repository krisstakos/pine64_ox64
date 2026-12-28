#!/usr/bin/env bash
# Build the Ox64 M0 Bluetooth controller image (Zephyr hci_uart + the BL808
# on-chip BLE controller blob), to be started by Linux from PSRAM 0x53F00000.
# Runs inside the ox64-dev container:  ./ox64 run scripts/bt-fw.sh [setup|build|all]
#
# Workspace: cache/zephyr (zephyr, modules/hal/bouffalolab, SDK, venv).
# Output:    out/bt-fw/bt-hci.{bin,elf}
set -euo pipefail

SRC=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)   # this checkout
TOP=/work                                                  # main tree: cache/, out/
WS=$TOP/cache/zephyr
ZEPHYR_REV=d3622367c100           # main 2026-11-30, has the BL808 BLE port
SDK_VER=1.0.1
FW=$SRC/firmware/bt-hci
OUT=$TOP/out/bt-fw

setup() {
	mkdir -p "$WS"
	cd "$WS"
	if [ ! -d zephyr/.git ]; then
		git clone --filter=blob:none https://github.com/zephyrproject-rtos/zephyr.git
	fi
	# Our two base patches, once. radio-coex-fw.sh applies the bl808-*
	# ones to the working tree; leave those and any other changes alone.
	if ! git -C zephyr rev-parse -q --verify refs/heads/ox64/m0-coproc >/dev/null; then
		git -C zephyr fetch -q origin "$ZEPHYR_REV" 2>/dev/null || true
		git -C zephyr checkout -q -B ox64/m0-coproc "$ZEPHYR_REV"
		git -C zephyr -c user.name=ox64 -c user.email=ox64@localhost \
			am -q "$SRC"/patches/zephyr/0001-soc-*.patch "$SRC"/patches/zephyr/0002-drivers-*.patch
	fi

	if [ ! -x .venv/bin/west ]; then
		# Zephyr main needs Python >= 3.12 and CMake >= 3.28; the image
		# has 3.10 / 3.22, so take both from PyPI via uv.
		python3 -m pip -q install --user uv
		"$HOME"/.local/bin/uv venv -q --python 3.12 .venv
		VIRTUAL_ENV=$WS/.venv "$HOME"/.local/bin/uv pip install -q west cmake ninja \
			-r zephyr/scripts/requirements-base.txt
	fi
	. .venv/bin/activate
	[ -d .west ] || west init -l zephyr
	west config manifest.project-filter -- "-.*,+hal_bouffalolab"
	west update --narrow -o=--depth=1
	west blobs fetch hal_bouffalolab

	if [ ! -x zephyr-sdk-$SDK_VER/gnu/riscv64-zephyr-elf/bin/riscv64-zephyr-elf-gcc ]; then
		local u=https://github.com/zephyrproject-rtos/sdk-ng/releases/download/v$SDK_VER
		local a=zephyr-sdk-${SDK_VER}_linux-x86_64_minimal.tar.xz
		local t=toolchain_gnu_linux-x86_64_riscv64-zephyr-elf.tar.xz
		curl -sSfLO "$u/$a" && curl -sSfLO "$u/$t" && curl -sSfL "$u/sha256.sum" -o sdk.sha256
		grep -E " ($a|$t)\$" sdk.sha256 | sha256sum -c -
		tar xf "$a" && mkdir -p zephyr-sdk-$SDK_VER/gnu && tar xf "$t" -C zephyr-sdk-$SDK_VER/gnu
		ln -sfn gnu/riscv64-zephyr-elf zephyr-sdk-$SDK_VER/riscv64-zephyr-elf
		rm -f "$a" "$t" sdk.sha256
	fi

	# environment for radio-coex-fw.sh and for work by hand
	cat > env.sh <<-EOF
		# source inside the ox64-dev container
		. $WS/.venv/bin/activate
		export ZEPHYR_BASE=$WS/zephyr
		export ZEPHYR_TOOLCHAIN_VARIANT=zephyr
		export ZEPHYR_SDK_INSTALL_DIR=$WS/zephyr-sdk-$SDK_VER
	EOF
}

build() {
	cd "$WS"
	. .venv/bin/activate
	export ZEPHYR_BASE=$WS/zephyr ZEPHYR_TOOLCHAIN_VARIANT=zephyr
	export ZEPHYR_SDK_INSTALL_DIR=$WS/zephyr-sdk-$SDK_VER
	west build -p -b m1s_dock -d build/bt-hci zephyr/samples/bluetooth/hci_uart -- \
		-DEXTRA_CONF_FILE="$FW/ox64-m0-coproc.conf" \
		-DEXTRA_DTC_OVERLAY_FILE="$FW/ox64-m0-coproc.overlay"
	mkdir -p "$OUT"
	cp build/bt-hci/zephyr/zephyr.bin "$OUT/bt-hci.bin"
	cp build/bt-hci/zephyr/zephyr.elf "$OUT/bt-hci.elf"
	cp "$FW"/m0-load.py "$OUT/"

	# HCI over shared SRAM to the Linux btbflb driver
	west build -p -b m1s_dock -d build/bt-shm "$FW/../bt-shm" -- \
		-DEXTRA_CONF_FILE="$FW/ox64-m0-coproc.conf" \
		-DEXTRA_DTC_OVERLAY_FILE="$FW/ox64-m0-coproc.overlay"
	cp build/bt-shm/zephyr/zephyr.bin "$OUT/bl808-m0-bt.bin"
	cp build/bt-shm/zephyr/zephyr.elf "$OUT/bl808-m0-bt.elf"
	ls -l "$OUT"
}

case "${1:-all}" in
setup) setup ;;
build) build ;;
all) setup; build ;;
*) echo "usage: $0 [setup|build|all]" >&2; exit 2 ;;
esac
