#!/bin/sh
# walk.sh <client>: the 64 MB client (manifests/manifest_rs289lc_64mb.ini, with lowmem=0: the
# owner's 64 MB are those) walked through eight areas with no server, over the rev-254 cache of
# this repository, and the most memory it ever has from malloc held against PEAK_MB. About 20
# seconds. The figure is a 64-bit one of a cache one revision older, so it is none of the 64 MB:
# it says when a change takes more, the day it does (what 32-bit Windows shows is taller by its
# image, its stacks and the holes in its heap). It is one client's, on one system: macOS.
#
# PEAK_MB is what the client takes today and half a megabyte. Lower it with every saving.
set -eu
PEAK_MB=${PEAK_MB:-65.5}

[ $# -eq 1 ] || { echo "usage: walk.sh <client>"; exit 2; }
BIN=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
OUT=$(mktemp -d "${TMPDIR:-/tmp}/mem64.XXXXXX")
trap 'rm -rf "$OUT"' EXIT

# The 289 world's client, but for where its cache comes from and what it logs in to.
awk -v root="$ROOT" '
    /^\[/ { section = $0; drop = section ~ /^\[(net:boot|derived:)/; if( !drop ) print; next }
    drop { next }
    section == "[cache:boot]" && /^source=/ { print "dir=" root "/cache254.lostcity"; next }
    section == "[cache:boot]" && /^revision=/ { print "revision=254"; next }
    /^client_revconfig=/ { print "client_revconfig=" root "/revconfig/rs245_2lc/client_revconfig_rs245_2lc.ini"; next }
    { sub(/=\.\.\//, "=" root "/"); sub(/^lowmem=1$/, "lowmem=0"); print }
' "$ROOT/manifests/manifest_rs289lc_64mb.ini" > "$OUT/mem64.ini"
grep -q '^lowmem=0$' "$OUT/mem64.ini" || { echo "mem64: FAIL: the manifest does not say lowmem=1 any more"; exit 1; }

if [ "$(uname)" = Darwin ]; then
    cc -O2 -dynamiclib -o "$OUT/shim" "$ROOT/tools/mem64/peak_shim.c"
    PRELOAD="DYLD_INSERT_LIBRARIES=$OUT/shim"
else
    cc -O2 -shared -fPIC -o "$OUT/shim" "$ROOT/tools/mem64/peak_shim.c"
    PRELOAD="LD_PRELOAD=$OUT/shim"
fi
printf '[preferences]\nversion=1\n' > "$OUT/prefs.ini"
: > "$OUT/plugin_prefs.ini"
cd "$ROOT"
env SDL_AUDIODRIVER=dummy SDL_VIDEODRIVER=dummy TORIRS_WINDOW_HIDDEN=1 TORIRS_WORLD_DIGEST=1 \
    TORIRS_WORLD_MAP=50,50 TORIRS_WORLD_JOB_WALK_EVERY=60 TORIRS_MAX_FRAMES=600 \
    TORIRS_WORLD_JOB_WALK="400,404;407,404;420,404;401,428;408,430;396,432;371,427;400,404" \
    TORIRS_DERIVED_DIR="$OUT" TORIRS_PREFS="$OUT/prefs.ini" TORIRS_PLUGIN_PREFS="$OUT/plugin_prefs.ini" \
    MEM64_PEAK_OUT="$OUT/peak" "$PRELOAD" \
    "$BIN" --manifest "$OUT/mem64.ini" --soft3d --window 765x503 > "$OUT/log" 2>&1 ||
    { echo "mem64: FAIL: the client ended with $?"; tail -5 "$OUT/log" | cut -c1-200; exit 1; }
WHOLE=$(grep -c 'world_digest: whole' "$OUT/log" || true)
[ "$WHOLE" -ge 9 ] || { echo "mem64: FAIL: $WHOLE of 9 areas came whole"; tail -5 "$OUT/log" | cut -c1-200; exit 1; }
awk -v most="$PEAK_MB" '{ mb = $1 / 1048576; ok = mb <= most
    printf "check-mem64: %s: %.2f MB at the most over the walk, %.1f allowed\n", ok ? "PASS" : "FAIL", mb, most; exit !ok }' "$OUT/peak"
