#!/bin/sh
# Makes the v3 that v4 is measured against: a throwaway worktree in build/v3_reference, at a commit of v3
# (default HEAD), with v4/compare/v3_every_tick.patch, and its binary build/v3_reference/src/torirs_ref.
#
#   v4/tools/build_v3_reference.sh [commit]
#
# Always from nothing (half a minute). It writes in that directory alone: OSRS-Content is an empty
# directory there, and the caches are links, which are only read (what a client derives from
# cache.osrsN goes beside it, to cache.osrsN.derived, here in the worktree).
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
REF="$ROOT/build/v3_reference"
COMMIT=$(git -C "$ROOT" rev-parse --verify "${1:-HEAD}^{commit}")

if [ -e "$REF" ]; then
    git -C "$ROOT" worktree remove --force "$REF"
fi
git -C "$ROOT" worktree add --quiet --detach "$REF" "$COMMIT"
git -C "$REF" apply "$ROOT/v4/compare/v3_every_tick.patch"
# digest.c is compiled from v4, as it is now: the reference compares it with v3's own at every tick.
mkdir -p "$REF/v4"
ln -s "$ROOT/v4/compare" "$REF/v4/compare"
for cache in "$ROOT"/cache.osrs2[0-9][0-9]; do
    ln -s "$cache" "$REF/$(basename "$cache")"
done
LOG="$REF/build_reference.log"
if ! make -C "$REF/src" -j"$(getconf _NPROCESSORS_ONLN)" OPT=1 PLATFORM_OBJ_BASE=build_ref \
    PLATFORM_TARGET=torirs_ref torirs_ref >"$LOG" 2>&1; then
    grep -n 'error:' "$LOG" | head -20
    echo "build_v3_reference: failed, see $LOG"
    exit 1
fi
echo "build_v3_reference: $REF/src/torirs_ref, v3 at $(git -C "$REF" log -1 --format='%h %s')"
