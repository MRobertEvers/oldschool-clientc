#!/bin/sh
#
# `cachepack import` writes into a world, as every other writer does
# (docs/PACK_REVCONFIG.md, "The content layout as it is"):
#
#   - the records in scripts/<feature>/<world>/<config_stem>.<type>, and that
#     file named in the world's list, pack/<world>/<type>.packsources, in its
#     sorted place (above the `// version of` note of the line after it);
#   - each record pinned in the world's id table, pack/<world>/<type>.pack,
#     appended under the lines already there (a bare line stays bare);
#   - each asset in <kind>/<world>/ and its line, `id = name file("<world>/name")`,
#     in the world's index pack file;
#   - nothing anywhere else: no <tree>/<dest>/ folder;
#   - a second run with the ledger changes nothing;
#   - a dest that is not a world is refused;
#   - a manifest with no prefix is refused (no name is chosen for it).
#
# The source is cache.osrs1 (npc 0, hans, and its closure), into a tree that
# holds one world.
#
# Usage: sh test/test_cachepack_import.sh CACHE_ROOT
#        CACHEPACK=/path/to/cachepack overrides the in-tree binary.
set -u
ROOT=${1:?usage: test_cachepack_import.sh CACHE_ROOT}
# The import runs from inside the tree it writes: the cache path must not be
# relative to here (make test passes ../..).
case "$ROOT" in /*) ;; *) ROOT=$(cd "$ROOT" 2>/dev/null && pwd || echo "$ROOT") ;; esac
CACHE=$ROOT/cache.osrs1
CP=${CACHEPACK:-tools/cachepack/cachepack}
TMP=${TMPDIR:-/tmp}/cachepack_import.$$
T=$TMP/tree
W=$T/pack/testw
fail=0

if [ ! -d "$CACHE" ]; then
    echo "cachepack-import: SKIP — no $CACHE"
    exit 0
fi
if [ -z "${CACHEPACK:-}" ] && ! make -s -C tools cachepack >/dev/null; then
    echo "cachepack-import: FAILED — cachepack did not build"
    exit 1
fi
case "$CP" in /*) ;; *) CP=$(pwd)/$CP ;; esac
rm -rf "$TMP"
mkdir -p "$W" "$T/port"

check() {
    if eval "$2"; then
        echo "  ok: $1"
    else
        echo "  FAIL: $1"
        fail=1
    fi
}

printf '[cache]\nrev_name = testw\n\n[worlds]\nlist = testw\n' > "$T/meta.ini"
: > "$W/pack_revconfig_testw.ini"
printf '// the world'"'"'s npc ids\n0=existing_npc\n' > "$W/npc.pack"
printf '0=existing_seq\nbare_seq\n' > "$W/seq.pack"
for p in 7_models 0_animations 1_skeletons 4_soundeffects 14_musicsamples; do
    printf '// %s\n' "$p" > "$W/$p.pack"
done
printf 'scripts/a/testw/a.npc\n// version of scripts/z/osrs243/z.npc hash 1\nscripts/z/testw/z.npc\n' \
    > "$W/npc.packsources"
: > "$T/port/test.map"
cat > "$TMP/import.ini" <<EOF
[import]
from_rev=osrs1
from_cache=$CACHE
to_rev=osrs243
to_tree=tree
dest=testw
feature=imports/test
ledger=port/test.map
prefix=imptest
npc_base=100
model_base=100000
seq_base=100
animset_base=100
framemap_base=100
[export:npc]
0=hans
EOF

if ! (cd "$TMP" && "$CP" import --manifest import.ini --apply) > "$TMP/import.log" 2>&1; then
    tail -20 "$TMP/import.log"
    echo "cachepack-import: FAILED — import"
    rm -rf "$TMP"
    exit 1
fi

check "the npc record is in the feature's folder of the world" \
    'grep -q "^\[imptest_hans\]" "$T/scripts/imports/test/testw/imptest.npc"'
check "the seq records beside it" \
    'grep -q "^\[imptest_seq_808\]" "$T/scripts/imports/test/testw/imptest.seq"'
check "the npc file is in the world's list, in its sorted place above the note" \
    '[ "$(cat "$W/npc.packsources")" = "$(printf "scripts/a/testw/a.npc\nscripts/imports/test/testw/imptest.npc\n// version of scripts/z/osrs243/z.npc hash 1\nscripts/z/testw/z.npc")" ]'
check "the seq file is in the world's seq list" \
    '[ "$(cat "$W/seq.packsources")" = "scripts/imports/test/testw/imptest.seq" ]'
check "the npc is pinned under the world's own lines" \
    '[ "$(cat "$W/npc.pack")" = "$(printf "// the world'"'"'s npc ids\n0=existing_npc\n100=imptest_hans")" ]'
check "a bare seq line stays bare, the imported seqs are pinned after it" \
    '[ "$(sed -n "2p;3p" "$W/seq.pack")" = "$(printf "bare_seq\n100=imptest_seq_808")" ]'
check "a model is in models/testw/ and its line names the file there" \
    'grep -q "^100000 = imptest_model_217 file(\"testw/imptest_model_217\")$" "$W/7_models.pack" &&
     ls "$T/models/testw/" | grep -q "^imptest_model_217\."'
check "the animset and framemap lines name the world's folder" \
    'grep -q "file(\"testw/imptest_animset_207\")" "$W/0_animations.pack" &&
     grep -q "file(\"testw/imptest_framemap_0\")" "$W/1_skeletons.pack"'
check "nothing is written in a <tree>/<dest>/ folder" \
    '[ ! -e "$T/testw" ]'
check "the ledger holds the npc" \
    'grep -q "^npc	0	hans	100	imptest_hans" "$T/port/test.map"'

cp -R "$T" "$TMP/before"
(cd "$TMP" && "$CP" import --manifest import.ini --apply) > "$TMP/again.log" 2>&1
again=$?
check "a second run with the ledger succeeds" '[ $again -eq 0 ]'
check "and changes nothing" 'diff -r "$TMP/before" "$T" > /dev/null'

sed 's/^dest=testw$/dest=nowhere/' "$TMP/import.ini" > "$TMP/nowhere.ini"
(cd "$TMP" && "$CP" import --manifest nowhere.ini) > "$TMP/nowhere.log" 2>&1
nowhere=$?
check "a dest that is not a world is refused" \
    '[ $nowhere -ne 0 ] && grep -q "is not a world" "$TMP/nowhere.log"'

grep -v '^prefix=' "$TMP/import.ini" > "$TMP/noprefix.ini"
(cd "$TMP" && "$CP" import --manifest noprefix.ini) > "$TMP/noprefix.log" 2>&1
noprefix=$?
check "a manifest with no prefix is refused" \
    '[ $noprefix -ne 0 ] && grep -q "prefix" "$TMP/noprefix.log"'

rm -rf "$TMP"
if [ $fail -ne 0 ]; then
    echo "cachepack-import: FAILED"
    exit 1
fi
echo "cachepack-import: ok"
