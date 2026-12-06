#!/bin/sh
# Buildroot post-build hook (BR2_ROOTFS_POST_BUILD_SCRIPT), runs before the
# rootfs images are made.
#   $1 = target dir
#
# - the M0 firmware images built or fetched outside buildroot
# - the kernel modules of our kernel (out/kernel${KTREE#linux}, the
#   `./ox64 kernel build` output) instead of buildroot's 6.5 kernel's;
#   buildroot-post-image.sh puts its Image and DTB on the boot partition
# - board test scripts (scripts/board) in /root/tests
# - local/rootfs-overlay (not in git): per-board files such as Wi-Fi
#   credentials (/etc/wpa-sae.conf) or the root password (/etc/shadow)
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
# Shared Wi-Fi and Bluetooth firmware for m0-radio coex.
coex=/work/out/radio-coex/bl808-m0-coex-net.bin
if [ -f "$coex" ]; then install -m 644 "$coex" "$FW/"; fi

t=/work/firmware/bt-shm/hci-test.py
[ -f "$t" ] && install -m 755 "$t" "$TARGET/usr/bin/hci-test" || true

# board test scripts, referenced by /root/README.md
mkdir -p "$TARGET/root/tests"
for t in /work/scripts/board/*.py /work/scripts/board/*.sh; do
	[ -f "$t" ] && install -m 755 "$t" "$TARGET/root/tests/"
done

K=/work/out/kernel${KTREE#linux}
if [ -d "$K/dsi-video" ]; then
	install -d "$TARGET/root/tests/dsi-video"
	cp -a "$K/dsi-video/." "$TARGET/root/tests/dsi-video/"
else
	rm -f "$TARGET/root/tests/dsi-video/run.sh" \
		"$TARGET/root/tests/dsi-video/video-overlay.ko" \
		"$TARGET/root/tests/dsi-video/video-probe.ko"
fi
if [ -d "$K/modules/lib/modules" ]; then
	rm -rf "$TARGET/lib/modules"
	mkdir -p "$TARGET/lib/modules"
	cp -a "$K/modules/lib/modules/." "$TARGET/lib/modules/"
	rm -f "$TARGET"/lib/modules/*/build "$TARGET"/lib/modules/*/source
	echo ">> kernel modules from ${K#/work/}: $(ls "$TARGET/lib/modules")"
else
	echo "!! no $K/modules: the image keeps buildroot's own kernel"
fi

# Advertise the system hostname in DHCP requests.
if [ -f "$TARGET/etc/dhcpcd.conf" ]; then
	sed -i 's/^#hostname$/hostname/' "$TARGET/etc/dhcpcd.conf"
fi

if [ -d /work/local/rootfs-overlay ]; then
	# a directory there replaces a symlink in the target (/etc/dropbear
	# links to /var/run/dropbear: keeping the host key makes it a directory)
	(cd /work/local/rootfs-overlay && find . -mindepth 1 -type d) | while read -r d; do
		if [ -L "$TARGET/$d" ]; then rm "$TARGET/$d"; fi
	done
	cp -a /work/local/rootfs-overlay/. "$TARGET/"
	echo ">> local/rootfs-overlay: $(cd /work/local/rootfs-overlay && find . -type f | tr '\n' ' ')"
fi
