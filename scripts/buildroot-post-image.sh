#!/bin/sh
# Buildroot post-image hook, after buildroot_bouffalo's post-build.sh (which
# makes the boot scripts and copies extlinux/ but cannot find genimage.sh
# with O= outside the buildroot tree): put our kernel's Image and DTB on
# the boot partition and make sdcard.img.
set -e
K=/work/out/kernel${KTREE#linux}
if [ -f "$K/Image" ]; then
	cp "$K/Image" "$BINARIES_DIR/Image"
	cp "$K"/*.dtb "$BINARIES_DIR/"
	echo ">> boot partition: Image + DTB from ${K#/work/}"
fi
/work/src/buildroot/support/scripts/genimage.sh -c "$BR2_EXTERNAL_BOUFFALO_BR_PATH/board/pine64/ox64/genimage.cfg"
