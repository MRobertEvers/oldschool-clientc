S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
bash $S/sync.sh >/dev/null || exit 1
cd ~/mi-pk11/3rd/rscache
make BUILD=build_pk11 CC="cc -D_GNU_SOURCE" build_pk11/test_packrevconfig > $S/prc_build.log 2>&1 || { tail -20 $S/prc_build.log; exit 1; }
./build_pk11/test_packrevconfig ~/mi-pk11/cache.osrs243 > $S/prc.log 2>&1; echo rc=$?
grep -E "FAIL|fail" $S/prc.log | head -60
tail -3 $S/prc.log
