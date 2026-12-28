#!/usr/bin/env bash
# Kernel workflow for BL808 / Ox64. Runs inside the container.
#
# Mainline Linux has no Bouffalo Lab support. The OpenBouffalo patch stack
# (written for v6.5) is split into one topic branch per feature
# (scripts/topics.conf), forward-ported onto mainline, and merged into
# ox64/integration for building and booting.
set -euo pipefail
. /work/scripts/versions.sh
git config --global --add safe.directory '*'

# KTREE selects the kernel worktree: "linux" (default) or "linux-<topic>",
# so parallel work on several topics never shares a checkout or a build dir.
KTREE=${KTREE:-linux}
case "$KTREE" in linux|linux-*) ;; *) echo "!! KTREE must be linux or linux-<topic>"; exit 1 ;; esac
KSRC=/work/src/$KTREE
KOUT=/work/out/kernel-build${KTREE#linux}
DEST=/work/out/kernel${KTREE#linux}
PATCHES=/work/src/buildroot_bouffalo/board/pine64/ox64/patches/linux
DEFCONFIG=/work/src/buildroot_bouffalo/board/pine64/ox64/linux_defconfig
TOPICS=/work/scripts/topics.conf
REF_BRANCH=ox64-ref/openbouffalo-${LINUX_OB_BASE}
DTB=bouffalolab/bl808-pine64-ox64.dtb

kmake() { make -C "$KSRC" O="$KOUT" ARCH=riscv CROSS_COMPILE=riscv64-linux-gnu- "$@"; }
g() { git -C "$KSRC" "$@"; }

usage() {
cat <<EOF
./ox64 kernel <subcommand>

Branches (in src/linux):
  $REF_BRANCH   whole OpenBouffalo stack on $LINUX_OB_BASE (known-good reference)
  ox64/<topic>         one feature per branch (see scripts/topics.conf)
  ox64/integration     base + all ox64/* topics merged; this is what you build

  reference            create $REF_BRANCH
  topics [base] [topic...]
                       (re)create topic branches from the OpenBouffalo patches on
                       <base> (default origin/master). Existing branches are kept
                       unless FORCE=1. On a conflict the topic is skipped and listed;
                       rerun with that single topic to resolve it by hand.
  new-topic <name> [parent]
                       start a new feature branch ox64/<name> from the base (or ox64/<parent>)
  list                 show topic branches and how far ahead of base they are
  integrate            merge the ox64/* topics that ox64/integration lacks
  integrate --rebuild [base]
                       start ox64/integration over: base + merge of every topic.
                       You resolve all conflicts between topics again.
  bundle               write all ox64/* branches to kernel/ox64-kernel.bundle, the
                       file that carries them in this repository
  verify               build topics on $LINUX_OB_BASE and check they equal the reference

  worktree <topic> [parent]
                       check out ox64/<topic> (created from the base or ox64/<parent> if
                       missing) in its own worktree src/linux-<topic>; then build it with
                       KTREE=linux-<topic> ./ox64 kernel build  (-> out/kernel-<topic>/)
  checkpatch <topic>   run checkpatch.pl on the commits of ox64/<topic> (upstream readiness)
  config | menuconfig | build | check | make <args>
                       configure/build the checked-out tree -> out/kernel/
                       (KTREE=linux-<topic>: the worktree src/linux-<topic> -> out/kernel-<topic>/)
  console-baud <rate>  set the Linux console speed in out/kernel/*.dtb (e.g. 115200).
                       CONSOLE_BAUD=<rate> ./ox64 kernel build does the same on each
                       build. OpenSBI and U-Boot keep printing at 2000000.
  spidev               add a spidev on SPI1 (/dev/spidev0.0) to out/kernel/*ox64*.dtb,
                       from scripts/dts/ox64-spidev.dtso. ./ox64 kernel build does it
                       on each build unless SPIDEV=0.
EOF
}

ensure_sources() {
    [ -e "$KSRC/.git" ] || /work/scripts/fetch.sh linux
    [ -d "$PATCHES" ] || /work/scripts/fetch.sh buildroot
}

ensure_clean() {
    if [ -d "$KSRC/.git/rebase-apply" ] || ! g diff --quiet HEAD; then
        echo "!! src/linux has uncommitted changes or a git am in progress; finish or stash it first"; exit 1
    fi
}

# topic_line <topic> -> "<topic> <parent> <paths...>"
topic_line() { grep -E "^$1[[:space:]]" "$TOPICS"; }
all_topics() { grep -vE '^\s*(#|$)' "$TOPICS" | awk '{print $1}'; }

# patches that touch any of the given paths
patches_for() {
    local p f path
    for p in "$PATCHES"/*.patch; do
        for f in $(grep '^+++ b/' "$p" | sed 's|^+++ b/||'); do
            for path in "$@"; do
                if [[ "$f" == "$path" || "$f" == "$path"/* ]]; then echo "$p"; continue 3; fi
            done
        done
    done
}

# build_topic <topic> <base> <prefix>
build_topic() {
    local topic=$1 base=$2 prefix=$3 line parent paths start include=()
    line=$(topic_line "$topic") || { echo "unknown topic $topic"; return 1; }
    read -r _ parent paths <<<"$line"
    if [ "$parent" = "-" ]; then start=$base; else start=$prefix/$parent; fi
    if ! g rev-parse -q --verify "$start" >/dev/null; then
        echo "!! $prefix/$topic needs $start, which does not exist yet; skipping"
        FAILED+=("$topic"); return 0
    fi
    if g rev-parse -q --verify "$prefix/$topic" >/dev/null && [ "${FORCE:-0}" != 1 ]; then
        echo "   $prefix/$topic exists, keeping it (FORCE=1 to recreate)"; return 0
    fi
    for p in $paths; do include+=(--include="$p" --include="$p/*"); done
    mapfile -t pl < <(patches_for $paths)
    echo ">> $prefix/$topic: ${#pl[@]} patches onto $start"
    g checkout -q -B "$prefix/$topic" "$start"
    if ! g am -q -3 "${include[@]}" "${pl[@]}"; then
        if [ "${INTERACTIVE:-0}" = 1 ]; then
            echo "!! conflict in $prefix/$topic. Resolve in src/linux, then: git am --continue"
            exit 1
        fi
        g am --abort; g checkout -q "$start"; g branch -D "$prefix/$topic" >/dev/null
        FAILED+=("$topic")
    fi
}

# Topics that touch the same lines (e.g. a new compatible in a shared
# binding) conflict on every integrate. git rerere records a resolution the
# first time it is made by hand and replays it on later integrates.
rebuild_integration() {
    local base=$1 prefix=$2 b
    g config rerere.enabled true
    g config rerere.autoUpdate true
    g checkout -q -B "$prefix/integration" "$base"
    for b in $(g for-each-ref --format='%(refname:short)' "refs/heads/$prefix/" | grep -v "^$prefix/integration$"); do
        echo ">> merging $b"
        g merge -q --no-ff --no-edit -m "Merge topic $b" "$b" && continue
        if [ -z "$(g diff --name-only --diff-filter=U)" ]; then
            echo ">> $b: conflict resolved from the rerere cache"
            g commit -q --no-edit
        else
            echo "!! conflict merging $b into $prefix/integration. In src/linux:"
            echo "!!   fix the files, git add them, git commit --no-edit"
            echo "!!   (rerere records the fix), then rerun this command"
            exit 1
        fi
    done
}

# Merge only what ox64/integration lacks, so earlier conflict resolutions
# (which are commits there) stay.
integrate() {
    local b n=0
    if ! g rev-parse -q --verify refs/heads/ox64/integration >/dev/null; then
        rebuild_integration "${BASE:-origin/master}" ox64; return
    fi
    g config rerere.enabled true
    [ "$(g branch --show-current)" = ox64/integration ] || g checkout -q ox64/integration
    for b in $(g for-each-ref --format='%(refname:short)' refs/heads/ox64/ | grep -v '^ox64/integration$'); do
        g merge-base --is-ancestor "$b" HEAD && continue
        echo ">> merging $b"; n=$((n + 1))
        g merge -q --no-ff --no-edit -m "Merge topic $b" "$b" && continue
        echo "!! conflict merging $b into ox64/integration. In src/$KTREE:"
        echo "!!   fix the files, git add them, git commit --no-edit, then rerun: ./ox64 kernel integrate"
        exit 1
    done
    echo ">> $n topics merged"
}

case "${1:-help}" in
  reference)
    ensure_sources; ensure_clean
    if g rev-parse -q --verify "$REF_BRANCH" >/dev/null; then echo ">> $REF_BRANCH exists"; exit 0; fi
    g checkout -q -b "$REF_BRANCH" "$LINUX_OB_BASE"
    g am -q -3 "$PATCHES"/*.patch
    echo ">> $REF_BRANCH: $(g rev-list --count "$LINUX_OB_BASE..$REF_BRANCH") commits on $LINUX_OB_BASE"
    ;;
  topics)
    ensure_sources; ensure_clean
    base="${2:-origin/master}"; shift $(( $# >= 2 ? 2 : 1 ))
    prefix=${PREFIX:-ox64}
    FAILED=()
    topics=("$@"); [ ${#topics[@]} -gt 0 ] || mapfile -t topics < <(all_topics)
    [ ${#topics[@]} -eq 1 ] && INTERACTIVE=${INTERACTIVE:-1}
    for t in "${topics[@]}"; do build_topic "$t" "$base" "$prefix"; done
    if [ ${#FAILED[@]} -gt 0 ]; then
        echo "!! did not apply cleanly on $base: ${FAILED[*]}"
        echo "   forward-port each one by hand: ./ox64 kernel topics $base <topic>"
        exit 1
    fi
    echo ">> all topics applied on $base"
    ;;
  new-topic)
    ensure_clean
    name=${2:?name}; parent=${3:-}
    start=${parent:+ox64/$parent}; start=${start:-${BASE:-origin/master}}
    g checkout -b "ox64/$name" "$start"
    echo ">> on ox64/$name (from $start). Commit there, then ./ox64 kernel integrate"
    ;;
  list)
    base=${2:-origin/master}
    for b in $(g for-each-ref --format='%(refname:short)' refs/heads/ox64/ refs/heads/ox64-ref/); do
        printf '%-32s %4s commits ahead of %s\n' "$b" "$(g rev-list --count "$base..$b" 2>/dev/null || echo ?)" "$base"
    done
    ;;
  integrate)
    ensure_clean
    if [ "${2:-}" = --rebuild ]; then rebuild_integration "${3:-origin/master}" ox64; else integrate; fi
    echo ">> ox64/integration checked out; now: ./ox64 kernel build"
    ;;
  bundle)
    # Everything under ox64/* that mainline doesn't have, for publishing with
    # this repository. fetch.sh unpacks it.
    out=/work/kernel/ox64-kernel.bundle
    for b in $(g for-each-ref --format='%(refname:short)' refs/heads/ox64/); do
        g merge-base --is-ancestor "$LINUX_BASE" "$b" \
            || { echo "!! $b does not start from LINUX_BASE (scripts/versions.sh)"; exit 1; }
        g merge-base --is-ancestor "$b" ox64/integration \
            || { echo "!! $b is not in ox64/integration: run ./ox64 kernel integrate"; exit 1; }
    done
    mkdir -p "${out%/*}"
    g bundle create "$out" $(g for-each-ref --format='%(refname)' refs/heads/ox64/) "^$LINUX_BASE"
    n=$(g rev-list --count ox64/integration "^$LINUX_BASE")
    echo ">> ${out#/work/}: $(g for-each-ref refs/heads/ox64/ | wc -l) branches, $n commits, $(du -h "$out" | cut -f1)"
    ;;
  verify)
    ensure_sources; ensure_clean
    "$0" reference
    PREFIX=ox64-verify FORCE=1 INTERACTIVE=0 "$0" topics "$LINUX_OB_BASE"
    rebuild_integration "$LINUX_OB_BASE" ox64-verify
    if g diff --quiet "$REF_BRANCH" ox64-verify/integration; then
        echo ">> OK: topic split reproduces the OpenBouffalo tree exactly"
    else
        echo "!! topic split differs from reference:"; g diff --stat "$REF_BRANCH" ox64-verify/integration; exit 1
    fi
    ;;
  worktree)
    t=${2:?topic}; wt=/work/src/linux-$t; br=ox64/$t
    [ -e "$wt" ] && { echo "!! $wt exists"; exit 1; }
    if g rev-parse -q --verify "refs/heads/$br" >/dev/null; then
        g worktree add "$wt" "$br"
    else
        g worktree add -b "$br" "$wt" "${3:+ox64/}${3:-${BASE:-origin/master}}"
    fi
    # relative link: the same worktree then works on the host and in the container
    echo "gitdir: ../linux/.git/worktrees/linux-$t" > "$wt/.git"
    echo ">> src/linux-$t on $br; build with: KTREE=linux-$t ./ox64 kernel build"
    ;;
  checkpatch)
    t=${2:?topic}; base=${BASE:-origin/master}
    cd "$KSRC"
    for c in $(git rev-list --reverse "$base..ox64/$t"); do
        echo "=== $(git log -1 --format='%h %s' "$c")"
        git format-patch -1 --stdout "$c" | ./scripts/checkpatch.pl --no-tree -q - || true
    done
    ;;
  config)
    mkdir -p "$KOUT"
    cp "$DEFCONFIG" "$KOUT/.config"
    # mainline renamed SOC_* -> ARCH_* (v6.7); set both so either tree works
    if grep -q '^config ARCH_BOUFFALOLAB' "$KSRC/arch/riscv/Kconfig.socs" 2>/dev/null; then
        echo "CONFIG_ARCH_BOUFFALOLAB=y" >> "$KOUT/.config"
    fi
    # options for the drivers developed here (see scripts/kernel-ox64.config)
    cat /work/scripts/kernel-ox64.config >> "$KOUT/.config"
    # options added by `./ox64 pkg install CONFIG_X=m`
    [ ! -f /work/scripts/kernel-pkg.config ] || cat /work/scripts/kernel-pkg.config >> "$KOUT/.config"
    kmake olddefconfig
    # Kconfig drops options without a word: a parent menu is off, or this
    # branch lacks the driver (normal on a single topic).
    lost=
    for opt in $(cat /work/scripts/kernel-ox64.config /work/scripts/kernel-pkg.config 2>/dev/null | grep -E '^CONFIG_[A-Z0-9_]+='); do
        grep -qxF "$opt" "$KOUT/.config" || lost+=" $opt"
    done
    if [ -n "$lost" ]; then
        echo "!! not in this kernel ($(g branch --show-current)), check the parent option or the branch:"
        printf '!!   %s\n' $lost
    else
        echo ">> all options from scripts/kernel-*.config are set"
    fi
    ;;
  menuconfig) kmake menuconfig ;;
  build)
    [ -f "$KOUT/.config" ] || "$0" config
    kmake -j"$(nproc)" Image dtbs modules
    rm -rf "$DEST"; mkdir -p "$DEST"
    kmake INSTALL_MOD_PATH="$DEST/modules" modules_install >/dev/null
    cp "$KOUT/arch/riscv/boot/Image" "$DEST/"
    cp "$KOUT/arch/riscv/boot/dts/$DTB" "$DEST/" 2>/dev/null \
        || echo "!! $DTB not built (no BL808 DT in this tree?)"
    [ "${SPIDEV:-1}" = 0 ] || "$0" spidev
    [ -z "${CONSOLE_BAUD:-}" ] || "$0" console-baud "$CONSOLE_BAUD"
    if grep -Eq '^CONFIG_DRM_BL808_DSI=[my]$' "$KOUT/.config" &&
        [ -f "$DEST/bl808-pine64-ox64.dtb" ]; then
        /work/scripts/board/dsi-video/build.sh "$KSRC" "$KOUT" "$DEST/dsi-video"
    fi
    echo ">> kernel $(kmake -s kernelrelease) from $KTREE, branch $(g branch --show-current) -> ${DEST#/work/}"
    ls -la "$DEST"
    ;;
  check)
    kmake dt_binding_check DT_SCHEMA_FILES=bouffalolab || true
    kmake CHECK_DTBS=y "$DTB"
    ;;
  make) shift; kmake "$@" ;;
  console-baud)
    # A local test tweak, kept out of the kernel sources: upstream stays at
    # 2000000. earlycon=sbi is dropped because OpenSBI prints at the speed the
    # firmware set (2000000); the console replays the early log once it starts.
    rate=${2:?usage: console-baud <rate>}
    [[ "$rate" =~ ^[0-9]+$ ]] || { echo "rate must be a number"; exit 1; }
    for dtb in "$DEST"/*.dtb; do
        [ -f "$dtb" ] || { echo "no DTB in out/kernel, run ./ox64 kernel build"; exit 1; }
        args=$(fdtget "$dtb" /chosen bootargs)
        args=$(sed -E "s/console=ttyS0,[0-9]+/console=ttyS0,$rate/; s/ ?earlycon=sbi//" <<<"$args")
        fdtput -t s "$dtb" /chosen bootargs "$args"
        fdtput -t s "$dtb" /chosen stdout-path "serial0:${rate}n8"
        echo ">> $(basename "$dtb"): $args"
    done
    ;;
  spidev)
    # A local tweak like console-baud: userspace SPI without a fake device in
    # the kernel's DTS. The overlay targets the SPI1 node by path.
    ovl=/work/scripts/dts/ox64-spidev.dtso
    dtbo=$(mktemp --suffix=.dtbo)
    dtc -q -I dts -O dtb -o "$dtbo" "$ovl"
    found=
    for dtb in "$DEST"/*ox64*.dtb; do
        [ -f "$dtb" ] || continue
        found=1
        fdtoverlay -i "$dtb" -o "$dtb" "$dtbo"
        echo ">> $(basename "$dtb"): spidev on SPI1 ($(fdtget "$dtb" /soc/spi@30008000/spidev@0 compatible))"
    done
    rm -f "$dtbo"
    [ -n "$found" ] || { echo "no Ox64 DTB in ${DEST#/work/}, run ./ox64 kernel build"; exit 1; }
    ;;
  help|*) usage ;;
esac
