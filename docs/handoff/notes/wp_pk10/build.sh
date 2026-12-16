# build.sh LABEL CODE OBJ [world...]: each world's exact pair from nothing from the content ~/mi-pk10/OSRS-Content,
# built with the tools of the code tree CODE (~/mi-pk10 or ~/mi-pk10b) in objdir OBJ. Pairs in ~/mi-pk10/build/keep/LABEL/<world>,
# hashes in $S/ident/LABEL.
set -u
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10
H=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk2/dat2hash.py
LABEL=$1; R=$2; OBJ=$3; shift 3
WORLDS=${*:-osrs1 osrs243 torirs torirs_extras}
TREE=$HOME/mi-pk10/OSRS-Content/osrs-content; cd $R
B=src/${OBJ}_opt
O="PLATFORM_OBJ_BASE=$OBJ TORIRSSERVER_CONTENT_DIR=$TREE"
OUT=$S/ident/$LABEL; mkdir -p $OUT
KEEP=$HOME/mi-pk10/build/keep/$LABEL
if [ -e $KEEP ]; then echo "keep $KEEP exists: use a new label"; exit 1; fi
mkdir -p $KEEP
for t in sscompile torirspack torirsserver; do
  make -C src -j24 $O $t > /tmp/pk10_mk_$t.log 2>&1 || { echo "FAIL build $t"; tail -5 /tmp/pk10_mk_$t.log; exit 1; }
done
for w in $WORLDS; do
  s=$(date +%s); C=$KEEP/$w
  (
  set -e
  if [ $w = osrs1 ]; then
    make -C src -j24 $O torirsserver-servcache-world WORLD=osrs1 WORLD_SERVCACHE_OUT=$C
  elif [ $w = osrs243 ]; then
    rm -rf $TREE/build/scripts/osrs243; mkdir -p $TREE/build/scripts/osrs243
    $B/sscompile --sources $TREE/pack/osrs243/script.packsources --out $TREE/build/scripts/osrs243 --content-root $TREE
    mkdir -p $C
    $B/torirspack build $TREE/pack/osrs243/pack_revconfig_osrs243.ini --exact --client-out $C/client --server-out $C/server --state $C/pack.state
    $B/torirspack stamp-check $C/client $C/server
  else
    python3 tools/check_world_files.py --content $TREE $w
    make -C src -j24 $O torirsserver-scripts-$w WORLD_SCRIPTS_OUT=$C/scripts
    $B/torirspack build $TREE/pack/$w/pack_revconfig_$w.ini --exact --client-out $C/client --server-out $C/server --state $C/pack.state --scripts-dir $C/scripts
    $B/torirspack stamp-check $C/client $C/server
  fi
  ) > $OUT/$w.log 2>&1
  rc=$?; echo "$w: build rc=$rc in $(( $(date +%s)-s )) s"
  if [ $rc = 0 ]; then
    python3 $H hash $C/client $OUT/$w.client.tsv
    python3 $H hash $C/server $OUT/$w.server.tsv
  else grep -i "error\|refus\|fail\|cachepack:\|differ" $OUT/$w.log | head -15; tail -3 $OUT/$w.log; fi
done
