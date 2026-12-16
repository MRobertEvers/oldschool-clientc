#!/bin/sh
#
# The lists of a scratch world made by `cachepack unpack --cache C --rev R --src T`,
# so `cachepack pack` / `exact` can read it back. The packer reads the records the
# world's lists name (cp_walk_content opens every config type's list and
# script.packsources); this world's records are the unpack's dump,
# scripts/_unpack/<rev>/all.<type> (RSCache_TreeUnpackDir). A real world's lists
# never name the dump: this is for a tree that is nothing but one unpack.
#
# Usage: sh test/unpack_lists.sh TREE REV
set -u
T=${1:?usage: unpack_lists.sh TREE REV}
REV=${2:?usage: unpack_lists.sh TREE REV}
DUMP=scripts/_unpack/$REV

mkdir -p "$T/pack/$REV"
for t in underlay overlay idk inv loc enum npc obj param seq spotanim varbit varp varc \
    hitsplat healthbar struct mapelement dbrow dbtable script; do
    echo "// the unpack's $t records" > "$T/pack/$REV/$t.packsources"
    if [ -f "$T/$DUMP/all.$t" ]; then
        echo "$DUMP/all.$t" >> "$T/pack/$REV/$t.packsources"
    fi
done
