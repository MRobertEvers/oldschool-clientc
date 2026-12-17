#!/bin/sh
# An editor on a WORLD saves, RUNs and sees its changes in the running game
# server, end to end (docs/MAPED_STATUS.md "The live session end to end").
#
#   src/maped/test/live_e2e/run.sh     (make -C src maped-live-e2e: torirs;
#                                       maped-live-e2e-extras: torirs_extras)
#
# Everything is written under src/<obj>/tmp/live_<world>/ (removed when every
# check passes, unless LIVE_E2E_KEEP=1); OSRS-Content is only read.
#
#   content/  a writable mirror of OSRS-Content/osrs-content (mirror.py): the
#             editor server saves into it and the world's build reads it
#   live/     the live dir: its development store devstore/gen/<generation>/
#             {client,server} and devstore/current (each RUN asks the session's
#             build service, `torirspack serve`, for the next generation; a
#             build that changes nothing publishes none), logs/, the bot's
#             scriptrun.log and wire.log
#
# The editor server is started as a person's torirs editor starts it:
# --pack-revconfig pack_revconfig_<world>.ini, so it serves the world (saves
# under maps/<world>/ and the world's folders scripts/<feature>/<world>/, each
# file named by the world's lists) and RUN builds
# and boots the world's generation. Its session's game server is server.sh: first the
# scriptrun bot (bot_world.lua), logged in at Lumbridge and watching; for
# Restart world the real torirsserver, which nobody logs into.
#
# Parts (LIVE_E2E_PARTS, all by default; the extras target runs
# "script spawn"):
#   run      RUN with the session down builds the world's first generation and
#            launches the session on it (<live>/devstore/gen/1, the world's
#            server revconfig). Every later RUN that changes something
#            publishes the next generation and the server runs it (the store
#            prunes old ones when its service opens, never the running one)
#   client   a world's own file that states a revision's record, named by the
#            world's list: blueflower's name edited through the editor (it
#            writes the world's file), RUN's client differs from the first in
#            exactly the loc group (2/6) and the config reference table
#            (255/2), decoded exactly that record's name, every file-mate
#            present and as it was; set back, the client is the first's in
#            every group. Then the world's file moved to another path in the
#            world's tree (the list line follows): the same client; a hand
#            edit there, the same exact checks; set back, the first's again.
#            (Fails until the packer takes a world's listed file's records
#            for its client wherever the file lives: PK10.)
#   fail     a script with a compile error, then a broken config record: each
#            RUN fails with the tool's own message, publishes no generation and
#            leaves the session running the one before; Restart world relaunches
#            on that last good generation and says so
#   check    Check (BUILD check) compiles the world's script.packsources: an
#            unsaved error in the world's own script is a job line
#   script   a body edit of the world's own [debugproc] through the authority;
#            RUN hot-swaps it and the cheat answers with the new line
#   loc      a loc placed in m50_50 (the bot's square), a map icon beside it and
#            the grass floor recoloured (decoded: the world's client holds all
#            the revision's underlays, underlay_63 recoloured; fails until
#            PK10), in one RUN: it reloads the square and
#            the floor live and the bot gets one REBUILD; maps/<world>/m50_50
#            and the world's 5_maps.pack line point at the world's copy
#   spawn    a spawn added to the world's edited spawns appears beside the bot;
#            removed, it goes
#   copy     Copy to new of an npc lands in the world's folders and its
#            files in the world's npc.packsources; spawned, the copy is live
#            (npc records reload live)
#   lists    a new script and a new constant made through the editor join
#            the world's script.packsources in the same save; the build reads
#            them (the cheat says the constant's value); the Check and
#            tools/check_world_files.py find no list line whose file is gone
#            and no file in no revconfig; emptied, the files and lines go
#   queue    a Submit during a Submit is queued and coalesced: a script edit
#            Submitted three times at once gives two jobs (the second
#            superseded by the third): the first applied, the waiting one
#            finding nothing changed, so one generation; the edit set back, the
#            next Submit publishes the next (torirs only)
#   scripts  a script edit Submitted scripts-only (the scope the debugger's
#            launch asks for): saved, built, swapped, timed
#   restart  a varp record changed (boot-only: RESTART_NEEDED) beside an enum
#            change (live) and a spawn,
#            Submitted with `restart`: the build applies nothing, so the
#            controlled restart runs -- the server tells the bot, saves it and
#            stops; the session boots on the new generation; the bot is back, the
#            same account at the same tile, timed -- and the boot applies the
#            pending set (the spawn stands beside the bot). Then Detach,
#            Launch boots the REAL server, which answers the control link with
#            nobody logged in; a RUN (a loc, so the client cache changes) then
#            reloads it, still nobody on, and the game port's JS5 serves the
#            new generation's client cache (its master index is a
#            js5_server's on that generation, materialized); no js5_server
#            runs in a world's session
#   again    the editor server restarted on the same live dir goes on from
#            the store's current generation (a RUN builds the next one and
#            boots it)
#   always   the session stops with LIVE_DETACH; nothing outside the world's
#            folders and the generated outputs changed in the mirror; the
#            content checkout is untouched
#
# Ports: LIVE_E2E_MAPED_PORT / _GAME_PORT / _JS5_PORT (default: free ones). The session
# servers run with TORIRSSERVER_DEV=1, so the real server hosts no account
# server on 127.0.0.1:8091 and no hiscores link.
set -u
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/../../../.." && pwd)
obj=${LIVE_E2E_OBJ:-build_opt}
# The RUN's make builds its tools (sscompile, torirspack) into this objdir
# base, not the default one another session may be using.
objbase=${LIVE_E2E_OBJ_BASE:-${obj%_opt}}
world=${LIVE_E2E_WORLD:-torirs}
parts=${LIVE_E2E_PARTS:-run client check script queue scripts fail loc spawn copy lists restart again}
dir="$repo/src/$obj/tmp/live_$world"
# The tree the mirror is made of (LIVE_E2E_CONTENT: another checkout of it).
content_src=${LIVE_E2E_CONTENT:-$repo/OSRS-Content/osrs-content}
# Ports below every ephemeral range, checked free by binding
# (tools/free_ports.py): fixed defaults collided with other tests' port-0
# binds when the table ran its slow targets at once.
set -- $(python3 "$repo/tools/free_ports.py" 3)
maped_port=${LIVE_E2E_MAPED_PORT:-$1}
game_port=${LIVE_E2E_GAME_PORT:-$2}
js5_port=${LIVE_E2E_JS5_PORT:-$3}
ctl="$repo/src/$obj/torirsmapedctl --port $maped_port"
fails=0
passes=0
started_all=$(date +%s)

say() { printf 'live-e2e[%s]: %s\n' "$world" "$*"; }
check() {
    # check <name> <0|1 pass> <detail>
    if [ "$2" = 1 ]; then printf 'live-e2e[%s]: %-62s ok   %s\n' "$world" "$1" "$3"; passes=$((passes + 1))
    else printf 'live-e2e[%s]: %-62s FAILED   %s\n' "$world" "$1" "$3"; fails=$((fails + 1)); fi
}
ok() { [ "$1" = 0 ] && echo 1 || echo 0; }
has() { grep -q -- "$2" "$1" 2>/dev/null; }
part() { case " $parts " in *" $1 "*) return 0;; esac; return 1; }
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
wait_for() {
    # wait_for <file> <pattern> <seconds>
    n=0
    while [ "$n" -lt "$3" ]; do
        grep -q -- "$2" "$1" 2>/dev/null && return 0
        sleep 1; n=$((n + 1))
    done
    return 1
}
# The bot's last state row: "elder=0 copy=0".
bot_state() { grep "live_e2e.state" "$dir/live/scriptrun.log" 2>/dev/null | tail -1 | sed -n 's/.*\(elder=[01] copy=[01]\).*/\1/p'; }
wait_state() {
    # wait_state <pattern> <seconds>: the bot's newest row matches
    n=0
    while [ "$n" -lt "$2" ]; do
        bot_state | grep -q -- "$1" && return 0
        sleep 1; n=$((n + 1))
    done
    return 1
}
# RUN, timed; its log is $dir/run_<name>.log.
run() {
    t0=$(date +%s)
    $ctl run 3600 > "$dir/run_$1.log" 2>&1
    run_rc=$?
    run_s=$(( $(date +%s) - t0 ))
    run_done=$(grep '^RUN done' "$dir/run_$1.log" | tail -1)
    say "RUN ($1) took ${run_s}s: $run_done"
}
# budget <name>: a RUN that follows the previous generation and changes no
# record, square or name (a script body, a spawn row) takes every asset group
# from that generation and is a build in seconds (docs/PACK_REVCONFIG.md, "A
# build that follows another"). It fails when the build packed anything anew
# (torirspack's "not reused" lines say why) and, past LIVE_E2E_SUBMIT_BUDGET
# seconds (30, generous on an idle machine), says so: a loaded machine slows
# a build that reused everything (an unspawn took 32 s at load 35), so time
# fails only past three budgets.
budget() {
    limit=${LIVE_E2E_SUBMIT_BUDGET:-30}
    why=$(grep -h 'not reused\|asset group(s) taken\|linked from' "$dir/run_$1.log" | sed 's/^ *\[build [0-9]*\] //' | head -4 | tr '\n' ' ')
    grep -q "torirspack: [0-9]* asset group(s) taken from the previous build, 0 built" "$dir/run_$1.log"
    check "RUN ($1) follows the previous generation and packs nothing anew" $(ok $?) "${run_s}s; $why"
    [ "$run_s" -le "$limit" ] || say "RUN ($1) took ${run_s}s, past the ${limit}s budget (the machine's load: $(cut -d' ' -f1-3 /proc/loadavg 2>/dev/null))"
    check "RUN ($1) within three budgets (${limit}s x 3), whatever the load" \
        $(ok $([ "$run_s" -le $((limit * 3)) ]; echo $?)) "${run_s}s"
}
# budget_records <name>: a RUN that edits a record or a square (a floor
# recoloured, Copy to new) packs the config types it edited and takes every
# other from the previous generation (docs/PACK_REVCONFIG.md, "A build that follows another"),
# under the same time budget as budget's.
budget_records() {
    limit=${LIVE_E2E_SUBMIT_BUDGET:-30}
    why=$(grep -h 'not reused\|config type(s) taken\|type(s) of the gathering' "$dir/run_$1.log" | sed 's/^ *\[build [0-9]*\] //' | head -4 | tr '\n' ' ')
    grep -q "config type(s) taken from the previous build" "$dir/run_$1.log"
    check "RUN ($1) takes the config types it did not edit from the previous generation" $(ok $?) "${run_s}s; $why"
    [ "$run_s" -le "$limit" ] || say "RUN ($1) took ${run_s}s, past the ${limit}s budget (the machine's load: $(cut -d' ' -f1-3 /proc/loadavg 2>/dev/null))"
    check "RUN ($1) within three budgets (${limit}s x 3), whatever the load" \
        $(ok $([ "$run_s" -le $((limit * 3)) ]; echo $?)) "${run_s}s"
}
pending() { $ctl live-status 2>/dev/null | sed -n 's/^live: run step [0-9]*, pending //p' | tail -1; }
# The world's generations (src/devstore/devstore.h): the folders of the
# session's development store, the newest published (devstore/current) and
# the next one a build asks for.
store="$dir/live/devstore"
generations() { ls "$store/gen" 2>/dev/null | grep -E '^[0-9]+$' | sort -n | tr '\n' ' '; }
built() { head -1 "$store/current" 2>/dev/null; }
next_gen() { echo $(( $(built) + 1 )); }
gen_dir() { echo "$store/gen/$1"; }
server_pid() { pgrep -f -- "--control-port $game_port|torirsserver $game_port --rev" | head -1; }
# materialize <generation> <out>: the generation's halves (overlays on the
# store's blobs) written out as dat2 caches, <out>/client and <out>/server,
# for the tools that read a cache folder (cache_groups.py, cachepack, js5_server).
materialize() {
    rm -rf "$2"
    "$repo/src/$obj/torirspack" materialize --session "$dir/live" --generation "$1" --out "$2" > "$2.log" 2>&1
}
# After a RUN that applied: generation $2 is published, after $3, and the
# server runs it.
switched() {
    # switched <name> <new generation> <old generation>
    check "RUN ($1) published generation $2 after $3 and the server runs it" \
        $(ok $([ "$(built)" = "$2" ] && [ -d "$(gen_dir "$2")/server" ] && echo "$run_done" | grep -q "runs generation $2"; echo $?)) \
        "built $(built), folders $(generations)"
}
cheat() {
    # cheat <name> <line>: the cheat's lines, as the server sent its player
    $ctl live-cheat "$bot" "$2" > "$dir/cheat_$1.log" 2>&1
}

# What each world edits: its own [debugproc] (torirs's Thistlewick cheat; on
# torirs_extras a debugproc added to its own Ancient Curses cheat file).
case "$world" in
torirs)
    script_rel=$(listed_file torirs quest_thistlewick/quest_thistlewick.rs2)
    script_find='mes("Thistlewick: not started.");'
    script_new='mes("Thistlewick: not started (editor).");'
    script_broken='mes2("Thistlewick: not started.");'
    cheat_line="::thistlewick"
    said_before="Thistlewick: not started."
    said_after="Thistlewick: not started (editor)."
    ;;
torirs_extras)
    script_rel=$(listed_file torirs_extras curses/cheat_curses.rs2)
    script_find='[debugproc,curses]'
    script_new=$(printf '[debugproc,e2e_extras]\nmes("e2e extras (editor).");\n\n[debugproc,curses]')
    script_broken=$(printf '[debugproc,e2e_extras]\nmes2("e2e extras");\n\n[debugproc,curses]')
    cheat_line="::e2e_extras"
    said_before="cheat: unknown command"
    said_after="e2e extras (editor)."
    ;;
rn_*)
    # A revconfig New from made (File > New revconfig from, tools/revconfig_new.py):
    # it has no script of its own, so only the parts that write its own
    # folders run on it (LIVE_E2E_PARTS="run spawn"); the script edits below
    # would be torirs's file and are never made.
    script_rel=$(home_of none "$world" none.rs2)
    script_find='-'
    script_new='-'
    script_broken='-'
    cheat_line="::none"
    said_before="-"
    said_after="-"
    ;;
*)
    say "no edits are written for world $world (torirs, torirs_extras, rn_*)"; exit 2;;
esac

for bin in torirsmaped torirsmapedctl torirsserver js5_server sscompile torirspack; do
    [ -x "$repo/src/$obj/$bin" ] || { say "missing src/$obj/$bin (make -C src torirsmaped torirsmapedctl torirsserver js5-server sscompile torirspack)"; exit 2; }
done
# What a world needs before an editor can RUN on it at all: said as the
# blocker, not run into.
grep -Eq "^list *=.*( |=)$world( |\$)" "$content_src/meta.ini" \
    || { say "BLOCKED: world $world is not on meta.ini's [worlds] list"; exit 2; }
for need in "pack/$world/pack_revconfig_$world.ini" \
    "pack/$world/server_revconfig_$world.ini" "pack/$world/script.packsources"; do
    [ -e "$content_src/$need" ] || { say "BLOCKED: world $world has no $need"; exit 2; }
done
[ -e "$repo/revconfig/$world/client_revconfig_$world.ini" ] \
    || { say "BLOCKED: world $world has no revconfig/$world/client_revconfig_$world.ini"; exit 2; }

content_status_before=$(git -C "$content_src" status --porcelain 2>/dev/null | cksum)
rm -rf "$dir"
mkdir -p "$dir/live"
python3 "$here/mirror.py" "$content_src" "$dir/content" > "$dir/mirror.log" || { cat "$dir/mirror.log"; exit 2; }
# The mirror's links, to find what a run removed (a save renames over a link,
# so a changed or new file is a real file outside pack/).
( cd "$dir/content" && find . -type l | sort ) > "$dir/links_before.txt"
echo bot > "$dir/live/server_mode"

# The daemon's environment is the session's: TORIRSSERVER_DEV for its servers,
# MAKEFLAGS (not the make that started this script's: its jobserver is not
# the daemon's) for RUN's make.
start_maped() {
    env MAKEFLAGS="PLATFORM_OBJ_BASE=$objbase" TORIRSSERVER_DEV=1 \
    LIVE_E2E_REPO="$repo" LIVE_E2E_DIR="$dir/live" LIVE_E2E_OBJ="$obj" \
    LIVE_E2E_BOT="$here/bot_world.lua" LIVE_E2E_SERVER_BIN="$repo/src/$obj/torirsserver" \
    TORIRSMAPED_LIVE_SERVER_BIN="$here/server.sh" TORIRSMAPED_LIVE_PLAY_BIN= TORIRSMAPED_LIVE_IO_BIN= \
    TORIRSMAPED_LIVE_JS5_BIN="$repo/src/$obj/js5_server" \
    TORIRSMAPED_LIVE_GAME_PORT="$game_port" TORIRSMAPED_LIVE_JS5_PORT="$js5_port" \
        "$repo/src/$obj/torirsmaped" "$maped_port" --content-dir "$dir/content" --repo-root "$repo" \
        --live-dir "$dir/live" --pack-revconfig "pack_revconfig_$world.ini" >> "$dir/maped.log" 2>&1 &
    maped_pid=$!
}
start_maped
# The daemon's SIGTERM closes it, and its Close stops the launched session.
trap 'kill $maped_pid 2>/dev/null' EXIT INT TERM
finish() {
    kill $maped_pid 2>/dev/null
    wait $maped_pid 2>/dev/null
    say "$passes passed, $fails failed ($(( $(date +%s) - started_all ))s)"
    if [ "$fails" = 0 ] && [ "${LIVE_E2E_KEEP:-0}" != 1 ]; then rm -rf "$dir"; fi
    [ "$fails" = 0 ]
    exit $?
}
stop_early() {
    say "stopping after: $1"
    tail -30 "$2"
    $ctl live-detach > /dev/null 2>&1
    finish
}
wait_for "$dir/maped.log" "serving $dir/content" 60 || { say "torirsmaped did not come up"; cat "$dir/maped.log"; exit 1; }
check "the editor serves world $world, own and writable" \
    $(ok $(grep -q "serving world $world (OWN, writable): saves go to its own files" "$dir/maped.log"; echo $?)) \
    "$(grep 'serving world' "$dir/maped.log")"

# ---- run: the session down; RUN builds the world's first generation and launches it ----
run first
[ $run_rc = 0 ] || stop_early "the first RUN" "$dir/run_first.log"
check "RUN with the session down launches it on the world's new build" \
    $(ok $(echo "$run_done" | grep -q "status 0, step 5, 'the session was not up: launched it"; echo $?)) "$run_done"
check "RUN's build was the session's build service's, into generation 1 of the store" \
    $(ok $(has "$dir/run_first.log" "torirspack: $store/gen/1/client and $store/gen/1/server are one build" \
        && has "$dir/run_first.log" "maped-world-pair: generation 1 published"; echo $?)) \
    "$(grep 'are one build\|generation [0-9]* published' "$dir/run_first.log" | head -2 | tr '\n' ' ')"
check "and says the generation it launched" $(ok $(echo "$run_done" | grep -q "launched it on the new pair, generation 1"; echo $?)) ""
wait_for "$dir/live/scriptrun.log" "live_e2e.state" 300
check "the session's server booted from <live>/devstore/gen/1/server" \
    $(ok $(has "$dir/live/scriptrun.log" "booting from the server cache $store/gen/1/server"; echo $?)) ""
check "on the world's server revconfig" \
    $(ok $(has "$dir/live/scriptrun.log" "server revconfig $dir/content/pack/$world/server_revconfig_$world.ini"; echo $?)) ""
check "devstore/current: 1" $(ok $([ "$(built)" = 1 ]; echo $?)) "$(cat "$store/current" 2>/dev/null)"
check "no pair/ folder: the store is the one place a build goes" $(ok $([ ! -e "$dir/live/pair" ]; echo $?)) ""
pgrep -f "js5_server --cache $dir/live" > /dev/null
check "no js5_server in a world's session (the game server's JS5 serves the generation)" $(ok $([ $? != 0 ]; echo $?)) ""
bot=$(sed -n 's/^scriptrun: \([^ ]*\) is pid.*/\1/p' "$dir/live/scriptrun.log" | head -1)
check "the bot is logged in and watching" $(ok $(bot_state | grep -q "elder=0 copy=0"; echo $?)) \
    "$bot: $(bot_state)"
n=0
until $ctl live-status 2>/dev/null | grep -q "^live: state 2 (launched)"; do
    n=$((n + 1)); [ $n -gt 60 ] && break; sleep 1
done
check "the editor is attached to the launched session" $(ok $([ $n -le 60 ]; echo $?)) \
    "$($ctl live-status 2>/dev/null | grep '^live: state' | tail -1)"

# ---- client: a client-visible edit reaches exactly its record's group ----
if part client; then
    cachepack="$repo/3rd/rscache/tools/cachepack/cachepack"
    [ -x "$cachepack" ] || make -C "$repo/3rd/rscache/tools" cachepack > /dev/null 2>&1
    # cachepack unpack's dump of the revision's records, under its --src.
    unpack_dir=$(python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); import content_layout; print(content_layout.unpack_dir("osrs243"))' "$repo/tools")
    g0=$(built)
    materialize "$g0" "$dir/gen_first"
    rm -rf "$dir/client_first"
    mv "$dir/gen_first/client" "$dir/client_first"
    rm -rf "$dir/gen_first"
    # client_edit <label> <name>: the newest generation's client against the
    # first: exactly the loc group and the config reference table, decoded
    # exactly blueflower's name -> <name> (every file-mate present, as it was).
    client_edit() {
        g=$(built)
        materialize "$g" "$dir/gen_now"
        python3 "$here/cache_groups.py" diff "$dir/client_first" "$dir/gen_now/client" > "$dir/client_diff_$1.txt"
        check "$1: generation $g's client differs from the first in exactly 2/6 (loc) and 255/2" \
            $(ok $([ "$(tr '\n' ' ' < "$dir/client_diff_$1.txt")" = "2 6 255 2 " ]; echo $?)) \
            "$(tr '\n' ' ' < "$dir/client_diff_$1.txt" | cut -c1-120)"
        rm -rf "$dir/dec_first" "$dir/dec_now"
        "$cachepack" unpack --cache "$dir/client_first" --rev osrs243 --src "$dir/dec_first" --types loc > /dev/null 2>&1
        "$cachepack" unpack --cache "$dir/gen_now/client" --rev osrs243 --src "$dir/dec_now" --types loc \
            > /dev/null 2>&1
        python3 "$here/cache_groups.py" blocks "$dir/dec_first/$unpack_dir/all.loc" \
            "$dir/dec_now/$unpack_dir/all.loc" > "$dir/client_blocks_$1.txt"
        check "$1: decoded, exactly blueflower's name is the edit; every file-mate present and as it was" \
            $(ok $([ "$(wc -l < "$dir/client_blocks_$1.txt")" = 1 ] && grep -q "^\[blueflower\] name: .* -> $2\$" "$dir/client_blocks_$1.txt"; echo $?)) \
            "$(head -3 "$dir/client_blocks_$1.txt" | tr '\n' ' ' | cut -c1-200)"
        rm -rf "$dir/dec_first" "$dir/dec_now" "$dir/gen_now"
    }
    # client_first_again <label>: the newest generation's client is the first's in every group.
    client_first_again() {
        g=$(built)
        materialize "$g" "$dir/gen_now"
        python3 "$here/cache_groups.py" diff "$dir/client_first" "$dir/gen_now/client" > "$dir/client_diff_$1.txt"
        rm -rf "$dir/gen_now"
        check "$1: generation $g's client is the first's in every group of every index" \
            $(ok $([ $run_rc = 0 ] && [ ! -s "$dir/client_diff_$1.txt" ]; echo $?)) \
            "$(tr '\n' ' ' < "$dir/client_diff_$1.txt" | cut -c1-120)"
    }
    # blueflower's name as the revision states it, and the world's file that
    # states the record once the editor saved it: a file of the world's loc
    # list in one of the world's folders (wherever the editor puts it).
    flower=$(cd "$dir/content" && grep -v '^//' pack/osrs243/loc.packsources | while read -r f; do
        [ -n "$f" ] && awk '/^\[blueflower\]$/{p=1;next} /^\[/{p=0} p&&/^name=/{sub(/^name=/,"");print;exit}' "$f" 2>/dev/null; done | head -1)
    world_file() {
        (cd "$dir/content" && grep -v '^//' "pack/$world/loc.packsources" | worlds_of | awk -v w="$world" '$1 == w { print $2 }' \
            | while read -r f; do [ -n "$f" ] && grep -q '^\[blueflower\]$' "$f" 2>/dev/null && { echo "$f"; break; }; done)
    }
    # A: through the editor.
    $ctl cfg-set loc:blueflower name "E2e flower" > "$dir/edit_client.log" 2>&1 && $ctl save > "$dir/save_client.log" 2>&1
    check "a revision-owned loc's name (blueflower) is edited and saved in the world" $(ok $?) \
        "$(tail -1 "$dir/save_client.log"); the world's file: $(world_file)"
    run client
    check "RUN (client) builds a new generation" $(ok $([ $run_rc = 0 ] && [ "$(built)" != "$g0" ]; echo $?)) "$run_done"
    client_edit "the editor's file" "E2e flower"
    $ctl cfg-set loc:blueflower name "$flower" > "$dir/edit_client_back.log" 2>&1 && $ctl save > "$dir/save_client_back.log" 2>&1
    run client_back
    client_first_again "the name set back"
    # B: the world's file moved to another path in the world's tree (its list
    # line follows): the path means nothing to the build.
    wf=$(world_file)
    moved=$(home_of e2e_moved "$world" flower.loc)
    if [ -n "$wf" ]; then
        mkdir -p "$dir/content/$(dirname "$moved")"
        cp "$dir/content/$wf" "$dir/content/$moved" && rm "$dir/content/$wf"
        # The line moves to the new path's sorted place (the lists are sorted
        # by path), the notes just above it going with it.
        python3 -c 'import sys
path, old, new = sys.argv[1:4]
lines = open(path, encoding="utf-8").read().split("\n")
at = lines.index(old)
top = at
while top > 0 and lines[top - 1].startswith("// version of "):
    top -= 1
block = lines[top:at] + [new]
del lines[top:at + 1]
where = next((i for i, l in enumerate(lines) if l and not l.startswith("//") and l > new),
             len(lines) - 1 if lines[-1] == "" else len(lines))
while where > 0 and lines[where - 1].startswith("// version of "):
    where -= 1
lines[where:where] = block
open(path, "w", encoding="utf-8", newline="\n").write("\n".join(lines))' \
            "$dir/content/pack/$world/loc.packsources" "$wf" "$moved"
    fi
    run client_moved
    client_first_again "the world's file at another path"
    awk 'BEGIN{p=0} /^\[blueflower\]$/{p=1} /^\[/{if($0!="[blueflower]")p=0} p&&/^name=/{print "name=E2e moved";p=0;next} {print}' \
        "$dir/content/$moved" > "$dir/moved.tmp" && cat "$dir/moved.tmp" > "$dir/content/$moved"
    run client_moved_edit
    client_edit "a hand edit at another path" "E2e moved"
    awk 'BEGIN{p=0} /^\[blueflower\]$/{p=1} /^\[/{if($0!="[blueflower]")p=0} p&&/^name=/{print "name='"$flower"'";p=0;next} {print}' \
        "$dir/content/$moved" > "$dir/moved.tmp" && cat "$dir/moved.tmp" > "$dir/content/$moved"
    run client_moved_back
    client_first_again "the hand edit set back"
    rm -rf "$dir/client_first" "$dir/moved.tmp" "$dir/list.tmp"
fi

# ---- check: Check compiles the world's own scripts ----
if part check; then
    $ctl text-replace "rs2:$script_rel" "$script_find" "$script_broken" > "$dir/edit_broken.log" 2>&1
    check "an error typed into the world's own script (unsaved)" $(ok $?) "$(tail -1 "$dir/edit_broken.log")"
    $ctl build check 600 > "$dir/check_broken.log" 2>&1
    check "Check names the world's script list" \
        $(ok $(has "$dir/check_broken.log" "check: world $world: compiling exactly"; echo $?)) \
        "$(grep 'check: world' "$dir/check_broken.log" | head -1)"
    check "Check reports the error in the world's own script" \
        $(ok $(grep -q "\] $script_rel:[0-9]*: " "$dir/check_broken.log"; echo $?)) \
        "$(grep "$script_rel:" "$dir/check_broken.log" | head -1)"
    $ctl undo > /dev/null 2>&1
    $ctl build check 600 > "$dir/check_fixed.log" 2>&1
    check "the same Check after an undo is clean" $(ok $(has "$dir/check_fixed.log" "\] check: ok, "; echo $?)) \
        "$(grep '\] check: ' "$dir/check_fixed.log" | tail -1)"
fi

# ---- script: a body edit, hot-swapped ----
if part script; then
    cheat before "$cheat_line"
    check "before the edit the cheat says what the scripts say" \
        $(ok $(has "$dir/cheat_before.log" "$said_before"; echo $?)) "$(grep '\[live\]' "$dir/cheat_before.log" | head -2 | tr '\n' ' ')"
    $ctl text-replace "rs2:$script_rel" "$script_find" "$script_new" > "$dir/edit_script.log" 2>&1
    check "TEXT_SPLICE on the world's own script is accepted" $(ok $?) "$(tail -1 "$dir/edit_script.log")"
    gen_before=$(built); gen_next=$(next_gen)
    run script
    check "RUN (script) finishes every step" $(ok $run_rc) "$run_done"
    budget script
    switched script "$gen_next" "$gen_before"
    check "RUN (script)'s build followed generation $gen_before (torirspack --previous-*), its state the store's" \
        $(ok $(has "$dir/run_script.log" "--previous-client $store/gen/$gen_before/client" \
            && has "$dir/run_script.log" "--state $store/state/next/pack.state"; echo $?)) ""
    check "RUN (script) swapped scripts in the running server" \
        $(ok $(echo "$run_done" | grep -q 'scripts_swapped [1-9]'; echo $?)) ""
    check "the server said the swap" $(ok $(has "$dir/run_script.log" "scripts: .*swapped\|script(s) .*swapped\|scripts:.*changed"; echo $?)) \
        "$(grep -i 'script' "$dir/run_script.log" | grep '\[live\]' | head -2 | tr '\n' ' ')"
    cheat after "$cheat_line"
    check "the same cheat, same session, says the new line" \
        $(ok $(has "$dir/cheat_after.log" "$said_after"; echo $?)) "$(grep '\[live\]' "$dir/cheat_after.log" | head -2 | tr '\n' ' ')"
    check "the edit is saved in the world's own folder" \
        $(ok $(grep -qF "$(echo "$script_new" | head -1)" "$dir/content/$script_rel"; echo $?)) \
        "$script_rel"
fi

# ---- queue: a Submit during a Submit is queued and coalesced ----
if part queue && [ "$world" = torirs ]; then
    # A Submit builds only what changed since the store's current generation
    # and publishes nothing when nothing did (as a session's Submit). So the
    # first Submit carries an edit (a line of the world's own script); the two
    # pressed while it builds coalesce into one job, which finds nothing moved
    # since the first's generation and publishes none. The build service is
    # resident and a script edit builds in well under a second: the three are
    # sent at once, and whichever builds first is "the first".
    if part script; then queue_find=$script_new; else queue_find=$script_find; fi
    queue_new='mes("Thistlewick: not started (queue).");'
    $ctl text-replace "rs2:$script_rel" "$queue_find" "$queue_new" > "$dir/edit_queue.log" 2>&1
    check "queue: an edit of the world's own script for the first Submit" $(ok $?) "$(tail -1 "$dir/edit_queue.log")"
    gen_before=$(built)
    t0=$(date +%s)
    $ctl submit 3600 > "$dir/queue_1.log" 2>&1 &
    q1=$!
    $ctl submit 3600 > "$dir/queue_2.log" 2>&1 &
    q2=$!
    $ctl submit 3600 > "$dir/queue_3.log" 2>&1 &
    q3=$!
    wait $q1; rc1=$?; wait $q2; rc2=$?; wait $q3; rc3=$?
    say "three Submits at once took $(( $(date +%s) - t0 ))s"
    # Every client sees every Submit's lines: the first to build is the first.
    first=$(cat "$dir"/queue_[123].log | sed -n 's/^submit #\([0-9]*\): building.*/\1/p' | sort -n | head -1)
    check "queue: the first Submit builds at once and applies" \
        $(ok $([ -n "$first" ] && cat "$dir"/queue_[123].log | grep -q "^submit #$first: done, applied live"; echo $?)) \
        "$(cat "$dir"/queue_[123].log | grep "^submit #$first: done" | head -1)"
    check "queue: none of them was refused" $(ok $(! grep -q "refused\|REFUSED" "$dir"/queue_[123].log; echo $?)) ""
    check "queue: a Submit while one builds waits, and the next request takes its place (superseded)" \
        $(ok $(cat "$dir"/queue_[123].log | grep -q "^submit #$((first + 1)): superseded"; echo $?)) \
        "$(cat "$dir"/queue_[123].log | grep "^submit #$((first + 1)): superseded" | head -1)"
    # (Which command line got which number is the race's: the one that waited
    # for the first stops at its done, the other two at the third's.)
    check "queue: the waiting Submit runs after the first, once, for both: nothing changed, no generation" \
        $(ok $([ $rc1 = 0 ] && [ $rc2 = 0 ] && [ $rc3 = 0 ] \
            && [ "$(grep -l "^submit #$((first + 2)): done, no change" "$dir"/queue_[123].log | wc -l)" -ge 2 ]; echo $?)) \
        "$(cat "$dir"/queue_[123].log | grep "^submit #$((first + 2)): done" | head -1)"
    check "queue: three presses published exactly one generation" \
        $(ok $([ "$(built)" = $((gen_before + 1)) ] && [ ! -e "$(gen_dir $((gen_before + 2)))" ]; echo $?)) \
        "generation $gen_before -> $(built), folders $(generations)"
    # The line set back, Submitted alone: the next generation.
    $ctl text-replace "rs2:$script_rel" "$queue_new" "$queue_find" > "$dir/edit_queue_back.log" 2>&1
    $ctl submit 3600 > "$dir/queue_back.log" 2>&1
    check "queue: the line set back, a Submit publishes the next generation" \
        $(ok $([ $? = 0 ] && grep -q "^submit #[0-9]*: done, applied live" "$dir/queue_back.log" \
            && [ "$(built)" = $((gen_before + 2)) ]; echo $?)) \
        "$(grep '^submit #.*: done' "$dir/queue_back.log" | tail -1)"
fi

# ---- scripts: a script edit Submitted scripts-only, timed ----
if part scripts && [ "$world" = torirs ]; then
    if part script; then find_text=$script_new; else find_text=$script_find; fi
    scripts_new='mes("Thistlewick: not started (scripts only).");'
    $ctl text-replace "rs2:$script_rel" "$find_text" "$scripts_new" > "$dir/edit_scripts.log" 2>&1
    check "an edit of the world's own script for a scripts-only Submit" $(ok $?) "$(tail -1 "$dir/edit_scripts.log")"
    t0=$(date +%s%N)
    $ctl submit scripts 3600 > "$dir/submit_scripts.log" 2>&1
    rc=$?
    scripts_ms=$(( ($(date +%s%N) - t0) / 1000000 ))
    say "the scripts-only Submit took ${scripts_ms} ms: $(grep '^submit #.*: done' "$dir/submit_scripts.log" | tail -1)"
    check "scripts only: saved, built, swapped live" \
        $(ok $([ $rc = 0 ] && grep -q "^submit #[0-9]*: done, applied live (scripts only).*(scripts only) applied live in .*[1-9][0-9]* script(s) swapped" "$dir/submit_scripts.log"; echo $?)) \
        "$(grep '^submit #.*: done' "$dir/submit_scripts.log" | tail -1)"
    cheat scripts_after "$cheat_line"
    check "scripts only: the cheat says the new line" \
        $(ok $(has "$dir/cheat_scripts_after.log" "Thistlewick: not started (scripts only)."; echo $?)) \
        "$(grep '\[live\]' "$dir/cheat_scripts_after.log" | head -2 | tr '\n' ' ')"
    $ctl text-replace "rs2:$script_rel" "$scripts_new" "$find_text" > /dev/null 2>&1
    $ctl submit scripts 3600 > "$dir/submit_scripts_back.log" 2>&1
    check "scripts only: the edit taken back the same way" $(ok $?) "$(grep '^submit #.*: done' "$dir/submit_scripts_back.log" | tail -1)"
fi

# ---- fail: failed builds leave the session on the generation before ----
if part fail; then
    gen_good=$(built)
    # 1. A script that does not compile (saved by the RUN, as a person's would be).
    if part script; then find_text=$script_new; else find_text=$script_find; fi
    $ctl text-replace "rs2:$script_rel" "$find_text" "$script_broken" > "$dir/edit_fail_script.log" 2>&1
    check "a compile error typed into the world's own script" $(ok $?) "$(tail -1 "$dir/edit_fail_script.log")"
    g1=$(next_gen)
    run fail_script
    check "RUN (fail_script) stops at the build" \
        $(ok $([ $run_rc != 0 ] && echo "$run_done" | grep -q "step 7, 'the pair build (generation $g1) failed"; echo $?)) "$run_done"
    check "its message is the compiler's own line, not make's Error tail" \
        $(ok $(echo "$run_done" | grep -q "$script_rel:[0-9]*:" && ! echo "$run_done" | grep -q "Error [0-9]"; echo $?)) ""
    check "and says the session keeps generation $gen_good" $(ok $(echo "$run_done" | grep -q "the session keeps generation $gen_good"; echo $?)) ""
    check "the failed build published nothing: generation $gen_good is still the store's current" \
        $(ok $([ ! -e "$(gen_dir "$g1")" ] && [ ! -e "$(gen_dir "$g1").tmp" ] && [ -d "$(gen_dir "$gen_good")/server" ] \
            && [ "$(built)" = "$gen_good" ]; echo $?)) \
        "current $(built), folders $(generations)"
    check "the session runs on, attached" \
        $(ok $($ctl live-status 2>/dev/null | grep -q "^live: state 2 (launched)"; echo $?)) ""
    $ctl undo > /dev/null 2>&1
    # 2. A world record broken in the file itself (the mirror's link replaced
    #    by a copy first: the checkout is only read): the pack build fails.
    #    The world's enum_3504 is in a file its enum list names.
    enum_file=""
    for f in $(grep -v '^//' "$dir/content/pack/$world/enum.packsources"); do
        grep -q '^\[enum_3504\]' "$dir/content/$f" 2>/dev/null && enum_file="$dir/content/$f" && break
    done
    if [ "$world" = torirs ] && [ -n "$enum_file" ]; then
        cp "$enum_file" "$dir/enum.orig" && rm "$enum_file" && cp "$dir/enum.orig" "$enum_file"
        printf '\n[enum_3504]\ninputtype=int\noutputtype=string\nval=0,stated twice\n' >> "$enum_file"
        g2=$(next_gen)
        run fail_pack
        check "RUN (fail_pack): a broken world record stops the pair build" \
            $(ok $([ $run_rc != 0 ] && echo "$run_done" | grep -q "the pair build (generation $g2) failed"; echo $?)) "$run_done"
        check "its message is the packer's own line" \
            $(ok $(echo "$run_done" | grep -q "failed: \(torirspack\|cachepack\|sscompile\|maped-world-pair\)\|failed: .*enum" && ! echo "$run_done" | grep -q "Error [0-9]"; echo $?)) ""
        check "the failed build published nothing: generation $gen_good is still the store's current" \
            $(ok $([ ! -e "$(gen_dir "$g2")" ] && [ ! -e "$(gen_dir "$g2").tmp" ] && [ "$(built)" = "$gen_good" ]; echo $?)) \
            "current $(built), folders $(generations)"
        cp "$dir/enum.orig" "$enum_file"
    fi
    # Restart world after a failed build: relaunched on the last good one.
    rows_before=$(grep -c 'live_e2e.state' "$dir/live/scriptrun.log")
    $ctl live-detach > "$dir/fail_detach.log" 2>&1
    $ctl live-attach launch > "$dir/fail_launch.log" 2>&1
    check "Restart world after the failed builds relaunches on generation $gen_good, the last good build" \
        $(ok $(grep -q "launched on generation $gen_good, the last good build\|running generation $gen_good" "$dir/fail_launch.log"; echo $?)) \
        "$(grep '^live: state' "$dir/fail_launch.log" | tail -1)"
    n=0
    until $ctl live-status 2>/dev/null | grep -q "^live: state 2 (launched) .*running generation $gen_good"; do
        n=$((n + 1)); [ $n -gt 120 ] && break; sleep 1
    done
    check "and its status settles: attached, running generation $gen_good" $(ok $([ $n -le 120 ]; echo $?)) \
        "$($ctl live-status 2>/dev/null | grep '^live: state' | tail -1)"
    wait_for "$dir/live/scriptrun.log" "booting from the server cache $store/gen/$gen_good/server" 5
    n=0
    until [ "$(grep -c 'live_e2e.state' "$dir/live/scriptrun.log")" -gt "$rows_before" ]; do
        n=$((n + 1)); [ $n -gt 300 ] && break; sleep 1
    done
    check "the relaunched bot is logged in again" $(ok $(bot_state | grep -q "elder=0 copy=0"; echo $?)) "$(bot_state)"
fi

# ---- loc: a square edit ----
if part loc; then
    rebuilds_before=$(grep -c "pkt	REBUILD_" "$dir/live/wire.log" 2>/dev/null)
    $ctl loc-add 50 50 65476 10 0 0 8 35 > "$dir/edit_loc.log" 2>&1
    check "a thistle_haybales placed in m50_50 is accepted" $(ok $?) "$(tail -1 "$dir/edit_loc.log")"
    # The minimap's edits ride on the same Submit: a floor recoloured (the
    # world's copy of underlay_63, the grass around the bot) and a map icon
    # (general_store_icon, a shape-22 marker loc). Both reload live.
    $ctl cfg-set underlay:underlay_63 colour 0x4060E0 > "$dir/edit_floor.log" 2>&1
    check "underlay_63 recoloured as the world's own record" $(ok $?) "$(tail -1 "$dir/edit_floor.log")"
    $ctl loc-add 50 50 2733 22 0 0 38 24 > "$dir/edit_icon.log" 2>&1
    check "a map icon (general_store_icon, shape 22) placed in m50_50" $(ok $?) "$(tail -1 "$dir/edit_icon.log")"
    gen_before=$(built); gen_next=$(next_gen)
    run loc
    check "RUN (loc) finishes every step" $(ok $run_rc) "$run_done"
    budget_records loc
    switched loc "$gen_next" "$gen_before"
    check "RUN (loc) reloaded the square" $(ok $(echo "$run_done" | grep -q 'squares_reloaded 1'; echo $?)) ""
    check "the recoloured floor was taken live: no restart, the players owed a REBUILD" \
        $(ok $(grep -q "reload: config: kind 1 (underlay) replaced: the server keeps no floor table; 1 player(s) owed a REBUILD" "$dir/live/scriptrun.log"; echo $?)) \
        "$(grep 'kind 1 (underlay)' "$dir/live/scriptrun.log" | tail -1)"
    # A world's change to a revision record is its version of the revision
    # file that holds it (editor_host_local.c cfg_base_files, the path from
    # editor_worldfile.h), named in the world's list under a version note
    # (`// version of <revision file> hash <h>`) in place of the revision
    # file's line; a record is stated once. Only the list says which file is
    # whose: the note, never a folder.
    floor_copy=""
    floor_of=""
    awk '/^\/\/ version of / { of = $4; next } of != "" && !/^\/\// { print of, $0 } { of = "" }' \
        "$dir/content/pack/$world/underlay.packsources" > "$dir/floor_versions.txt"
    while read -r of f; do
        grep -q '^\[underlay_63\]' "$dir/content/$f" 2>/dev/null && floor_copy=$f && floor_of=$of && break
    done < "$dir/floor_versions.txt"
    floor_colour=""
    [ -n "$floor_copy" ] && floor_colour=$(awk '/^\[underlay_63\]/ { p = 1; next } /^\[/ { p = 0 } p && /^colour=/' \
        "$dir/content/$floor_copy")
    floor_rc=1
    # the version takes the revision file's line: the list no longer names it
    [ -n "$floor_of" ] && ! grep -qx "$floor_of" "$dir/content/pack/$world/underlay.packsources" && floor_rc=0
    check "the world's version of the floor file is in its pack, under a version note" \
        $(ok $([ "$floor_colour" = "colour=0x4060E0" ] && [ $floor_rc = 0 ]; echo $?)) "$floor_copy (version of $floor_of): $floor_colour"
    check "and the world's underlay.packsources names it (its save added the line)" \
        $(ok $([ -n "$floor_copy" ]; echo $?)) "$(grep -v '^//' "$dir/content/pack/$world/underlay.packsources" | tr '\n' ' ')"
    # Decoded, the world's client holds every underlay the revision's cache
    # does (the file-mates of the world's file are its records, not dropped)
    # and underlay_63 at its new colour.
    cachepack="$repo/3rd/rscache/tools/cachepack/cachepack"
    [ -x "$cachepack" ] || make -C "$repo/3rd/rscache/tools" cachepack > /dev/null 2>&1
    # cachepack unpack's dump of the revision's records, under its --src.
    unpack_dir=$(python3 -c 'import sys; sys.path.insert(0, sys.argv[1]); import content_layout; print(content_layout.unpack_dir("osrs243"))' "$repo/tools")
    rm -rf "$dir/dec_floor" "$dir/dec_floor_rev"
    materialize "$(built)" "$dir/gen_floor"
    "$cachepack" unpack --cache "$dir/gen_floor/client" --rev osrs243 --src "$dir/dec_floor" --types underlay \
        > /dev/null 2>&1
    "$cachepack" unpack --cache "$repo/cache.osrs243" --rev osrs243 --src "$dir/dec_floor_rev" --types underlay \
        > /dev/null 2>&1
    floors_world=$(grep -c '^\[' "$dir/dec_floor/$unpack_dir/all.underlay" 2>/dev/null)
    floors_rev=$(grep -c '^\[' "$dir/dec_floor_rev/$unpack_dir/all.underlay" 2>/dev/null)
    floor_world_colour=$(awk '/^\[underlay_63\]/ { p = 1; next } /^\[/ { p = 0 } p && /^colour=/' \
        "$dir/dec_floor/$unpack_dir/all.underlay" 2>/dev/null)
    check "decoded, the world's client holds all $floors_rev underlays, underlay_63 at its new colour" \
        $(ok $([ -n "$floors_rev" ] && [ "$floors_world" = "$floors_rev" ] && [ -n "$floor_world_colour" ] \
            && [ "$floor_world_colour" != "$(awk '/^\[underlay_63\]/ { p = 1; next } /^\[/ { p = 0 } p && /^colour=/' \
                "$dir/dec_floor_rev/$unpack_dir/all.underlay")" ]; echo $?)) \
        "${floors_world:-none} of ${floors_rev:-none}; $floor_world_colour"
    rm -rf "$dir/dec_floor" "$dir/dec_floor_rev" "$dir/gen_floor"
    check "the server re-read the square and owed its covering player a REBUILD" \
        $(ok $(grep -q "reload: 1 square(s) current .* 1 player(s) owed a REBUILD" "$dir/live/scriptrun.log"; echo $?)) \
        "$(grep 'owed a REBUILD' "$dir/live/scriptrun.log" | tail -1)"
    rebuilds_after=$(grep -c "pkt	REBUILD_" "$dir/live/wire.log" 2>/dev/null)
    check "the covering bot got one REBUILD" $(ok $([ $((rebuilds_after - rebuilds_before)) = 1 ]; echo $?)) \
        "$rebuilds_before -> $rebuilds_after"
    check "and CACHE_INVALIDATE for the rewritten archives" $(ok $(has "$dir/live/wire.log" "ctl	CACHE_INVALIDATE"; echo $?)) ""
    check "the square is saved as the world's own (maps/$world/m50_50.jm2)" \
        $(ok $([ -f "$dir/content/maps/$world/m50_50.jm2" ] && [ ! -L "$dir/content/maps/$world/m50_50.jm2" ]; echo $?)) ""
    check "the world's 5_maps.pack line names its copy" \
        $(ok $(grep -q "= m50_50 file(\"$world/m50_50\")" "$dir/content/pack/$world/5_maps.pack"; echo $?)) \
        "$(grep ' m50_50 ' "$dir/content/pack/$world/5_maps.pack")"
fi

# ---- spawn: added, live; removed, gone ----
if part spawn; then
    $ctl spawn-add npc thistle_elder 3209 3233 0 > "$dir/edit_spawn.log" 2>&1
    check "a thistle_elder added beside the bot is accepted" $(ok $?) "$(tail -1 "$dir/edit_spawn.log")"
    gen_before=$(built); gen_next=$(next_gen)
    run spawn
    check "RUN (spawn) finishes every step" $(ok $run_rc) "$run_done"
    budget spawn
    switched spawn "$gen_next" "$gen_before"
    check "RUN (spawn) changed the spawns" $(ok $(echo "$run_done" | grep -q 'spawns_changed [1-9]'; echo $?)) ""
    wait_state "elder=1" 60
    check "the bot sees the elder appear, live" $(ok $?) "$(bot_state)"
    # The world's edited spawns of the square (editor_worldfile.h EDITOR_WORLDFILE_SPAWN).
    spawn_rel=$(home_of areas/edited "$world" m50_50.spawn)
    check "the row is in the world's edited spawns" \
        $(ok $(grep -q "^thistle_elder *3209 *3233 *0" "$dir/content/$spawn_rel"; echo $?)) "$spawn_rel"
    $ctl spawn-remove npc thistle_elder 3209 3233 0 > "$dir/edit_unspawn.log" 2>&1
    check "removing it is accepted" $(ok $?) "$(tail -1 "$dir/edit_unspawn.log")"
    gen_before=$(built); gen_next=$(next_gen)
    run unspawn
    check "RUN (unspawn) finishes every step" $(ok $run_rc) "$run_done"
    budget unspawn
    switched unspawn "$gen_next" "$gen_before"
    wait_state "elder=0" 60
    check "the bot sees the elder go" $(ok $?) "$(bot_state)"
fi

# ---- copy: Copy to new, an npc (a kind the server reloads live) ----
if part copy; then
    $ctl cfg-copy npc thistle_elder thistle_elder_e2e > "$dir/edit_copy.log" 2>&1
    check "Copy to new of npc thistle_elder is accepted" $(ok $?) "$(tail -1 "$dir/edit_copy.log")"
    $ctl spawn-add npc thistle_elder_e2e 3210 3234 0 > "$dir/edit_copy_spawn.log" 2>&1
    check "the copy is spawned beside the bot" $(ok $?) "$(tail -1 "$dir/edit_copy_spawn.log")"
    gen_before=$(built); gen_next=$(next_gen)
    run copy
    check "RUN (copy) finishes every step: npc records reload live" $(ok $run_rc) "$run_done"
    budget_records copy
    switched copy "$gen_next" "$gen_before"
    wait_state "copy=1" 60
    check "the bot sees the copy" $(ok $?) "$(bot_state)"
    copy_cfg=$(cd "$dir/content" && grep -rl '^\[thistle_elder_e2e\]' scripts 2>/dev/null | tr '\n' ' ')
    copy_worlds=$(echo "$copy_cfg" | tr ' ' '\n' | grep . | worlds_of | cut -d' ' -f1 | sort -u | tr '\n' ' ')
    check "the copy's record is in the world's folders" \
        $(ok $([ -n "$copy_cfg" ] && [ "$copy_worlds" = "$world " ]; echo $?)) "$copy_cfg"
    check "its name is in the world's name table" \
        $(ok $(grep -q "=thistle_elder_e2e$" "$dir/content/pack/$world/npc.pack"; echo $?)) ""
    for f in $copy_cfg; do
        list=$(basename "$f" | sed 's/.*\.//').packsources
        check "the copy's file $f is named by the world's $list" \
            $(ok $(grep -qx "$f" "$dir/content/pack/$world/$list"; echo $?)) ""
    done
fi

# ---- lists: every file the editor makes joins the world's lists ----
if part lists; then
    # A new script and a new constant it reads, made through the editor (the
    # record files, a cache record's world copy, the spawn file and the
    # square's first copy were made by the parts before): each save names its
    # file in the world's list, the build reads them, the Check finds no list
    # line whose file is gone and no file in no revconfig; emptied, both files
    # and their lines go.
    lists_constant=$(home_of e2e_lists "$world" e2e_lists.constant)
    lists_script=$(home_of e2e_lists "$world" e2e_lists.rs2)
    # (the texts end in a newline, which $(...) alone would drop)
    constant_text=$(printf '^e2e_lists_word = 7\n_'); constant_text=${constant_text%_}
    script_text=$(printf '[debugproc,e2e_lists]\nmes("e2e lists: <tostring(^e2e_lists_word)>");\n_'); script_text=${script_text%_}
    $ctl text-new "rs2:$lists_constant" "$constant_text" > "$dir/edit_lists.log" 2>&1
    rc_constant=$?
    $ctl text-new "rs2:$lists_script" "$script_text" >> "$dir/edit_lists.log" 2>&1
    check "a new constant and a new script are made through the editor" $(ok $(( rc_constant + $? ))) \
        "$(tr '\n' ' ' < "$dir/edit_lists.log")"
    gen_before=$(built); gen_next=$(next_gen)
    run lists
    check "RUN (lists) finishes every step" $(ok $run_rc) "$run_done"
    # A .constant line of script.packsources feeds the records (the constants
    # a record may name): the configs index is asked again and takes every
    # type from the previous generation; no other index moves.
    budget_records lists
    switched lists "$gen_next" "$gen_before"
    lines=$(grep -v '^//' "$dir/content/pack/$world/script.packsources")
    check "the world's script.packsources names both new files, in sorted place" \
        $(ok $(echo "$lines" | grep -qx "$lists_constant" && echo "$lines" | grep -qx "$lists_script" \
            && echo "$lines" | LC_ALL=C sort -c; echo $?)) ""
    cheat lists "::e2e_lists"
    check "the new script runs with the new constant's value" \
        $(ok $(has "$dir/cheat_lists.log" "e2e lists: 7"; echo $?)) "$(grep '\[live\]' "$dir/cheat_lists.log" | head -2 | tr '\n' ' ')"
    $ctl build check 600 > "$dir/check_lists.log" 2>&1
    check "Check: the world's lists name every file it has, and each is there" \
        $(ok $(has "$dir/check_lists.log" "its lists checked against its own folders (0 error(s))" \
            && ! has "$dir/check_lists.log" "in no revconfig" && has "$dir/check_lists.log" "\] check: ok, "; echo $?)) \
        "$(grep 'in no revconfig\|does not exist\|\] check: ' "$dir/check_lists.log" | head -3 | tr '\n' ' ')"
    python3 "$repo/tools/check_world_files.py" --content "$dir/content" "$world" > "$dir/check_world_files.log" 2>&1
    check "tools/check_world_files.py agrees: no stale line, no list problem" $(ok $?) \
        "$(grep -v ': 0 problem' "$dir/check_world_files.log" | head -3 | tr '\n' ' ')"
    $ctl text-replace "rs2:$lists_script" "$script_text" "" > /dev/null 2>&1
    $ctl text-replace "rs2:$lists_constant" "$constant_text" "" > /dev/null 2>&1
    gen_before=$(built); gen_next=$(next_gen)
    run lists_gone
    check "RUN (lists_gone): both emptied, the build finishes" $(ok $run_rc) "$run_done"
    check "their files and their lines are gone" \
        $(ok $([ ! -e "$dir/content/$lists_script" ] && [ ! -e "$dir/content/$lists_constant" ] \
            && ! grep -q "e2e_lists" "$dir/content/pack/$world/script.packsources"; echo $?)) ""
fi

# ---- restart: a boot-only change; nothing applied; Restart world ----
if part restart; then
    $ctl cfg-set enum:enum_3504 default "Unlimited (editor)" > "$dir/edit_enum.log" 2>&1
    check "a field of the world's own enum_3504 is set (an enum reloads live now)" $(ok $?) "$(tail -1 "$dir/edit_enum.log")"
    # The boot-only change: a field of the world's own varp_hw26 (players'
    # varps are laid out by the varp records at boot), in its copy of the
    # revision's halloween.varp.
    $ctl cfg-set varp:varp_hw26 protect yes > "$dir/edit_varp.log" 2>&1
    check "a field of the world's own varp_hw26 is set (a restart by nature)" $(ok $?) "$(tail -1 "$dir/edit_varp.log")"
    $ctl spawn-add npc thistle_elder 3211 3235 0 > "$dir/edit_spawn2.log" 2>&1
    check "and a spawn beside it" $(ok $?) "$(tail -1 "$dir/edit_spawn2.log")"
    gen_running=$(built); gen_restart=$(next_gen)
    bot_rows_before=$(grep -c 'live_e2e.state' "$dir/live/scriptrun.log")
    # Submit with `restart`: the build applies nothing (a boot-only change),
    # so the controlled restart follows at once.
    t0=$(date +%s%N)
    $ctl submit restart 3600 > "$dir/run_restart.log" 2>&1
    run_rc=$?
    restart_ms=$(( ($(date +%s%N) - t0) / 1000000 ))
    run_done=$(grep '^RUN done' "$dir/run_restart.log" | tail -1)
    restart_line=$(grep '\[live\] restart: done' "$dir/run_restart.log" | tail -1)
    say "Submit (restart) took ${restart_ms} ms: $(grep '^submit #.*: done' "$dir/run_restart.log" | tail -1)"
    check "Submit (restart): its build applied nothing, at the restart step" \
        $(ok $(echo "$run_done" | grep -q "step 8, 'nothing applied: the game server must restart"; echo $?)) "$run_done"
    check "it names the changed kind (varp), the record and why, and not the enum" $(ok $(grep -A3 '^RUN done' "$dir/run_restart.log" | grep -q 'restart needed: config varp varp_hw26 changed: read at boot' && ! grep 'restart needed' "$dir/run_restart.log" | grep -q 'config enum'; echo $?)) \
        "$(grep 'restart needed' "$dir/run_restart.log" | head -1)"
    check "the server told its players and stopped (CTL_RESTART)" \
        $(ok $(grep -q "restart: told 1 player(s); saving them and stopping" "$dir/run_restart.log"; echo $?)) \
        "$(grep 'restart: told' "$dir/run_restart.log" | head -1)"
    check "the controlled restart brought the bot back: the same account, at the same tile, on generation $gen_restart" \
        $(ok $([ $run_rc = 0 ] && echo "$restart_line" | grep -q "generation $gen_restart runs; 1 of 1 player(s) back, 1 at the tile they left"; echo $?)) \
        "$restart_line"
    check "the Submit ends applied by the restart" \
        $(ok $(grep -q "^submit #[0-9]*: done, applied by a restart" "$dir/run_restart.log"; echo $?)) ""
    check "the restarted server booted from generation $gen_restart" \
        $(ok $(grep -c "booting from the server cache $store/gen/$gen_restart/server" "$dir/live/scriptrun.log" | grep -q '^[1-9]'; echo $?)) ""
    owed=$(pending)
    check "its boot applied the pending set" $(ok $(echo "$owed" | grep -q "^0 square(s) 0 spawn file(s) 0 archive(s)"; echo $?)) "pending $owed"
    wait_state "elder=1" 60
    check "the restarted world has the spawn beside the bot" $(ok $(bot_state | grep -q "elder=1"; echo $?)) "$(bot_state)"
    check "the store's current is generation $gen_restart (after $gen_running)" $(ok $([ "$(built)" = "$gen_restart" ]; echo $?)) \
        "current $(built), folders $(generations)"
    # Then the REAL torirsserver, as Detach then Launch boots it, and no play
    # client: nobody ever logs in.
    echo real > "$dir/live/server_mode"
    $ctl live-detach > "$dir/restart_detach.log" 2>&1
    check "Restart world: Detach stops the session" $(ok $?) "$(tail -1 "$dir/restart_detach.log")"
    t0=$(date +%s)
    $ctl live-attach launch > "$dir/restart_launch.log" 2>&1
    rc=$?
    say "Restart world's launch answered in $(( $(date +%s) - t0 ))s"
    check "Restart world: the real server answers the control link before any login" \
        $(ok $([ $rc = 0 ] && grep -q "^live: state 2 (launched) .* players 0 " "$dir/restart_launch.log"; echo $?)) \
        "$(grep '^live: state' "$dir/restart_launch.log" | tail -1)"
    check "it booted from the RUN's generation ($gen_restart) on the world's server revconfig" \
        $(ok $(has "$dir/live/logs/server.log" "booting from the server cache $store/gen/$gen_restart/server" \
            && has "$dir/live/logs/server.log" "wire osrs243 from $dir/content/pack/$world/server_revconfig_$world.ini"; echo $?)) ""
    check "and nobody logged in" $(ok $(! grep -q " logged in (pid" "$dir/live/logs/server.log"; echo $?)) ""
    sleep 2
    owed=$(pending)
    check "the pending set is clear" $(ok $(echo "$owed" | grep -q "^0 square(s) 0 spawn file(s) 0 archive(s)"; echo $?)) "pending $owed"
    # The game port's JS5 store: the client cache of the generation the world
    # runs, switched at the reload's tick (no js5_server in a world's session).
    master_before=$(python3 "$here/js5_master.py" 127.0.0.1 "$game_port" 243 2> "$dir/js5_before.err")
    check "the game port serves JS5 (the restarted real server's own store)" $(ok $([ -n "$master_before" ]; echo $?)) \
        "$(cat "$dir/js5_before.err")"
    # A RUN against the restarted server, still before any login: a reload
    # of the next generation (the spawn back out) must be answered, not wait on a world
    # nobody has built.
    $ctl spawn-remove npc thistle_elder 3211 3235 0 > /dev/null 2>&1
    # And a loc: the client cache changes too.
    $ctl loc-add 50 50 65476 10 0 0 12 35 > "$dir/edit_loc2.log" 2>&1
    gen_before=$(built); gen_next=$(next_gen)
    run nobody
    check "a RUN reloads the restarted server with nobody logged in" $(ok $run_rc) "$run_done"
    switched nobody "$gen_next" "$gen_before"
    master_after=$(python3 "$here/js5_master.py" 127.0.0.1 "$game_port" 243 2> "$dir/js5_after.err")
    materialize "$gen_next" "$dir/gen_js5"
    "$repo/src/$obj/js5_server" --cache "$dir/gen_js5/client" --revision 243 --port "$js5_port" \
        > "$dir/js5_probe.log" 2>&1 &
    probe_pid=$!
    n=0; master_js5=""
    while [ -z "$master_js5" ] && [ $n -lt 30 ]; do
        sleep 1; n=$((n + 1))
        master_js5=$(python3 "$here/js5_master.py" 127.0.0.1 "$js5_port" 243 2>/dev/null)
    done
    kill $probe_pid 2>/dev/null; wait $probe_pid 2>/dev/null
    rm -rf "$dir/gen_js5"
    check "after the reload the game port's JS5 serves generation $gen_next's client cache (a js5_server's master on that folder)" \
        $(ok $([ -n "$master_after" ] && [ "$master_after" = "$master_js5" ] && [ "$master_after" != "$master_before" ]; echo $?)) \
        "master $(echo "$master_before" | cut -c1-24)... -> $(echo "$master_after" | cut -c1-24)..., js5_server $(echo "$master_js5" | cut -c1-24)..."
    kill -0 "$(pgrep -f "torirsserver $game_port --rev" | head -1)" 2>/dev/null
    check "and the server is still up" $(ok $?) ""
fi

# ---- again: the editor server restarted on the same live dir ----
if part again; then
    gen_last=$(built); gen_next=$(next_gen)
    $ctl live-detach > /dev/null 2>&1
    kill $maped_pid 2>/dev/null; wait $maped_pid 2>/dev/null
    served=$(grep -c "serving $dir/content" "$dir/maped.log")
    start_maped
    n=0
    until [ "$(grep -c "serving $dir/content" "$dir/maped.log")" -gt "$served" ]; do
        n=$((n + 1)); [ $n -gt 60 ] && break; sleep 1
    done
    check "the editor server came up again on the same live dir" $(ok $([ $n -le 60 ]; echo $?)) ""
    $ctl spawn-add npc thistle_elder 3212 3236 0 > /dev/null 2>&1
    run again
    check "its first RUN builds the next generation ($gen_next) and launches the session on it" \
        $(ok $(echo "$run_done" | grep -q "launched it on the new pair, generation $gen_next"; echo $?)) "$run_done"
    check "the store goes on: current $gen_next, after $gen_last" \
        $(ok $([ "$(built)" = "$gen_next" ] && [ -d "$(gen_dir "$gen_next")/server" ]; echo $?)) \
        "current $(built), folders $(generations)"
    n=0
    until $ctl live-status 2>/dev/null | grep -q "^live: state 2 (launched) .*running generation $gen_next"; do
        n=$((n + 1)); [ $n -gt 120 ] && break; sleep 1
    done
    check "the session runs generation $gen_next" $(ok $([ $n -le 120 ]; echo $?)) \
        "$($ctl live-status 2>/dev/null | grep '^live: state' | tail -1)"
    $ctl spawn-remove npc thistle_elder 3212 3236 0 > /dev/null 2>&1
fi

# ---- always: detach, the writes, the content checkout ----
$ctl live-detach > "$dir/detach.log" 2>&1
check "LIVE_DETACH stops the launched session" $(ok $?) "$(tail -1 "$dir/detach.log")"
sleep 1
pgrep -f "js5_server --cache $dir/live" > /dev/null
check "no js5_server runs for the session" $(ok $([ $? != 0 ]; echo $?)) ""
pgrep -f "$here/server.sh\|torirsserver $game_port \|--control-port $game_port" > /dev/null
check "the game server stopped with the session" $(ok $([ $? != 0 ]; echo $?)) ""

# Every path the run changed in the mirror: a real file outside pack/ (saved
# over its link, or new), a pack/ file that differs from the tree's, a link
# that is gone. Each must be the world's or a generated output.
(
    cd "$dir/content" || exit 1
    find . -type f ! -path './pack/*' | sed 's#^\./##'
    find ./pack -type f | sed 's#^\./##' | while read -r f; do
        cmp -s "$f" "$content_src/$f" || echo "$f"
    done
    find . -type l | sort | comm -23 "$dir/links_before.txt" - | sed 's#^\./##; s#$# (removed)#'
) | sort > "$dir/changed.txt"
worlds_of < "$dir/changed.txt" > "$dir/changed_worlds.txt"
bad=$(awk -v w="$world" '
    $1 == w { next }
    { p = substr($0, length($1) + 2) }
    p ~ ("^(configs|maps|pack|worldmap/geography|build/scripts)/" w "/") || p == ".editor-session.lock" { next }
    { print p }' "$dir/changed_worlds.txt")
say "changed in the mirror: $(wc -l < "$dir/changed.txt") path(s)"
check "every changed path is the world's own or its generated output" $(ok $([ -z "$bad" ]; echo $?)) \
    "$(echo "$bad" | head -5 | tr '\n' ' ')"
check "nothing written in osrs243's folders or configs/osrs243/" \
    $(ok $(! grep -q -e "^osrs243 " -e "^- configs/osrs243/" "$dir/changed_worlds.txt"; echo $?)) ""
check "nothing written under scripts/ outside a world's folder" \
    $(ok $(! grep -q "^- scripts/" "$dir/changed_worlds.txt"; echo $?)) ""
check "the content checkout is untouched" \
    $(ok $([ "$(git -C "$content_src" status --porcelain 2>/dev/null | cksum)" = "$content_status_before" ]; echo $?)) ""

finish
