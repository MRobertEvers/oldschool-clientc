cd ~/mi-pk10; T=$HOME/mi-pk10/OSRS-Content/osrs-content; X=/tmp/pk10_tree; rm -rf $X; mkdir -p $X/server/scripts
ls $T $T/server $T/server/scripts; du -sh $T/pack
time cp -a $T/pack $X/pack
for e in $(ls -A $T); do [ $e = pack ] || [ $e = server ] || ln -s $T/$e $X/$e; done
for e in $(ls -A $T/server); do [ $e = scripts ] || ln -s $T/server/$e $X/server/$e; done
for e in $(ls -A $T/server/scripts); do ln -s $T/server/scripts/$e $X/server/scripts/$e; done
ls $T/server/scripts/build_torirs 2>&1 | head -3
rm -f $X/server/scripts/build_torirs; mkdir -p $X/server/scripts/build_torirs; : > $X/server/scripts/build_torirs/scripts.pack
rm -rf /tmp/pk10_c1; mkdir -p /tmp/pk10_c1
time 3rd/rscache/tools/cachepack/cachepack pack --revconfig $X/pack/torirs/pack_revconfig_torirs.ini --output client --out /tmp/pk10_c1 --exact > /tmp/pk10_c1.log 2>&1
echo rc; tail -5 /tmp/pk10_c1.log; ls -la /tmp/pk10_c1
