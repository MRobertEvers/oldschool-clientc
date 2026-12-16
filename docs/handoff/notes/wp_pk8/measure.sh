# measure.sh LABEL: build a revision session's client (maped-client-cache, osrs243) on the clone's tree,
# hash it against cache.osrs243, decode differing config archives (loc/npc/obj) of both into text.
set -u
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk8
P=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk2
L=$1; R=$HOME/mi-pk; T=$R/OSRS-Content/osrs-content; D=$R/build/pk8/$L; rm -rf $D; mkdir -p $D
cd $R
s=$(date +%s.%N)
make -C src PLATFORM_OBJ_BASE=build_mipk5 TORIRSSERVER_CONTENT_DIR=$T MAPED_PACK_REVCONFIG=osrs243 \
  MAPED_CACHE_REV=osrs243 TORIRSSERVER_CACHE_BASE=$R/cache.osrs243 MAPED_LIVE_CACHE=$D/cache maped-client-cache > $D/build.log 2>&1
echo "build rc=$? in $(echo "$(date +%s.%N) - $s" | bc) s"
python3 $P/dat2hash.py hash $D/cache $D/client.tsv
python3 $P/dat2hash.py diff $S/../wp_pk7/ident/official_osrs243.client.tsv $D/client.tsv | tail -8
git -C $R/OSRS-Content status --short | head -5
