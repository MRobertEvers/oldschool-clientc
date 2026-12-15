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
#   3. A spawn row and a script line are saved, under server/scripts/osrs243/.
#   4. Check compiles the tree's walk (no world list).
#   5. Every path changed in the mirror is under server/scripts/osrs243/, or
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
content_src="$repo/OSRS-Content/osrs-content"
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

for bin in torirsmaped torirsmapedctl sscompile; do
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
# block (its home or the dump once organized), still the mirror's link.
loc_file=$(cd "$dir/content" && grep -v '^//' "pack/$rev/loc.packsources" | while read -r f; do
    [ -n "$f" ] && grep -q '^\[blueflower\]' "$f" 2>/dev/null && { echo "$f"; break; }; done)
check "a loc record field (client-side) is refused" \
    $(ok $([ -n "$loc_file" ] && [ -L "$dir/content/$loc_file" ] && { [ $cfg_rc != 0 ] || ! grep -q "^saved [1-9]" "$dir/save_cfg.log"; }; echo $?)) \
    "edit: $(tail -1 "$dir/edit_cfg.log"); save: $(tail -1 "$dir/save_cfg.log")"
$ctl undo > /dev/null 2>&1

# Server-only edits: saved in the revision's folder.
$ctl spawn-add npc man 3209 3233 0 > "$dir/edit_spawn.log" 2>&1
check "a spawn row is accepted" $(ok $?) "$(tail -1 "$dir/edit_spawn.log")"
$ctl text-replace "rs2:$rev/areas/area_lumbridge/scripts/hans.rs2" 'Hello. What are you doing here?' \
    'Hello. What are you doing here, editor?' > "$dir/edit_script.log" 2>&1
check "a script line is accepted" $(ok $?) "$(tail -1 "$dir/edit_script.log")"
$ctl save > "$dir/save.log" 2>&1
check "both are saved" $(ok $?) "$(tail -1 "$dir/save.log")"
check "the spawn is in server/scripts/$rev/areas/edited/configs/m50_50.spawn" \
    $(ok $(grep -q "^man *3209 *3233 *0" "$dir/content/server/scripts/$rev/areas/edited/configs/m50_50.spawn"; echo $?)) ""
check "the script is saved in place under server/scripts/$rev/" \
    $(ok $(grep -q "here, editor?" "$dir/content/server/scripts/$rev/areas/area_lumbridge/scripts/hans.rs2"; echo $?)) ""

# Check on a revision: the tree's walk, not a world's list.
$ctl build check 600 > "$dir/check.log" 2>&1
check "Check on $rev compiles the tree's walk" \
    $(ok $(grep -q '\] check: ok, ' "$dir/check.log" && ! grep -q 'check: world' "$dir/check.log"; echo $?)) \
    "$(grep '\] check: ' "$dir/check.log" | tail -1)"

(
    cd "$dir/content" || exit 1
    find . -type f ! -path './pack/*' | sed 's#^\./##'
    find ./pack -type f | sed 's#^\./##' | while read -r f; do cmp -s "$f" "$content_src/$f" || echo "$f"; done
) | sort > "$dir/changed.txt"
bad=$(grep -v -e "^server/scripts/$rev/" -e "^pack/$rev/[a-z]*\.packsources$" -e "^\.editor-session\.lock$" "$dir/changed.txt")
check "the new spawn file is named by the revision's own spawn.packsources" \
    $(ok $(grep -qx "server/scripts/$rev/areas/edited/configs/m50_50.spawn" "$dir/content/pack/$rev/spawn.packsources"; echo $?)) ""
check "every changed path is under server/scripts/$rev/ or one of its lists" $(ok $([ -z "$bad" ]; echo $?)) \
    "$(wc -l < "$dir/changed.txt") changed; outside: $(echo "$bad" | head -5 | tr '\n' ' ')"

kill $maped_pid 2>/dev/null
wait $maped_pid 2>/dev/null
say "$passes passed, $fails failed ($(( $(date +%s) - started_all ))s)"
if [ "$fails" = 0 ] && [ "${LIVE_E2E_KEEP:-0}" != 1 ]; then rm -rf "$dir"; fi
[ "$fails" = 0 ]
