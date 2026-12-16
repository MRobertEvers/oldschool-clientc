# replaces.sh: does a world build keep a revision file's records once the world lists its own copy
# (server/scripts/torirs/replaces/...)? Builds torirs on a hard-linked tree copy with the old (656c360414)
# and the new torirspack; decodes loc; looks for blueflower and its file's six others.
set -u
R=$HOME/mi-pk; D=$R/build/pk8rep; rm -rf $D; mkdir -p $D
cp -al $R/OSRS-Content/osrs-content $D/tree
T=$D/tree; f=server/scripts/osrs243/general/configs/flower.loc; w=server/scripts/torirs/replaces/general/configs/flower.loc
mkdir -p $T/$(dirname $w); cp $T/$f $T/$w
cp --remove-destination $T/pack/torirs/loc.packsources $T/pack/torirs/loc.tmp && mv $T/pack/torirs/loc.tmp $T/pack/torirs/loc.packsources
sed -i "s#^$f\$#$w#" $T/pack/torirs/loc.packsources; grep -c "$w" $T/pack/torirs/loc.packsources
cd $R
if [ ! -d build/w656 ]; then git worktree add -q --detach build/w656 656c360414; fi
make -C build/w656/src -j16 PLATFORM_OBJ_BASE=build_mipk8b torirspack sscompile > /tmp/pk8_rep_old.log 2>&1 || { echo old build failed; exit 1; }
for v in old new; do
  if [ $v = old ]; then B=$R/build/w656/src/build_mipk8b_opt; else B=$R/src/build_mipk5_opt; fi
  mkdir -p $D/$v/scripts
  $B/sscompile --sources $T/pack/torirs/script.packsources --out $D/$v/scripts $(cd $R && python3 tools/revconfig_new.py --content $T make-args torirs scripts) --content-root $T > $D/$v.ssc.log 2>&1
  $B/torirspack build $T/pack/torirs/pack_revconfig_torirs.ini --exact --client-out $D/$v/client --server-out $D/$v/server --state $D/$v/pack.state --scripts-dir $D/$v/scripts > $D/$v.log 2>&1
  echo "$v build rc=$?"
  $R/3rd/rscache/tools/cachepack/cachepack unpack --cache $D/$v/client --rev osrs243 --src $D/$v/dec --types loc > /dev/null 2>&1
  echo "$v: $(grep -c '^\[' $D/$v/dec/configs/osrs243/all.loc) locs; flower records: $(grep -c '^\[blueflower\]\|^\[tulips\]\|^\[sunflower\]\|^\[blue_rareflowers\]' $D/$v/dec/configs/osrs243/all.loc)"
  rm -rf $D/$v/dec $D/$v/server
done
