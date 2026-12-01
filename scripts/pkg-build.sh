#!/usr/bin/env bash
# Container side of `./ox64 pkg` (scripts/pkg.sh runs the board side).
#   pkg-build.sh search <term>             buildroot packages matching <term>
#   pkg-build.sh prepare <pkg|CONFIG_X=v>... add them to the fragments, apply
#                                          the kernel options to $KTREE's build
#   pkg-build.sh paths <out> <pkg>...      files of <pkg> + its dependencies in
#                                          the rootfs (and the kernel modules)
# Packages go to scripts/buildroot-pkg.config and kernel options to
# scripts/kernel-pkg.config, so the next full image has them too.
set -euo pipefail
BR=/work/src/buildroot
EXT=/work/src/buildroot_bouffalo
OUT=/work/out/buildroot
BFRAG=/work/scripts/buildroot-pkg.config
KFRAG=/work/scripts/kernel-pkg.config
KSRC=/work/src/$KTREE
KOUT=/work/out/kernel-build${KTREE#linux}

brmake() { make -C "$BR" O="$OUT" BR2_EXTERNAL="$EXT" "$@"; }
kmake() { make -C "$KSRC" O="$KOUT" ARCH=riscv CROSS_COMPILE=riscv64-linux-gnu- "$@"; }
die() { echo "!! $*" >&2; exit 1; }

# buildroot package directories (package name = directory name)
pkg_dirs() { find "$BR/package" "$EXT/package" -mindepth 2 -maxdepth 2 -name '*.mk' -printf '%h\n' 2>/dev/null; }
pkg_dir() { pkg_dirs | awk -F/ -v p="$1" '$NF == p' | head -1; }
pkg_sym() { echo "BR2_PACKAGE_$(tr 'a-z-.' 'A-Z__' <<<"$1")"; }

search() {
	local t=${1:?search term} d prompt sym
	for d in $(pkg_dirs | sort -t/ -k6); do
		[ -f "$d/Config.in" ] || continue
		prompt=$(grep -m1 -E '^\s*bool "' "$d/Config.in" | sed -E 's/^\s*bool "(.*)"/\1/') || true
		sym=$(pkg_sym "$(basename "$d")")
		if grep -qi -- "$t" <<<"$(basename "$d") $prompt"; then
			printf '%-24s %-40s %s\n' "$(basename "$d")" "$prompt" \
				"$(grep -q "^$sym=y" "$OUT/.config" 2>/dev/null && echo '[in image]')"
		fi
	done
}

# set SYM=VAL in fragment file $1, replacing an earlier value
frag_set() {
	local f=$1 sym=$2 val=$3
	[ -f "$f" ] || printf '# Added by ./ox64 pkg install (scripts/pkg.sh). Applied on top of the\n# other fragments by the image build; edit or delete lines freely.\n' > "$f"
	sed -i "/^$sym=/d; /^# $sym is not set/d" "$f"
	echo "$sym=$val" >> "$f"
}

prepare() {
	local a sym val d kopts=()
	for a in "$@"; do
		case "$a" in
		CONFIG_*=*)
			sym=${a%%=*}; val=${a#*=}
			grep -rqE "^\s*(menu)?config ${sym#CONFIG_}\s*$" --include='Kconfig*' "$KSRC" \
				|| die "$sym: no such kernel option in $KTREE"
			frag_set "$KFRAG" "$sym" "$val"; kopts+=("$sym=$val") ;;
		*)
			d=$(pkg_dir "$a")
			if [ -z "$d" ]; then
				echo "!! no buildroot package '$a'. Close matches:" >&2
				search "$a" >&2 || true
				exit 1
			fi
			sym=$(pkg_sym "$a")
			grep -qE "^\s*config $sym\s*$" "$d/Config.in" || die "$a: $sym not in $d/Config.in"
			frag_set "$BFRAG" "$sym" y ;;
		esac
	done
	if [ ${#kopts[@]} -gt 0 ]; then
		[ -f "$KOUT/.config" ] || die "$KOUT/.config missing: build the kernel once first"
		cat "$KFRAG" >> "$KOUT/.config"
		kmake -s olddefconfig 2>&1 | { grep -v "warning: override: reassigning" || true; } >&2
		for a in "${kopts[@]}"; do
			sym=${a%%=*}; val=${a#*=}
			if [ "$val" = n ]; then
				grep -q "^$sym=" "$KOUT/.config" && die "$sym=n did not stick (selected by another option)"
			else
				grep -qx "$sym=$val" "$KOUT/.config" || die "$a did not stick (unmet dependency?): $(grep -E "^(# )?$sym[= ]" "$KOUT/.config")"
			fi
		done
		echo ">> kernel options set in ${KOUT#/work/}/.config: ${kopts[*]}"
	fi
}

# rootfs paths owned by the packages and everything they depend on
paths() {
	local out=$1 p deps all=() list=$OUT/build/packages-file-list.txt
	shift
	for p in "$@"; do
		deps=$(brmake -s --no-print-directory "$p-show-recursive-depends" 2>/dev/null) \
			|| die "$p-show-recursive-depends failed"
		all+=("$p" $deps)
	done
	printf '%s\n' "${all[@]}" | grep -vE '^(host-|toolchain|skeleton)' | sort -u > "$out.pkgs"
	awk -F, 'NR == FNR { want[$1] = 1; next } want[$1] { print $2 }' "$out.pkgs" "$list" | sort -u > "$out"
	echo ">> $(wc -l < "$out.pkgs") packages ($(tr '\n' ' ' < "$out.pkgs")), $(wc -l < "$out") files"
}

cmd=${1:-}; shift || true
case "$cmd" in
	search) search "$@" ;;
	prepare) prepare "$@" ;;
	paths) paths "$@" ;;
	*) die "usage: pkg-build.sh search <term> | prepare <pkg|CONFIG_X=v>... | paths <out> <pkg>..." ;;
esac
