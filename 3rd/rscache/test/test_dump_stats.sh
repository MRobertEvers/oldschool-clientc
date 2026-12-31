#!/bin/sh
#
# tools/dump_stats (repo root): what it does with the profile it is given.
#
#   dat1     a dat1 profile is refused with a message naming it, exit 1. It used
#            to reach the dat2 npc decoder, which asserts on a profile with no
#            dat2 layout: an abort (134) and an empty CSV.
#   dat2     a plain run (no --raw-dir) writes both CSVs, exit 0. The raw sink
#            is optional, and the optional fields (an absent name, action or
#            empty list) are empty columns, not aborts.
#
# Needs a dat2 cache to show either: without cache.osrs239 it skips, loudly.
#
# Usage: sh test/test_dump_stats.sh [CACHE_ROOT] [BUILD_DIR]
set -u
ROOT=${1:-../..}
BUILD=${2:-build}
CACHE="$ROOT/cache.osrs239"
OUT="$BUILD/dump_stats_test"
BIN="$OUT/dump_stats"
fail=0

if [ ! -f "$CACHE/main_file_cache.dat2" ]; then
    echo "dump-stats: SKIPPED — no cache at $CACHE"
    exit 0
fi
mkdir -p "$OUT"
OUT_ABS=$(cd "$OUT" && pwd)
if ! make -s -C ../../tools/dump_stats BUILD="$OUT_ABS/obj" TARGET="$OUT_ABS/dump_stats" >"$OUT/build.log" 2>&1; then
    echo "dump-stats: FAILED — dump_stats did not build (see $OUT/build.log)"
    exit 1
fi

for identity in "--rev lc254" "--game rs2 --epoch dat1 --revision 254"; do
    # shellcheck disable=SC2086
    "$BIN" $identity "$CACHE" --npc-csv "$OUT/n.csv" --obj-csv "$OUT/o.csv" 2>"$OUT/err.txt"
    rc=$?
    if [ "$rc" != 1 ]; then
        echo "   FAIL dat1 ($identity): exit $rc, want 1"
        fail=1
    elif ! grep -q "dat1 profile" "$OUT/err.txt"; then
        echo "   FAIL dat1 ($identity): no message naming the dat1 profile:"
        sed 's/^/      /' "$OUT/err.txt"
        fail=1
    fi
done

rm -f "$OUT/n.csv" "$OUT/o.csv"
"$BIN" --rev osrs239 "$CACHE" --npc-csv "$OUT/n.csv" --obj-csv "$OUT/o.csv" >"$OUT/out.txt" 2>&1
rc=$?
if [ "$rc" != 0 ]; then
    echo "   FAIL dat2 (osrs239): exit $rc, want 0"
    sed 's/^/      /' "$OUT/out.txt"
    fail=1
elif [ "$(wc -l <"$OUT/n.csv")" -lt 2 ] || [ "$(wc -l <"$OUT/o.csv")" -lt 2 ]; then
    echo "   FAIL dat2 (osrs239): a CSV has no rows"
    fail=1
fi

if [ "$fail" = 0 ]; then
    echo "dump-stats: dat1 refused with a message, dat2 writes both CSVs"
fi
exit $fail
