#!/bin/sh
# An editor on a LABELLED REVISION (osrs243, the tree's own: Jagex's cache)
# saves only what is server-side, and saves it in the revision's folder
# (make -C src maped-live-e2e-revision). No session is launched: this is about
# where saves go.
#
#   1. torirsmaped serves a writable mirror (mirror.py) with
#      --pack-revconfig pack_revconfig_osrs243.ini: FROZEN, server-only saves.
#   2. A tile height (a client-side square) and a loc record field are
#      refused; the square and the record stay the tree's.
#   3. A spawn row and a script line are saved, in osrs243's folders
#      (scripts/<feature>/osrs243/).
#   4. Check compiles what the revision's build compiles: its own
#      pack/osrs243/script.packsources.
#   5. The session's build (BUILD packs: the revision's own client and
#      server, a generation of the live dir's development store asked of its
#      build service) succeeds and its client is Jagex's cache in every group
#      of every index. A client-visible edit made by hand in the mirror (a loc's
#      name: the editor refuses it at save, step 2) is refused by the build,
#      naming the record and the key, and the session keeps the generation it
#      had; put back, the next build is Jagex's cache again.
#   6. Every path changed in the mirror is in one of osrs243's folders, or
#      is one of the revision's own lists: the spawn file the save made is
#      named by pack/osrs243/spawn.packsources (the revision's session is the
#      open revconfig; every pack names its sources).
#
# Writes only under src/<obj>/tmp/live_revision/ (removed when it passes
# unless LIVE_E2E_KEEP=1); OSRS-Content is only read.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../../.." && pwd)
obj=${LIVE_E2E_OBJ:-build_opt}
objbase=${LIVE_E2E_OBJ_BASE:-${obj%_opt}}
dir="$repo/src/$obj/tmp/live_revision"
# The tree the mirror is made of (LIVE_E2E_CONTENT: another checkout of it).
content_src=${LIVE_E2E_CONTENT:-$repo/OSRS-Content/osrs-content}
rev=$(sed -n 's/^rev_name *= *//p' "$content_src/meta.ini")
# A port below every ephemeral range, checked free (tools/free_ports.py).
maped_port=${LIVE_E2E_MAPED_PORT:-$(python3 "$repo/tools/free_ports.py" 1)}
ctl="$repo/src/$obj/torirsmapedctl --port $maped_port"
fails=0
passes=0
started_all=$(date +%s)

say() { printf 'live-e2e[%s]: %s\n' "$rev" "$*"; }
check() {
    if [ "$2" = 1 ]; then printf 'live-e2e[%s]: %-62s ok   %s\n' "$rev" "$1" "$3"; passes=$((passes + 1))
    else printf 'live-e2e[%s]: %-62s FAILED   %s\n' "$rev" "$1" "$3"; fails=$((fails + 1)); fi
}
ok() { [ "$1" = 0 ] && echo 1 || echo 0; }
# Where a file is, as every reader finds it: the worlds' lists
# (tools/world_lists.py) and the layout's split and home (tools/content_layout.py).
# listed_file <world> <spec>: the one file of the world's lists spec names.
listed_file() {
    python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); import world_lists; print(world_lists.find(*sys.argv[2:5]))' \
        "$repo/tools" "$content_src" "$1" "$2"
}
# home_of <feature> <world> <name>: where a new file of the feature goes in the world.
home_of() {
    python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); import content_layout; print(content_layout.home(*sys.argv[2:5]))' \
        "$repo/tools" "$1" "$2" "$3"
}
# worlds_of: each path on stdin as "<world> <path>", the world whose folder
# holds it ("-" for a path in no world's folder: not scripts/, or no world's).
worlds_of() {
    python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); import content_layout as c; ws = c.worlds(sys.argv[2])
for line in sys.stdin:
    p = line.rstrip("\n"); s = c.split(p, ws); print((s[1] if s else "-") + " " + p)' "$repo/tools" "$content_src"
}

for bin in torirsmaped torirsmapedctl sscompile torirspack; do
    [ -x "$repo/src/$obj/$bin" ] || { say "missing src/$obj/$bin"; exit 2; }
done
[ -n "$rev" ] || { say "$content_src/meta.ini names no [cache] rev_name"; exit 2; }

rm -rf "$dir"
mkdir -p "$dir/live"
python3 "$here/mirror.py" "$content_src" "$dir/content" > "$dir/mirror.log" || { cat "$dir/mirror.log"; exit 2; }
env MAKEFLAGS="PLATFORM_OBJ_BASE=$objbase" \
    "$repo/src/$obj/torirsmaped" "$maped_port" --content-dir "$dir/content" --repo-root "$repo" \
    --live-dir "$dir/live" --pack-revconfig "pack_revconfig_$rev.ini" > "$dir/maped.log" 2>&1 &
maped_pid=$!
trap 'kill $maped_pid 2>/dev/null' EXIT INT TERM
n=0
until grep -q "serving $dir/content" "$dir/maped.log" 2>/dev/null; do
    n=$((n + 1)); [ $n -gt 60 ] && { say "torirsmaped did not come up"; cat "$dir/maped.log"; exit 1; }
    sleep 1
done
check "the editor serves $rev as a frozen revision" \
    $(ok $(grep -q "serving $rev (FROZEN, a labelled revision)" "$dir/maped.log"; echo $?)) "$(grep "serving $rev (" "$dir/maped.log")"

# Client-side edits: refused, at the edit or at the save.
$ctl tile-height 50 50 0 22 18 60 > "$dir/edit_tile.log" 2>&1
tile_rc=$?
$ctl save > "$dir/save_tile.log" 2>&1
check "a tile height on $rev's square is refused" \
    $(ok $([ -L "$dir/content/maps/$rev/m50_50.jm2" ] && { [ $tile_rc != 0 ] || ! grep -q "^saved [1-9]" "$dir/save_tile.log"; }; echo $?)) \
    "edit: $(tail -1 "$dir/edit_tile.log"); save: $(tail -1 "$dir/save_tile.log")"
$ctl undo > /dev/null 2>&1
$ctl cfg-set loc:blueflower op3 Search > "$dir/edit_cfg.log" 2>&1
cfg_rc=$?
$ctl save > "$dir/save_cfg.log" 2>&1
# The file that states blueflower: the one of $rev's loc list that holds its
# block, still the mirror's link.
loc_file=$(cd "$dir/content" && grep -v '^//' "pack/$rev/loc.packsources" | while read -r f; do
    [ -n "$f" ] && grep -q '^\[blueflower\]' "$f" 2>/dev/null && { echo "$f"; break; }; done)
check "a loc record field (client-side) is refused" \
    $(ok $([ -n "$loc_file" ] && [ -L "$dir/content/$loc_file" ] && { [ $cfg_rc != 0 ] || ! grep -q "^saved [1-9]" "$dir/save_cfg.log"; }; echo $?)) \
    "edit: $(tail -1 "$dir/edit_cfg.log"); save: $(tail -1 "$dir/save_cfg.log")"
$ctl undo > /dev/null 2>&1

# Server-only edits: saved in the revision's folders. Hans's script is the
# file the revision's list names; the square's edited spawns go in the
# revision's folder of them (editor_worldfile.h EDITOR_WORLDFILE_SPAWN).
hans_rel=$(listed_file "$rev" area_lumbridge/hans.rs2)
spawn_rel=$(home_of areas/edited "$rev" m50_50.spawn)
$ctl spawn-add npc man 3209 3233 0 > "$dir/edit_spawn.log" 2>&1
check "a spawn row is accepted" $(ok $?) "$(tail -1 "$dir/edit_spawn.log")"
$ctl text-replace "rs2:$hans_rel" 'Hello. What are you doing here?' \
    'Hello. What are you doing here, editor?' > "$dir/edit_script.log" 2>&1
check "a script line is accepted" $(ok $?) "$(tail -1 "$dir/edit_script.log")"
$ctl save > "$dir/save.log" 2>&1
check "both are saved" $(ok $?) "$(tail -1 "$dir/save.log")"
check "the spawn is in $spawn_rel" \
    $(ok $(grep -q "^man *3209 *3233 *0" "$dir/content/$spawn_rel"; echo $?)) ""
check "the script is saved in place, $hans_rel" \
    $(ok $(grep -q "here, editor?" "$dir/content/$hans_rel"; echo $?)) ""

# Check on a revision: what its build compiles, its own script list.
$ctl build check 600 > "$dir/check.log" 2>&1
check "Check on $rev compiles its own script list, as its build does" \
    $(ok $(grep -q '\] check: ok, ' "$dir/check.log" && grep -q "check: world $rev: compiling exactly .*pack/$rev/script.packsources" "$dir/check.log"; echo $?)) \
    "$(grep '\] check: ' "$dir/check.log" | tail -1)"

# The session's build: the revision's own, its client Jagex's cache. The
# store's current generation (src/devstore/devstore.h), and a generation's
# client written out as a dat2 cache for cache_groups.py.
newest() { head -1 "$dir/live/devstore/current" 2>/dev/null; }
client_of() {
    rm -rf "$dir/gen"
    "$repo/src/$obj/torirspack" materialize --session "$dir/live" --generation "$1" --out "$dir/gen" > "$dir/gen.log" 2>&1
    echo "$dir/gen/client"
}
$ctl build packs 3600 > "$dir/build1.log" 2>&1
build_rc=$?
g1=$(newest)
check "the session's build publishes a generation (the revision's own)" $(ok $([ $build_rc = 0 ] && [ -n "$g1" ]; echo $?)) \
    "generation ${g1:-none}; $(grep 'maped-world-pair: generation [0-9]* published\|maped-world-pair: build service' "$dir/build1.log" | tail -2 | tr '\n' ' ')"
if [ -n "$g1" ]; then
    python3 "$here/cache_groups.py" diff "$repo/cache.$rev" "$(client_of "$g1")" > "$dir/diff1.txt"
    check "its client is cache.$rev in every group of every index" $(ok $?) \
        "$(wc -l < "$dir/diff1.txt") group(s) differ: $(head -4 "$dir/diff1.txt" | tr '\n' ' ')"
fi
if [ -n "$loc_file" ] && [ -n "$g1" ]; then
    # The file as it stands (a link into OSRS-Content, or the session's own
    # copy once a save wrote it), put back below as it was.
    cp -p "$dir/content/$loc_file" "$dir/loc.keep"
    link=""
    [ -L "$dir/content/$loc_file" ] && link=$(readlink "$dir/content/$loc_file")
    rm "$dir/content/$loc_file"
    awk 'BEGIN{p=0} /^\[blueflower\]$/{p=1} /^\[/{if($0!="[blueflower]")p=0} p&&/^name=/{print "name=E2e flower";p=0;next} {print}' \
        "$dir/loc.keep" > "$dir/content/$loc_file"
    $ctl build packs 3600 > "$dir/build2.log" 2>&1
    build_rc=$?
    grep -q 'refused: '"$rev"' is a labelled revision and its client is Jagex.s cache: loc blueflower (id [0-9]*) states `name` = `E2e flower` where Jagex.s cache says `[^`]*`.*make this change in a world' \
        "$dir/build2.log"
    named=$?
    check "a hand edit of a loc's name is refused by the build, naming the record and key" \
        $(ok $([ $build_rc != 0 ] && [ $named = 0 ]; echo $?)) \
        "$(grep 'refused: ' "$dir/build2.log" | tail -1 | cut -c1-220)"
    check "and the store keeps generation $g1, publishing none" \
        $(ok $([ "$(newest)" = "$g1" ] && [ ! -e "$dir/live/devstore/gen/$((g1 + 1))" ]; echo $?)) "current $(newest)"
    rm "$dir/content/$loc_file"
    if [ -n "$link" ]; then ln -s "$link" "$dir/content/$loc_file"; else cp -p "$dir/loc.keep" "$dir/content/$loc_file"; fi
    # The link put back reads as it did for generation 1: the build says
    # "no change" and the session stays on it, or builds the next.
    $ctl build packs 3600 > "$dir/build3.log" 2>&1
    build_rc=$?
    g3=$(newest)
    check "put back, the build succeeds" $(ok $([ $build_rc = 0 ]; echo $?)) \
        "generation $g3: $(grep 'maped-world-pair: no change\|maped-world-pair: generation [0-9]* published' "$dir/build3.log" | tail -1 | cut -c1-120)"
    python3 "$here/cache_groups.py" diff "$repo/cache.$rev" "$(client_of "$g3")" > "$dir/diff3.txt"
    rm -rf "$dir/gen"
    check "and its client is cache.$rev again in every group" $(ok $?) "$(wc -l < "$dir/diff3.txt") group(s) differ"
fi

(
    cd "$dir/content" || exit 1
    find . -type f ! -path './pack/*' | sed 's#^\./##'
    find ./pack -type f | sed 's#^\./##' | while read -r f; do cmp -s "$f" "$content_src/$f" || echo "$f"; done
) | sort > "$dir/changed.txt"
bad=$(worlds_of < "$dir/changed.txt" | awk -v w="$rev" '
    $1 == w { next }
    { p = substr($0, length($1) + 2) }
    p ~ ("^pack/" w "/[a-z]*\\.packsources$") || p == ".editor-session.lock" { next }
    { print p }')
check "the new spawn file is named by the revision's own spawn.packsources" \
    $(ok $(grep -qx "$spawn_rel" "$dir/content/pack/$rev/spawn.packsources"; echo $?)) ""
check "every changed path is in $rev's folders or one of its lists" $(ok $([ -z "$bad" ]; echo $?)) \
    "$(wc -l < "$dir/changed.txt") changed; outside: $(echo "$bad" | head -5 | tr '\n' ' ')"

kill $maped_pid 2>/dev/null
wait $maped_pid 2>/dev/null
say "$passes passed, $fails failed ($(( $(date +%s) - started_all ))s)"
if [ "$fails" = 0 ] && [ "${LIVE_E2E_KEEP:-0}" != 1 ]; then rm -rf "$dir"; fi
[ "$fails" = 0 ]
