# build.sh LABEL TREE [world...]: each world's exact pair from TREE by the steps of its make recipe
# (minus check-content-staleness unless STALE=1); pairs kept in ~/mi-pk/build/pk7keep/LABEL/<world>, hashes in $S/ident/LABEL.
set -u
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk7
P=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk2
LABEL=$1; TREE=$(cd $2 && pwd); shift 2
WORLDS=${*:-osrs1 osrs243 torirs torirs_extras}
R=${R:-$HOME/mi-pk}; OBJ=${OBJ:-build_mipk5}; cd $R
B=src/${OBJ}_opt
O="PLATFORM_OBJ_BASE=$OBJ TORIRSSERVER_CONTENT_DIR=$TREE"
OUT=$S/ident/$LABEL; mkdir -p $OUT
for t in sscompile torirspack torirsserver; do
  make -C src -j16 $O $t > /tmp/pk7_mk_$t.log 2>&1 || { echo "FAIL build $t"; tail -5 /tmp/pk7_mk_$t.log; exit 1; }
done
for w in $WORLDS; do
  s=$(date +%s); C=build/servcache/pk7_$w; rm -rf $C
  rm -f $OUT/$w.opens
  (
  set -e
  # TRACE=<opentrace.so>: every open of a configs/, _unpack/ or .generated. path into $OUT/$w.opens
  if [ -n "${TRACE:-}" ]; then export LD_PRELOAD=$TRACE OPENTRACE_LOG=$OUT/$w.opens; fi
  if [ $w = osrs1 ]; then
    make -C src -j16 $O torirsserver-servcache-world WORLD=osrs1 WORLD_SERVCACHE_OUT=$R/$C
  elif [ $w = osrs243 ]; then
    mkdir -p $TREE/build/scripts/osrs243
    $B/sscompile --sources $TREE/pack/osrs243/script.packsources --out $TREE/build/scripts/osrs243 --content-root $TREE
    mkdir -p $C
    $B/torirspack build $TREE/pack/osrs243/pack_revconfig_osrs243.ini --exact --client-out $C/client --server-out $C/server --state $C/pack.state
    $B/torirspack stamp-check $C/client $C/server
  else
    python3 tools/check_world_files.py --content $TREE $w
    make -C src -j16 $O torirsserver-scripts-$w WORLD_SCRIPTS_OUT=$R/$C/scripts
    $B/torirspack build $TREE/pack/$w/pack_revconfig_$w.ini --exact --client-out $C/client --server-out $C/server --state $C/pack.state --scripts-dir $R/$C/scripts
    $B/torirspack stamp-check $C/client $C/server
  fi
  ) > $OUT/$w.log 2>&1
  rc=$?; echo "$w: build rc=$rc in $(( $(date +%s)-s )) s"
  if [ $rc = 0 ]; then
    python3 $P/dat2hash.py hash $C/client $OUT/$w.client.tsv
    python3 $P/dat2hash.py hash $C/server $OUT/$w.server.tsv
    mkdir -p $HOME/mi-pk/build/pk7keep/$LABEL; rm -rf $HOME/mi-pk/build/pk7keep/$LABEL/$w; mv $C $HOME/mi-pk/build/pk7keep/$LABEL/$w
  else grep -i "error\|refus\|fail\|cachepack:\|differ" $OUT/$w.log | head -15; tail -3 $OUT/$w.log; fi
done
