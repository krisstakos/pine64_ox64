#!/usr/bin/env bash
# Download the prebuilt OpenBouffalo release (lowload, bl808-firmware.bin, SD image)
# into out/prebuilt/<variant>/ for a quick first boot or comparison. Runs in the container.
set -euo pipefail
TAG=${TAG:-v1.0.1}
VARIANT=${1:-pine64_ox64_full_defconfig}
D=/work/out/prebuilt/$VARIANT
mkdir -p "$D" && cd "$D"
url=https://github.com/openbouffalo/buildroot_bouffalo/releases/download/$TAG/bl808-linux-$VARIANT.tar.gz
echo ">> $url"
curl -fL --retry 3 -o release.tar.gz "$url"
tar -xzf release.tar.gz --no-same-owner
# flatten whatever directory layout the tarball has
find . -mindepth 2 -type f -exec mv -n {} . \;
find . -mindepth 1 -type d -empty -delete
ls -la
