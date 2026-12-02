#!/bin/sh
# Build the manual Ox64 display diagnostic for the kernel and DTB in this image.
set -eu
ksrc=$1
kout=$2
dest=$3
test_dir=$kout/ox64-dsi-video
mkdir -p "$test_dir" "$dest"
cp "$(dirname "$0")"/Kbuild "$(dirname "$0")"/video-*.c "$test_dir/"
phandle=$(fdtget -t x "$kout/arch/riscv/boot/dts/bouffalolab/bl808-pine64-ox64.dtb" \
	/soc/syscon@30007000 phandle)
cat > "$test_dir/test.dtso" <<DT
/dts-v1/;
/plugin/;
/ {
	fragment@0 {
		target-path = "/soc";
		__overlay__ {
			dsi-video-probe {
				compatible = "test,bl808-dsi-video";
				interrupts = <63 4>;
				clocks = <0x$phandle 0>;
			};
		};
	};
};
DT
dtc -q -I dts -O dtb -o "$test_dir/test.dtbo" "$test_dir/test.dtso"
python3 - "$test_dir/test.dtbo" > "$test_dir/test-overlay-data.h" <<'PY'
import sys
from pathlib import Path

data = Path(sys.argv[1]).read_bytes()
print("static const unsigned char test_dtbo[] __aligned(8) = {")
for start in range(0, len(data), 12):
    print("\t" + ", ".join(f"0x{byte:02x}" for byte in data[start:start + 12]) + ",")
print("};")
PY
make -C "$ksrc" O="$kout" M="$test_dir" ARCH=riscv CROSS_COMPILE=riscv64-linux-gnu- modules
install -m 644 "$test_dir/video-overlay.ko" "$test_dir/video-probe.ko" "$dest/"
install -m 755 "$(dirname "$0")/run.sh" "$dest/"
