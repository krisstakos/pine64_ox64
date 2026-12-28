#!/usr/bin/env bash
# Build the Wi-Fi and Bluetooth firmware inside the ox64-dev container.
set -euo pipefail

src=$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)
ws=/work/cache/zephyr
out=/work/out/radio-coex
app=$src/firmware/radio-coex
bt=$src/firmware/bt-hci
hostap=$ws/modules/lib/hostap
sae_patch=$src/patches/hostap/0001-sme-respect-station-sae-offload.patch
acl_patch=$src/patches/zephyr/0001-bl808-size-acl-for-br-edr.patch
acl_rx_patch=$src/patches/zephyr/0002-bl808-release-acl-rx-when-host-pool-is-empty.patch
eapol_patch=$src/patches/zephyr/0003-bl808-resend-unacknowledged-eapol-frames.patch

apply_patch() {
    if ! git -C "$1" apply --reverse --check "$2" 2>/dev/null; then
        git -C "$1" apply "$2"
    fi
}

[ -f "$ws/env.sh" ] || "$src/scripts/bt-fw.sh" setup
cd "$ws"
. "$ws/env.sh"

fetch_modules() {
    west update --narrow -o=--depth=1 mbedtls tf-psa-crypto tf-psa-crypto-drivers hostap
}
[ -d modules/lib/hostap ] || [ "${1:-}" = setup ] || fetch_modules

case ${1:-build} in
setup)
    fetch_modules
    ;;
build|net)
    build_dir=$out/build
    image=$out/bl808-m0-coex
    config=()
    if [[ ${1:-build} == net ]]; then
        app=$src/firmware/coex-net
        build_dir=$out/linux-net-build
        image=$out/bl808-m0-coex-net
        config+=(-DCONFIG_ENTROPY_GENERATOR=y)
        # BL808 performs SAE during the firmware join, after the synthetic
        # authentication event used by the Zephyr station SME.
        apply_patch "$hostap" "$sae_patch"
        apply_patch "$ws/zephyr" "$acl_patch"
        apply_patch "$ws/zephyr" "$acl_rx_patch"
        apply_patch "$ws/zephyr" "$eapol_patch"
    fi
    modules="$ws/modules/hal/bouffalolab;$ws/modules/crypto/mbedtls"
    modules+=";$ws/modules/crypto/tf-psa-crypto;$ws/modules/crypto/tf-psa-crypto-drivers"
    modules+=";$ws/modules/lib/hostap"
    west build -b m1s_dock -d "$build_dir" "$app" -- \
        "${config[@]}" -DZEPHYR_MODULES="$modules" \
        -DEXTRA_CONF_FILE="$bt/ox64-m0-coproc.conf" \
        -DDTC_OVERLAY_FILE="$bt/ox64-m0-coproc.overlay;$bt/debug-console.overlay;$app/app.overlay"
    install -m 644 "$build_dir/zephyr/zephyr.bin" "$image.bin"
    install -m 644 "$build_dir/zephyr/zephyr.elf" "$image.elf"
    ;;
*)
    printf 'Usage: %s [setup|build|net]\n' "$0" >&2
    exit 2
    ;;
esac
