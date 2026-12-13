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
# record's field; and one with nothing changed.
# make -C src test-torirspack-incremental runs it.
set -u
TP=$1; SSC=$2; TREE=$3; WORLD=$4; S=$5
REV=osrs243
mkdir -p "$S"
fail=0
step=0
prev=""

compile() {
	"$SSC" --sources "$TREE/pack/$WORLD/scripts.sources" --out "$TREE/server/scripts/build_$WORLD" \
		--pack "$TREE/pack/$REV" --pack "$TREE/configs/$REV" --pack "$TREE/configs/$WORLD" \
		--content-root "$TREE" > "$S/ssc.log" 2>&1 || { echo "FAIL: sscompile (see $S/ssc.log)"; exit 1; }
}

# build <dir> [previous dir]: the pair into <dir>, timed.
build() {
	local out=$1 p=${2:-} args=()
	rm -rf "$out"; mkdir -p "$out"
	[ -n "$p" ] && args=(--previous-client "$p/client" --previous-server "$p/server" --previous-state "$p/pack.state")
	local t0=$(date +%s%N)
	"$TP" build "$TREE/pack/$WORLD/pack_revconfig_$WORLD.ini" --exact --client-out "$out/client" \
		--server-out "$out/server" --state "$out/pack.state" "${args[@]}" > "$out.log" 2>&1 \
		|| { echo "FAIL: torirspack build into $out:" >&2; tail -5 "$out.log" >&2; exit 1; }
	local t1=$(date +%s%N)
	echo "$(( (t1 - t0) / 1000000 ))"
}

same() {
	local a=$1 b=$2 what=$3
	if diff -r -q "$a/client" "$b/client" > "$S/diff.txt" && diff -r -q "$a/server" "$b/server" >> "$S/diff.txt" &&
		cmp -s "$a/pack.state" "$b/pack.state"; then
		echo "ok   $what: the pair a build that follows writes is the pair a build from nothing writes"
	else
		echo "FAIL $what: the pairs differ:"; head -5 "$S/diff.txt"; fail=1
	fi
}

# case <name> <file under the tree> <sed expression> -- edit, build both ways, compare, put back.
case_() {
	local name=$1 file=$2 expr=$3
	step=$((step + 1))
	if [ -n "$file" ]; then
		cp -p "$TREE/$file" "$S/saved"
		sed -i "$expr" "$TREE/$file"
		cmp -s "$TREE/$file" "$S/saved" && { echo "FAIL $name: the edit changed nothing in $file"; fail=1; }
	fi
	compile
	local tinc=$(build "$S/inc$step" "$prev")
	local tcold=$(build "$S/cold$step")
	echo "     $name: following build ${tinc} ms ($(grep -h 'asset group(s) taken' "$S/inc$step.log" | sed 's/^torirspack: //')), from nothing ${tcold} ms"
	same "$S/cold$step" "$S/inc$step" "$name"
	[ -n "$prev" ] && rm -rf "$prev" "$prev.log"
	rm -rf "$S/cold$step" "$S/cold$step.log"
	prev="$S/inc$step"
	if [ -n "$file" ]; then
		cp -p "$S/saved" "$TREE/$file"
	fi
}

compile
build "$S/first" > /dev/null
prev="$S/first"
case_ "nothing changed" "" ""
case_ "an .rs2 body" "server/scripts/$WORLD/halloween2026/scripts/hw26_main.rs2" '$a // torirspack_incremental_check'
case_ "a .spawn row" "server/scripts/$WORLD/thistle/thistle.spawn" '0,/^thistle_elder .*/s//&\nthistle_elder                                 4686  3660 0/'
case_ "a map square's .jl2" "maps/$WORLD/m72_56.jl2" 's/^0 34 40: 312 10$/0 34 40: 312 10 1/'
case_ "a revision square's .jl2" "maps/$REV/m50_50.jl2" 's/^0 5 57: 301 10$/0 5 57: 301 10 1/'
case_ "a record's field" "configs/$WORLD/thistle.obj" 's/^desc=An old iron key from the hay cart\.$/desc=An old iron key from the hay wagon./'
case_ "everything put back" "" ""
rm -rf "$prev" "$prev.log"
[ $fail = 0 ] && echo "torirspack incremental: every case the same" || echo "torirspack incremental: FAILED"
exit $fail
