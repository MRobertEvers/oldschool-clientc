# build.sh LABEL [world...]: each world's exact pair from the rehearsal content ~/mi-pk6/OSRS-Content/osrs-content,
# by the steps of its make recipe (pk5's build.sh, pk6's paths). Pairs in ~/mi-pk6/build/keep/LABEL/<world>,
# hashes in $S/ident/LABEL. TRACE=1: every open of a configs/, _unpack/ or .generated. path into ident/LABEL/<w>.opens
set -u
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk6/reh
H=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk2/dat2hash.py
LABEL=$1; shift
WORLDS=${*:-osrs1 osrs243 torirs torirs_extras}
R=$HOME/mi-pk6; TREE=$R/OSRS-Content/osrs-content; OBJ=build_mipk6; cd $R
B=src/${OBJ}_opt
O="PLATFORM_OBJ_BASE=$OBJ TORIRSSERVER_CONTENT_DIR=$TREE"
OUT=$S/ident/$LABEL; mkdir -p $OUT
KEEP=$R/build/keep/$LABEL
if [ -e $KEEP ]; then echo "keep $KEEP exists: use a new label"; exit 1; fi
mkdir -p $KEEP
for t in sscompile torirspack torirsserver; do
  make -C src -j16 $O $t > /tmp/pk6_mk_$t.log 2>&1 || { echo "FAIL build $t"; tail -5 /tmp/pk6_mk_$t.log; exit 1; }
done
for w in $WORLDS; do
  s=$(date +%s); C=$KEEP/$w
  (
  set -e
  if [ -n "${TRACE:-}" ]; then export LD_PRELOAD=$R/build/opentrace.so OPENTRACE_LOG=$OUT/$w.opens; fi
  if [ $w = osrs1 ]; then
    make -C src -j16 $O torirsserver-servcache-world WORLD=osrs1 WORLD_SERVCACHE_OUT=$C
  elif [ $w = osrs243 ]; then
    # FRESH=1: the osrs243 script build from nothing (else its incremental state is reused)
    if [ -n "${FRESH:-}" ]; then rm -rf /home/mrobe/mi-pk6/OSRS-Content/osrs-content/build/scripts/osrs243; fi
    mkdir -p $TREE/build/scripts/osrs243
    $B/sscompile --sources $TREE/pack/osrs243/script.packsources --out $TREE/build/scripts/osrs243 --content-root $TREE
    mkdir -p $C
    $B/torirspack build $TREE/pack/osrs243/pack_revconfig_osrs243.ini --exact --client-out $C/client --server-out $C/server --state $C/pack.state
    $B/torirspack stamp-check $C/client $C/server
  else
    python3 tools/check_world_files.py --content $TREE $w
    make -C src -j16 $O torirsserver-scripts-$w WORLD_SCRIPTS_OUT=$C/scripts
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
