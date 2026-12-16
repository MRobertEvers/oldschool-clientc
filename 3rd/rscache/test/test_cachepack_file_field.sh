#!/bin/sh
#
# A pack line's file("<path>"): where an id's files are under its kind's
# folder, when they are not at its name (tools/cachepack/README.md).
#
#   pack reads it
#       cache.osrs1 is unpacked; sprite 970's folder and clientscript 5's
#       source are moved under moved/ and their lines say so with file().
#       `cachepack exact` must still give the cache back byte for byte, so
#       the packer took both from the file() path. Without the field the
#       pack looks at the name and finds nothing, which the last check
#       shows: exact fails with the sprite missing from index 8.
#
#   unpack keeps it
#       Unpacking again into the same tree writes both to the file() path,
#       keeps the field on the line, and writes nothing at the name.
#
# Usage: sh test/test_cachepack_file_field.sh CACHE_ROOT
#        CACHEPACK=/path/to/cachepack overrides the in-tree binary.
set -u
ROOT=${1:?usage: test_cachepack_file_field.sh CACHE_ROOT}
CACHE=$ROOT/cache.osrs1
CP=${CACHEPACK:-tools/cachepack/cachepack}
TMP=${TMPDIR:-/tmp}/cachepack_file_field.$$
T=$TMP/tree
# The export's own pack revconfig: the unpack writes it, naming its statements,
# and the lists beside it.
REVCONFIG=$T/pack/osrs1/pack_revconfig_osrs1.ini
fail=0

if [ ! -d "$CACHE" ]; then
    echo "cachepack-file-field: SKIP — no $CACHE"
    exit 0
fi
if [ -z "${CACHEPACK:-}" ] && ! make -s -C tools cachepack >/dev/null; then
    echo "cachepack-file-field: FAILED — cachepack did not build"
    exit 1
fi
rm -rf "$TMP"
mkdir -p "$TMP"

check() {
    if eval "$2"; then
        echo "  ok: $1"
    else
        echo "  FAIL: $1"
        fail=1
    fi
}

if ! "$CP" unpack --cache "$CACHE" --rev osrs1 --src "$T" --assets > "$TMP/unpack.log" 2>&1; then
    tail -20 "$TMP/unpack.log"
    echo "cachepack-file-field: FAILED — unpack"
    rm -rf "$TMP"
    exit 1
fi
script=$(ls "$T/clientscripts" | grep '^script_5\.' | head -1)
check "the unpack wrote sprite 970 and script 5 at their names" \
    '[ -d "$T/sprites/sprite_970" ] && [ -n "$script" ]'

mkdir -p "$T/sprites/moved" "$T/clientscripts/moved"
mv "$T/sprites/sprite_970" "$T/sprites/moved/sprite_970"
mv "$T/clientscripts/$script" "$T/clientscripts/moved/$script"
sed -i.bak 's#^970=sprite_970$#970=sprite_970 file("moved/sprite_970")#' "$T/pack/osrs1/8_sprites.pack"
sed -i.bak 's#^5=script_5$#5=script_5 file("moved/script_5")#' "$T/pack/osrs1/12_clientscripts.pack"
rm -f "$T/pack/osrs1/8_sprites.pack.bak" "$T/pack/osrs1/12_clientscripts.pack.bak"
check "the lines carry file()" \
    'grep -qx "970=sprite_970 file(\"moved/sprite_970\")" "$T/pack/osrs1/8_sprites.pack" &&
     grep -qx "5=script_5 file(\"moved/script_5\")" "$T/pack/osrs1/12_clientscripts.pack"'

"$CP" exact --cache "$CACHE" --revconfig "$REVCONFIG" --tmp "$TMP/gate" > "$TMP/exact.log" 2>&1
check "pack read both from file(): exact PASS" 'grep -q "cachepack exact: PASS" "$TMP/exact.log"'
rm -rf "$TMP/gate"

# Unpack again into the same tree: the line, and so the place, is kept.
"$CP" unpack --cache "$CACHE" --rev osrs1 --src "$T" --assets > "$TMP/unpack2.log" 2>&1
rc=$?
check "re-unpack ran" '[ $rc -eq 0 ]'
check "re-unpack keeps file() on both lines" \
    'grep -qx "970=sprite_970 file(\"moved/sprite_970\")" "$T/pack/osrs1/8_sprites.pack" &&
     grep -qx "5=script_5 file(\"moved/script_5\")" "$T/pack/osrs1/12_clientscripts.pack"'
check "re-unpack wrote them at the file() path" \
    '[ -f "$T/sprites/moved/sprite_970/pack.meta" ] && [ -f "$T/clientscripts/moved/$script" ]'
check "and nothing at the name" \
    '[ ! -e "$T/sprites/sprite_970" ] && [ ! -e "$T/clientscripts/$script" ]'

# Without file() the moved sprite is looked for at its name, not found, and
# the gate says which index lost a group.
sed -i.bak 's#^970=sprite_970 file("moved/sprite_970")$#970=sprite_970#' "$T/pack/osrs1/8_sprites.pack"
rm -f "$T/pack/osrs1/8_sprites.pack.bak"
"$CP" exact --cache "$CACHE" --revconfig "$REVCONFIG" --tmp "$TMP/gate" > "$TMP/exact2.log" 2>&1
rc=$?
check "a line without file() reads at the name: exact fails" '[ $rc -ne 0 ]'
check "with sprite 970 the one group missing from index 8" \
    'grep -Eq "^8 +1041 +1040 +0 +1 +0 " "$TMP/exact2.log"'

if [ $fail -ne 0 ]; then
    echo "cachepack-file-field: FAILED (kept $TMP)"
    exit 1
fi
rm -rf "$TMP"
echo "cachepack-file-field: OK"
exit 0
