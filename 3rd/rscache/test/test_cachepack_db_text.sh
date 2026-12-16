#!/bin/sh
#
# dbtable / dbrow text: the authored grammar, both directions.
#
# A world's `.dbtable` and `.dbrow` files (the ones pack/<world>/dbtable.packsources
# and dbrow.packsources name) and unpack's dump of them are written and read in
# LostCity's grammar (`column=` / `default=`, `table=` / `data=`), the one the
# authored tree and the game server already use. Two bars:
#
#   synthetic  a hand-written tree exercising what the cache needs and LostCity
#              never wrote -- an ABSENT hole in the column numbering, a comma in a
#              non-last string (`\,`), a last string holding bare commas, trailing
#              blanks (`\ `), a leading caret that is not a constant (`\^`), a
#              `^constant`, a `//` comment, `null`, coords and booleans. It must
#              pack, unpack to the values it stated, and pack again to the same
#              bytes. No cache needed.
#
#   cache      `cachepack verify --types dbtable,dbrow` against a real cache: every
#              record exact. Skipped, loudly, without one.
#
# Usage: sh test/test_cachepack_db_text.sh [CACHE_ROOT]
#        CACHEPACK=/path/to/cachepack overrides the in-tree binary.
set -u
ROOT=${1:-../..}
CP=${CACHEPACK:-tools/cachepack/cachepack}
TMP=${TMPDIR:-/tmp}/cachepack_db_text.$$
fail=0

if [ ! -x "$CP" ]; then
    echo "cachepack-db-text: FAILED — no cachepack at $CP (make -C tools cachepack)"
    exit 1
fi

# The fixture's files are one feature's (`t`) of the world osrs239, where the
# layout puts them (scripts/<feature>/<world>/, tools/content_layout.py home());
# the packer reads them because the world's lists name them, not because of
# where they are. `cachepack unpack <rev> <cache>` writes its dump to
# scripts/_unpack/<rev>/ (RSCache_TreeUnpackDir).
HOME_T=scripts/t/osrs239
DUMP=scripts/_unpack/osrs239

rm -rf "$TMP"
mkdir -p "$TMP/tree/$HOME_T" "$TMP/tree/pack/osrs239" "$TMP/un/pack/osrs239" "$TMP/re/$HOME_T" \
    "$TMP/re/pack/osrs239"

# A tree is packed as a world: pack/<rev>/pack_revconfig_<rev>.ini names its
# content root and profile (kept when an unpack wrote it), and the lists beside
# it (every config type's and script.packsources: cp_walk_content opens each)
# name every file it builds from. `world TREE REV FILE...` names each FILE (from
# TREE) in the list of its extension (a .constant in script.packsources); every
# other list names nothing.
world() {
    w_tree=$1
    w_rev=$2
    shift 2
    w_dir="$w_tree/pack/$w_rev"
    mkdir -p "$w_dir"
    [ -f "$w_dir/pack_revconfig_$w_rev.ini" ] ||
        printf '[sources]\ncontent = ../..\nrev = %s\n\n[statements]\n' "$w_rev" >"$w_dir/pack_revconfig_$w_rev.ini"
    { "$CP" --list | awk 'NR > 1 { print $1 }'; echo script; } | while read -r w_type; do
        echo "// the fixture's $w_type files" >"$w_dir/$w_type.packsources"
    done
    for w_file in "$@"; do
        w_ext=${w_file##*.}
        [ "$w_ext" = constant ] && w_ext=script
        echo "$w_file" >>"$w_dir/$w_ext.packsources"
    done
}

# ---- synthetic -------------------------------------------------------------
T="$TMP/tree"
printf '0=t_test\n' >"$T/pack/osrs239/dbtable.pack"
printf '0=r_one\n1=r_two\n' >"$T/pack/osrs239/dbrow.pack"
printf '0=coins\n1=bones\n' >"$T/pack/osrs239/obj.pack"
cat >"$T/$HOME_T/t.dbtable" <<'EOF'
[t_test]
column=id,int
column=hole,ABSENT
column=text,string,int
column=where,coord
column=thing,obj,string,LIST
column=flag,boolean
default=flag,true
EOF
cat >"$T/$HOME_T/t.dbrow" <<'EOF'
[r_one]
table=t_test
data=id,7  // a trailing comment the server's line cleaner drops
data=text,a\, b,3
data=where,0_50_50_10_20
data=thing,coins,last, with commas
data=thing,null,second tuple
data=flag,false

[r_two]
table=t_test
data=id,^answer
data=text,\^not a constant,-1
data=flag,true
EOF
# Built with printf: an editor would strip the trailing blank a heredoc line needs.
printf 'data=thing,bones,ends in blanks\\ \\ \n' >>"$T/$HOME_T/t.dbrow"
printf '^answer = 42 // the constant\n' >"$T/$HOME_T/t.constant"
world "$T" osrs239 "$HOME_T/t.dbtable" "$HOME_T/t.dbrow" "$HOME_T/t.constant"

if ! "$CP" pack --revconfig "$T/pack/osrs239/pack_revconfig_osrs239.ini" --out "$TMP/c1" --rev osrs239 --types dbtable,dbrow \
        >"$TMP/pack1.log" 2>&1; then
    echo "cachepack-db-text: FAILED — the synthetic tree did not pack"
    cat "$TMP/pack1.log"
    exit 1
fi

# The id tables only: a list naming the fixture's files would make unpack refuse
# to dump their records a second time.
cp "$T"/pack/osrs239/*.pack "$TMP/un/pack/osrs239/"
"$CP" unpack osrs239 "$TMP/c1" --src "$TMP/un" --types dbtable,dbrow \
    >"$TMP/un.log" 2>&1 || { echo "cachepack-db-text: FAILED — unpack"; cat "$TMP/un.log"; exit 1; }

# The cache carries no column names (a gameval table does), so they come back
# as col<N>; the values are what is checked.
expect() {
    if ! grep -qxF -- "$2" "$TMP/un/$DUMP/all.$1"; then
        echo "cachepack-db-text: FAILED — all.$1 lacks the line: $2"
        fail=1
    fi
}
expect dbtable 'column=col1,ABSENT'
expect dbtable 'column=col2,string,int'
expect dbtable 'default=col5,true'
expect dbrow 'data=col0,7'
expect dbrow 'data=col0,42'
expect dbrow 'data=col2,a\, b,3'
expect dbrow 'data=col2,\^not a constant,-1'
expect dbrow 'data=col3,0_50_50_10_20'
expect dbrow 'data=col4,coins,last, with commas'
expect dbrow 'data=col4,null,second tuple'
expect dbrow 'data=col4,bones,ends in blanks\ \ '
expect dbrow 'data=col5,false'

# And the unpacked text packs to the same bytes: the grammar's fixed point.
# The dump becomes the feature's files of a new tree, named by its lists.
cp "$TMP/un/$DUMP/all.dbtable" "$TMP/re/$HOME_T/t.dbtable"
cp "$TMP/un/$DUMP/all.dbrow" "$TMP/re/$HOME_T/t.dbrow"
cp "$TMP/un/pack/osrs239/"*.pack "$TMP/re/pack/osrs239/"
world "$TMP/re" osrs239 "$HOME_T/t.dbtable" "$HOME_T/t.dbrow"
if ! "$CP" pack --revconfig "$TMP/re/pack/osrs239/pack_revconfig_osrs239.ini" --out "$TMP/c2" --rev osrs239 --types dbtable,dbrow \
        >"$TMP/pack2.log" 2>&1; then
    echo "cachepack-db-text: FAILED — the unpacked text did not pack"
    cat "$TMP/pack2.log"
    fail=1
else
    rm -rf "$TMP/un2"
    mkdir -p "$TMP/un2/pack/osrs239"
    cp "$TMP/un/pack/osrs239/"*.pack "$TMP/un2/pack/osrs239/"
    "$CP" unpack osrs239 "$TMP/c2" --src "$TMP/un2" --types dbtable,dbrow \
        >/dev/null 2>&1
    for t in dbtable dbrow; do
        if ! cmp -s "$TMP/un/$DUMP/all.$t" "$TMP/un2/$DUMP/all.$t"; then
            echo "cachepack-db-text: FAILED — all.$t is not a fixed point of unpack -> pack"
            diff "$TMP/un/$DUMP/all.$t" "$TMP/un2/$DUMP/all.$t" | head -10
            fail=1
        fi
    done
fi
[ "$fail" -eq 0 ] && echo "cachepack-db-text: synthetic tree packs, unpacks and repacks exactly"

# ---- a real cache ------------------------------------------------------------
for c in osrs239 osrs230; do
    CACHE="$ROOT/cache.$c"
    if [ ! -f "$CACHE/main_file_cache.dat2" ]; then
        echo "cachepack-db-text: cache.$c SKIPPED — no cache at $CACHE"
        continue
    fi
    world "$TMP/un" "$c"
    "$CP" verify --cache "$CACHE" --rev "$c" --revconfig "$TMP/un/pack/$c/pack_revconfig_$c.ini" --types dbtable,dbrow \
        --tmp "$TMP/v_$c" >"$TMP/v_$c.log" 2>&1
    rows=$(grep -E '^(dbtable|dbrow) +[0-9]' "$TMP/v_$c.log")
    echo "$rows" | sed "s/^/   cache.$c /"
    if [ -z "$rows" ] || echo "$rows" | awk '$2 != $3 || $7 != 0 { bad = 1 } END { exit !bad }'; then
        echo "cachepack-db-text: FAILED — cache.$c does not round-trip exactly"
        fail=1
    fi
done

rm -rf "$TMP"
if [ "$fail" -ne 0 ]; then
    exit 1
fi
echo "cachepack-db-text: all bars met"
exit 0
