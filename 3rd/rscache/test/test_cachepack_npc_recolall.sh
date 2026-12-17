#!/bin/sh
#
# Npc opcode 42, the rev-241+ recolour-all, through cachepack's text: the key
# `recolall` (tools/cachepack/config/cp_npc.c). It is a key like any other:
# every npc block states it.
#
#   binary -> text -> binary
#       A record stating opcode 42 is packed into a scratch cache, then
#       `cachepack verify` decodes every record, writes it as text, packs the
#       text and compares the bytes: both records must come back exact. Before
#       the key existed the text had no line for 42 and the record came back
#       three bytes short.
#
#   stated by every record
#       A record that does not set 42 unpacks with `recolall=default`, and a
#       block with no `recolall` line is refused by the packer: there are no
#       optional keys.
#
# No cache is needed: the cache is made here from text, under osrs242.
#
# Usage: sh test/test_cachepack_npc_recolall.sh
#        CACHEPACK=/path/to/cachepack overrides the in-tree binary.
set -u
CP=${CACHEPACK:-tools/cachepack/cachepack}
TMP=${TMPDIR:-/tmp}/cachepack_npc_recolall.$$
REV=osrs242
fail=0

if [ -z "${CACHEPACK:-}" ] && ! make -s -C tools cachepack >/dev/null; then
    echo "cachepack-npc-recolall: FAILED — cachepack did not build"
    exit 1
fi

# The fixture's npc file is one feature's (`t`) of the world, where the layout
# puts it (scripts/<feature>/<world>/, tools/content_layout.py home()); the
# packer reads it because the world's npc.packsources names it.
# `cachepack unpack <rev> <cache>` writes its dump to scripts/_unpack/<rev>/
# (RSCache_TreeUnpackDir).
HOME_T=scripts/t/$REV
DUMP=scripts/_unpack/$REV

rm -rf "$TMP"
mkdir -p "$TMP/tree/$HOME_T" "$TMP/tree/pack/$REV" "$TMP/un"

# A tree is packed as a world: pack/<rev>/pack_revconfig_<rev>.ini names its
# content root and profile (kept when an unpack wrote it), and the lists beside
# it (every config type's and script.packsources: cp_walk_content opens each)
# name every file it builds from. `world TREE FILE...` names each FILE (from
# TREE) in the list of its extension; every other list names nothing.
world() {
    w_tree=$1
    shift
    w_dir="$w_tree/pack/$REV"
    mkdir -p "$w_dir"
    [ -f "$w_dir/pack_revconfig_$REV.ini" ] ||
        printf '[sources]\ncontent = ../..\nrev = %s\n\n[statements]\n' "$REV" >"$w_dir/pack_revconfig_$REV.ini"
    { "$CP" --list | awk 'NR > 1 { print $1 }'; echo script; } | while read -r w_type; do
        echo "// the fixture's $w_type files" >"$w_dir/$w_type.packsources"
    done
    for w_file in "$@"; do
        echo "$w_file" >>"$w_dir/${w_file##*.}.packsources"
    done
}

# Every key of the type, `default` unless the block states it (the packer
# refuses a record missing one).
block() {
    name=$1
    shift
    echo "[$name]"
    for line in "$@"; do
        echo "$line"
    done
    "$CP" keys --rev "$REV" --types npc | while read -r type key kind rest; do
        stated=0
        for line in "$@"; do
            case "$line" in
            "$key="* | "$key"[0-9]*) stated=1 ;;
            esac
        done
        [ "$stated" = 1 ] || echo "$key=default"
    done
    echo
}

printf '0=fairy_recolall\n1=fairy_plain\n' >"$TMP/tree/pack/$REV/npc.pack"
{
    block fairy_recolall "name=Treasure fairy" "model1=2857" "size=1" "vislevel=0" \
        "recol1s=22753" "recol1d=43239" "recol2s=9447" "recol2d=8" "recolall=4660"
    block fairy_plain "name=Treasure fairy" "model1=2857" "size=1" "vislevel=0" \
        "recol1s=22753" "recol1d=43239" "recol2s=9447" "recol2d=8"
} >"$TMP/tree/$HOME_T/t.npc"
world "$TMP/tree" "$HOME_T/t.npc"

if ! "$CP" pack --revconfig "$TMP/tree/pack/$REV/pack_revconfig_$REV.ini" --out "$TMP/cache" --rev "$REV" --types npc \
    >"$TMP/pack.log" 2>&1; then
    echo "FAIL: the tree did not pack"
    sed 's/^/    /' "$TMP/pack.log"
    fail=1
fi

if [ "$fail" = 0 ]; then
    "$CP" verify --cache "$TMP/cache" --rev "$REV" --revconfig "$TMP/tree/pack/$REV/pack_revconfig_$REV.ini" --types npc \
        >"$TMP/verify.log" 2>&1
    status=$?
    # The table row: type, records, exact, same-len, differ, codec-ex, lost-here.
    line=$(awk '/^ *type +records/{t=1; next} t && $1=="npc"{print; exit}' "$TMP/verify.log")
    echo "verify: $line"
    if [ "$status" != 0 ] || [ "$(echo "$line" | awk '{print $2, $3, $7}')" != "2 2 0" ]; then
        echo "FAIL: binary -> text -> binary is not exact for both records"
        sed 's/^/    /' "$TMP/verify.log"
        fail=1
    else
        echo "ok: binary -> text -> binary, both records byte-identical"
    fi

    # The id table only: a list naming the fixture's file would make unpack
    # refuse to dump its records a second time.
    mkdir -p "$TMP/un/pack/$REV"
    cp "$TMP/tree/pack/$REV/npc.pack" "$TMP/un/pack/$REV/"
    "$CP" unpack "$REV" "$TMP/cache" --src "$TMP/un" --types npc \
        >"$TMP/unpack.log" 2>&1
    text="$TMP/un/$DUMP/all.npc"
    with=$(awk '/^\[/{b=$0} b=="[fairy_recolall]" && /^recolall=/' "$text")
    without=$(awk '/^\[/{b=$0} b=="[fairy_plain]" && /^recolall/' "$text")
    if [ "$with" = "recolall=4660" ]; then
        echo "ok: the record stating 42 unpacks to recolall=4660"
    else
        echo "FAIL: the record stating 42 unpacks to '$with', not recolall=4660"
        fail=1
    fi
    if [ "$without" = "recolall=default" ]; then
        echo "ok: a record without 42 unpacks to recolall=default"
    else
        echo "FAIL: a record without 42 unpacks to '$without', not recolall=default"
        fail=1
    fi

    # A block that leaves the key out is refused, and the refusal names it.
    mkdir -p "$TMP/short/$HOME_T" "$TMP/short/pack/$REV"
    cp "$TMP/tree/pack/$REV/npc.pack" "$TMP/short/pack/$REV/"
    grep -v '^recolall=default$' "$TMP/tree/$HOME_T/t.npc" >"$TMP/short/$HOME_T/t.npc"
    world "$TMP/short" "$HOME_T/t.npc"
    if "$CP" pack --revconfig "$TMP/short/pack/$REV/pack_revconfig_$REV.ini" --out "$TMP/short_cache" --rev "$REV" --types npc \
        >"$TMP/short.log" 2>&1; then
        echo "FAIL: a block with no recolall line packed"
        fail=1
    elif grep -q 'npc \[fairy_plain\]: no `recolall` line' "$TMP/short.log"; then
        echo "ok: a block with no recolall line is refused"
    else
        echo "FAIL: the refusal does not name the missing recolall line"
        sed 's/^/    /' "$TMP/short.log"
        fail=1
    fi
fi

rm -rf "$TMP"
if [ "$fail" = 0 ]; then
    echo "cachepack-npc-recolall: ok"
else
    echo "cachepack-npc-recolall: FAILED"
fi
exit $fail
