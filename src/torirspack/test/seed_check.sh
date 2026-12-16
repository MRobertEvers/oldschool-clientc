#!/usr/bin/env bash
# seed_check.sh -- a session's first generation and its seed
# (src/torirspack/torirspack_seed.h; make -C src test-torirspack-seed).
#
#   src/torirspack/test/seed_check.sh <torirspack> <sscompile> <tree> <scratch> <repo> <cache base>
#
# <tree> is a COPY of the content tree (one npc record's server field is
# edited and put back). The tree's labelled revision (osrs243) is built
# through `torirspack submit` as an editor session builds it:
#
#   1. no seed asked: built from nothing, and the log says so -- the reference;
#   2. a seed of the same tree (`torirspack build --seed`): the first
#      generation follows it (its log says so) and is the reference's bytes;
#      the seed is unchanged afterwards (its files' checksums, and it still
#      checks whole): a session never writes into it;
#   3. a seed built while one record stated something else (the record put
#      back since, under a new mtime): followed, and the reference's bytes;
#   4. a seed with a truncated file, another torirspack's, one missing its
#      server half, one with a file it does not state, one mid-write (no seed
#      file yet), one of another pack revconfig: each refused by
#      `torirspack seed-check`, naming why; the truncated one through a
#      whole Submit, which builds from nothing and writes the reference's
#      bytes;
#   5. a following generation whose previous pair another torirspack built:
#      not followed (only its ids carried over), the reference's bytes.
#
# inputs.stat is left out of the comparison: it holds the build's own start
# time (tools/torirspack_incremental_check.sh says the same). Every session
# here compiles into one scripts folder: the server's input manifest names
# that folder, so sessions with folders of their own differ there and only
# there.
set -u
TP=$1; SSC=$2; TREE=$3; S=$4; REPO=$5; BASE=$6
REV=osrs243
INI=$TREE/pack/$REV/pack_revconfig_$REV.ini
fail=0
started=$(date +%s)
rm -rf "$S"
mkdir -p "$S"

say() { printf 'seed-check: %s\n' "$*"; }
check() {
	if [ "$2" = 0 ]; then printf 'seed-check: %-66s ok   %s\n' "$1" "$3"
	else printf 'seed-check: %-66s FAILED   %s\n' "$1" "$3"; fail=1; fi
}
manifest() {
	(cd "$1" && find client server -type f ! -name inputs.stat ! -name .pack.lock -exec cksum {} + | LC_ALL=C sort -k3)
}
whole() {
	(cd "$1" && find . -type f -exec cksum {} + | LC_ALL=C sort -k3)
}
# submit <session> <generation> [<previous generation>] [<seed dir>]
submit() {
	"$TP" submit --content "$TREE" --world $REV --pair-out "$S/$1/pair/$2" \
		${3:+--pair-previous "$S/$1/pair/$3"} ${4:+--seed "$4"} --session "$S/$1" --scripts "$S/scripts" \
		--repo "$REPO" --cache-base "$BASE" --sscompile "$SSC" > "$S/$1.$2.log" 2>&1
}
# seed <dir> [<previous seed>]: a seed of the tree as it stands now.
seed() {
	mkdir -p "$1/scripts"
	"$SSC" --sources "$TREE/pack/$REV/script.packsources" --out "$1/scripts" --content-root "$TREE" \
		> "$1.ssc.log" 2>&1 || return 1
	"$TP" build "$INI" --exact --client-out "$1/client" --server-out "$1/server" --state "$1/pack.state" \
		--scripts-dir "$1/scripts" --seed \
		${2:+--previous-client "$2/client" --previous-server "$2/server" --previous-state "$2/pack.state"} \
		> "$1.log" 2>&1
}
same_as_ref() { manifest "$1" > "$1.manifest"; cmp -s "$S/ref.manifest" "$1.manifest"; }

# 1. The reference: no seed.
submit r 1
rc=$?
check "no seed asked: the pair is built (from nothing)" $rc "$(tail -1 "$S/r.1.log")"
grep -q "no generation before this one and no seed asked: the pair is built from nothing" "$S/r.1.log"
check "  and the log says it was built from nothing" $? ""
[ $rc = 0 ] || { say "no reference: stopping"; exit 1; }
manifest "$S/r/pair/1" > "$S/ref.manifest"

# 2. A seed of the same tree.
seed "$S/A"
check "a seed of the tree builds (torirspack build --seed)" $? "$(tail -1 "$S/A.log")"
"$TP" seed-check "$S/A" "$INI" > "$S/A.check" 2>&1
check "  seed-check: whole" $? "$(cat "$S/A.check")"
whole "$S/A" > "$S/A.before"
submit s1 1 "" "$S/A"
check "the first generation with the seed builds" $? "$(tail -1 "$S/s1.1.log")"
grep -q "the first generation follows the seed $S/A" "$S/s1.1.log"
check "  it followed the seed, and says so" $? ""
same_as_ref "$S/s1/pair/1"
check "  its pair is the from-nothing pair's bytes" $? ""
whole "$S/A" > "$S/A.after"
cmp -s "$S/A.before" "$S/A.after"
check "  the seed is unchanged (no file of it written)" $? ""
"$TP" seed-check "$S/A" "$INI" > /dev/null 2>&1
check "  and still checks whole" $? ""

# 3. A seed built while one npc record stated another server field value.
npc=$(cd "$TREE" && grep -v '^//' "pack/$REV/npc.packsources" | while read -r f; do
	[ -n "$f" ] && grep -q '^hitpoints=[0-9]' "$f" 2>/dev/null && { echo "$f"; break; }; done)
if [ -z "$npc" ]; then
	check "an npc file with a hitpoints line" 1 "none found in pack/$REV/npc.packsources"
else
	cp -p "$TREE/$npc" "$S/npc.keep"
	sed -i '0,/^hitpoints=\([0-9]*\)/s//hitpoints=\1999/' "$TREE/$npc"
	seed "$S/B" "$S/A"
	check "a seed of the tree with one record changed ($npc) builds" $? "$(tail -1 "$S/B.log")"
	cp "$S/npc.keep" "$TREE/$npc" && touch "$TREE/$npc"
	submit s2 1 "" "$S/B"
	check "the first generation with that seed builds (the record put back)" $? "$(tail -1 "$S/s2.1.log")"
	grep -q "the first generation follows the seed" "$S/s2.1.log"
	check "  it followed the seed" $? ""
	same_as_ref "$S/s2/pair/1"
	check "  its pair is the from-nothing pair's bytes" $? ""
fi

# 4. Seeds that are not whole: refused, each saying why.
cp -a "$S/A" "$S/C"
refused() { # refused <name> <what the refusal must say>
	"$TP" seed-check "$S/C" "${3:-$INI}" > "$S/C.check" 2>&1
	if [ $? != 0 ] && grep -q "$2" "$S/C.check"; then check "a seed $1 is refused" 0 "$(cat "$S/C.check")"
	else check "a seed $1 is refused" 1 "$(cat "$S/C.check")"; fi
}
dat=$(cd "$S/C" && ls client/main_file_cache.dat2)
cp -p "$S/C/$dat" "$S/dat.keep"
truncate -s -1 "$S/C/$dat"
refused "with a truncated file" "is not the bytes the seed states"
submit s3 1 "" "$S/C"
check "the first generation with the truncated seed builds" $? "$(tail -1 "$S/s3.1.log")"
grep -q "no seed followed (.*is not the bytes the seed states): the pair is built from nothing" "$S/s3.1.log"
check "  it did not follow it, and says why" $? ""
same_as_ref "$S/s3/pair/1"
check "  its pair is the from-nothing pair's bytes" $? ""
cp -p "$S/dat.keep" "$S/C/$dat"
cp -p "$S/C/pack.state.seed" "$S/seed.keep"
sed -i 's/^torirspack-builder 1 .*/torirspack-builder 1 0123456789abcdef/' "$S/C/pack.state.seed"
refused "another torirspack built" "built by another torirspack"
cp -p "$S/seed.keep" "$S/C/pack.state.seed"
mv "$S/C/server" "$S/C/server.away"
refused "missing its server half" "has no client/ or server/"
mv "$S/C/server.away" "$S/C/server"
echo stray > "$S/C/client/stray"
refused "with a file it does not state" "not the ones the seed states"
rm "$S/C/client/stray"
rm "$S/C/pack.state.seed"
refused "mid-write (its seed file not written yet)" "has no pack.state.seed"
cp -p "$S/seed.keep" "$S/C/pack.state.seed"
other=$(ls "$TREE"/pack/*/pack_revconfig_*.ini | grep -v "/$REV/" | head -1)
refused "of another pack revconfig" "is a build of" "$other"
"$TP" seed-check "$S/C" "$INI" > /dev/null 2>&1
check "  the copy put back checks whole again" $? ""

# 5. A previous generation another torirspack built: not followed.
sed -i 's/^torirspack-builder 1 .*/torirspack-builder 1 0123456789abcdef/' "$S/s1/pair/1/pack.state.builder"
submit s1 2 1
check "a generation after one another torirspack built builds" $? "$(tail -1 "$S/s1.2.log")"
grep -q "the previous build is not followed: it was built by another torirspack" "$S/s1.2.log"
check "  it did not follow it, and says so" $? ""
same_as_ref "$S/s1/pair/2"
check "  its pair is the from-nothing pair's bytes" $? ""

say "$([ $fail = 0 ] && echo passed || echo FAILED) ($(( $(date +%s) - started ))s)"
[ $fail = 0 ] && rm -rf "$S"
exit $fail
