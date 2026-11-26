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

what="${1:-all}"
case "$what" in
  all|buildroot)
    clone_or_update buildroot        "$BUILDROOT_URL"  "$BUILDROOT_REF"
    clone_or_update buildroot_bouffalo "$BR_BOUFFALO_URL" "$BR_BOUFFALO_REF"
    ;;&
  all|lowload)
    clone_or_update OBLFR            "$OBLFR_URL"      "$OBLFR_REF"
    clone_or_update bl_mcu_sdk       "$BL_SDK_URL"     "$BL_SDK_REF"
    ;;&
  all|linux)
    clone_or_update linux            "$LINUX_URL"      master --filter=blob:none
    ;;
esac
echo ">> sources ready in src/"
