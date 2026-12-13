#!/bin/sh
# Two editor SESSIONS at once, each with a play client logged in
# (docs/MAPED_SESSIONS.md; make -C src maped-session-play):
#
#   1. torirsmaped --revconfig torirs and --revconfig torirs_extras on one
#      content tree, both at once: each builds its first pair (or boots the
#      one its session folder has) and starts its game server with the
#      debugger on its own ports;
#   2. `play` in each: the session's play client (the real client, headless)
#      logs in through that session's game server -- torirs_extras's lists
#      models past 65535, which its JS5 reference table must not refuse;
#   3. a game server that dies is started again once; a SIGKILLed editor
#      server takes its game server and play client with it;
#   4. the sessions are closed as an editor closes them, and nothing of
#      theirs is left running.
#
# The tree is a writable mirror of the repository's OSRS-Content (mirror.py,
# as the live end to end makes one): a pair build regenerates pack/<world>/
# and a session saves into its tree, and targets that run at once
# (check-maped) must not write one tree. Sessions live in
# build/sessions/<world>@<hash of the mirror> of the repository.
# SESSIONS_PLAY_KEEP=1 keeps them (and their pairs) for the next run.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../../.." && pwd)
obj=${LIVE_E2E_OBJ:-build_opt}
bin="$repo/src/$obj"
content_src="$repo/OSRS-Content/osrs-content"
# The client this make linked from current sources (session.mk); never a
# ./torirs of whatever build was last.
play_bin=${LIVE_E2E_PLAY_BIN:-}
dir="$repo/src/$obj/tmp/sessions_play"
fails=0

say() { printf 'sessions-play: %s\n' "$*"; }
check() {
    if [ "$2" = 1 ]; then printf 'sessions-play: %-62s ok   %s\n' "$1" "$3"
    else printf 'sessions-play: %-62s FAILED   %s\n' "$1" "$3"; fails=$((fails + 1)); fi
}
for b in torirsmaped torirsmapedctl torirsserver sscompile torirspack; do
    [ -x "$bin/$b" ] || { say "missing src/$obj/$b"; exit 2; }
done
[ -n "$play_bin" ] && [ -x "$play_bin" ] || { say "no play client at \"$play_bin\": run make maped-session-play, which links one"; exit 2; }
rm -rf "$dir"
mkdir -p "$dir"
content="$dir/content"
python3 "$here/mirror.py" "$content_src" "$content" > "$dir/mirror.log" || { cat "$dir/mirror.log"; exit 2; }
# The session folder of world $1 on this mirror, as torirsmaped names it
# (ToriRSMapEdSession_DirFor: <world>@<FNV-1a of the tree's real path>).
tree_hash=$(python3 -c 'import os, sys
h = 2166136261
for c in os.path.realpath(sys.argv[1]).encode():
    h = ((h ^ c) * 16777619) & 0xffffffff
print("%08x" % h)' "$content")
sdir() { echo "$repo/build/sessions/$1@$tree_hash"; }
[ "${SESSIONS_PLAY_KEEP:-0}" = 1 ] || rm -rf "$(sdir torirs)" "$(sdir torirs_extras)"

pids=""
for w in torirs torirs_extras; do
    TORIRSMAPED_LIVE_SERVER_BIN="$bin/torirsserver" TORIRSMAPED_LIVE_JS5_BIN= TORIRSMAPED_LIVE_PLAY_BIN="$play_bin" \
    TORIRSMAPED_PLAY_ENV_SDL_VIDEODRIVER="${LIVE_E2E_VIDEO:-dummy}" TORIRSMAPED_PLAY_ENV_TORIRS_PLUGINS=0 \
    MAKEFLAGS="PLATFORM_OBJ_BASE=${obj%_opt}" \
        "$bin/torirsmaped" 0 --content-dir "$content" --repo-root "$repo" --revconfig "$w" \
        --port-file "$dir/$w.port" > "$dir/maped_$w.log" 2>&1 &
    pids="$pids $!"
done
trap 'kill $pids 2>/dev/null' EXIT INT TERM

state() { sed -n 's/.*"server": "\([a-z]*\)".*/\1/p' "$(sdir "$1")/session.json" 2>/dev/null; }
started=$(date +%s)
while :; do
    a=$(state torirs); b=$(state torirs_extras)
    [ "$a" = running ] && [ "$b" = running ] && break
    grep -q "did not build\|was not started" "$dir/maped_torirs.log" "$dir/maped_torirs_extras.log" 2>/dev/null && break
    [ $(( $(date +%s) - started )) -gt "${SESSIONS_PLAY_BOOT_S:-1800}" ] && break
    sleep 2
done
say "both sessions' game servers: $a / $b after $(( $(date +%s) - started ))s"
check "torirs's game server runs" $([ "$a" = running ] && echo 1 || echo 0) "$(grep -h "session:" "$dir/maped_torirs.log" | tail -1)"
check "torirs_extras's game server runs at the same time" $([ "$b" = running ] && echo 1 || echo 0) \
    "$(grep -h "session:" "$dir/maped_torirs_extras.log" | tail -1)"
sa=$(sdir torirs)
sb=$(sdir torirs_extras)
ga=$(sed -n 's/.*"game": \([0-9]*\).*/\1/p' "$sa/session.json")
gb=$(sed -n 's/.*"game": \([0-9]*\).*/\1/p' "$sb/session.json")
check "the two game servers have their own ports" $([ -n "$ga" ] && [ "$ga" != "$gb" ] && echo 1 || echo 0) "$ga $gb"

for w in torirs torirs_extras; do
    port=$(cat "$dir/$w.port")
    "$bin/torirsmapedctl" --port "$port" play 300 > "$dir/play_$w.log" 2>&1
    rc=$?
    check "a play client logs into $w" $([ $rc = 0 ] && echo 1 || echo 0) "$(grep '^play: state' "$dir/play_$w.log" | tail -1)"
    [ $rc = 0 ] || tail -15 "$(sdir "$w")/logs/play.log"
done
check "the torirs_extras client primed its JS5 reference tables" \
    $(grep -q "reference-table prime failed" "$sb/logs/play.log" && echo 0 || echo 1) ""

# A game server that dies on its own is started again once; a second death
# within a minute is reported and left down.
srv() { pgrep -f "torirsserver $ga " 2>/dev/null | head -n 1; }
first=$(srv)
[ -n "$first" ] && [ "$first" -gt 1 ] && kill -9 "$first" 2>/dev/null
n=0; while [ $n -lt 60 ]; do s=$(srv); [ -n "$s" ] && [ "$s" != 0 ] && [ "$s" != "$first" ] && [ "$(state torirs)" = running ] && break; n=$((n + 1)); sleep 1; done
check "a game server that died is started again once" \
    $(grep -q "stopped on its own" "$dir/maped_torirs.log" && [ "$(state torirs)" = running ] && echo 1 || echo 0) \
    "pid $first -> $(srv)"
second=$(srv)
[ -n "$second" ] && [ "$second" -gt 1 ] && [ "$second" != "$first" ] && kill -9 "$second" 2>/dev/null
n=0; while [ $n -lt 30 ]; do grep -q "left down" "$dir/maped_torirs.log" && break; n=$((n + 1)); sleep 1; done
check "a second death within a minute is reported and left down" \
    $(grep -q "left down" "$dir/maped_torirs.log" && echo 1 || echo 0) "$(grep -h 'left down' "$dir/maped_torirs.log" | head -1 | cut -c1-120)"

# An editor server that is SIGKILLed (nothing of it runs to stop anything)
# takes its game server and play client with it (PR_SET_PDEATHSIG).
extras_maped=${pids##* }
extras_server=$(pgrep -f "torirsserver $gb " 2>/dev/null | head -n 1)
extras_play=$(pgrep -f "$sb/" 2>/dev/null | head -n 1)
kill -9 "$extras_maped" 2>/dev/null
wait "$extras_maped" 2>/dev/null
n=0; while [ $n -lt 20 ]; do
    [ -z "$(pgrep -f "torirsserver $gb " 2>/dev/null)" ] && [ -z "$(pgrep -f "$sb/" 2>/dev/null)" ] && break
    n=$((n + 1)); sleep 0.5
done
check "a SIGKILLed editor server's game server and play client end with it" \
    $([ -n "$extras_server" ] && [ -z "$(pgrep -f "torirsserver $gb " 2>/dev/null)" ] \
      && [ -z "$(pgrep -f "$sb/" 2>/dev/null)" ] && echo 1 || echo 0) \
    "server ${extras_server:-none} play ${extras_play:-none} after $((n / 2))s"

kill -TERM $pids 2>/dev/null
for p in $pids; do wait "$p" 2>/dev/null; done
sleep 2
left=$( { pgrep -f "$sa/" ; pgrep -f "$sb/" ; pgrep -f "torirsserver $ga " ; pgrep -f "torirsserver $gb " ; } 2>/dev/null | wc -l)
check "closing the sessions stops their servers and play clients" $([ "$left" = 0 ] && echo 1 || echo 0) "$left left"
trap - EXIT INT TERM
say "$fails check(s) failed"
[ $fails = 0 ]
