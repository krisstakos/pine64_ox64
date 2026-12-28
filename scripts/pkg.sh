#!/usr/bin/env bash
# ./ox64 pkg: build buildroot packages (and kernel options) and install them
# on the running board over SSH, without reflashing.
#
#   ./ox64 pkg search <term>
#   ./ox64 pkg install [-n] [--kernel] <package|CONFIG_X=m|y>...
#
# install:
#  1. adds packages to scripts/buildroot-pkg.config and kernel options to
#     scripts/kernel-pkg.config (the next SD image has them as well)
#  2. with kernel options or --kernel: rebuilds the $KTREE kernel + modules
#  3. rebuilds the image (buildroot builds only what is new)
#  4. takes the files of the packages and of everything they depend on
#     from out/images/rootfs.tar (plus /lib/modules after a kernel
#     change), asks the board which ones it lacks or has in another
#     version, and sends only those (tar over ssh). Existing /etc files
#     are never overwritten (board-local config); missing users/groups
#     are added; depmod runs after new modules.
#  5. if the kernel image itself changed (System.map differs), modules may
#     not load into the running kernel: --kernel also installs Image + DTB
#     (also for kernel source changes alone: ./ox64 pkg install --kernel)
#     to /boot (takes effect after a reboot).
#  -n: build and show what would be sent, send nothing.
#
# Environment: OX64_HOST (board address, default: local/board-host), SSHPASS
# (root password, used through sshpass -e when set; otherwise ssh keys),
# KTREE (kernel tree, default: local/ktree or linux), CONSOLE_BAUD (default 115200).
set -euo pipefail
TOP="$(cd "$(dirname "$(readlink -f "$0")")/.." && pwd)"
HOST=${OX64_HOST:-$(cat "$TOP/local/board-host" 2>/dev/null || true)}
export KTREE=${KTREE:-$(cat "$TOP/local/ktree" 2>/dev/null || echo linux)}
export CONSOLE_BAUD=${CONSOLE_BAUD:-115200}
KOUT=$TOP/out/kernel-build${KTREE#linux}
KDEST=$TOP/out/kernel${KTREE#linux}
WORK=$TOP/out/pkg
die() { echo "!! $*" >&2; exit 1; }

board() {
	local ssh=(ssh -o ConnectTimeout=10 -o StrictHostKeyChecking=accept-new "root@$HOST")
	if [ -n "${SSHPASS:-}" ]; then sshpass -e "${ssh[@]}" "$@"; else "${ssh[@]}" "$@"; fi
}

usage() { sed -n '2,27p' "$0" | sed 's/^# \{0,1\}//'; exit "${1:-0}"; }

cmd=${1:-help}; shift || true
case "$cmd" in
	search) exec "$TOP/ox64" run /work/scripts/pkg-build.sh search "$@" ;;
	install) ;;
	help|-h|--help) usage ;;
	*) usage 1 ;;
esac

dry=0 kernel_inst=0 pkgs=() kopts=()
for a in "$@"; do
	case "$a" in
		-n) dry=1 ;;
		--kernel) kernel_inst=1 ;;
		CONFIG_*=*) kopts+=("$a") ;;
		-*) usage 1 ;;
		*) pkgs+=("$a") ;;
	esac
done
[ ${#pkgs[@]} -gt 0 ] || [ ${#kopts[@]} -gt 0 ] || [ $kernel_inst = 1 ] || usage 1
mkdir -p "$WORK"

[ -n "$HOST" ] || die "set OX64_HOST or put the board address in local/board-host"

# the board must run the kernel release we build modules for
krel=$(board uname -r) || die "board $HOST not reachable over ssh"

"$TOP/ox64" run /work/scripts/pkg-build.sh prepare "${pkgs[@]}" "${kopts[@]}"

kchanged=0
if [ ${#kopts[@]} -gt 0 ] || [ $kernel_inst = 1 ]; then
	before=$(md5sum < "$KOUT/System.map")
	"$TOP/ox64" kernel build > "$WORK/kernel-build.log" 2>&1 \
		|| { tail -20 "$WORK/kernel-build.log"; die "kernel build failed (out/pkg/kernel-build.log)"; }
	[ "$(md5sum < "$KOUT/System.map")" = "$before" ] || kchanged=1
	brel=$(cat "$KOUT/include/config/kernel.release")
	[ "$brel" = "$krel" ] || die "built kernel $brel, board runs $krel"
fi

echo ">> building the image (log: out/pkg/buildroot.log)"
"$TOP/ox64" buildroot > "$WORK/buildroot.log" 2>&1 \
	|| { tail -20 "$WORK/buildroot.log"; die "image build failed (out/pkg/buildroot.log)"; }
grep -a '^>> .* changed: rebuilding' "$WORK/buildroot.log" || true

: > "$WORK/paths"
if [ ${#pkgs[@]} -gt 0 ]; then
	"$TOP/ox64" run /work/scripts/pkg-build.sh paths /work/out/pkg/paths "${pkgs[@]}"
fi
[ ${#kopts[@]} -eq 0 ] && [ $kernel_inst = 0 ] || echo "./lib/modules/$krel/" >> "$WORK/paths"

# What the board needs: compare the rootfs.tar entries with the board's files
python3 - "$TOP/out/images/rootfs.tar" "$WORK" <<'EOF'
import hashlib, sys, tarfile
tar, work = sys.argv[1:]
want = [l.strip() for l in open(work + "/paths") if l.strip()]
exact = {w for w in want if not w.endswith("/")}
dirs = tuple(w for w in want if w.endswith("/"))
man = open(work + "/manifest", "w")
with tarfile.open(tar) as t:
    for m in t:
        n = m.name if m.name.startswith("./") else "./" + m.name
        if not (n in exact or n.startswith(dirs)):
            continue
        if m.isfile():
            man.write("F %s %s\n" % (hashlib.md5(t.extractfile(m).read()).hexdigest(), n[1:]))
        elif m.issym():
            man.write("L %s %s\n" % (m.linkname, n[1:]))
    for f in ("etc/passwd", "etc/group"):
        open("%s/%s" % (work, f.split("/")[1]), "wb").write(t.extractfile("./" + f).read())
EOF
echo ">> $(wc -l < "$WORK/manifest") rootfs entries belong to these packages, asking the board"

# Board side: print the paths that are missing or differ. /etc files that
# exist are left alone (local config).
board 'while read -r k v p; do
	case "$p" in /etc/*) [ -e "$p" ] || [ -L "$p" ] && continue ;; esac
	if [ "$k" = F ]; then
		[ -f "$p" ] && [ ! -L "$p" ] && [ "$(md5sum < "$p")" = "$v  -" ] && continue
	else
		[ "$(readlink "$p" 2>/dev/null)" = "$v" ] && continue
	fi
	echo "$p"
done' < "$WORK/manifest" > "$WORK/send"
n=$(wc -l < "$WORK/send")
echo ">> board needs $n files"
[ "$n" -eq 0 ] || sed 's/^/   /' "$WORK/send" | head -40
[ "$n" -le 40 ] || echo "   ... ($n total, list in out/pkg/send)"

# users and groups the packages need that the board lacks
board 'cat /etc/passwd' > "$WORK/board-passwd"
board 'cat /etc/group' > "$WORK/board-group"
newu=$(awk -F: 'NR == FNR { have[$1] = 1; next } !have[$1]' "$WORK/board-passwd" "$WORK/passwd")
newg=$(awk -F: 'NR == FNR { have[$1] = 1; next } !have[$1]' "$WORK/board-group" "$WORK/group")
[ -z "$newu$newg" ] || echo ">> new users/groups: $(cut -d: -f1 <<<"$newu$newg" | xargs)"

if [ $kernel_inst = 0 ] && [ $kchanged = 1 ]; then
	echo "!! the kernel image changed too (System.map differs): new modules may not load into"
	echo "   the running kernel. Rerun with --kernel to install Image + DTB, then reboot."
fi
if [ $dry = 1 ]; then echo ">> -n: nothing sent"; exit 0; fi

if [ "$n" -gt 0 ]; then
	python3 - "$TOP/out/images/rootfs.tar" "$WORK/send" <<'EOF' | board 'tar -xf - -C /'
import sys, tarfile
src, lst = sys.argv[1:]
need = {"." + l.rstrip("\n") for l in open(lst) if l.strip()}
with tarfile.open(src) as t, tarfile.open(fileobj=sys.stdout.buffer, mode="w|") as o:
    for m in t:
        n = m.name if m.name.startswith("./") else "./" + m.name
        if n in need:
            m.uid = m.gid = 0
            m.uname = m.gname = "root"
            o.addfile(m, t.extractfile(m) if m.isfile() else None)
EOF
	echo ">> sent $n files"
fi
if [ -n "$newg" ]; then printf '%s\n' "$newg" | board 'cat >> /etc/group'; fi
if [ -n "$newu" ]; then
	printf '%s\n' "$newu" | board 'while IFS=: read -r u r; do echo "$u:$r" >> /etc/passwd; echo "$u:*:::::::" >> /etc/shadow; done'
fi
if grep -q "^/lib/modules/" "$WORK/send"; then board "depmod -a $krel" && echo ">> depmod done"; fi
if [ $kernel_inst = 1 ]; then
	for f in Image bl808-pine64-ox64.dtb; do
		board "cp /boot/$f /boot/$f.pre-pkg 2>/dev/null; cat > /boot/$f.new && mv /boot/$f.new /boot/$f" < "$KDEST/$f"
	done
	board sync
	echo ">> new Image + DTB in /boot (old ones: *.pre-pkg); reboot to use them"
fi
grep -E '^/etc/init.d/S' "$WORK/send" | while read -r s; do echo ">> new init script $s: runs at boot (start it now: $s start)"; done || true
board sync
echo ">> done"
