#!/bin/sh
#
# The multi-PROCESS half of ToriRSMapEd, which no in-process test can reach:
# a real daemon, several client processes, and the Client (session group)
# scoping that decides who hears what.
#
# What it proves, and why each one matters:
#
#   1. Separate processes attach to one daemon and are told their Client id.
#   2. A connection publishing state reaches the OTHER connections of its
#      Client — the viewer-click-to-controller path, across process
#      boundaries, with no shared memory anywhere.
#   3. A different Client hears none of it. This is the isolation the design
#      turns on: two people editing one world must not fight over a
#      selection.
#   4. A late joiner's STATE_SYNC replays its own Client's store and nobody
#      else's.
#   5. The authoritative document answers a square open to a client that
#      holds no document of its own.
#   7. cfg-copy (SAVE_AS on a config record) through the daemon: the copy's
#      block and its pinned name table line land byte-exact
#      on save; a second copy takes the next id; undo takes the whole copy
#      back as one step; a taken name, a missing source and a non-config
#      type are refused.
#   8. spawn-edit / spawn-move / cfg-set through the daemon: a move rewrites
#      one line of a hand-written .spawn in place (its comment kept), a kind
#      change is a delete + add, undo + save puts the file back byte for
#      byte, a row the file does not hold is refused; cfg-set edits a record
#      block of the world's record file (scripts/npcs/t/npcs.npc) and of an
#      overlay ("<type>:<name>@<content path>") and save writes exactly that.
#   9. The named areas (editor/areas.txt): area-set marks an area (rectangles,
#      level, quoted name with a space), a second area-set of the same name
#      replaces it keeping its colour and note, `rename` renames it, a taken
#      name is refused, collection-set lists squares (a bad key is refused),
#      `areas` prints the records, area-remove + undo restores the row, save
#      writes the file with its header, and removing everything then saving
#      removes the file.
#  10. The catalog palettes (editor/palettes.txt): palette-set 0 fills the
#      first free slot (with a pose), a held slot is replaced, slot 11 is
#      refused, `palettes` lists, rename moves every line, palette-remove of a
#      slot + undo, save writes the file with its header, palette-remove with
#      no slot deletes the palette and the emptied file goes on save.
#  11. Accounts (torirs_maped_accounts.h) through a SECOND daemon bound to a
#      live dir (--repo-root + --live-dir beside the scratch tree; no binary is
#      run): `accounts` lists none, account-new makes a save from a fixture
#      (a bad password refused), account-set writes the position, a stat, a
#      varp and an item into the save and queues a quest cheat, account-place
#      moves the save, account-view reads it back, account-use makes it the
#      play account (remembered in accounts.ini), account-dup / account-delete.
#
# Document facts (FACT_CMD/FACT_SAVED) are proven in test-torirsmaped-embed,
# which has real mirror documents to apply them to; this script covers what
# that one structurally cannot — that the same protocol works between
# processes.
#
# Three parts run at once, each on daemons of its own over a copy of the
# fixture tree: 1-10 (one daemon, then the WebSocket probe), 11 (accounts) and
# 12 (sessions). Run one after another they were the test's whole wall time
# (347 s on a loaded Windows run, where every torirsmapedctl call is a process
# start); nothing in one part reads what another writes.
#
#   maped_daemon_test.sh <daemon-binary> <ctl-binary> <scratch-dir> <sample-jm2> <sample-jl2>

set -eu

DAEMON="$1"
CTL="$2"
SCRATCH="$3"
SAMPLE_JM2="$4"
SAMPLE_JL2="$5"
# Every daemon binds port 0 and says the port it got in its --port-file: a
# fixed port (43611.., then a block from the runner) met whatever else held it
# on a machine many sessions share -- another run of this test, a js5_server,
# an ephemeral port -- and the checks talked to that process or the daemon
# could not bind (2026-12-01, 2026-12-13). A port picked by a probe socket and
# released could be taken before the daemon bound it.

# start_daemon <log> <port-file> <daemon args...>: start one in the background
# (its pid in DAEMON_STARTED), with the NAME=value words of DAEMON_ENV in its
# environment (through env: an assignment in front of a shell function is not
# exported by every sh); wait_serving below reads the port it bound.
DAEMON_ENV=""
start_daemon() {
    _log="$1"; _pf="$2"; shift 2
    rm -f "$_pf"
    # shellcheck disable=SC2086 # DAEMON_ENV is a list of words
    env $DAEMON_ENV "$DAEMON" 0 --port-file "$_pf" "$@" > "$_log" 2>&1 &
    DAEMON_STARTED=$!
}

# wait_serving <log> <pid> <port-file>: wait for the port file, then for the
# daemon's "serving ... on 127.0.0.1:<port>" line (it prints it once bound and
# loaded); the port in SERVED_PORT. Stop the part, saying why, if the daemon
# exits first.
wait_serving() {
    _log="$1"; _pid="$2"; _pf="$3"; _i=0; SERVED_PORT=""
    while [ "$_i" -lt 600 ]; do
        if [ -z "$SERVED_PORT" ] && [ -s "$_pf" ]; then
            SERVED_PORT="$(tr -d '\r\n ' < "$_pf")"
        fi
        if [ -n "$SERVED_PORT" ] && grep -q "on 127.0.0.1:$SERVED_PORT" "$_log" 2>/dev/null; then
            return 0
        fi
        kill -0 "$_pid" 2>/dev/null || break
        sleep 0.1
        _i=$((_i + 1))
    done
    echo "FAIL: the daemon of $_log is not serving (port '${SERVED_PORT}'): $(tail -n 3 "$_log" | tr '\n' ' ')"
    exit 1
}

# Wait until a backgrounded `watch` has subscribed ("watching" in its log).
wait_watching() {
    _i=0
    while [ "$_i" -lt 300 ]; do
        grep -q "^watching" "$1" 2>/dev/null && return 0
        sleep 0.1
        _i=$((_i + 1))
    done
    echo "FAIL: the watcher writing $1 never subscribed: $(tail -n 3 "$1" | tr '\n' ' ')"
    exit 1
}

FAILURES=0
CHECKS=0

check() {
    CHECKS=$((CHECKS + 1))
    if [ "$1" = "1" ]; then
        :
    else
        echo "FAIL: $2"
        FAILURES=$((FAILURES + 1))
    fi
}

contains() {
    # contains <file> <needle> <description>
    if grep -qF -- "$2" "$1"; then check 1 "$3"; else check 0 "$3 (looked for '$2' in $1)"; fi
}

lacks() {
    if grep -qF -- "$2" "$1"; then check 0 "$3 (found '$2' in $1)"; else check 1 "$3"; fi
}

rm -rf "$SCRATCH" "$SCRATCH".?.log "$SCRATCH".?.count "$SCRATCH".?.port
# The scratch names its revision, t, its one world: its name tables are in
# pack/t/, its files in t's folder of each feature (scripts/<feature>/t/).
mkdir -p "$SCRATCH/maps" "$SCRATCH/scripts/props/t" "$SCRATCH/scripts/npcs/t" "$SCRATCH/pack/t"
printf '[cache]\nrev_name = t\n\n[worlds]\nlist = t\n' > "$SCRATCH/meta.ini"
cp "$SAMPLE_JM2" "$SCRATCH/maps/"
cp "$SAMPLE_JL2" "$SCRATCH/maps/"

# A loc type of two records for cfg-copy (7): a repeated key, a comment and a
# blank line inside the block, an empty value and a value past what one
# CFG_FIELD carries (both go across as splices).
LONG_VALUE=$(printf 'x%.0s' $(seq 1 240))
{
    printf '// two locs for cfg-copy\n\n'
    printf '[src_loc]\nname=Crate\nmodels=15402\n// a comment the copy drops\nparam=a,1\n'
    printf 'desc=\nparam=b,2\nop1=Search\nlongfield=%s\n\n' "$LONG_VALUE"
    printf '[other_loc]\nname=Other\n'
} > "$SCRATCH/scripts/props/t/props.loc"

# A hand-written edited spawn file, an npc record and an overlay for 8 (a
# second listed file stating [guard], after its home in merge order). The
# spawn file is in the tree revision's place of the edited spawns (t: the
# daemon names no pack revconfig), scripts/areas/edited/t/, where
# Editor_HostServerRoot and EDITOR_WORLDFILE_SPAWN send a spawn save.
mkdir -p "$SCRATCH/scripts/areas/edited/t" "$SCRATCH/scripts/shops/t"
printf '// hand-written\n==== NPC ====\ngoblin   3205  3210 0   // keep me\nrat                                           3206  3211 0\n' \
    > "$SCRATCH/scripts/areas/edited/t/m50_50.spawn"
cp "$SCRATCH/scripts/areas/edited/t/m50_50.spawn" "$SCRATCH/m50_50.spawn.before"
printf '[guard]\nname=Guard\n' > "$SCRATCH/scripts/npcs/t/npcs.npc"
printf '0=guard\n' > "$SCRATCH/pack/t/npc.pack"
printf '// authored\n[guard]\nwanderrange=2\n\n[other]\nwanderrange=1\n' > "$SCRATCH/scripts/shops/t/guards.npc"
# The tree revision's id table (pack/<rev>/<type>.pack).
printf '// Our loc ids.\n0=src_loc\n1=other_loc\n' > "$SCRATCH/pack/t/loc.pack"
# Its record lists (editor/editor_records.h: records are found through them;
# editor/test/editor_test_lists.h is the C tests' twin).
for type in loc npc; do
    (cd "$SCRATCH" && find scripts -name "*.$type" | sort) > "$SCRATCH/pack/t/$type.packsources"
done

part_a() {
    # --repo-root '' disables baking: a test must never shell out to a cache build.
    start_daemon "$SCRATCH/daemon.log" "$SCRATCH.a.port" --content-dir "$SCRATCH" --repo-root ''
    DAEMON_PID=$DAEMON_STARTED
    trap 'kill "$DAEMON_PID" 2>/dev/null || true' EXIT INT TERM
    wait_serving "$SCRATCH/daemon.log" "$DAEMON_PID" "$SCRATCH.a.port"
    PORT=$SERVED_PORT

# 1. Two processes attach and are granted distinct Clients.
"$CTL" --port "$PORT" status > "$SCRATCH/status_a.log" 2>&1
"$CTL" --port "$PORT" status > "$SCRATCH/status_b.log" 2>&1
contains "$SCRATCH/status_a.log" "as client 1" "the first connection is granted Client 1"
contains "$SCRATCH/status_b.log" "as client 2" "the second connection is granted Client 2"
contains "$SCRATCH/status_a.log" "1 square(s) in the tree" "the daemon serves its content tree"

# 2 + 3. State reaches one Client's connections and no other's.
# Explicit pids, never job specs: this runs under a non-interactive shell
# with no job control, where `wait %1` is an error and `wait` alone would
# block on the daemon, which never exits.
# The watchers stay until Client 1's watcher has printed both facts (or 60 s
# pass), not for a fixed 4 s: on a loaded machine, or on Windows where each
# process starts slowly, the two publishing processes took longer than that
# and the watcher had left before the tool change came. `select` and `tool`
# return once the server has applied the publish (torirsmapedctl
# publish_state), so the broadcast is already on its way when they do.
"$CTL" --port "$PORT" --client 1 watch 60 > "$SCRATCH/watch_c1.log" 2>&1 &
WATCH_C1=$!
"$CTL" --port "$PORT" --client 2 watch 60 > "$SCRATCH/watch_c2.log" 2>&1 &
WATCH_C2=$!
wait_watching "$SCRATCH/watch_c1.log"
wait_watching "$SCRATCH/watch_c2.log"
"$CTL" --port "$PORT" --client 1 select 3200 3200 0 > "$SCRATCH/select.log" 2>&1
"$CTL" --port "$PORT" --client 1 tool 2 > "$SCRATCH/tool.log" 2>&1
_i=0
while [ "$_i" -lt 600 ]; do
    grep -q "sel  terrain at 3200,3200 level 0" "$SCRATCH/watch_c1.log" 2>/dev/null \
        && grep -q "tool 2" "$SCRATCH/watch_c1.log" 2>/dev/null && break
    sleep 0.1
    _i=$((_i + 1))
done
# Client 2's watcher was sent the same broadcasts' worth of time to print a
# misrouted one: a second more, then both go.
sleep 1
kill "$WATCH_C1" "$WATCH_C2" 2>/dev/null || true
wait "$WATCH_C1" 2>/dev/null || true
wait "$WATCH_C2" 2>/dev/null || true

contains "$SCRATCH/watch_c1.log" "sel  terrain at 3200,3200 level 0" \
    "a Client's own connections receive its selection, across processes"
contains "$SCRATCH/watch_c1.log" "tool 2" "and its tool change"
lacks "$SCRATCH/watch_c2.log" "sel  terrain" \
    "another Client never hears that selection"
lacks "$SCRATCH/watch_c2.log" "tool 2" "nor the tool change"

# 4. STATE_SYNC replays this Client's store only.
"$CTL" --port "$PORT" --client 1 sync > "$SCRATCH/sync_c1.log" 2>&1
"$CTL" --port "$PORT" --client 2 sync > "$SCRATCH/sync_c2.log" 2>&1
contains "$SCRATCH/sync_c1.log" "2 state key(s)" "a late joiner replays its Client's two keys"
contains "$SCRATCH/sync_c1.log" "sel  terrain at 3200,3200" "with the stored values"
contains "$SCRATCH/sync_c2.log" "0 state key(s)" "the other Client's store is empty"

# 5. The authoritative document answers a client that holds none.
"$CTL" --port "$PORT" open 50 50 > "$SCRATCH/open.log" 2>&1
contains "$SCRATCH/open.log" "m50_50 open:" "the document answers a square open"
contains "$SCRATCH/open.log" "dirty map=0 loc=0" "a freshly opened square is clean"

# 7. cfg-copy through the daemon.
cp "$SCRATCH/scripts/props/t/props.loc" "$SCRATCH/props.loc.before"
cp "$SCRATCH/pack/t/loc.pack" "$SCRATCH/loc.pack.before"
"$CTL" --port "$PORT" cfg-copy loc src_loc copy_loc > "$SCRATCH/copy.log" 2>&1 || true
contains "$SCRATCH/copy.log" "copied loc:src_loc to loc:copy_loc, id 2" \
    "cfg-copy pins the next id past the table's highest (2)"
"$CTL" --port "$PORT" save > "$SCRATCH/copy_save.log" 2>&1 || true
contains "$SCRATCH/copy_save.log" "loc:copy_loc" "save writes the copied record"
contains "$SCRATCH/copy_save.log" "table:t/loc" "and the id table"
# The copy is the world's own new record: its own file in t's folder of the
# new records (editor_worldfile.h EDITOR_WORLDFILE_RECORD,
# scripts/general/t/), named in t's loc list; the source's file is untouched.
COPY_FILE="$SCRATCH/scripts/general/t/copy_loc.loc"
{
    printf '[copy_loc]\nname=Crate\nmodels=15402\nparam=a,1\ndesc=\nparam=b,2\nop1=Search\n'
    printf 'longfield=%s\n' "$LONG_VALUE"
} > "$SCRATCH/copy_loc.expected"
if cmp -s "$SCRATCH/copy_loc.expected" "$COPY_FILE"; then
    check 1 "scripts/general/t/copy_loc.loc is exactly [copy_loc] with every field"
else
    check 0 "scripts/general/t/copy_loc.loc is exactly [copy_loc] with every field"
    diff "$SCRATCH/copy_loc.expected" "$COPY_FILE" | head -20
fi
check "$(grep -qx 'scripts/general/t/copy_loc.loc' "$SCRATCH/pack/t/loc.packsources" && echo 1)" \
    "t's loc list names the copy's file"
check "$(cmp -s "$SCRATCH/props.loc.before" "$SCRATCH/scripts/props/t/props.loc" && echo 1)" \
    "the source's props.loc is untouched"
{ cat "$SCRATCH/loc.pack.before"; printf '2=copy_loc\n'; } > "$SCRATCH/loc.pack.expected"
if cmp -s "$SCRATCH/loc.pack.expected" "$SCRATCH/pack/t/loc.pack"; then
    check 1 "pack/t/loc.pack gains exactly one pinned 2=copy_loc line"
else
    check 0 "pack/t/loc.pack gains exactly one pinned 2=copy_loc line"
fi
cp "$SCRATCH/scripts/props/t/props.loc" "$SCRATCH/props.loc.saved"
cp "$SCRATCH/pack/t/loc.pack" "$SCRATCH/loc.pack.saved"

"$CTL" --port "$PORT" cfg-copy loc src_loc copy_two > "$SCRATCH/copy2.log" 2>&1 || true
contains "$SCRATCH/copy2.log" "copied loc:src_loc to loc:copy_two, id 3" \
    "a second copy takes the next id"
"$CTL" --port "$PORT" undo > "$SCRATCH/copy_undo.log" 2>&1 || true
contains "$SCRATCH/copy_undo.log" "undo " "undo answers"
lacks "$SCRATCH/copy_undo.log" "undo 0 command(s)" "and takes the copy back"
"$CTL" --port "$PORT" save > "$SCRATCH/copy_save2.log" 2>&1 || true
for f in scripts/props/t/props.loc pack/t/loc.pack; do
    b=$(basename "$f")
    if cmp -s "$SCRATCH/$f" "$SCRATCH/$b.saved"; then
        check 1 "after undo + save, $f is byte-identical to before the second copy"
    else
        check 0 "after undo + save, $f is byte-identical to before the second copy"
    fi
done
"$CTL" --port "$PORT" cfg-copy loc src_loc copy_loc > "$SCRATCH/copy_taken.log" 2>&1 || true
contains "$SCRATCH/copy_taken.log" "was refused" "copying onto a taken name is refused"
"$CTL" --port "$PORT" cfg-copy loc no_such_loc copy_three > "$SCRATCH/copy_absent.log" 2>&1 || true
contains "$SCRATCH/copy_absent.log" "was refused" "copying a record that is not there is refused"
"$CTL" --port "$PORT" cfg-copy enum some_enum copy_enum > "$SCRATCH/copy_enum.log" 2>&1 || true
contains "$SCRATCH/copy_enum.log" "was refused" "a non-loc/npc/obj type is refused"

# 8. spawn-edit / spawn-move / cfg-set.
SPAWN="$SCRATCH/scripts/areas/edited/t/m50_50.spawn"
"$CTL" --port "$PORT" spawn-move npc goblin 3205 3210 0 to 3207 3212 > "$SCRATCH/smove.log" 2>&1 || true
contains "$SCRATCH/smove.log" "moved npc goblin 3205 3210 0 -> goblin 3207 3212 0 (1 command, one undo step)" \
    "spawn-move is one SPAWN_EDIT"
"$CTL" --port "$PORT" save > "$SCRATCH/smove_save.log" 2>&1 || true
printf '// hand-written\n==== NPC ====\ngoblin                                        3207  3212 0   // keep me\nrat                                           3206  3211 0\n' \
    > "$SCRATCH/m50_50.spawn.moved"
if cmp -s "$SCRATCH/m50_50.spawn.moved" "$SPAWN"; then
    check 1 "the save rewrites exactly the moved line, its comment kept"
else
    check 0 "the save rewrites exactly the moved line, its comment kept"
    diff "$SCRATCH/m50_50.spawn.moved" "$SPAWN" | head -10
fi
"$CTL" --port "$PORT" spawn-edit npc rat 3206 3211 0 to obj rat 3206 3211 0 5 > "$SCRATCH/skind.log" 2>&1 || true
contains "$SCRATCH/skind.log" "(2 commands, one undo step)" "npc -> obj is a delete and an add"
"$CTL" --port "$PORT" undo > "$SCRATCH/skind_undo.log" 2>&1 || true
contains "$SCRATCH/skind_undo.log" "undo 2 command(s)" "one undo takes both back"
"$CTL" --port "$PORT" undo > "$SCRATCH/smove_undo.log" 2>&1 || true
contains "$SCRATCH/smove_undo.log" "undo 1 command(s)" "undo the move"
"$CTL" --port "$PORT" save > "$SCRATCH/smove_save2.log" 2>&1 || true
if cmp -s "$SCRATCH/m50_50.spawn.before" "$SPAWN"; then
    check 1 "after undo + save the hand-spaced spawn file is byte-identical"
else
    check 0 "after undo + save the hand-spaced spawn file is byte-identical"
    diff "$SCRATCH/m50_50.spawn.before" "$SPAWN" | head -10
fi
if "$CTL" --port "$PORT" spawn-move npc nobody 3205 3210 0 to 3200 3200 > "$SCRATCH/snone.log" 2>&1; then
    check 0 "moving a row the file does not hold fails"
else
    check 1 "moving a row the file does not hold fails"
fi
contains "$SCRATCH/snone.log" "was refused" "and says the authority refused it"
"$CTL" --port "$PORT" cfg-set npc:guard@scripts/shops/t/guards.npc wanderrange 6 > "$SCRATCH/cfgset.log" 2>&1 || true
contains "$SCRATCH/cfgset.log" "wanderrange: '2' -> '6'" "cfg-set edits the overlay block"
"$CTL" --port "$PORT" cfg-set npc:guard op1 Talk-to > "$SCRATCH/cfgset2.log" 2>&1 || true
contains "$SCRATCH/cfgset2.log" "op1: '' -> 'Talk-to'" "cfg-set adds a field to the npcs.npc block"
"$CTL" --port "$PORT" save > "$SCRATCH/cfgset_save.log" 2>&1 || true
contains "$SCRATCH/cfgset_save.log" "npc:guard@scripts/shops/t/guards.npc" "save names the overlay key"
check "$( [ "$(cat "$SCRATCH/scripts/shops/t/guards.npc")" = "$(printf '// authored\n[guard]\nwanderrange=6\n\n[other]\nwanderrange=1')" ] && echo 1 )" \
    "the overlay file changes in [guard] only"
check "$( [ "$(cat "$SCRATCH/scripts/npcs/t/npcs.npc")" = "$(printf '[guard]\nname=Guard\nop1=Talk-to')" ] && echo 1 )" \
    "scripts/npcs/t/npcs.npc gains op1"
if "$CTL" --port "$PORT" cfg-set 'npc:guard@../t.npc' wanderrange 1 > "$SCRATCH/cfgbad.log" 2>&1; then
    check 0 "an overlay key with .. is refused"
else
    check 1 "an overlay key with .. is refused"
fi

# 9. The named areas and square collections.
AREAS_FILE="$SCRATCH/editor/areas.txt"
"$CTL" --port "$PORT" area-set "Lumbridge castle" 0 3205 3208 3225 3226 colour 2 note "the castle" > "$SCRATCH/aset.log" 2>&1 || true
contains "$SCRATCH/aset.log" "Mark area Lumbridge castle" "area-set marks a named area"
"$CTL" --port "$PORT" area-set "Lumbridge castle" 0 3205 3208 3225 3226 3226 3210 3230 3214 > "$SCRATCH/aset2.log" 2>&1 || true
contains "$SCRATCH/aset2.log" "Add rect to area Lumbridge castle" "a second area-set replaces it (one more rect)"
"$CTL" --port "$PORT" area-set Courtyard all 3210 3215 3220 3222 > "$SCRATCH/aset3.log" 2>&1 || true
contains "$SCRATCH/aset3.log" "Mark area Courtyard" "an area on every level"
if "$CTL" --port "$PORT" area-set Courtyard all 3210 3215 3220 3222 rename "Lumbridge castle" > "$SCRATCH/ataken.log" 2>&1; then
    check 0 "renaming onto a taken name fails"
else
    check 1 "renaming onto a taken name fails"
fi
"$CTL" --port "$PORT" area-set Courtyard all 3210 3215 3220 3222 rename Yard > "$SCRATCH/arename.log" 2>&1 || true
contains "$SCRATCH/arename.log" "Rename area Courtyard to Yard" "rename gives the area a new name"
"$CTL" --port "$PORT" collection-set Lumbridge m50_50 m50_51 > "$SCRATCH/cset.log" 2>&1 || true
contains "$SCRATCH/cset.log" "New collection Lumbridge" "collection-set names a collection of squares"
if "$CTL" --port "$PORT" collection-set Bad 50_50 > "$SCRATCH/cbad.log" 2>&1; then
    check 0 "a key that is not a square is refused"
else
    check 1 "a key that is not a square is refused"
fi
"$CTL" --port "$PORT" areas > "$SCRATCH/areas.log" 2>&1 || true
contains "$SCRATCH/areas.log" "2 area(s), 1 collection(s)" "areas counts the records"
contains "$SCRATCH/areas.log" "area Lumbridge castle | level 0 | rects 3205 3208 3225 3226, 3226 3210 3230 3214 | colour 2 | note the castle" \
    "the replaced area kept its colour and note"
contains "$SCRATCH/areas.log" "collection Lumbridge | squares m50_50 m50_51" "areas lists the collection"
"$CTL" --port "$PORT" area-remove Yard > "$SCRATCH/arm.log" 2>&1 || true
contains "$SCRATCH/arm.log" "Delete area Yard" "area-remove deletes it"
"$CTL" --port "$PORT" undo > "$SCRATCH/aundo.log" 2>&1 || true
contains "$SCRATCH/aundo.log" "undo 1 command(s)" "undo takes the delete back"
"$CTL" --port "$PORT" save > "$SCRATCH/asave.log" 2>&1 || true
contains "$SCRATCH/asave.log" "areas" "save names the areas document"
check "$( [ "$(head -n 1 "$AREAS_FILE")" = "# ToriRSMapEd named areas and square collections (editor/areas.txt)." ] && echo 1 )" \
    "editor/areas.txt starts with its header"
check "$( [ "$(grep -cE '^(area|collection) ' "$AREAS_FILE")" = 3 ] && echo 1 )" \
    "editor/areas.txt holds the three records"
contains "$AREAS_FILE" "area Yard | level all | rects 3210 3215 3220 3222" "the undone delete is saved in place"
"$CTL" --port "$PORT" area-remove "Lumbridge castle" > /dev/null 2>&1 || true
"$CTL" --port "$PORT" area-remove Yard > /dev/null 2>&1 || true
"$CTL" --port "$PORT" collection-remove Lumbridge > "$SCRATCH/crm.log" 2>&1 || true
contains "$SCRATCH/crm.log" "Delete collection Lumbridge" "collection-remove deletes it"
"$CTL" --port "$PORT" save > /dev/null 2>&1 || true
check "$( [ ! -e "$AREAS_FILE" ] && echo 1 )" "removing every record and saving removes the file"

# 10. The catalog palettes.
PALETTES_FILE="$SCRATCH/editor/palettes.txt"
"$CTL" --port "$PORT" palette-set Lumbridge 0 loc:tree > "$SCRATCH/pset.log" 2>&1 || true
contains "$SCRATCH/pset.log" "Add tree to palette Lumbridge slot 1" "palette-set 0 fills the first free slot"
"$CTL" --port "$PORT" palette-set Lumbridge 0 loc:oaktree shape 10 rot 2 > "$SCRATCH/pset2.log" 2>&1 || true
contains "$SCRATCH/pset2.log" "Add oaktree to palette Lumbridge slot 2" "then the next one, with a pose"
"$CTL" --port "$PORT" palette-set Lumbridge 2 npc:hans > "$SCRATCH/pset3.log" 2>&1 || true
contains "$SCRATCH/pset3.log" "Replace oaktree with hans in palette Lumbridge slot 2" "a held slot is replaced"
if "$CTL" --port "$PORT" palette-set Lumbridge 11 loc:tree > "$SCRATCH/pbad.log" 2>&1; then
    check 0 "slot 11 is refused"
else
    check 1 "slot 11 is refused"
fi
"$CTL" --port "$PORT" palettes > "$SCRATCH/palettes.log" 2>&1 || true
contains "$SCRATCH/palettes.log" "1 palette(s)" "palettes counts them"
contains "$SCRATCH/palettes.log" "palette Lumbridge | slot 2 | npc:hans" "palettes lists the slots"
"$CTL" --port "$PORT" palette-set Lumbridge rename Castle > "$SCRATCH/prename.log" 2>&1 || true
contains "$SCRATCH/prename.log" "Rename palette Lumbridge to Castle" "rename moves the palette"
"$CTL" --port "$PORT" palette-remove Castle 1 > "$SCRATCH/prm.log" 2>&1 || true
contains "$SCRATCH/prm.log" "Remove tree from palette Castle slot 1" "palette-remove empties a slot"
"$CTL" --port "$PORT" undo > "$SCRATCH/pundo.log" 2>&1 || true
contains "$SCRATCH/pundo.log" "undo 1 command(s)" "undo puts the slot back"
"$CTL" --port "$PORT" save > "$SCRATCH/psave.log" 2>&1 || true
contains "$SCRATCH/psave.log" "palettes" "save names the palettes document"
check "$( [ "$(head -n 1 "$PALETTES_FILE")" = "# ToriRSMapEd catalog palettes (editor/palettes.txt)." ] && echo 1 )" \
    "editor/palettes.txt starts with its header"
contains "$PALETTES_FILE" "palette Castle | slot 1 | loc:tree" "the undone remove is saved"
contains "$PALETTES_FILE" "palette Castle | slot 2 | npc:hans" "the renamed slot is saved"
"$CTL" --port "$PORT" palette-remove Castle > "$SCRATCH/pdel.log" 2>&1 || true
contains "$SCRATCH/pdel.log" "Remove hans from palette Castle slot 2" "palette-remove with no slot takes every line"
"$CTL" --port "$PORT" save > /dev/null 2>&1 || true
check "$( [ ! -e "$PALETTES_FILE" ] && echo 1 )" "deleting the last palette and saving removes the file"

# This daemon has no live binding (no repo root): the accounts verb says so.
"$CTL" --port "$PORT" accounts > "$SCRATCH/acct_nolive.log" 2>&1 || true
contains "$SCRATCH/acct_nolive.log" "no live binding" "accounts on a daemon without a live binding says so"

# 6. The browser's route in: the same daemon, upgraded, framed. Skipped
# rather than failed when python3 is absent — the probe needs a WebSocket
# client and hand-rolling one in sh is not a test, it is a liability.
if command -v python3 > /dev/null 2>&1; then
    if python3 "$(dirname "$0")/maped_ws_probe.py" "$PORT" > "$SCRATCH/ws.log" 2>&1; then
        check 1 "a WebSocket client completes the handshake and the protocol"
    else
        check 0 "a WebSocket client completes the handshake and the protocol"
        cat "$SCRATCH/ws.log"
    fi
    contains "$SCRATCH/ws.log" "0 failures" "every WebSocket probe check passed"
else
    echo "(python3 absent — skipping the WebSocket probe)"
fi
}

part_b() {
# 11. Accounts: a second daemon with a live dir (the first has no repo root, so
# no live binding), over its own copy of the fixture. Its live dir sits beside the scratch tree; nothing in it
# is launched.
SB="$SCRATCH.b"
ACCT_LIVE="$SCRATCH.live"
REPO_ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"
rm -rf "$ACCT_LIVE"
mkdir -p "$ACCT_LIVE"
printf '; a fixture\n[player]\nversion = 1\nname = fixture\nx = 3206\nz = 3233\nlevel = 0\n\n[varps]\n281 = 1000\n\n[inv]\n0 = 1277 1\n' \
    > "$SB/fixture.ini"
# A save names what it writes (never the number): the obj the test gives
# has a name in the revision's table.
printf '// Our obj ids.\n995=coins\n' > "$SB/pack/t/obj.pack"
DAEMON_ENV="TORIRSMAPED_LIVE_SERVER_BIN=/nonexistent/torirsserver TORIRSMAPED_LIVE_PLAY_BIN=/nonexistent/torirs"
start_daemon "$SB/daemon_acct.log" "$SCRATCH.b.port" --content-dir "$SB" --repo-root "$REPO_ROOT" \
    --live-dir "$ACCT_LIVE"
ACCT_DAEMON_PID=$DAEMON_STARTED
trap 'kill "$ACCT_DAEMON_PID" 2>/dev/null || true' EXIT INT TERM
wait_serving "$SB/daemon_acct.log" "$ACCT_DAEMON_PID" "$SCRATCH.b.port"
ACCT_PORT=$SERVED_PORT
ACTL() { "$CTL" --port "$ACCT_PORT" "$@"; }
ACTL accounts > "$SB/acct0.log" 2>&1 || true
contains "$SB/acct0.log" "0 account(s) in " "accounts lists the live dir's empty saves dir"
contains "$SB/acct0.log" "/saves (play account" "naming its saves dir"
contains "$SB/acct0.log" "play account maped43620" "and the default play account"
if ACTL account-new tester short > "$SB/acct_bad.log" 2>&1; then
    check 0 "account-new refuses a short password"
else
    check 1 "account-new refuses a short password"
fi
contains "$SB/acct_bad.log" "8 to 20 characters" "and says the rule"
ACTL account-new tester Secret123x "$SB/fixture.ini" > "$SB/acct_new.log" 2>&1 || true
contains "$SB/acct_new.log" "created tester from $SB/fixture.ini" "account-new makes the save from the fixture"
check "$( [ -f "$ACCT_LIVE/saves/tester.ini" ] && echo 1 )" "the save file exists"
contains "$ACCT_LIVE/saves/tester.ini" "name = tester" "with the account's name"
contains "$ACCT_LIVE/accounts.ini" "tester = Secret123x" "the registry remembers the password"
ACTL account-set tester player.pos 3222 3218 1 > "$SB/acct_pos.log" 2>&1 || true
contains "$SB/acct_pos.log" "offline: wrote saves/tester.ini (position 3222,3218 level 1)" "account-set player.pos writes the save (offline)"
contains "$ACCT_LIVE/saves/tester.ini" "x = 3222" "x is in the file"
ACTL account-set tester stats.cooking 50 > "$SB/acct_stat.log" 2>&1 || true
contains "$ACCT_LIVE/saves/tester.ini" "7 = 50 1013330" "stats.cooking 50 is boosted + xp_tenths"
ACTL account-set tester varps.281 0 > "$SB/acct_varp.log" 2>&1 || true
lacks "$ACCT_LIVE/saves/tester.ini" "281 = 1000" "varps.281 0 removes the line"
ACTL account-set tester inv.3 995 100 > "$SB/acct_inv.log" 2>&1 || true
contains "$ACCT_LIVE/saves/tester.ini" "3 = coins 100" "inv.3 995 100 lands in [inv], the obj by name"
ACTL account-set tester inv.4 59999 1 > "$SB/acct_unnamed.log" 2>&1 || true
contains "$SB/acct_unnamed.log" "obj 59999 has no name" "an obj with no name is refused, never written as its number"
lacks "$ACCT_LIVE/saves/tester.ini" "59999" "and the save holds no number for it"
if ACTL account-set tester stats.cooking 100 > "$SB/acct_refuse.log" 2>&1; then
    check 0 "a level of 100 is refused (exit 1)"
else
    check 1 "a level of 100 is refused (exit 1)"
fi
contains "$SB/acct_refuse.log" "1..99" "with the range"
ACTL account-set tester cheat ::give coins 5 > "$SB/acct_cheat.log" 2>&1 || true
contains "$SB/acct_cheat.log" "queued for tester's next login" "an offline cheat is queued"
contains "$ACCT_LIVE/accounts.ini" "tester.0 = give coins 5" "in the registry"
ACTL account-place tester 3100 3300 2 > "$SB/acct_place.log" 2>&1 || true
contains "$SB/acct_place.log" "offline: wrote saves/tester.ini (position 3100,3300 level 2)" "account-place writes the save"
ACTL account-view tester > "$SB/acct_view.log" 2>&1 || true
contains "$SB/acct_view.log" "position 3100,3300 level 2" "account-view reads the position back"
contains "$SB/acct_view.log" "cooking=50/101333" "and the stat"
contains "$SB/acct_view.log" "3=995x100" "and the item"
contains "$SB/acct_view.log" "::give coins 5" "and the queue"
ACTL account-use tester > "$SB/acct_use.log" 2>&1 || true
contains "$SB/acct_use.log" "RUN and Play log in as tester" "account-use sets the play account"
contains "$ACCT_LIVE/accounts.ini" "play_user = tester" "remembered in accounts.ini"
ACTL accounts > "$SB/acct1.log" 2>&1 || true
contains "$SB/acct1.log" "play account tester" "accounts shows the new play account"
contains "$SB/acct1.log" "tester         offline 3100,3300,2 play password queued 1" "and the row with its flags"
ACTL account-dup tester second Other9pass > "$SB/acct_dup.log" 2>&1 || true
contains "$SB/acct_dup.log" "duplicated as second" "account-dup copies it"
contains "$ACCT_LIVE/saves/second.ini" "name = second" "under its own name"
ACTL account-delete second > "$SB/acct_del.log" 2>&1 || true
contains "$SB/acct_del.log" "deleted second" "account-delete removes it"
check "$( [ ! -e "$ACCT_LIVE/saves/second.ini" ] && echo 1 )" "the save is gone"
ACTL quests > "$SB/acct_quests.log" 2>&1 || true
contains "$SB/acct_quests.log" "quest row(s)" "quests answers (the scratch tree has none)"
kill "$ACCT_DAEMON_PID" 2>/dev/null || true
rm -rf "$ACCT_LIVE"
}

part_c() {
# 12. Editor sessions (torirsmaped/torirs_maped_session.h): a daemon opened
# on a revconfig (--revconfig sess) locks it in its session folder under its
# repo root, allocates its ports and writes session.json; a second daemon on
# the same revconfig is refused with the holder named; another revconfig of
# the same tree opens beside it on other ports; a stopped session leaves no
# session.json. No game server is started
# (TORIRSMAPED_LIVE_SERVER_BIN is empty).
SC="$SCRATCH.c"
SESS_REPO="$SCRATCH.repo"
SESS_LOGS="$SCRATCH.sesslogs"
rm -rf "$SESS_REPO" "$SESS_LOGS"
mkdir -p "$SESS_REPO" "$SESS_LOGS"
mkdir -p "$SC"
printf '[cache]\nrev_name = osrs243\n\n[worlds]\nlist = osrs243 sess other\n' > "$SC/meta.ini"
for world in sess other; do
    mkdir -p "$SC/pack/$world"
    printf '[pack]\n[sources]\nrev = osrs243\n' > "$SC/pack/$world/pack_revconfig_$world.ini"
done
DAEMON_ENV="TORIRSMAPED_LIVE_SERVER_BIN="
start_daemon "$SESS_LOGS/sess_a.log" "$SESS_LOGS/a.port" --content-dir "$SC" \
    --repo-root "$SESS_REPO" --revconfig sess
SESS_A_PID=$DAEMON_STARTED
cleanup_sess() {
    kill "$SESS_A_PID" 2>/dev/null || true
    kill "${SESS_C_PID:-0}" 2>/dev/null || true
    kill "${SESS_D_PID:-0}" 2>/dev/null || true
}
trap cleanup_sess EXIT INT TERM
wait_serving "$SESS_LOGS/sess_a.log" "$SESS_A_PID" "$SESS_LOGS/a.port"
SESS_PORT=$SERVED_PORT
contains "$SESS_LOGS/sess_a.log" "session sess: folder " "the daemon opens a session on its revconfig"
SESS_JSON="$(ls "$SESS_REPO"/build/sessions/sess@*/session.json 2>/dev/null | head -n 1)"
check "$( [ -n "$SESS_JSON" ] && [ -f "$SESS_JSON" ] && echo 1 )" \
    "session.json is in build/sessions/<world>@<hash> of the repo root (a tree that is not the repo's own)"
contains "$SESS_JSON" '"world": "sess"' "session.json names the revconfig"
contains "$SESS_JSON" '"debug": { "host": "127.0.0.1", "port": ' "and the debugger's port"
check "$( [ ! -e "$SC/build" ] && echo 1 )" "nothing of the session is written into the content tree"
# The same revconfig again: refused, the holder named, exit 3.
set +e
TORIRSMAPED_LIVE_SERVER_BIN= "$DAEMON" 0 --content-dir "$SC" --repo-root "$SESS_REPO" --revconfig sess \
    --port-file "$SESS_LOGS/b.port" > "$SESS_LOGS/sess_b.log" 2>&1
SESS_B_RC=$?
set -e
check "$( [ "$SESS_B_RC" -eq 3 ] && echo 1 )" "a second session on the same revconfig is refused (exit 3)"
contains "$SESS_LOGS/b.port.refused" "revconfig sess on " "the refusal names the revconfig"
# The holder by the pid the daemon itself knows (session.json): under Git
# Bash $! is the MSYS pid, not the Windows one the lock names.
HOLDER="$(sed -n 's/.*"torirsmaped": \([0-9]*\).*/\1/p' "$SESS_JSON")"
contains "$SESS_LOGS/b.port.refused" "is held by pid $HOLDER" "and the session that holds it"
contains "$SESS_LOGS/b.port.refused" "join=$SESS_PORT" "and names its editor server, for the window to join"
check "$( [ ! -e "$SESS_LOGS/b.port" ] && echo 1 )" "a refused server never said a port a window could dial"
# Another revconfig of the same tree, at the same time, on its own ports.
start_daemon "$SESS_LOGS/sess_c.log" "$SESS_LOGS/c.port" --content-dir "$SC" \
    --repo-root "$SESS_REPO" --revconfig other
SESS_C_PID=$DAEMON_STARTED
wait_serving "$SESS_LOGS/sess_c.log" "$SESS_C_PID" "$SESS_LOGS/c.port"
OTHER_JSON="$(ls "$SESS_REPO"/build/sessions/other@*/session.json 2>/dev/null | head -n 1)"
GAME_A="$(sed -n 's/.*"game": \([0-9]*\).*/\1/p' "$SESS_JSON")"
GAME_C="$(sed -n 's/.*"game": \([0-9]*\).*/\1/p' "$OTHER_JSON")"
check "$( [ -n "$GAME_A" ] && [ -n "$GAME_C" ] && [ "$GAME_A" != "$GAME_C" ] && echo 1 )" \
    "two revconfigs run at once with different game ports ($GAME_A, $GAME_C)"
# (A session's saves write the tree itself -- there is no other place for
# them -- which test-torirsmaped-embed and the live end-to-end cover; this
# fixture's world has no squares of its own to save.)
kill "$SESS_A_PID" 2>/dev/null || true
wait "$SESS_A_PID" 2>/dev/null || true
# A SIGTERM is a clean close on POSIX. On Windows `kill` from Git Bash
# terminates the process: nothing runs at exit, as after a crash or Task
# Manager. Either way the revconfig must open again.
case "$(uname -s)" in
    MINGW* | MSYS* | CYGWIN*) ;;
    *)
        check "$( [ ! -e "$SESS_JSON" ] && echo 1 )" "a stopped session leaves no session.json"
        check "$( ! ls "$SESS_REPO"/build/sessions/sess@*/session.lock > /dev/null 2>&1 && echo 1 )" \
            "and releases its lock"
        ;;
esac
start_daemon "$SESS_LOGS/sess_d.log" "$SESS_LOGS/d.port" --content-dir "$SC" \
    --repo-root "$SESS_REPO" --revconfig sess
SESS_D_PID=$DAEMON_STARTED
wait_serving "$SESS_LOGS/sess_d.log" "$SESS_D_PID" "$SESS_LOGS/d.port"
REOPENED="$(sed -n 's/.*"torirsmaped": \([0-9]*\).*/\1/p' "$SESS_JSON" 2>/dev/null)"
check "$( [ -n "$REOPENED" ] && [ "$REOPENED" != "$HOLDER" ] && echo 1 )" \
    "the revconfig opens again after its session stopped or died (session.json names the new pid $REOPENED)"
kill "$SESS_D_PID" 2>/dev/null || true
wait "$SESS_D_PID" 2>/dev/null || true
kill "$SESS_C_PID" 2>/dev/null || true
wait "$SESS_C_PID" 2>/dev/null || true
rm -rf "$SESS_REPO" "$SESS_LOGS" "$SC"
}


# The fixture is made once; parts b and c work on copies of it, made before
# any daemon writes the original.
rm -rf "$SCRATCH.b" "$SCRATCH.c"
cp -R "$SCRATCH" "$SCRATCH.b"
cp -R "$SCRATCH" "$SCRATCH.c"
REPO_ROOT="$(cd "$(dirname "$0")/../../.." && pwd)"

# run_part <name> <function>: the part in a subshell of its own (its own
# counters, its own EXIT trap stopping its daemons), its output in
# <scratch>.<name>.log and its counts in <scratch>.<name>.count. A part that
# stops early (set -e, or a daemon that never served) leaves no count file.
run_part() {
    _name="$1"; _fn="$2"
    rm -f "$SCRATCH.$_name.count"
    (
        _t0=$(date +%s)
        CHECKS=0
        FAILURES=0
        "$_fn"
        echo "$CHECKS $FAILURES $(( $(date +%s) - _t0 ))" > "$SCRATCH.$_name.count"
    ) > "$SCRATCH.$_name.log" 2>&1
}

run_part a part_a &
PART_A=$!
run_part b part_b &
PART_B=$!
run_part c part_c &
PART_C=$!
trap 'kill "$PART_A" "$PART_B" "$PART_C" 2>/dev/null || true' INT TERM
wait "$PART_A" || true
wait "$PART_B" || true
wait "$PART_C" || true

for part in a b c; do
    cat "$SCRATCH.$part.log"
    if [ -f "$SCRATCH.$part.count" ]; then
        read -r part_checks part_failures part_seconds < "$SCRATCH.$part.count"
        echo "(part $part: $part_checks checks, $part_failures failures, $part_seconds s)"
        CHECKS=$((CHECKS + part_checks))
        FAILURES=$((FAILURES + part_failures))
    else
        echo "FAIL: part $part stopped before its end (its log is above)"
        CHECKS=$((CHECKS + 1))
        FAILURES=$((FAILURES + 1))
    fi
done

echo "maped_daemon_test: $CHECKS checks, $FAILURES failures"
[ "$FAILURES" -eq 0 ]
