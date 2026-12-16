#!/usr/bin/env bash
# torirspack_incremental_check.sh -- a build that follows another
# (`torirspack build --previous-client/--previous-server/--previous-state`)
# writes the same pair as a build from nothing, edit by edit.
#
#   tools/torirspack_incremental_check.sh <torirspack> <sscompile> <tree> <world> <scratch>
#
# <tree> is a COPY of the content tree: each case edits one file in it and
# puts it back. Per case: the world's scripts are compiled (as RUN does), the
# pair is built against the previous case's pair, then from nothing, and the
# two must be the same bytes: client/, server/ and pack.state. The cases are
# the editor's four everyday edits: an .rs2 body, a `.spawn` row, a map
# square's .jl2 line (a square of the world's own, always rebuilt, and one of
# the revision's, which a following build otherwise takes whole), a
# record's field; and one with nothing changed. Then the racy cases (git's
# racy-clean problem): each kind edited under an mtime ahead of the clock (so
# the build that reads it cannot trust it by size and mtime), built, then
# edited again to other bytes of the SAME length under the very SAME mtime --
# the editor's "7 to 9, Submit, 9 to 7, Submit" within one second -- which a
# build that trusted size and mtime would miss; and a --verify-content build.
# inputs.stat is left out of the comparison: it is a hint holding the build's
# own start time (`built`), not content.
#
# The builds from nothing are what take the time (two minutes each), so they
# run at the end, side by side (JOBS at once; default a quarter of the
# cores, 1 on Windows, where they run at once per case as before: a snapshot
# there, 236,000 hard links, took minutes per case): each case keeps a
# snapshot of the tree as it stood, hard links of every file but the compiled
# scripts (copied: sscompile rewrites them in place). Every edit and put-back
# replaces a file (sed -i, cp --remove-destination, `append`; the pack folder
# is unlinked before it is regenerated), never writing into a linked one. A
# second run on the same content takes the kept references (REF_CACHE below)
# and builds nothing from nothing, on every platform. CASES: quick (one case
# per edit kind and the record cases: the full tier), records (the record
# cases), racy (the racy cases), all (the default: the slow tier).
# make -C src test-torirspack-incremental runs it (CASES=quick:
# test-torirspack-incremental-quick).
set -u
TP=$1; SSC=$2; TREE=$3; WORLD=$4; S=$5
REV=osrs243
mkdir -p "$S"
fail=0
step=0
prev=""
started=$(date +%s)
case "$(uname -s)" in
MINGW* | MSYS* | CYGWIN*) JOBS=${JOBS:-1} ;;
*) JOBS=${JOBS:-$(( $(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4) / 4 ))} ;;
esac
[ "$JOBS" -ge 1 ] 2>/dev/null || JOBS=1
names=()

# The builds from nothing depend on the content and the case list, not on the
# packer under test (whose job is to write the same bytes): with REF_CACHE (a
# folder) and REF_KEY (what names the content: the makefile passes its
# commit, and none when the checkout has changes), each case's reference --
# a list of its pair's files and their checksums -- and the first pair are
# kept there and taken by the next run of the same cases on the same content.
# A packer change that moves the bytes a build from nothing writes FAILS
# against them: bump REF_EPOCH when that is the intent. 2 (2026-12-14): the
# kept first pair is rebuilt in the current formats (<state>.reads version 3,
# <state>.records), so the cases follow it as they follow a fresh one.
REF_EPOCH=2
refdir=""
if [ -n "${REF_CACHE:-}" ] && [ -n "${REF_KEY:-}" ]; then
	refdir="$REF_CACHE/$(printf '%s %s %s %s\n' "$REF_KEY" "${CASES:-all}" "$REF_EPOCH" "$(cksum < "$0")" | cksum | cut -d' ' -f1)"
	mkdir -p "$refdir"
fi
# manifest <pair dir>: its files (inputs.stat aside: a hint holding the
# build's own start time) and their checksums, in path order.
manifest() {
	(cd "$1" && find client server pack.state -type f ! -name inputs.stat -exec cksum {} + | LC_ALL=C sort -k3)
}

compile() {
	mkdir -p "$TREE/server/scripts/build_$WORLD"
	"$SSC" --sources "$TREE/pack/$WORLD/script.packsources" --out "$TREE/server/scripts/build_$WORLD" \
		--pack "$TREE/pack/$REV" --pack "$TREE/configs/$REV" --pack "$TREE/configs/$WORLD" \
		--content-root "$TREE" > "$S/ssc.log" 2>&1 || { echo "FAIL: sscompile (see $S/ssc.log)"; exit 1; }
}

# regen: the world's pack folder regenerated from the tree, as a Submit does
# before its build (tools/pack_revconfig_init.py): a record's new name, or a
# world's first copy of a revision record, moves its tables and pack lines.
# REGEN_REPO is the repository (the makefile passes it); without it the record
# cases that need it are skipped.
regen() {
	local args
	# The snapshots (pair) hard-link the tree, and the generator writes the
	# pack folder in place: the folder gets files of its own first.
	cp -a "$TREE/pack/$WORLD" "$TREE/pack/$WORLD.unlinked"
	rm -rf "${TREE:?}/pack/${WORLD:?}"
	mv "$TREE/pack/$WORLD.unlinked" "$TREE/pack/$WORLD"
	args="$(cd "$REGEN_REPO" && python3 tools/revconfig_new.py --content "$TREE" make-args "$WORLD" pack)" ||
		{ echo "FAIL: revconfig_new.py make-args"; exit 1; }
	(cd "$REGEN_REPO" && python3 tools/pack_revconfig_init.py --content "$TREE" --name "$WORLD" --pure \
		--base "${REGEN_BASE:-$REGEN_REPO/cache.$REV}" \
		--client-revconfig "$REGEN_REPO/revconfig/$WORLD/client_revconfig_$WORLD.ini" \
		--scripts "$TREE/server/scripts/build_$WORLD" $args --force) > "$S/regen.log" 2>&1 ||
		{ echo "FAIL: pack_revconfig_init.py (see $S/regen.log)"; exit 1; }
}

# pin <names file> <name>: a new record's line, as Copy to new writes it: the
# id after the highest the world's table pins (a world's client records are
# pinned: pack_revconfig_init.py refuses a bare name there).
pin() { append "$1" "$(( $(sed -n 's/^\([0-9][0-9]*\)=.*/\1/p' "$1" | sort -n | tail -1) + 1 ))=$2"; }

# append <file> <text>: the file replaced by itself and the text, never written
# into (a snapshot may hold a link to it).
append() { { cat "$1"; printf '%s\n' "$2"; } > "$1.appended" && mv "$1.appended" "$1"; }

# list_add / list_del <file under the tree>: the world's list of that kind of
# file (pack/<world>/<type>.packsources; script for .rs2 and .constant) gains
# the file's line in sorted place, or loses it, as the editor's save writes it
# (editor_host_local.c Editor_HostListFor): every file a case makes by hand is
# named, or the build has no record of it. The list is replaced, never
# written into (a snapshot may hold a link to it).
list_of() { case "$1" in *.rs2|*.constant) echo script;; *) echo "${1##*.}";; esac; }
list_add() {
	local list="$TREE/pack/$WORLD/$(list_of "$1").packsources"
	grep -qxF "$1" "$list" && return
	LC_ALL=C awk -v p="$1" '!done && $0 != "" && $0 !~ /^(\/\/|;|#)/ && $0 > p { print p; done = 1 } { print }
		END { if( !done ) print p }' "$list" > "$list.new" && mv "$list.new" "$list"
}
list_del() {
	local list="$TREE/pack/$WORLD/$(list_of "$1").packsources"
	grep -vxF "$1" "$list" > "$list.new"; mv "$list.new" "$list"
}

# block <file> <record>: the record's block (its [name] line to the next).
block() { awk -v want="[$2]" '$0 == want { on = 1; print; next } /^\[/ { on = 0 } on' "$1"; }

# records: the editor's record edits, one config type each, then Copy to new
# of an npc and of a loc (a new name in a world table), the copy renamed and
# deleted, and a floor recoloured in a file of the world's own that holds the
# revision's record (its list names it instead of the revision's file). Each is
# built following the previous case and from nothing, and compared.
records() {
	local npc=configs/$WORLD/thistle.npc loc=configs/$WORLD/thistle.loc
	case_ "an npc record's field" "$npc" 's/^name=Elder Bramwen$/name=Elder Bramwyn/'
	case_ "a loc record's field" "$loc" 's/^name=Cellar door$/name=Cellar hatch/'
	# The world's own colosseum.enum (a revision's records, the world's file:
	# wherever its list says it is).
	local colosseum
	colosseum=$(grep -m1 '/colosseum\.enum$' "$TREE/pack/$WORLD/enum.packsources")
	case "$colosseum" in
	server/scripts/$REV/*) echo "FAIL: pack/$WORLD names the revision's colosseum.enum, not a world's" >&2; exit 1 ;;
	"") echo "FAIL: pack/$WORLD names no colosseum.enum" >&2; exit 1 ;;
	esac
	case_ "an enum's value (a world's own file of revision records)" \
		"$colosseum" 's/^val=0,5 fps$/val=0,6 fps/'
	case_ "a shop's stock (an inv record)" \
		"server/scripts/$REV/minigames/minigame_motherlode/configs/motherlode_shop.inv" \
		's/^stock1=motherlode_reward_hat,100,1$/stock1=motherlode_reward_hat,99,1/'
	if [ -z "${REGEN_REPO:-}" ]; then
		echo "skip the record cases that regenerate the pack folder: no REGEN_REPO"
		return
	fi
	# Copy to new of an npc as the editor saves it (torirsmapedctl cfg-copy):
	# the client section a new file of the world's records, the server section
	# a new file under edited/, the name pinned; the copy renamed; deleted.
	local snpc=server/scripts/$WORLD/thistle/thistle_elder/configs/thistle_elder.npc
	local sloc=server/scripts/$WORLD/thistle/thistle_cellar_door/configs/thistle_cellar_door.loc
	local cnew=configs/$WORLD/thistle_elder_p5.npc
	local snew=server/scripts/$WORLD/edited/thistle_elder_p5/configs/thistle_elder_p5.npc
	local f
	cp -p "$TREE/configs/$WORLD/npc.names" "$S/saved_npc.names"
	block "$TREE/$npc" thistle_elder | sed 's/^\[thistle_elder\]$/[thistle_elder_p5]/' > "$TREE/$cnew"
	pin "$TREE/configs/$WORLD/npc.names" thistle_elder_p5
	list_add "$cnew"
	# Its server section a file of its own while the record is split; a whole
	# record (tools/organize_worlds.py) is copied whole into the one file.
	if [ -f "$TREE/$snpc" ] && grep -q '^\[thistle_elder\]' "$TREE/$snpc"; then
		mkdir -p "$(dirname "$TREE/$snew")"
		block "$TREE/$snpc" thistle_elder | sed 's/^\[thistle_elder\]$/[thistle_elder_p5]/' > "$TREE/$snew"
		list_add "$snew"
	else
		snew=""
	fi
	regen; pair "Copy to new of an npc (a new name, new files)"
	sed -i 's/^\[thistle_elder_p5\]$/[thistle_elder_p6]/' "$TREE/$cnew" ${snew:+"$TREE/$snew"}
	sed -i 's/=thistle_elder_p5$/=thistle_elder_p6/' "$TREE/configs/$WORLD/npc.names"
	regen; pair "a record renamed"
	rm -rf "$TREE/$cnew" "$TREE/server/scripts/$WORLD/edited/thistle_elder_p5"
	list_del "$cnew"; [ -z "$snew" ] || list_del "$snew"
	rmdir "$TREE/server/scripts/$WORLD/edited" 2>/dev/null
	cp -p --remove-destination "$S/saved_npc.names" "$TREE/configs/$WORLD/npc.names"
	regen; pair "a record deleted"
	# Copy to new of a loc, deleted by the next case's put-back: the block in
	# every file that states it (one whole block once the world's records are
	# organized, tools/organize_worlds.py; a client and a server section before).
	local holds=()
	for f in "$loc" "$sloc"; do
		[ -f "$TREE/$f" ] && grep -q '^\[thistle_cellar_door\]' "$TREE/$f" && holds+=("$f")
	done
	for f in "${holds[@]}" "configs/$WORLD/loc.names"; do cp -p "$TREE/$f" "$S/saved_$(basename "$f")"; done
	for f in "${holds[@]}"; do
		append "$TREE/$f" "$(echo; block "$TREE/$f" thistle_cellar_door | sed 's/^\[thistle_cellar_door\]$/[thistle_cellar_door_p5]/')"
	done
	pin "$TREE/configs/$WORLD/loc.names" thistle_cellar_door_p5
	regen; pair "Copy to new of a loc (a new name)"
	for f in "${holds[@]}" "configs/$WORLD/loc.names"; do
		cp -p --remove-destination "$S/saved_$(basename "$f")" "$TREE/$f"
	done
	# A floor recoloured: a file of the world's own holding the revision file's
	# records whole, underlay_63's colour changed, named by the world's list
	# instead of the revision's file (a record is stated once; the file's
	# folder decides nothing).
	local official="" copy
	for f in $(grep -x "server/scripts/$REV/.*\.underlay" "$TREE/pack/$WORLD/underlay.packsources"); do
		grep -q '^\[underlay_63\]' "$TREE/$f" && official=$f && break
	done
	[ -n "$official" ] || { echo "FAIL: no listed revision file holds underlay_63" >&2; exit 1; }
	copy=server/scripts/$WORLD/${official#server/scripts/$REV/}
	[ ! -e "$TREE/$copy" ] || { echo "FAIL: $copy is already a file of the tree" >&2; exit 1; }
	mkdir -p "$(dirname "$TREE/$copy")"
	awk '/^\[/ { on = $0 == "[underlay_63]" } on && /^colour=/ { print "colour=0x4060E0"; next } { print }' \
		"$TREE/$official" > "$TREE/$copy"
	list_del "$official"; list_add "$copy"
	regen; pair "a floor recoloured (the world's own file of the revision's records)"
	rm -f "$TREE/$copy"; rmdir -p "$(dirname "$TREE/$copy")" 2>/dev/null
	list_del "$copy"; list_add "$official"
	regen
}

# build <dir> [previous dir] [tree]: the pair into <dir>, timed.
build() {
	local out=$1 p=${2:-} tree=${3:-$TREE} args=()
	rm -rf "$out"; mkdir -p "$out"
	[ -n "$p" ] && args=(--previous-client "$p/client" --previous-server "$p/server" --previous-state "$p/pack.state")
	[ -n "$p" ] && [ -n "${VERIFY:-}" ] && args+=(--verify-content)
	local t0=$(date +%s%N)
	"$TP" build "$tree/pack/$WORLD/pack_revconfig_$WORLD.ini" --exact --client-out "$out/client" \
		--server-out "$out/server" --state "$out/pack.state" "${args[@]}" > "$out.log" 2>&1 \
		|| { echo "FAIL: torirspack build into $out:" >&2; tail -5 "$out.log" >&2; exit 1; }
	local t1=$(date +%s%N)
	echo "$(( (t1 - t0) / 1000000 ))"
}

same() {
	local a=$1 b=$2 what=$3
	if diff -r -q "$a/client" "$b/client" > "$S/diff.txt" &&
		diff -r -q -x inputs.stat "$a/server" "$b/server" >> "$S/diff.txt" &&
		cmp -s "$a/pack.state" "$b/pack.state"; then
		echo "ok   $what: the pair a build that follows writes is the pair a build from nothing writes"
	else
		echo "FAIL $what: the pairs differ:"; head -5 "$S/diff.txt"; fail=1
	fi
}

# pair <name>: compile, build following the previous pair; the build from
# nothing now (JOBS=1) or at the end from a snapshot of the tree (cold_all).
pair() {
	local name=$1
	step=$((step + 1))
	compile
	local tinc=$(build "$S/inc$step" "$prev")
	# build's own exit leaves only its subshell: the case stops here.
	[ -n "$tinc" ] || { echo "FAIL $name: the following build failed"; exit 1; }
	echo "     $name: following build ${tinc} ms ($(grep -h 'asset group(s) taken' "$S/inc$step.log" | sed 's/^torirspack: //'))"
	names[$step]=$name
	if [ -n "$refdir" ] && [ -f "$refdir/$step.ref" ]; then
		manifest "$S/inc$step" > "$S/inc$step.ref"
		if cmp -s "$refdir/$step.ref" "$S/inc$step.ref"; then
			echo "ok   $name: the pair a build that follows writes is the pair a build from nothing writes (kept reference)"
		else
			echo "FAIL $name: the pair differs from the kept reference ($refdir/$step.ref):"
			diff "$refdir/$step.ref" "$S/inc$step.ref" | head -5; fail=1
		fi
		names[$step]=""
		[ -n "$prev" ] && [ "$prev" != "$S/first" ] && rm -rf "$prev" "$prev.log"
	elif [ "$JOBS" -le 1 ]; then
		local tcold=$(build "$S/cold$step")
		[ -n "$tcold" ] || { echo "FAIL $name: the build from nothing failed"; exit 1; }
		echo "     $name: from nothing ${tcold} ms"
		local before=$fail
		same "$S/cold$step" "$S/inc$step" "$name"
		[ -n "$refdir" ] && [ $fail = $before ] && manifest "$S/cold$step" > "$refdir/$step.ref"
		[ -n "$prev" ] && rm -rf "$prev" "$prev.log"
		rm -rf "$S/cold$step" "$S/cold$step.log"
	else
		cp -al "$TREE" "$S/tree$step"
		rm -rf "$S/tree$step/server/scripts/build_$WORLD"
		cp -a "$TREE/server/scripts/build_$WORLD" "$S/tree$step/server/scripts/"
	fi
	prev="$S/inc$step"
}

# cold_all: every snapshot's build from nothing, JOBS at once, then compared.
cold_all() {
	[ "$JOBS" -le 1 ] && return
	local k running=0 t0=$(date +%s)
	# In batches of JOBS (no `wait -n`: macOS's bash 3.2 has none).
	for k in $(seq 1 "$step"); do
		[ -n "${names[$k]}" ] || continue
		build "$S/cold$k" "" "$S/tree$k" > "$S/cold$k.ms" &
		running=$((running + 1))
		if [ "$running" -ge "$JOBS" ]; then wait; running=0; fi
	done
	wait
	echo "     $step build(s) from nothing, $JOBS at once: $(( $(date +%s) - t0 )) s"
	for k in $(seq 1 "$step"); do
		if [ -n "${names[$k]}" ]; then
			local before=$fail
			same "$S/cold$k" "$S/inc$k" "${names[$k]}"
			[ -n "$refdir" ] && [ $fail = $before ] && manifest "$S/cold$k" > "$refdir/$k.ref"
		fi
		rm -rf "$S/cold$k" "$S/cold$k.log" "$S/tree$k" "$S/inc$k" "$S/inc$k.log"
	done
}

# racy <name> <file> <first sed expression> <second, to bytes of the same length> [compiled]
# `compiled`: the second edit must change sscompile's output too (an .rs2:
# both builds pack the one compile, so the pair alone cannot show a compile
# that missed it).
racy() {
	local name=$1 file=$2 first=$3 second=$4 compiled=${5:-} stamp=$(( $(date +%s) + 60 )) size dat
	cp -p "$TREE/$file" "$S/saved"
	sed -i "$first" "$TREE/$file"
	cmp -s "$TREE/$file" "$S/saved" && { echo "FAIL $name: the first edit changed nothing"; fail=1; }
	touch -d "@$stamp" "$TREE/$file"
	pair "$name, under an mtime ahead of the clock"
	dat=$(cksum < "$TREE/server/scripts/build_$WORLD/script.dat")
	size=$(wc -c < "$TREE/$file")
	cp -p "$TREE/$file" "$S/first"
	sed -i "$second" "$TREE/$file"
	touch -d "@$stamp" "$TREE/$file"
	cmp -s "$TREE/$file" "$S/first" && { echo "FAIL $name: the second edit changed nothing"; fail=1; }
	[ "$(wc -c < "$TREE/$file")" = "$size" ] || { echo "FAIL $name: the second edit moved the length"; fail=1; }
	pair "$name, again: other bytes, same length, same mtime"
	if [ -n "$compiled" ]; then
		if [ "$(cksum < "$TREE/server/scripts/build_$WORLD/script.dat")" = "$dat" ]; then
			echo "FAIL $name: sscompile did not recompile the edit"; fail=1
		else
			echo "ok   $name: sscompile recompiled the edit"
		fi
	fi
	cp -p --remove-destination "$S/saved" "$TREE/$file"
}

# added <name> <new file under the tree> <its text> -- a file made (a new
# script, a world's first spawns in a folder made for them), built both ways,
# compared, removed with its folders.
added() {
	local name=$1 file=$2 text=$3 top
	top=$(dirname "$file")
	while [ "$top" != . ] && [ ! -e "$TREE/$(dirname "$top")" ]; do top=$(dirname "$top"); done
	[ -e "$TREE/$top" ] && top=$file
	mkdir -p "$(dirname "$TREE/$file")"
	printf '%s\n' "$text" > "$TREE/$file"
	list_add "$file"
	pair "$name"
	rm -rf "${TREE:?}/${top:?}"
	list_del "$file"
}

# own <name> <kind dir> <revision file stem> <pack file> <group name> <ext> <edit>
# -- a world's FIRST copy of a revision file, as the editor saves it: the
# revision's files copied into <kind>/<world>/, <edit> (a sed expression) made
# to the copy's <stem>.<ext>, and the group's statement line pointed at it
# (`file("<world>/...")`); built both ways, compared, all put back.
own() {
	local name=$1 kind=$2 stem=$3 pack=$4 group=$5 ext=$6 edit=$7 f made=()
	local fresh=
	cp -p "$TREE/pack/$WORLD/$pack" "$S/saved_pack"
	[ -d "$TREE/$kind/$WORLD" ] || { mkdir -p "$TREE/$kind/$WORLD"; fresh=1; }
	for f in "$TREE/$kind/$REV/$stem".*; do
		[ -f "$f" ] || continue
		cp -p "$f" "$TREE/$kind/$WORLD/"
		made+=("$TREE/$kind/$WORLD/$(basename "$f")")
	done
	[ ${#made[@]} -gt 0 ] || { echo "FAIL $name: no $kind/$REV/$stem.*"; fail=1; return; }
	sed -i "$edit" "$TREE/$kind/$WORLD/$stem.$ext"
	sed -i "s|^\\([0-9]* = $group\\) file(\"$REV/$stem\")\$|\\1 file(\"$WORLD/$stem\")|" "$TREE/pack/$WORLD/$pack"
	cmp -s "$TREE/pack/$WORLD/$pack" "$S/saved_pack" && { echo "FAIL $name: no line of $pack named $REV/$stem"; fail=1; }
	pair "$name"
	rm -f "${made[@]}"
	[ -n "$fresh" ] && rmdir "$TREE/$kind/$WORLD"
	cp -p --remove-destination "$S/saved_pack" "$TREE/pack/$WORLD/$pack"
}

# unlisted <name> -- a file and a folder no list names, under the world's
# configs and server/scripts roots (what the editor makes before a list names
# it): the configs index (2) is reused, because the world's name tables are the
# ones its layout names and never a folder's listing; built both ways,
# compared, removed.
unlisted() {
	local name=$1
	mkdir -p "$TREE/configs/$WORLD/incremental_unlisted" "$TREE/server/scripts/$WORLD/incremental_unlisted"
	printf 'not a source\n' > "$TREE/configs/$WORLD/incremental_unlisted.txt"
	printf 'not a source\n' > "$TREE/configs/$WORLD/incremental_unlisted/notes.txt"
	printf 'not a source\n' > "$TREE/server/scripts/$WORLD/incremental_unlisted/notes.txt"
	pair "$name"
	if grep -q "index 2 not reused" "$S/inc$step.log"; then
		echo "FAIL $name: the configs index was packed anew:"; grep "index 2 not reused" "$S/inc$step.log" | head -3
		fail=1
	else
		echo "ok   $name: the configs index (2) reused"
	fi
	rm -rf "$TREE/configs/$WORLD/incremental_unlisted" "$TREE/configs/$WORLD/incremental_unlisted.txt" \
		"$TREE/server/scripts/$WORLD/incremental_unlisted"
}

# case <name> <file under the tree> <sed expression> -- edit, build both ways, compare, put back.
case_() {
	local name=$1 file=$2 expr=$3
	if [ -n "$file" ]; then
		cp -p "$TREE/$file" "$S/saved"
		sed -i "$expr" "$TREE/$file"
		cmp -s "$TREE/$file" "$S/saved" && { echo "FAIL $name: the edit changed nothing in $file"; fail=1; }
	fi
	pair "$name"
	if [ -n "$file" ]; then
		cp -p --remove-destination "$S/saved" "$TREE/$file"
	fi
}

compile
if [ -n "$refdir" ] && [ -f "$refdir/first/pack.state" ]; then
	rm -rf "$S/first"; cp -a "$refdir/first" "$S/first"
	echo "     the first pair: kept ($refdir/first)"
else
	echo "     the first pair, from nothing: $(build "$S/first") ms"
	[ -n "$refdir" ] && { rm -rf "$refdir/first"; cp -a "$S/first" "$refdir/first"; }
fi
prev="$S/first"
cases=${CASES:-all}
if [ "$cases" = quick ]; then
case_ "an .rs2 body" "server/scripts/$WORLD/halloween2026/scripts/hw26_main.rs2" '$a // torirspack_incremental_check'
case_ "a .spawn row" "server/scripts/$WORLD/thistle/thistle.spawn" '0,/^thistle_elder .*/s//&\nthistle_elder                                 4686  3660 0/'
case_ "a map square's .jl2" "maps/$WORLD/m72_56.jl2" 's/^0 34 40: 312 10$/0 34 40: 312 10 1/'
added "a spawn in a folder made for it" "server/scripts/$WORLD/incremental_check/edited/configs/m50_50.spawn" \
	"$(printf '==== NPC ====\nthistle_elder 3209 3233 0')"
own "a world's first copy of a square" maps m50_50 5_maps.pack m50_50 jl2 '$a 0 8 35: 65476 10 0'
own "world-map geography of an edited square" worldmap/geography worldmapgeo_12850 \
	18_worldmapgeography.pack worldmapgeo_12850 wmg 's/^0: s u48$/0: s u49/'
unlisted "a file and a folder no list names"
records
case_ "a record's field" "configs/$WORLD/thistle.obj" 's/^desc=An old iron key from the hay cart\.$/desc=An old iron key from the hay wagon./'
fi
if [ "$cases" = all ]; then
case_ "nothing changed" "" ""
case_ "an .rs2 body" "server/scripts/$WORLD/halloween2026/scripts/hw26_main.rs2" '$a // torirspack_incremental_check'
case_ "a .spawn row" "server/scripts/$WORLD/thistle/thistle.spawn" '0,/^thistle_elder .*/s//&\nthistle_elder                                 4686  3660 0/'
case_ "a map square's .jl2" "maps/$WORLD/m72_56.jl2" 's/^0 34 40: 312 10$/0 34 40: 312 10 1/'
case_ "a revision square's .jl2" "maps/$REV/m50_50.jl2" 's/^0 5 57: 301 10$/0 5 57: 301 10 1/'
case_ "a record's field" "configs/$WORLD/thistle.obj" 's/^desc=An old iron key from the hay cart\.$/desc=An old iron key from the hay wagon./'
records
case_ "everything put back" "" ""
unlisted "a file and a folder no list names"
added "a new script" "server/scripts/$WORLD/halloween2026/scripts/hw26_incremental_check.rs2" \
	'[proc,hw26_incremental_check]() mes("torirspack incremental check");'
added "a spawn in a folder made for it" "server/scripts/$WORLD/incremental_check/edited/configs/m50_50.spawn" \
	"$(printf '==== NPC ====\nthistle_elder 3209 3233 0')"
own "a world's first copy of a square" maps m50_50 5_maps.pack m50_50 jl2 '$a 0 8 35: 65476 10 0'
own "world-map geography of an edited square" worldmap/geography worldmapgeo_12850 \
	18_worldmapgeography.pack worldmapgeo_12850 wmg 's/^0: s u48$/0: s u49/'
fi
if [ "$cases" = records ]; then
records
case_ "everything put back" "" ""
fi
if [ "$cases" = all ] || [ "$cases" = racy ]; then
racy "a racy .rs2 string" "server/scripts/$WORLD/halloween2026/scripts/hw26_main.rs2" \
	's/world event is on\./world event is ON./' 's/world event is ON\./world event is On./' compiled
racy "a racy map square" "maps/$WORLD/m72_56.jl2" \
	's/^0 34 40: 312 10$/0 34 40: 312 10 1/' 's/^0 34 40: 312 10 1$/0 34 40: 312 10 2/'
racy "a racy .spawn row" "server/scripts/$WORLD/thistle/thistle.spawn" \
	's/^thistle_elder                                 4686  3659 0$/thistle_elder                                 4686  3658 0/' \
	's/^thistle_elder                                 4686  3658 0$/thistle_elder                                 4686  3657 0/'
racy "a racy record field" "configs/$WORLD/thistle.obj" \
	's/^desc=An old iron key from the hay cart\.$/desc=An old iron key from the hay CART./' \
	's/^desc=An old iron key from the hay CART\.$/desc=An old iron key from the hay Cart./'
VERIFY=1 case_ "--verify-content, nothing changed" "" ""
fi
cold_all
rm -rf "$prev" "$prev.log" "$S/first" "$S/first.log"
echo "     $step case(s) in $(( $(date +%s) - started )) s"
[ $fail = 0 ] && echo "torirspack incremental: every case the same" || echo "torirspack incremental: FAILED"
exit $fail
