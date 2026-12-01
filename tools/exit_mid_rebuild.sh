#!/bin/bash
# exit_mid_rebuild.sh <client> <manifest> <recording.bin> [out dir]
#
# An exit while a background world rebuild is out must be clean. App_Shutdown
# used to cancel the job from app_background_runner_free, after the scene, the
# world and the views had been freed; an exit during a staged rebuild then read
# the freed scene (td_scene_clear_pool, address 0x4) and the replay ended in
# SIGSEGV instead of exit 0.
#
# A frame-locked replay (--unlocked, TORIRS_MAX_FRAMES) puts a REBUILD on the
# same frame every run. One pass to the end of the recording finds the cycle
# the first background job starts on (world_job: start ... cycle=N; the frame
# count runs ahead of the cycle by the boot's frames, ~40). Then runs exit at
# N+20, N+26, ... until one exits after the job's commit: each must exit 0,
# and at least one must have exited inside the job ("world_job: cancelled":
# the gather, the staging build or the wait for the renderer's bake). The
# renderer is GL3 os241tfa, the lane that stages; TORIRS_WINDOW_HIDDEN=1
# keeps its window off the screen.
#
# Needs a window (a GL context); run from anywhere with the owner's recording:
#   tools/exit_mid_rebuild.sh src/torirs manifests/manifest_osrs242_replay.ini \
#       ~/torirs-recordings/<acct>/<session>.bin
# Exit 0 pass, 1 fail, 2 usage.
set -u
if [ $# -lt 3 ]; then
    echo "usage: $0 <client> <manifest> <recording.bin> [out dir]" >&2
    exit 2
fi
BIN=$1
MANIFEST=$2
REC=$3
OUT=${4:-$(mktemp -d "${TMPDIR:-/tmp}/exit_mid_rebuild.XXXXXX")}
if [ ! -x "$BIN" ] || [ ! -f "$MANIFEST" ] || [ ! -f "$REC" ]; then
    echo "exit_mid_rebuild: need an executable client, a manifest and a recording" >&2
    exit 2
fi
mkdir -p "$OUT"
RENDERER=${EXIT_MID_REBUILD_RENDERER:---opengl3-os241tfa}
FULL=${EXIT_MID_REBUILD_FRAMES:-9000}

run() {
    # run <max frames> <log>
    TORIRS_WINDOW_HIDDEN=1 TORIRS_PLUGINS=0 TORIRS_WORLD_REBUILD=background TORIRS_REBUILD_TIMING=1 \
        TORIRS_MAX_FRAMES=$1 TORIRS_PREFS="$OUT/prefs.ini" TORIRS_EDITOR_LAYOUT="$OUT/layout.ini" \
        "$BIN" --manifest "$MANIFEST" --replay "$REC" --unlocked "$RENDERER" > "$2" 2>&1
}

run "$FULL" "$OUT/full.log"
rc=$?
if [ $rc -ne 0 ]; then
    echo "exit_mid_rebuild: FAIL the full pass exited $rc ($OUT/full.log)"
    exit 1
fi
START=$(grep -o 'world_job: start .*cycle=[0-9]*' "$OUT/full.log" | head -1 | sed -E 's/.*cycle=//')
if [ -z "$START" ]; then
    echo "exit_mid_rebuild: FAIL no background rebuild in the first $FULL frames ($OUT/full.log)"
    exit 1
fi
echo "exit_mid_rebuild: first background job starts on cycle $START"

fail=0
cancelled=0
k=20
while [ $k -le 200 ]; do
    frames=$((START + k))
    log="$OUT/exit_$frames.log"
    run "$frames" "$log"
    rc=$?
    if [ $rc -ne 0 ]; then
        phase="CRASHED (the job's cancel ran on a freed scene before the fix)"
    elif grep -q "world_job: cancelled" "$log"; then
        phase="inside the job: cancelled by the exit"
        cancelled=$((cancelled + 1))
    elif grep -q "world_job: commit" "$log"; then
        phase="after the job's commit"
    else
        phase="before the job"
    fi
    echo "exit_mid_rebuild: exit at frame $frames: rc=$rc, $phase"
    [ $rc -eq 0 ] || fail=1
    grep -q "world_job: commit" "$log" && break
    k=$((k + 6))
done
if [ $fail -ne 0 ]; then
    echo "exit_mid_rebuild: FAIL ($OUT)"
    exit 1
fi
if [ $cancelled -eq 0 ]; then
    echo "exit_mid_rebuild: FAIL no exit landed inside the job"
    exit 1
fi
echo "exit_mid_rebuild: PASS ($cancelled exits inside the job, all clean)"
exit 0
