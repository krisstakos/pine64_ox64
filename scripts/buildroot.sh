#!/usr/bin/env bash
# OpenBouffalo buildroot build. Runs inside the container.
#   buildroot.sh build [defconfig]   configure (if needed) + full build, copy images to out/images
#   buildroot.sh make <args>         raw make in the buildroot tree
set -euo pipefail
BR=/work/src/buildroot
EXT=/work/src/buildroot_bouffalo
OUT=/work/out/buildroot          # buildroot O= directory (keeps src/buildroot clean)
[ -d "$BR" ] && [ -d "$EXT" ] || /work/scripts/fetch.sh buildroot
mkdir -p "$BR2_DL_DIR" "$OUT"

brmake() { make -C "$BR" O="$OUT" BR2_EXTERNAL="$EXT" "$@"; }

# Packages newer than the pinned buildroot ships, built through buildroot's
# <PKG>_OVERRIDE_SRCDIR ($OUT/local.mk) so src/buildroot stays untouched.
# Patches come from scripts/buildroot-patches/<pkg>/.
#
# wpa_supplicant: 2.10 cannot offload SAE to the driver. The bflb Wi-Fi
# firmware runs its own supplicant and takes only the passphrase, not a
# WPA2 PMK, so SAE offload (2.11+) is the only way wpa_supplicant can
# connect through it.
WPAS_VER=2.11
WPAS_SHA256=912ea06f74e30a8e36fbb68064d6cdff218d8d591db0fc5d75dee6c81ac7fc0a
override_packages() {
    local tgz="$BR2_DL_DIR/wpa_supplicant/wpa_supplicant-$WPAS_VER.tar.gz"
    local src="$OUT/override/wpa_supplicant-$WPAS_VER"
    local pdir=/work/scripts/buildroot-patches/wpa_supplicant p
    if [ ! -f "$src/.ox64_patched" ]; then
        mkdir -p "$(dirname "$tgz")" "$OUT/override"
        [ -f "$tgz" ] || wget -nv -O "$tgz" "https://w1.fi/releases/$(basename "$tgz")"
        echo "$WPAS_SHA256  $tgz" | sha256sum -c --quiet - || { rm -f "$tgz"; exit 1; }
        rm -rf "$src"
        tar -xzf "$tgz" -C "$OUT/override"
        for p in "$pdir"/*.patch; do patch -d "$src" -p1 -s < "$p"; done
        touch "$src/.ox64_patched"
    fi
    local mk="WPA_SUPPLICANT_OVERRIDE_SRCDIR = $src"
    if ! grep -qxF "$mk" "$OUT/local.mk" 2>/dev/null; then
        echo "$mk" > "$OUT/local.mk"
        # drop the build of the version buildroot ships
        [ ! -f "$OUT/.config" ] || brmake wpa_supplicant-dirclean
    fi
}

case "${1:-build}" in
  build)
    defconfig="${2:-pine64_ox64_full_defconfig}"
    if [ ! -f "$OUT/.config" ] || [ "$(cat "$OUT/.ox64_defconfig" 2>/dev/null)" != "$defconfig" ]; then
        # Buildroot neither removes deselected packages nor rebuilds changed
        # ones, so another package set needs a clean build.
        if [ -d "$OUT/build" ]; then
            echo ">> package set changed to $defconfig: starting a clean build"
            brmake clean
        fi
        rm -f "$OUT/.ox64_fragment" "$OUT"/.ox64_patches_*
        # buildroot_bouffalo's defconfigs (since Oct 2023) use the RISC-V ISA option
        # names of buildroot >= 2023.02 (BR2_RISCV_ISA_RVM ...). On the pinned
        # 2022.11.x those are hidden and silently dropped, which yields an lp64
        # soft-float userspace that cannot link against the lp64d Xuantie toolchain.
        # Translate them to the 2022.11 names (BR2_RISCV_ISA_CUSTOM_RVM ...).
        src="$EXT/configs/$defconfig"
        if [ -f "$src" ] && grep -q '^config BR2_RISCV_ISA_CUSTOM_RVM' "$BR/arch/Config.in.riscv"; then
            sed -E 's/^BR2_RISCV_ISA_RV([MAFDC])=y/BR2_RISCV_ISA_CUSTOM_RV\1=y/' "$src" > "$OUT/ox64_defconfig"
            brmake defconfig BR2_DEFCONFIG="$OUT/ox64_defconfig"
        else
            brmake "$defconfig"
        fi
        for opt in $(grep -oE '^BR2_RISCV_ABI_[A-Z0-9]+' "${src:-/dev/null}" 2>/dev/null); do
            grep -q "^$opt=y" "$OUT/.config" || { echo "!! $opt from $defconfig was dropped by kconfig"; exit 1; }
        done
        echo "$defconfig" > "$OUT/.ox64_defconfig"
    fi
    # The container runs as root inside a rootless-Docker user namespace.
    # tar as root restores the archived owners, and uids outside the
    # namespace (e.g. perl's tarball, uid 197609) fail with EINVAL.
    if [ "$(id -u)" = 0 ] && ! grep -q '^BR2_TAR_OPTIONS=".*--no-same-owner' "$OUT/.config"; then
        "$BR/utils/config" --file "$OUT/.config" --set-str BR2_TAR_OPTIONS "--no-same-owner"
        brmake olddefconfig
    fi
    # Our package additions (scripts/buildroot-ox64.config), re-applied
    # whenever the fragment changes. Buildroot then builds only what's new.
    # scripts/buildroot-pkg.config holds the packages `./ox64 pkg install` added.
    frags=(/work/scripts/buildroot-ox64.config)
    [ -f /work/scripts/buildroot-pkg.config ] && frags+=(/work/scripts/buildroot-pkg.config)
    sum=$(cat "${frags[@]}" | md5sum | cut -d' ' -f1)
    if [ "$(cat "$OUT/.ox64_fragment" 2>/dev/null)" != "$sum" ]; then
        cp "$OUT/.config" "$OUT/.config.pre-fragment"
        cat "${frags[@]}" >> "$OUT/.config"
        brmake olddefconfig
        for opt in $(grep -ohE '^BR2_[A-Z0-9_]+=y' "${frags[@]}" | cut -d= -f1); do
            grep -q "^$opt=y" "$OUT/.config" || { echo "!! $opt from ${frags[*]##*/} was dropped by kconfig"; exit 1; }
        done
        # Buildroot does not rebuild a package whose options changed (a new
        # package can select options of one already built, e.g. util-linux
        # libraries): dirclean the packages that define a changed option.
        for opt in $(diff <(grep -E '^(# )?BR2_PACKAGE_' "$OUT/.config.pre-fragment" | sort) \
                          <(grep -E '^(# )?BR2_PACKAGE_' "$OUT/.config" | sort) \
                     | grep -oE '^[<>] (# )?BR2_PACKAGE_[A-Z0-9_]+' | grep -oE 'BR2_PACKAGE_[A-Z0-9_]+' | sort -u); do
            cfg=$(grep -rlE "^\s*config $opt\s*$" --include='Config.in*' "$BR/package" "$EXT/package" 2>/dev/null | head -1) || true
            [ -n "$cfg" ] || continue
            pkg=$(basename "$(dirname "$cfg")")
            if [ "$opt" != "BR2_PACKAGE_$(tr 'a-z-.' 'A-Z__' <<<"$pkg")" ] && ls -d "$OUT/build/$pkg-"* >/dev/null 2>&1; then
                echo ">> $opt changed: rebuilding $pkg"
                brmake "$pkg-dirclean"
            fi
        done
        echo "$sum" > "$OUT/.ox64_fragment"
    fi
    override_packages
    # Buildroot patches a package only when it unpacks it: start a package
    # over when its patches in scripts/buildroot-patches/global change.
    for d in /work/scripts/buildroot-patches/global/*/; do
        pkg=$(basename "$d"); stamp=$OUT/.ox64_patches_$pkg
        sum=$(cat "$d"*.patch | md5sum | cut -d' ' -f1)
        if [ "$(cat "$stamp" 2>/dev/null)" != "$sum" ]; then
            if ls -d "$OUT/build/$pkg-"* >/dev/null 2>&1; then
                echo ">> patches for $pkg changed: rebuilding it"
                brmake "$pkg-dirclean"
            fi
            echo "$sum" > "$stamp"
        fi
    done
    brmake -j"$(nproc)"
    mkdir -p /work/out/images
    # for flash.sh, see lowload.sh
    sed -n 's/^FW_TEXT_START=//p' "$OUT"/build/opensbi-*/platform/generic/objects.mk \
        | tr 'A-F' 'a-f' > /work/out/images/opensbi-addr
    cp -v "$OUT"/images/{Image,*.dtb,fw_jump.bin,u-boot.bin,bl808-firmware.bin,sdcard.img,boot.scr,rootfs.ext4,rootfs.tar} \
        /work/out/images/ 2>/dev/null || true
    echo ">> images in out/images (sdcard.img, bl808-firmware.bin, ...)"
    ;;
  make)
    shift; brmake "$@" ;;
  *) echo "usage: $0 build [defconfig] | make <args>"; exit 1 ;;
esac
