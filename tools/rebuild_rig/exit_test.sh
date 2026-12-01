#!/bin/sh
# Exit while a background world rebuild is pending, at each of its phases:
# App_Shutdown must cancel the job before it frees the World and the scene
# the job writes to (a crash in app_world_job_stage_free / app_world_job_end
# otherwise, logs/taskq/rebuild_review/lldb_exit).
#
#   tools/rebuild_rig/exit_test.sh <client binary> <output dir>
#
# The binary: as rig.sh's (OPT=1 or OPT=0, EMBED_SERVER=1, a private objdir).
# The embedded Lumbridge fixture; ::goto Varrock at frame 2200, then the run
# ends (TORIRS_MAX_FRAMES) at a sweep of frames after it:
#   paced   the job at its own pace on the wall clock (no --unlocked, no
#           framed window): an exit lands in the gather, the staging build
#           or after it, as the clock falls;
#   framed  TORIRS_WORLD_JOB_WINDOW_FRAMES=150 under --unlocked: the job's
#           work is done at its first poll and the exit lands while the built
#           scene waits for its commit.
# Each run passes when it exits 0 with no assertion, sanitizer report or
# signal. The phase each exit cancelled in is read from the client's
# "world_job: ... cancelling in the <phase> phase (shutdown)" line.
set -eu
export LC_ALL=C

BIN="${1:?usage: exit_test.sh <client binary> <output dir>}"
OUT="${2:?usage: exit_test.sh <client binary> <output dir>}"
HERE="$(cd "$(dirname "$0")" && pwd)"
REPO="${RIG_REPO:-$(cd "$(git -C "$HERE" rev-parse --git-common-dir)/.." && pwd)}"
case "$BIN" in /*) ;; *) BIN="$(pwd)/$BIN" ;; esac
[ -x "$BIN" ] || { echo "exit_test: no client at $BIN" >&2; exit 2; }
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
PACKS="${RIG_PACKS:-$REPO/logs/taskq/pack_base}"
MANIFEST="${RIG_EMBED_MANIFEST:-$REPO/logs/taskq/baseline/manifest_embed_osrs242.ini}"
FIX=test/quests/fixtures/fresh_lumbridge.ini
PAR="${EXIT_TEST_JOBS:-4}"

one()
{
    name="$1"; frames="$2"; extra="$3"; args="$4"
    d="$OUT/$name"
    rm -rf "$d"; mkdir -p "$d/saves"
    printf '[preferences]\nversion=1\n' > "$d/preferences.ini"
    cp "$REPO/plugin_prefs.ini" "$d/plugin_prefs.ini"
    sed -e "s/^name = fresh_lumbridge/name = rigacct/" "$REPO/$FIX" > "$d/saves/rigacct.ini"
    # shellcheck disable=SC2086
    (cd "$REPO" && env SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy TORIRS_TRANSPORT=embed \
        TORIRS_MAX_FRAMES="$frames" TORIRS_DUMP_CLIENTCODES=1 \
        TORIRS_PREFS="$d/preferences.ini" TORIRS_EDITOR_LAYOUT="$d/editor_layout.ini" \
        TORIRS_PLUGIN_PREFS="$d/plugin_prefs.ini" \
        TORIRSSERVER_SAVES="$d/saves" TORIRSSERVER_STAFF_LEVEL=2 \
        TORIRSSERVER_SCRIPTS="$PACKS/scripts" TORIRSSERVER_PACK_DIR="$PACKS/servpack" \
        TORIRS_SIM_CLICK_AT="1500,382,336" TORIRS_SIM_CMD="2200,goto 3213 3424 0" \
        TORIRS_WORLD_REBUILD=background TORIRS_REBUILD_TIMING=1 $extra \
        "$BIN" --manifest "$MANIFEST" --user rigacct --pass test --soft3d --window 765x503 $args) \
        > "$d/log.txt" 2>&1 && echo "exit=0" >> "$d/log.txt" || echo "exit=$?" >> "$d/log.txt"
}

i=0
for f in 2205 2210 2215 2220 2225 2230 2235 2240 2245 2250 2260 2270 2280 2300 2320 2340; do
    one "paced_$f" "$f" "" "" &
    i=$((i + 1))
    [ $((i % PAR)) -eq 0 ] && wait
done
wait
for f in 2230 2260 2300; do
    one "framed_$f" "$f" "TORIRS_WORLD_JOB_WINDOW_FRAMES=150" "--unlocked" &
done
wait

fail=0
for d in "$OUT"/paced_* "$OUT"/framed_*; do
    n="$(basename "$d")"
    st="$(tail -1 "$d/log.txt")"
    phase="$(sed -n 's/.*cancelling in the \(.*\) phase (shutdown).*/\1/p' "$d/log.txt" | tail -1)"
    [ -n "$phase" ] || phase="no job pending at exit"
    bad="$(grep -E "Assertion failed|AddressSanitizer|Segmentation|Abort trap" "$d/log.txt" | head -1 || true)"
    if [ "$st" = "exit=0" ] && [ -z "$bad" ]; then
        echo "$n: PASS ($phase)"
    else
        echo "$n: FAIL $st ${bad:-} ($phase)"
        fail=1
    fi
done | tee "$OUT/verdict.txt"
grep -q FAIL "$OUT/verdict.txt" && exit 1
exit 0
