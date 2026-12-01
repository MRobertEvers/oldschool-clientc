#!/bin/sh
# The rebuild-window rig: run scenarios through a BACKGROUND world rebuild
# with real traffic in its window, and the same scenarios BLOCKING, and judge
# the background run's world against the blocking run's, tick by tick.
#
#   tools/rebuild_rig/rig.sh <client binary> <output dir> [scenario ...]
#   tools/rebuild_rig/rig_compare.py <output dir>       (rig.sh runs it too)
#
# The binary: an OPT=1 EMBED_SERVER=1 client in a private objdir, e.g.
#   make -C src -j12 OPT=1 EMBED_SERVER=1 PLATFORM_OBJ_BASE=build_qd_<x> \
#       PLATFORM_TARGET=torirs_qd_<x> torirs_qd_<x>
#
# Each scenario runs in five modes (the knobs are app/app_rebuild_rig.c's):
#   blocking   TORIRS_WORLD_REBUILD=blocking: the reference.
#   bg_default TORIRS_WORLD_REBUILD=background with v3's own rules for when a
#              REBUILD may be a job (App_WorldJobWanted) -- what a live
#              client does -- and the window fixed at $RIG_WINDOW frames.
#   bg_hold    TORIRS_WORLD_REBUILD=background TORIRS_WORLD_JOB_FORCE=1
#              TORIRS_WORLD_JOB_WINDOW_FRAMES=$RIG_WINDOW: every REBUILD
#              after the first load is a background job whose window is
#              exactly RIG_WINDOW frames; the packet pump as v3 has it.
#   bg_nohold  bg_hold + TORIRS_WORLD_JOB_NO_HOLD=1: the pump pops and
#              executes everything behind the REBUILD inside the window,
#              untranslated -- "nothing held" with no translation layer.
#   bg_translate  bg_nohold + TORIRS_WORLD_JOB_TRANSLATE=1: the same, with
#              the translation layer on -- the mode that must pass.
# All modes: --unlocked (one logic cycle a frame), TORIRS_PACE_BUDGET_US=0
# (no wall-clock paced catch-up after a commit), TORIRS_REBUILD_RIG_DIGEST=1
# (a rig_digest line at every server tick's fence) and
# TORIRS_REBUILD_RIG_TRACE=1 (rig_window blocks: what the old scene draws
# where inside each window). Replays also set TORIRS_REPLAY_MAP_WAIT=0: the
# recording's ticks behind a REBUILD are handed out on its own clock, as the
# server sent them, not held until MAP_BUILD_COMPLETE.
#
# Window length: RIG_WINDOW frames for the embedded server (default 150 = 5
# server ticks at 30 frames a tick) and RIG_REPLAY_WINDOW for a replay
# (default 5: a fullsim seek plays one tick a frame). Set by frames, never by
# wall time: the job's own work is finished unsliced at its first poll and
# the commit waits for the frames.
set -eu
export LC_ALL=C

BIN="${1:?usage: rig.sh <client binary> <output dir> [scenario ...]}"
OUT="${2:?usage: rig.sh <client binary> <output dir> [scenario ...]}"
shift 2
HERE="$(cd "$(dirname "$0")" && pwd)"
# The checkout whose ignored data (caches, packs, keys) the runs read: the
# main checkout even when this script runs from a worktree.
REPO="${RIG_REPO:-$(cd "$(git -C "$HERE" rev-parse --git-common-dir)/.." && pwd)}"
case "$BIN" in /*) ;; *) BIN="$(pwd)/$BIN" ;; esac
[ -x "$BIN" ] || { echo "rig: no client at $BIN" >&2; exit 2; }
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd)"
PACKS="${RIG_PACKS:-$REPO/logs/taskq/pack_base}"
EMBED_MANIFEST="${RIG_EMBED_MANIFEST:-$REPO/logs/taskq/baseline/manifest_embed_osrs242.ini}"
REPLAY_MANIFEST="$REPO/manifests/manifest_osrs242_replay.ini"
WINDOW="${RIG_WINDOW:-150}"
# A replay seek plays one server tick a frame (fullsim), so its window is
# counted in ticks: 5 frames = 5 ticks, about a real window's length.
REPLAY_WINDOW="${RIG_REPLAY_WINDOW:-5}"
MODES="${RIG_MODES:-blocking bg_default bg_hold bg_nohold bg_translate}"
LOCAL="$HOME/.rsprox/binary/Old School RuneScape"

mode_env()
{
    WINDOW="$2"
    case "$1" in
    blocking)  echo "TORIRS_WORLD_REBUILD=blocking" ;;
    bg_default) echo "TORIRS_WORLD_REBUILD=background TORIRS_WORLD_JOB_WINDOW_FRAMES=$WINDOW" ;;
    bg_hold)   echo "TORIRS_WORLD_REBUILD=background TORIRS_WORLD_JOB_FORCE=1 TORIRS_WORLD_JOB_WINDOW_FRAMES=$WINDOW" ;;
    bg_nohold) echo "TORIRS_WORLD_REBUILD=background TORIRS_WORLD_JOB_FORCE=1 TORIRS_WORLD_JOB_WINDOW_FRAMES=$WINDOW TORIRS_WORLD_JOB_NO_HOLD=1" ;;
    bg_translate) echo "TORIRS_WORLD_REBUILD=background TORIRS_WORLD_JOB_FORCE=1 TORIRS_WORLD_JOB_WINDOW_FRAMES=$WINDOW TORIRS_WORLD_JOB_NO_HOLD=1 TORIRS_WORLD_JOB_TRANSLATE=1" ;;
    *) echo "rig: unknown mode $1" >&2; exit 2 ;;
    esac
}

COMMON="TORIRS_PACE_BUDGET_US=0 TORIRS_REBUILD_RIG_DIGEST=1 TORIRS_REBUILD_RIG_TRACE=1 TORIRS_REBUILD_TIMING=1"

# name | frames | fixture | sim clicks | sim commands
embed_scenario()
{
    name="$1"; frames="$2"; fixture="$3"; clicks="$4"; cmds="$5"
    for mode in $MODES; do
        d="$OUT/$name/$mode"
        rm -rf "$d"; mkdir -p "$d/saves"
        printf '[preferences]\nversion=1\n' > "$d/preferences.ini"
        cp "$REPO/plugin_prefs.ini" "$d/plugin_prefs.ini"
        sed -e "s/^name = fresh_lumbridge/name = rigacct/" "$REPO/$fixture" > "$d/saves/rigacct.ini"
        s=$(date +%s)
        # shellcheck disable=SC2046
        (cd "$REPO" && env SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy TORIRS_TRANSPORT=embed \
            TORIRS_MAX_FRAMES="$frames" TORIRS_DUMP_CLIENTCODES=1 \
            TORIRS_PREFS="$d/preferences.ini" TORIRS_EDITOR_LAYOUT="$d/editor_layout.ini" \
            TORIRS_PLUGIN_PREFS="$d/plugin_prefs.ini" \
            TORIRSSERVER_SAVES="$d/saves" TORIRSSERVER_STAFF_LEVEL=2 \
            TORIRSSERVER_SCRIPTS="$PACKS/scripts" TORIRSSERVER_PACK_DIR="$PACKS/servpack" \
            TORIRS_EXIT_BMP="$d/exit.bmp" TORIRS_DUMP_TREE_EXIT=1 \
            TORIRS_SIM_CLICK_AT="$clicks" TORIRS_SIM_CMD="$cmds" TORIRS_REBUILD_RIG_DUMP="$d/dump" \
            $COMMON $(mode_env "$mode" "$WINDOW") \
            "$BIN" --manifest "$EMBED_MANIFEST" --user rigacct --pass test \
            --soft3d --window 765x503 --unlocked) > "$d/log.txt" 2>&1 || echo "exit=$?" >> "$d/log.txt"
        e=$(date +%s)
        cp "$d/saves/rigacct.ini" "$d/save.ini" 2>/dev/null || true
        echo "rig: $name/$mode ($((e - s)) s)"
    done
}

# name | recording | tick
replay_scenario()
{
    name="$1"; rec="$2"; tick="$3"
    [ -f "$rec" ] || { echo "rig: $name: no recording $rec; skipped"; return 0; }
    for mode in $MODES; do
        d="$OUT/$name/$mode"
        rm -rf "$d"; mkdir -p "$d"
        s=$(date +%s)
        # shellcheck disable=SC2046
        (cd "$REPO" && env SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy TORIRS_PLUGINS=0 \
            TORIRS_PREFS="$d/prefs.ini" TORIRS_EDITOR_LAYOUT="$d/layout.ini" \
            TORIRS_MAX_FRAMES=2000000 TORIRS_REPLAY_SEEK=fullsim TORIRS_REPLAY_MAP_WAIT=0 \
            TORIRS_REPLAY_TRACE_REBUILD=1 TORIRS_REPLAY_DIGEST_DUMP="$d/replaydump" \
            TORIRS_REBUILD_RIG_DUMP="$d/dump" \
            $COMMON $(mode_env "$mode" "$REPLAY_WINDOW") \
            "$BIN" --manifest "$REPLAY_MANIFEST" --replay "$rec" --unlocked \
            --replay-at "$tick" --replay-digest) > "$d/log.txt" 2>&1 || echo "exit=$?" >> "$d/log.txt"
        e=$(date +%s)
        echo "rig: $name/$mode ($((e - s)) s)"
    done
}

want()
{
    [ -z "$WANTED" ] && return 0
    for w in $WANTED; do [ "$w" = "$1" ] && return 0; done
    return 1
}
WANTED="$*"

# Lumbridge fixture, the boot drained before frame 1 (TORIRS_DUMP_CLIENTCODES,
# App_BootWait) so frame-numbered clicks land the same in every run:
# 1500 "Click here to play", then the scenario.
PLAY="1500,382,336"
FIX=test/quests/fixtures/fresh_lumbridge.ini

# A teleport far away: ::goto Varrock. The player leaves the old scene.
want embed_goto && embed_scenario embed_goto 3000 "$FIX" "$PLAY" "2200,goto 3213 3424 0"
# A second REBUILD before the first swaps: two teleports two ticks apart.
want embed_goto_twice && embed_scenario embed_goto_twice 3000 "$FIX" "$PLAY" \
    "2200,goto 3213 3424 0;2260,goto 2965 3380 0"
# Walking across a build-area boundary, with Lumbridge's npcs around:
# minimap clicks north-north-west (680,40) every 90 frames from the spawn;
# the last one (frame 3240) carries the walk over the scene's inner edge and
# the server rebuilds (cycle ~3333, centre zone 397,409). No click lands in
# or after the window: a click is made against the scene on screen, so one
# that lands in a window walks somewhere else in a background run.
want embed_walk && embed_scenario embed_walk 4500 "$FIX" \
    "$PLAY;1700,575,186;1800,680,40;1890,680,40;1980,680,40;2070,680,40;2160,680,40;2250,680,40;2340,680,40;2430,680,40;2520,680,40;2610,680,40;2700,680,40;2790,680,40;2880,680,40;2970,680,40;3060,680,40;3150,680,40;3240,680,40" ""
# The same walk, its clicks going on through the window and after it: a
# click is made against the scene on screen, and what it sends must be the
# absolute tile the blocking run sends (rig_compare checks the rig_out lines).
want embed_walk_click && embed_scenario embed_walk_click 4500 "$FIX" \
    "$PLAY;1700,575,186;1800,680,40;1890,680,40;1980,680,40;2070,680,40;2160,680,40;2250,680,40;2340,680,40;2430,680,40;2520,680,40;2610,680,40;2700,680,40;2790,680,40;2880,680,40;2970,680,40;3060,680,40;3150,680,40;3240,680,40;3330,680,40;3420,680,40;3510,680,40;3600,680,40" ""
# A short teleport across the scene's inner edge: the player stays inside the
# old scene while the server rebuilds around it (D = 40 tiles east).
want embed_step && embed_scenario embed_step 3000 "$FIX" "$PLAY" \
    "2000,goto 3236 3233 0;2200,goto 3244 3233 0"

# Recorded traffic (rev 241): REBUILDs with players, npcs, loc changes,
# ground items, projectiles and spot anims behind them.
want replay241 && replay_scenario replay241 "$LOCAL/20261022T192814-8945dd0.bin" 4000
want replayand && replay_scenario replayand "$LOCAL/20261028T103055-f422064.bin" 900

python3 "$HERE/rig_compare.py" "$OUT" | tee "$OUT/verdict.txt"
