#!/bin/sh
# Run the real client headless, desk and phone identities, with the whole-tree
# scan meter set to abort (TORIRS_SCAN_METER_STRICT=1), and fail if any run
# reports a steady frame that keeps walking the UI tree. @see UITREE_SCAN_METER.
#
#   tools/scan_meter_gate.sh <client binary built with EMBED_SERVER=1>
#
# `make -C src check-scan-meter` builds a private binary and runs this.
#
# Why a client run and not only a unit test: the failure this catches is a
# PER-FRAME lookup reached through a plugin, and the unit tests do not run the
# plugins. On 2026-09-21 the Stone Drawer re-walked a 7,000-node tree dozens of
# times a frame -- 68 ms a frame on the Moto X, 1 ms on this desktop -- and
# nothing failed. Here it aborts on the desktop, where the time never showed.
#
# The second arm is the phone's own configuration: the mobile client identity
# (toplevel_osm) and the mobile plugin set. The last two are the same with the
# plugins that ship off but run every frame once a player turns them on
# (Quest Helper: its boot, the quest list, the residency pass and its overlays
# with no quest open), so a PASS also covers them.
set -eu

BIN="${1:?usage: tools/scan_meter_gate.sh <client binary>}"
REPO="$(cd "$(dirname "$0")/.." && pwd)"
case "$BIN" in /*) ;; *) BIN="$(pwd)/$BIN" ;; esac
[ -x "$BIN" ] || { echo "scan_meter_gate: no client at $BIN" >&2; exit 2; }
FRAMES="${SCAN_METER_GATE_FRAMES:-1500}"
# Steady frames each arm must spend with the 3D world on screen, so the meter
# judged the game frame and not a title, welcome or loading screen.
IN_WORLD_MIN="${SCAN_METER_GATE_IN_WORLD:-512}"
# The world: the current revision unless the makefile's OSRS_REV says another.
WORLD="${OSRS_REV:-osrs243}"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/scan_meter_gate.XXXXXX")"

# The checked-in world, pointed at the pristine cache over the embedded
# transport -- what `./launch run <world>` resolves -- with absolute paths so
# it can live outside the tree.
sed -e "s#^dir=.*#dir=$REPO/cache.$WORLD#" \
    -e "s#^transport=.*#transport=embed#" \
    -e "s#^client_revconfig_ui=\.\./#client_revconfig_ui=$REPO/#" \
    -e "s#^client_revconfig=\.\./#client_revconfig=$REPO/#" \
    -e "s#^out=\.\./#out=$REPO/#" \
    "$REPO/manifests/manifest_$WORLD.ini" > "$OUT/$WORLD.ini"

failed=0
arm=0
# name | plugin prefs | extra env | plugins turned on (space-separated ids)
run_arm()
{
    name="$1"; plugin_prefs="$2"; extra="$3"; turn_on="${4:-}"
    arm=$((arm + 1))
    dir="$OUT/$name"
    mkdir -p "$dir/saves"
    printf '[preferences]\nversion=1\n' > "$dir/preferences.ini"
    cp "$REPO/$plugin_prefs" "$dir/plugin_prefs.ini"
    for id in $turn_on; do
        printf '\n[plugin:%s]\nenabled=1\n' "$id" >> "$dir/plugin_prefs.ini"
    done
    set +e
    # shellcheck disable=SC2086
    (cd "$REPO" && env SDL_VIDEODRIVER=dummy TORIRS_TRANSPORT=embed \
        TORIRS_MAX_FRAMES="$FRAMES" TORIRS_SCAN_METER_STRICT=1 \
        TORIRS_PREFS="$dir/preferences.ini" TORIRS_EDITOR_LAYOUT="$dir/editor_layout.ini" TORIRS_PLUGIN_PREFS="$dir/plugin_prefs.ini" \
        TORIRSSERVER_SAVES="$dir/saves" TORIRSSERVER_ALLOW_STALE_SCRIPTS=1 \
        TORIRS_SIM_RESIZE="40,1600x1000" $extra \
        "$BIN" --manifest "$OUT/$WORLD.ini" --user "scangate$arm" --pass test \
        --windowmode resizable --window 1600x1000) > "$dir/run.log" 2>&1
    status=$?
    set -e
    if [ "$status" -ne 0 ] || grep -q "^uitree: steady frames" "$dir/run.log"; then
        echo "scan_meter_gate: FAIL $name (exit $status)"
        grep "^uitree: steady frames" "$dir/run.log" | head -3
        [ "$status" -ne 0 ] && tail -5 "$dir/run.log"
        failed=1
    elif [ -n "$turn_on" ] && grep -q "plugin: Lua script '.*' disabled" "$dir/run.log"; then
        # a plugin turned on for this arm that faulted measured nothing
        echo "scan_meter_gate: FAIL $name (a plugin turned on for it was disabled)"
        grep "plugin: Lua script '.*' disabled" "$dir/run.log" | head -3
        failed=1
    elif ! grep -q "session=ok" "$dir/run.log"; then
        # A run that never logged in measured the title screen, not a frame.
        echo "scan_meter_gate: FAIL $name (never reached the world; see $dir/run.log)"
        failed=1
    elif [ "$(grep '^scan_meter: frames=' "$dir/run.log" | tail -1 | sed 's/.*steady_in_world=//')" -lt "$IN_WORLD_MIN" ] 2>/dev/null ||
         ! grep -q '^scan_meter: frames=' "$dir/run.log"; then
        # Logged in is not in the world: a welcome screen or a loading box is
        # a steady frame too, and the meter would certify it. The client
        # counts the steady frames that had a world on screen.
        echo "scan_meter_gate: FAIL $name (fewer than $IN_WORLD_MIN steady frames with the world on screen;" \
            "$(grep '^scan_meter: frames=' "$dir/run.log" | tail -1))"
        failed=1
    else
        echo "scan_meter_gate: pass $name ($(grep '^scan_meter: frames=' "$dir/run.log" | tail -1))"
    fi
}

run_arm desk  plugin_prefs.ini ""
run_arm phone plugin_prefs.mobile.ini "TORIRS_CLIENTTYPE=7 TORIRS_ON_MOBILE=1"
run_arm desk-optin  plugin_prefs.ini "" "quest-helper"
run_arm phone-optin plugin_prefs.mobile.ini "TORIRS_CLIENTTYPE=7 TORIRS_ON_MOBILE=1" "quest-helper"

if [ "$failed" -ne 0 ]; then
    echo "scan_meter_gate: FAIL (logs in $OUT)"
    exit 1
fi
rm -rf "$OUT"
echo "scan_meter_gate: PASS"
