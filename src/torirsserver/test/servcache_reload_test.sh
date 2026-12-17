#!/bin/bash
# The server-cache reload against today's reload, edit by edit, and its
# refusals. Run by `make -C src test-torirsserver-servcache-reload`.
#
# usage: servcache_reload_test.sh <servcache_reload_test> <sscompile> <torirspack> <cachepack>
#            <tree> <pack revconfig> <scratch> [<another world's revconfig>]
#   <tree>      a content tree of YOUR OWN (a scratch copy): the test edits
#               files in it and puts them back on exit
#   <pack revconfig>  the tree's revconfig, already built once is not needed:
#               the test builds it; its [sources] scripts directory is where
#               sscompile writes, for both worlds
#
# Two worlds run side by side from the same tree: one on today's server pack +
# script pack + `.spawn` text, one on the server cache. Each step edits the
# tree, rebuilds each world's inputs the way a developer would (today's:
# cachepack's server pack, sscompile, nothing for spawn text; the server
# cache: sscompile, then `torirspack build` into the directories the world
# runs from), sends both a RELOAD, and compares the two worlds' dumps.
#
# A step that edits only what the server reads (an npc's server field, a
# script, a `.spawn` row) rebuilds the server cache alone by default
# (`torirspack server --client <the world's client cache> --base
# $SERVCACHE_RELOAD_BASE`): a whole `torirspack build --exact` re-states every
# client group as well, ~120 s of the step for a client output that comes out
# the same. The no-op step checks that claim on every run: its server-only
# rebuild must write, byte for byte, the server cache the first full build
# wrote. SERVCACHE_RELOAD_REBUILD=full (or no SERVCACHE_RELOAD_BASE) makes every
# step a whole build, as a developer's RUN does. The client steps (stamp,
# client master, world) are whole builds either way. Today's server pack is
# packed beside each build, not after it.
set -u
BIN=$1 SSC=$2 TP=$3 CP=$4 TREE=$5 RC=$6 SCR=$7 OTHER_RC=${8:-}
mkdir -p "$SCR"
SCR=$(cd "$SCR" && pwd)
TREE=$(cd "$TREE" && pwd)
RCDIR=$(cd "$(dirname "$RC")" && pwd)
SCRIPTS=$(sed -n 's/^scripts *= *//p' "$RC" | head -1)
case $SCRIPTS in /*) ;; *) SCRIPTS=$RCDIR/$SCRIPTS ;; esac
mkdir -p "$SCRIPTS"; SCRIPTS=$(cd "$SCRIPTS" && pwd)
CLI=$SCR/cli SRV=$SCR/srv OLDPACK=$SCR/oldpack
REBUILD=${SERVCACHE_RELOAD_REBUILD:-server} BASE=${SERVCACHE_RELOAD_BASE:-}
[ -n "$BASE" ] || REBUILD=full
CHECKS=0 FAILS=0
check(){ CHECKS=$((CHECKS+1)); if [ "$1" = 0 ]; then echo "servcache-reload: ok   $2"; else FAILS=$((FAILS+1)); echo "servcache-reload: FAIL $2"; fi; }

# The tree's files the steps edit, put back however the test ends: each found
# by the world's own list (beside its revconfig), as the list spells it, never
# by a folder; a client record by the listed file that states it.
listed(){ # list file-name [path part]: the one line of the list naming it
  grep -E "(^|/)$2\$" "$RCDIR/$1.packsources" | grep -F "${3:-}" | head -1; }
NPC=$(listed npc lumbridge.npc)
SPAWN=$(listed spawn lumbridge.spawn)
SCRIPT=$(listed script bob.rs2 area_lumbridge)
VARP=$(listed varp tanner.varp)
for f in NPC SPAWN SCRIPT VARP; do
  [ -n "${!f}" ] || { echo "servcache-reload: the world's lists in $RCDIR name no $f file"; exit 1; }
done
stating(){ # list line: the first file the list names holding a line that is exactly `line`
  while IFS= read -r f; do f=${f%$'\r'}
    case "$f" in ''|'#'*|';'*|'//'*) continue ;; esac
    [ -f "$TREE/$f" ] && grep -qxF -- "$2" "$TREE/$f" && { echo "$f"; return; }
  done < "$RCDIR/$1.packsources"; }
ALLNPC=$(stating npc '[man]')
ALLENUM=$(stating enum 'val=0,15 fps')
ALLUNDERLAY=$(stating underlay 'colour=0xB7D49A')
for f in ALLNPC ALLENUM ALLUNDERLAY; do
  [ -n "${!f}" ] || { echo "servcache-reload: no file the world's lists in $RCDIR name states $f's record"; exit 1; }
done
mkdir -p "$SCR/orig"
# Kept by role, not by file name: two roles may be one file ([man] is stated
# where its server fields are).
EDITED="NPC SPAWN SCRIPT ALLNPC ALLENUM ALLUNDERLAY VARP"
for v in $EDITED; do cp -p "$TREE/${!v}" "$SCR/orig/$v"; done
restore(){ for v in $EDITED; do cp -p "$SCR/orig/$v" "$TREE/${!v}"; done; }
# [man]'s name back to `Man`, leaving the rest of the file as the steps left it.
unname(){ sed -i '/^\[man\]$/,/^name=/ s/^name=Man .*$/name=Man/' "$TREE/$ALLNPC"; }
# ... and the scripts directory compiled from the restored tree again, since
# the steps compiled edited sources into it.
cleanup(){ restore; for m in old new; do [ -n "${PID[$m]:-}" ] && kill ${PID[$m]} 2>/dev/null; done
  [ -n "${COMPILED:-}" ] && compile; }
trap cleanup EXIT

t0=$(date +%s)
compile(){ COMPILED=1; "$SSC" --sources "$RCDIR/script.packsources" --out "$SCRIPTS" --content-root "$TREE" > "$SCR/ssc.log" 2>&1; }
oldpack(){ "$CP" pack --revconfig "$RC" --server-only --server-out "$OLDPACK" --defaults=warn > "$SCR/cachepack.log" 2>&1; }
# A whole build: on the base cache when there is one. `--exact` re-states the
# revision's own cache, and a labelled revision's exact build refuses a client
# record that is not the cache's (client.crcs), which every client step makes.
build(){ "$TP" build "${1:-$RC}" $([ -n "$BASE" ] || echo --exact) ${BASE:+--base "$BASE"} --client-out "${2:-$CLI}" --server-out "${3:-$SRV}" > "$SCR/torirspack.log" 2>&1; }
# The rebuild after a server-only edit (see the top).
srvbuild(){
  if [ "$REBUILD" = full ]; then build; return; fi
  "$TP" server "$RC" --client "$CLI" --base "$BASE" --out "$SRV" > "$SCR/torirspack.log" 2>&1
}
# Today's server pack and the server cache, packed at once; the step checks the
# server cache's rc, as before (today's pack is checked by the worlds' dumps).
oldpack_and(){ oldpack & local op=$!; "$@"; local rc=$?; wait $op; return $rc; }

compile; check $? "sscompile"
oldpack & OLDPACK_PID=$!
build; BUILD_RC=$?
wait $OLDPACK_PID; check $? "today's server pack"
check $BUILD_RC "torirspack build"
# What a whole build wrote, for the no-op step's comparison.
rm -rf "$SCR/srv_full"; cp -a "$SRV" "$SCR/srv_full"
echo "servcache-reload: inputs built in $(( $(date +%s) - t0 )) s"

declare -A PID FD
start(){ # mode
  local m=$1
  # The reload finds the content tree as the server does (TORIRSSERVER_CONTENT),
  # not from the boot's argument.
  export TORIRSSERVER_CONTENT="$TREE"
  rm -f "$SCR/$m.in" "$SCR/$m.out"; mkfifo "$SCR/$m.in"; : > "$SCR/$m.out"
  if [ $m = new ]; then
    env TORIRSSERVER_SERVER_CACHE="$SRV" TORIRSSERVER_CACHE="$CLI" TORIRSSERVER_RELOAD_LOCK_WAIT_MS=3000 \
      "$BIN" "$TREE" "$CLI" "$SCRIPTS" < "$SCR/$m.in" > "$SCR/$m.out" 2> "$SCR/$m.log" &
  else
    # Today's world serves the same build's client cache, as the selftest's
    # old mode does: the two worlds differ only in where the server half
    # comes from.
    env -u TORIRSSERVER_SERVER_CACHE TORIRSSERVER_PACK_DIR="$OLDPACK" TORIRSSERVER_CACHE="$CLI" \
      "$BIN" "$TREE" "$CLI" "$SCRIPTS" < "$SCR/$m.in" > "$SCR/$m.out" 2> "$SCR/$m.log" &
  fi
  PID[$m]=$!
  if [ $m = new ]; then exec 4> "$SCR/$m.in"; FD[$m]=4; else exec 3> "$SCR/$m.in"; FD[$m]=3; fi
}
oks(){ grep -c '^ok$' "$SCR/$1.out"; }
await(){ # mode count
  while [ "$(oks $1)" -lt "$2" ]; do
    if ! kill -0 ${PID[$1]} 2>/dev/null; then echo "servcache-reload: the $1 world died (see $SCR/$1.log)"; exit 1; fi
    sleep 0.2
  done
}
send(){ # mode command...
  local m=$1; shift; local n; n=$(oks $m)
  echo "$*" >&${FD[$m]}
  await $m $((n+1))
}
# The last reload's answer of a world.
answer(){ awk '/^status /{buf=""} {buf=buf $0 "\n"} END{printf "%s", buf}' "$SCR/$1.out" | sed '/^ok$/d'; }
status(){ answer $1 | sed -n 's/^status //p' | tail -1; }

start old; start new
await old 1; await new 1
check 0 "both worlds booted ($(head -1 $SCR/old.out), $(head -1 $SCR/new.out))"

dumps(){ # step
  send old dump "$SCR/$1.old.dump"; send new dump "$SCR/$1.new.dump"
  cmp -s "$SCR/$1.old.dump" "$SCR/$1.new.dump"
  check $? "$1: the two worlds hold the same ($(wc -l < $SCR/$1.old.dump) dump lines)"
  if ! cmp -s "$SCR/$1.old.dump" "$SCR/$1.new.dump"; then diff "$SCR/$1.old.dump" "$SCR/$1.new.dump" | head -10; fi
}
reload_both(){ # step, old reload args
  local step=$1; shift
  send old reload "$@"; answer old > "$SCR/$step.old.answer"
  send new reload; answer new > "$SCR/$step.new.answer"
  [ "$(status old)" = 0 ]; check $? "$step: today's reload OK ($(grep '^counts' $SCR/$step.old.answer))"
  [ "$(status new)" = 0 ]; check $? "$step: the server-cache reload OK ($(grep '^counts' $SCR/$step.new.answer))"
}
# A reload names a spawn file as the world's spawn.packsources does.
SPAWNREL=$SPAWN

dumps boot

# 0. Nothing changed: each world's inputs rebuilt as they are, RELOADed with
#    every row today's editor would send; both worlds hold what they held.
compile; oldpack_and srvbuild; check $? "no-op: rebuilt ($REBUILD)"
if [ "$REBUILD" != full ]; then
  # inputs.stat is left out: it records the inputs' sizes and mtimes, and the
  # step's sscompile has rewritten some of them since the whole build.
  diff -rq -x .pack.lock -x inputs.stat "$SCR/srv_full" "$SRV" > "$SCR/srv_full.diff" 2>&1
  check $? "no-op: the server-only rebuild wrote the server cache the whole build wrote ($(wc -l < "$SCR/srv_full.diff") files differ)"
fi
reload_both noop script "$SCRIPTS" group 255 9 spawn $SPAWNREL
dumps noop
cmp -s "$SCR/boot.old.dump" "$SCR/noop.old.dump"; check $? "no-op: today's world unchanged"
cmp -s "$SCR/boot.new.dump" "$SCR/noop.new.dump"; check $? "no-op: the server-cache world unchanged"
grep -q "config: no record changed" "$SCR/noop.new.answer" && grep -q "scripts: none changed" "$SCR/noop.new.answer" &&
  grep -q "spawns: the mapspawns index is unchanged" "$SCR/noop.new.answer"
check $? "no-op: the server-cache reload says nothing changed"

# 1. A server field of an npc: [man] hitpoints 7 -> 9.
sed -i '/^\[man\]$/,/^hitpoints=/ s/^hitpoints=7$/hitpoints=9/' "$TREE/$NPC"
oldpack_and srvbuild; check $? "npc field: rebuilt"
reload_both npcfield group 255 9
dumps npcfield
grep -q " man hp 9 " "$SCR/npcfield.new.dump"; check $? "npc field: man has 9 hitpoints"

# 2. A script body.
sed -i 's/Bob turns your axe over in his hands and gives it back\./Bob turns your axe over in his hands and gives it back, reloaded./' "$TREE/$SCRIPT"
compile; check $? "script: compiled"; srvbuild; check $? "script: rebuilt"
reload_both script script "$SCRIPTS"
dumps script
[ "$(diff "$SCR/npcfield.new.dump" "$SCR/script.new.dump" | grep -c '^> script ')" -ge 1 ]; check $? "script: a script's code changed in the dump"

# 3. A `.spawn` row added.
sed -i '0,/^==== NPC ====$/ s/^==== NPC ====$/==== NPC ====\nman                                           3222  3220 0/' "$TREE/$SPAWN"
srvbuild; check $? "spawn add: rebuilt"
reload_both spawnadd spawn $SPAWNREL
dumps spawnadd
grep -q "^spawn npc [0-9]* [0-9]* 3222 3220 0 " "$SCR/spawnadd.new.dump"; check $? "spawn add: the row is in the roster"

# 4. A `.spawn` row removed (one that was there at boot).
sed -i '/^wilfred  *3228  *3245 0$/d' "$TREE/$SPAWN"
srvbuild; check $? "spawn remove: rebuilt"
reload_both spawnremove spawn $SPAWNREL
dumps spawnremove
! grep -q " 3228 3245 0 " "$SCR/spawnremove.new.dump"; check $? "spawn remove: wilfred's row is gone"

# 5. A suppression row (of a generated-lane row).
sed -i '0,/^==== NPC ====$/ s/^==== NPC ====$/==== NPC ====\n-giantspider1                                 3200  3238 0/' "$TREE/$SPAWN"
srvbuild; check $? "suppression: rebuilt"
reload_both suppress spawn $SPAWNREL
dumps suppress
! grep -q "^spawn npc [0-9]* [0-9]* 3200 3238 0 " "$SCR/suppress.new.dump"; check $? "suppression: the generated row is gone"

# ---- the server-cache reload's refusals and waits (that world only) ----
before=$SCR/suppress.new.dump
same_world(){ send new dump "$SCR/$1.new.dump"; cmp -s "$before" "$SCR/$1.new.dump"; check $? "$1: the world is as it was"; }

# A build holding the lock past the reload's wait: a clean refusal.
flock -x "$SRV/.pack.lock" sleep 6 & HOLD=$!; sleep 0.5
send new reload; answer new > "$SCR/locktimeout.answer"
[ "$(status new)" = 2 ] && grep -q "for more than 3000 ms" "$SCR/locktimeout.answer"; check $? "lock held 6 s: refused after 3000 ms"
wait $HOLD
same_world locktimeout
# A build holding it briefly: the reload waits, then reads the finished cache.
flock -x "$SRV/.pack.lock" sleep 1.5 & HOLD=$!; sleep 0.3
send new reload; answer new > "$SCR/lockwait.answer"; wait $HOLD
[ "$(status new)" = 0 ]; check $? "lock held 1.5 s: the reload waited and read the cache"
# ...on its worker: the caller polled (a tick each) the whole time.
[ "$(sed -n 's/^async polls \([0-9]*\) .*/\1/p' "$SCR/lockwait.answer")" -ge 500 ] 2>/dev/null
check $? "lock held 1.5 s: the world kept ticking while the worker waited ($(grep '^async' $SCR/lockwait.answer))"
grep -q "waits\|waiting\|wait" "$SCR/new.log"; check $? "lock held 1.5 s: the wait was said"

# A client-visible edit: the npc's name.
sed -i '/^\[man\]$/,/^name=/ s/^name=Man$/name=Man of Lumbridge/' "$TREE/$ALLNPC"
grep -q "^name=Man of Lumbridge$" "$TREE/$ALLNPC"; check $? "client edit: [man] renamed in $ALLNPC"
# ... built into another client directory: the server cache's stamp no longer
#     names the client cache the world serves.
rm -rf "$SCR/cli_other"
build "$RC" "$SCR/cli_other" "$SRV"; check $? "stamp: built against another client cache"
send new reload; answer new > "$SCR/stamp.answer"
[ "$(status new)" = 2 ] && grep -q "pair (stamp" "$SCR/stamp.answer"; check $? "stamp: refused"
same_world stamp
# ... built as a pair: a changed client master index, taken live as today's
#     reload takes a client edit: the changed archives invalidated.
build; check $? "client master: rebuilt as a pair"
send new reload; answer new > "$SCR/client.answer"
[ "$(status new)" = 0 ] && grep -q "client cache: master index" "$SCR/client.answer"; check $? "client master: reloaded, archives invalidated ($(grep 'client cache' $SCR/client.answer))"
unname; build; send new reload; answer new > "$SCR/client_back.answer"
[ "$(status new)" = 0 ]; check $? "client master: the edit undone and reloaded"

# Another world: refused, a restart.
if [ -n "$OTHER_RC" ]; then
  send new dump "$SCR/world_before.new.dump"; before=$SCR/world_before.new.dump
  build "$OTHER_RC"; check $? "world: the other world built into the same directories"
  send new reload; answer new > "$SCR/world.answer"
  [ "$(status new)" = 2 ]; check $? "world: refused"
  same_world world
  build; send new reload; answer new > "$SCR/world_back.answer"
  [ "$(status new)" = 0 ]; check $? "world: this world rebuilt and reloaded"
fi

# ---- a pair in folders of its own (control version 2: RELOAD names them) ----
# An editor builds every pair into a new folder (Windows cannot replace a
# cache a server holds open) and names it in the reload. Applied: the world
# runs the new folder's pair and holds nothing of the old one open (it can
# be deleted). RESTART_NEEDED or FAILED: it keeps the folder it ran, and
# holds nothing of the refused one.
GEN=$SCR/gen
open_in(){ # dir: 0 when the server-cache world holds a file under it open
  ls -l /proc/${PID[new]}/fd 2>/dev/null | grep -q -- "-> $1/"; }
rm -rf "$GEN"; mkdir -p "$GEN/1" "$GEN/2" "$GEN/3" # torirspack stages beside each output
open_in "$SRV" && open_in "$CLI"; check $? "folders: the world holds the pair it runs ($SRV, $CLI)"
sed -i '/^\[man\]$/,/^hitpoints=/ s/^hitpoints=[0-9]*$/hitpoints=11/' "$TREE/$NPC"
build "$RC" "$GEN/1/client" "$GEN/1/server"; check $? "folders: generation 1 built into folders of its own"
send new reload server "$GEN/1/server" client "$GEN/1/client"; answer new > "$SCR/gen1.answer"
[ "$(status new)" = 0 ] && grep -q "switching from $SRV to $GEN/1/server" "$SCR/gen1.answer"
check $? "folders: a RELOAD naming generation 1 switched to it ($(grep '^counts' $SCR/gen1.answer))"
grep -q "client cache: unchanged .* now served from $GEN/1/client" "$SCR/gen1.answer"
check $? "folders: the same client cache in a new folder is served from it"
send new dump "$SCR/gen1.new.dump"; grep -q " man hp 11 " "$SCR/gen1.new.dump"; check $? "folders: man has 11 hitpoints"
! open_in "$SRV" && ! open_in "$CLI"; check $? "folders: nothing of the old pair is open any more"
open_in "$GEN/1/server" && open_in "$GEN/1/client"; check $? "folders: generation 1's server and client caches are open"
# A boot-only change (a varp's scope: players' varps are laid out by the varp
# records at boot): RESTART_NEEDED, generation 1 kept.
sed -i '/^\[varp_torirs_tanner_werewolf\]$/,/^scope=/ s/^scope=temp$/scope=perm/' "$TREE/$VARP"
grep -q "^scope=perm$" "$TREE/$VARP"; check $? "folders: varp_torirs_tanner_werewolf's scope changed"
# ... and a client-visible edit beside it, so generation 2's client cache is
# not generation 1's (the mixed pair below must fail its stamp).
sed -i '/^\[man\]$/,/^name=/ s/^name=Man$/name=Man of generation 2/' "$TREE/$ALLNPC"
build "$RC" "$GEN/2/client" "$GEN/2/server"; check $? "folders: generation 2 (a varp changed) built"
unname
send new reload server "$GEN/2/server" client "$GEN/2/client"; answer new > "$SCR/gen2.answer"
[ "$(status new)" = 1 ]; check $? "folders: generation 2 is RESTART_NEEDED ($(grep '^restart' $SCR/gen2.answer | head -1))"
grep -q "^restart config varp varp_torirs_tanner_werewolf changed: read at boot" "$SCR/gen2.answer"
check $? "folders: the restart row names the kind (varp) and the changed record, and why ($(grep '^restart' $SCR/gen2.answer | head -1 | cut -c1-120))"
open_in "$GEN/1/server" && open_in "$GEN/1/client" && ! open_in "$GEN/2/server" && ! open_in "$GEN/2/client"
check $? "folders: RESTART_NEEDED: generation 1 still open, nothing of generation 2"
# Half of one pair and half of another: FAILED (stamp), generation 1 kept.
send new reload server "$GEN/2/server" client "$GEN/1/client"; answer new > "$SCR/gen_mixed.answer"
[ "$(status new)" = 2 ] && grep -q "pair (stamp" "$SCR/gen_mixed.answer"; check $? "folders: two builds' halves are FAILED (stamp)"
open_in "$GEN/1/server" && ! open_in "$GEN/2/server"; check $? "folders: FAILED: generation 1 still open, nothing of generation 2"
send new reload server "$GEN/2/server"; answer new > "$SCR/gen_half.answer"
[ "$(status new)" = 2 ] && grep -q "a pair is switched whole" "$SCR/gen_half.answer"; check $? "folders: a server cache named without its client cache is FAILED"
# The varp back, a client-visible edit instead: applied, archives invalidated.
cp "$SCR/orig/VARP" "$TREE/$VARP"
sed -i '/^\[man\]$/,/^name=/ s/^name=Man$/name=Man of the generations/' "$TREE/$ALLNPC"
build "$RC" "$GEN/3/client" "$GEN/3/server"; check $? "folders: generation 3 (a client edit) built"
send new reload server "$GEN/3/server" client "$GEN/3/client"; answer new > "$SCR/gen3.answer"
[ "$(status new)" = 0 ] && grep -q "client cache: master index" "$SCR/gen3.answer"; check $? "folders: generation 3 applied, its client cache's archives invalidated"
! open_in "$GEN/1/server" && ! open_in "$GEN/1/client" && open_in "$GEN/3/server" && open_in "$GEN/3/client"
check $? "folders: generation 1 closed, generation 3 open"
rm -rf "$GEN/1" "$GEN/2"; check $? "folders: the old generations are deleted under the running world"
send new reload; answer new > "$SCR/gen3_again.answer"
[ "$(status new)" = 0 ]; check $? "folders: an unnamed RELOAD re-reads the running pair (generation 3) in place"
# A floor recoloured (the minimap's Recolour): taken live, no restart. The
# server keeps no floor table; its clients are owed the rebuilt floors.
mkdir -p "$GEN/4"
sed -i '0,/^colour=0xB7D49A$/ s/^colour=0xB7D49A$/colour=0xB7D49B/' "$TREE/$ALLUNDERLAY"
grep -q "^colour=0xB7D49B$" "$TREE/$ALLUNDERLAY"; check $? "floor: underlay_1 recoloured in $ALLUNDERLAY"
# ... and an enum's value beside it (enums reload live: the values of an enum
# the boot's names know).
sed -i '0,/^val=0,15 fps$/ s/^val=0,15 fps$/val=0,16 fps/' "$TREE/$ALLENUM"
build "$RC" "$GEN/4/client" "$GEN/4/server"; check $? "floor: generation 4 (an underlay recoloured) built"
send new reload server "$GEN/4/server" client "$GEN/4/client"; answer new > "$SCR/gen4.answer"
[ "$(status new)" = 0 ] && grep -q "config: kind 1 (underlay) replaced: the server keeps no floor table" "$SCR/gen4.answer"
check $? "floor: generation 4 applied live ($(grep 'kind 1 (underlay)' $SCR/gen4.answer | head -1))"
grep -q "client cache: master index" "$SCR/gen4.answer"; check $? "floor: its client cache's archives invalidated"
grep -q "config: kind 8 (enum) replaced: [0-9]* enum(s) replaced" "$SCR/gen4.answer"
check $? "enum: the changed enum applied live with it ($(grep 'kind 8 (enum)' $SCR/gen4.answer | head -1))"
cp "$SCR/orig/ALLUNDERLAY" "$TREE/$ALLUNDERLAY"; cp "$SCR/orig/ALLENUM" "$TREE/$ALLENUM"
unname

# Every server-cache reload above was prepared on the worker, and the
# thread that applied it never waited on a lock or on the preparation.
asyncs=$(grep -c '^async ' "$SCR/new.out"); nowait=$(grep -c '^async .* waits 0$' "$SCR/new.out")
[ "$asyncs" -gt 0 ] && [ "$asyncs" = "$nowait" ]
check $? "off the tick: $asyncs reload(s) prepared on the worker, $nowait with no wait on the applying thread"
grep -q "^line reload: prepared in [0-9]* ms off the tick" "$SCR/new.out"; check $? "off the tick: the answer gives the timings ($(grep -m1 '^line reload: prepared' "$SCR/new.out" | cut -c1-160))"

send old quit; send new quit
echo "servcache-reload: $CHECKS checks, $FAILS failed ($(( $(date +%s) - t0 )) s)"
[ $FAILS = 0 ]
