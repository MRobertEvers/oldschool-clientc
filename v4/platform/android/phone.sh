#!/bin/sh
# v4 on a phone that is connected by adb (ANDROID_SERIAL picks one of several). It touches com.torirs.v4 alone.
#
#   phone.sh install                          v4/build/android/ToriRS-v4.apk (make -C v4/platform/android first)
#   phone.sh data                             manifest, revconfig, plugins and the revision 243 cache: once, minutes
#   phone.sh play idx4683.bin 70 [ARG ...]    plays it for 70 s and prints what the run said. ARGs are the
#                                             client's: --turn-camera, --replay-from 725, --window 1280x720
#   phone.sh log                              the log of the last run again
#   phone.sh start MANIFEST CACHE "PORTS" [ARG ...]    ./launch run ... --v4 --client android: installs, and plays
#                                             MANIFEST against the servers that listen here on PORTS, until the app
#                                             ends. Paths are from the repository. The cache is copied once, minutes
#
# A recording is looked for in ~/.rsprox-index-cache/bin. It names players: `forget` takes them off the phone.
set -eu
ROOT=$(cd "$(dirname "$0")/../../.." && pwd)
APP=com.torirs.v4
FILES=/sdcard/Android/data/$APP/files

# The app's process: an old phone has no pidof, and ps of a new one shows the shell's alone.
is_running() { adb shell "pidof $APP || ps | grep $APP" </dev/null | grep -q .; }

case "${1:-}" in
install)
    adb install -r "$ROOT/v4/build/android/ToriRS-v4.apk"
    ;;
data)
    adb shell "mkdir -p $FILES/manifests $FILES/recordings" </dev/null
    adb push "$ROOT/manifests/manifest_osrs243_replay.ini" "$FILES/manifests/"
    adb push "$ROOT/revconfig" "$FILES/"
    adb shell "mkdir -p $FILES/script" </dev/null
    adb push "$ROOT/script/plugins" "$FILES/script/"
    # Its files alone: a link in it leads back to itself.
    adb shell "mkdir -p $FILES/cache.osrs243" </dev/null
    find "$ROOT/cache.osrs243/" -maxdepth 1 -type f -print0 | xargs -0 -J {} adb push {} "$FILES/cache.osrs243/"
    ;;
play)
    recording=$2 seconds=$3
    shift 3
    list=$(mktemp)
    printf '%s\n' --manifest manifests/manifest_osrs243_replay.ini --replay "recordings/$recording" \
        --seconds "$seconds" "$@" >"$list"
    adb push "$HOME/.rsprox-index-cache/bin/$recording" "$FILES/recordings/" >/dev/null 2>&1
    adb push "$list" "$FILES/args.txt" >/dev/null 2>&1
    # What each late frame was made of, 300 frames at a time, and how long each map took.
    # And without sound: it is a check, and the phone lies beside its owner.
    printf 'TORIRS_HEADLESS_AUDIO=0\nTORIRS_PACER_TRACE=1\nTORIRS_SWAP_DEBUG=1\nTORIRS_REBUILD_TIMING=1\nTORIRS_TELEMETRY_OFF=gl_census,io_budget\n' >"$list"
    # V4_ENV has more of them, without spaces in one. The plugins, which a recording is played without:
    # V4_ENV="TORIRS_PLUGINS=1 TORIRS_CHROME_EXECUTOR=native"
    printf '%s\n' ${V4_ENV:-} >>"$list"
    adb push "$list" "$FILES/env.txt" >/dev/null 2>&1
    adb shell "am start -n $APP/.MainActivity" </dev/null
    # It ends by itself and says what it was. No key is sent: one could reach another app.
    waited=0
    while sleep 5 && waited=$((waited + 5)) && [ "$waited" -lt $((seconds + 180)) ]; do
        [ "$waited" -ge 10 ] && ! adb shell "ps | grep $APP" </dev/null | grep -q $APP && break
        [ $((waited % 30)) -eq 0 ] && adb shell "dumpsys battery | grep temperature; dumpsys meminfo $APP | grep -E '^ *TOTAL'" </dev/null
    done
    "$0" log
    ;;
log)
    adb shell "cat $FILES/v4.log" </dev/null | grep -E '^(run|draw|late|tier|pieces|world_window|OpenGL|ES3|GLES|torirs4)' || true
    ;;
start)
    manifest=$2 cache=$3 ports=$4
    shift 4
    list=$(mktemp)
    end_run() {
        trap '' INT TERM HUP
        # Without args.txt the app's icon opens the sign-in again (StartActivity.java).
        adb shell "am force-stop $APP; rm -f $FILES/args.txt $FILES/env.txt" </dev/null || true
        for port in $ports; do adb reverse --remove "tcp:$port" || true; done
        rm -f "$list"
    }
    "$0" install
    trap end_run EXIT
    trap 'exit 130' INT TERM HUP
    adb shell "mkdir -p $FILES/$(dirname "$manifest") $FILES/script $FILES/$cache" </dev/null
    adb push "$ROOT/$manifest" "$FILES/$manifest"
    adb push "$ROOT/revconfig" "$FILES/"
    adb push "$ROOT/script/plugins" "$FILES/script/"
    # Its data comes last, and under its name only when all of it is there: a copy that was cut short is made again.
    data=main_file_cache.dat2
    if ! adb shell "ls $FILES/$cache/$data" </dev/null 2>&1 | grep -q "^$FILES/$cache/$data"'.\{0,1\}$'; then
        echo "phone.sh: copying $cache onto the phone, which takes minutes"
        find "$ROOT/$cache/" -maxdepth 1 -type f ! -name "$data" -exec adb push {} "$FILES/$cache/" \;
        adb push "$ROOT/$cache/$data" "$FILES/$cache/$data.part"
        adb shell "mv $FILES/$cache/$data.part $FILES/$cache/$data" </dev/null
    fi
    printf '%s\n' --manifest "$manifest" "$@" >"$list"
    adb push "$list" "$FILES/args.txt"
    # Of an earlier `play`: that one had no sound.
    adb shell "rm -f $FILES/env.txt" </dev/null
    for port in $ports; do adb reverse "tcp:$port" "tcp:$port"; done
    adb shell "am force-stop $APP; am start -n $APP/.MainActivity" </dev/null
    sleep 5
    while is_running; do sleep 2; done
    ;;
forget)
    adb shell "rm -f $FILES/recordings/*.bin $FILES/v4.log $FILES/logs/v4/*.txt $FILES/args.txt $FILES/env.txt" </dev/null
    ;;
*)
    sed -n '2,15p' "$0"
    exit 2
    ;;
esac
