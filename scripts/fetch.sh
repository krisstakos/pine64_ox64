#!/usr/bin/env bash
# Clone or update sources into /work/src. Runs inside the container.
set -euo pipefail
. /work/scripts/versions.sh
cd /work/src 2>/dev/null || { mkdir -p /work/src && cd /work/src; }
git config --global --add safe.directory '*'

# clone_or_update <dir> <url> <ref> [extra clone args...]
clone_or_update() {
    local dir=$1 url=$2 ref=$3; shift 3
    # pinned commit SHA: shallow-fetch exactly that commit
    if [[ "$ref" =~ ^[0-9a-f]{40}$ ]]; then
        if [ "$(git -C "$dir" rev-parse HEAD 2>/dev/null)" = "$ref" ]; then
            echo ">> $dir already at ${ref:0:12}"; return 0
        fi
        echo ">> fetching $dir @ ${ref:0:12}"
        [ -d "$dir/.git" ] || { git init -q "$dir"; git -C "$dir" remote add origin "$url"; }
        git -C "$dir" fetch -q --depth 1 origin "$ref"
        git -C "$dir" checkout -q --detach FETCH_HEAD
        git -C "$dir" submodule update -q --init --recursive --depth 1 || true
        return 0
    fi
    if [ ! -d "$dir/.git" ]; then
        echo ">> cloning $dir ($ref)"
        git clone "$@" "$url" "$dir"
    else
        echo ">> updating $dir"
        git -C "$dir" fetch --tags origin
    fi
    # only move the checkout if the tree is clean (do not clobber your work)
    if git -C "$dir" diff --quiet && git -C "$dir" diff --cached --quiet; then
        git -C "$dir" checkout -q "$ref" 2>/dev/null || git -C "$dir" checkout -q "origin/$ref"
        git -C "$dir" symbolic-ref -q HEAD >/dev/null && git -C "$dir" pull -q --ff-only || true
    else
        echo "   $dir has local changes, leaving checkout alone"
    fi
}

# The kernel: mainline plus our branches from kernel/ox64-kernel.bundle.
# The bundle holds only what we added on top of $LINUX_BASE.
#   refs/remotes/ox64/<topic>  what the bundle has, updated on every fetch
#   ox64/<topic>               your local branch: created if missing, moved
#                              only if that loses no commit of yours
# LINUX_SHALLOW=1: take only the base commit (about 250 MB instead of 4 GB).
# Enough to build and to work on a topic; not to rebase onto newer mainline.
fetch_linux() {
    local bundle=/work/kernel/ox64-kernel.bundle fresh= b l
    if [ ! -e linux/.git ]; then
        fresh=1
        if [ "${LINUX_SHALLOW:-0}" = 1 ]; then
            echo ">> fetching mainline Linux @ ${LINUX_BASE:0:12} (shallow)"
            git init -q linux
            git -C linux remote add origin "$LINUX_URL"
            git -C linux fetch -q --depth 1 origin "$LINUX_BASE"
            git -C linux update-ref refs/remotes/origin/master "$LINUX_BASE"
        else
            echo ">> cloning mainline Linux"
            git clone --no-checkout "$LINUX_URL" linux
        fi
    elif [ "$(git -C linux rev-parse --is-shallow-repository)" = false ]; then
        echo ">> updating mainline Linux"
        git -C linux fetch -q --tags origin
    fi
    [ -f "$bundle" ] || { echo "!! no $bundle: mainline only, no BL808 drivers"; return 0; }
    git -C linux fetch -q "$bundle" '+refs/heads/ox64/*:refs/remotes/ox64/*'
    for b in $(git -C linux for-each-ref --format='%(refname:lstrip=3)' refs/remotes/ox64/); do
        l=ox64/$b
        if ! git -C linux rev-parse -q --verify "refs/heads/$l" >/dev/null; then
            git -C linux branch -q --no-track "$l" "refs/remotes/ox64/$b"
        elif [ "$(git -C linux rev-parse "$l")" = "$(git -C linux rev-parse "refs/remotes/ox64/$b")" ]; then
            :
        elif git -C linux merge-base --is-ancestor "$l" "refs/remotes/ox64/$b"; then
            git -C linux fetch -q . "refs/remotes/ox64/$b:refs/heads/$l" 2>/dev/null \
                && echo "   $l updated" || echo "   $l is checked out: update it with git merge --ff-only refs/remotes/ox64/$b"
        elif ! git -C linux merge-base --is-ancestor "refs/remotes/ox64/$b" "$l"; then
            echo "   $l has commits of its own, left alone (new version: refs/remotes/ox64/$b)"
        fi
    done
    [ -z "$fresh" ] || git -C linux checkout -q ox64/integration
    echo ">> src/linux: on $(git -C linux branch --show-current), $(git -C linux for-each-ref refs/heads/ox64/ | wc -l) ox64/* branches"
}

what="${1:-all}"
case "$what" in
  all|buildroot|lowload|wifi-fw|linux) ;;
  *) echo "usage: fetch [all|buildroot|lowload|wifi-fw|linux]"; exit 1 ;;
esac
case "$what" in
  all|buildroot)
    clone_or_update buildroot        "$BUILDROOT_URL"  "$BUILDROOT_REF"
    clone_or_update buildroot_bouffalo "$BR_BOUFFALO_URL" "$BR_BOUFFALO_REF"
    ;;&
  all|lowload)
    clone_or_update OBLFR            "$OBLFR_URL"      "$OBLFR_REF"
    clone_or_update bl_mcu_sdk       "$BL_SDK_URL"     "$BL_SDK_REF"
    ;;&
  all|wifi-fw)
    mkdir -p ext
    clone_or_update ext/blwnet_xram  "$WIFI_FW_URL"    "$WIFI_FW_REF"
    ;;&
  all|linux)
    fetch_linux
    ;;
esac
echo ">> sources ready in src/"
