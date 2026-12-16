S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
bash $S/sync.sh >/dev/null || exit 1
cd ~/mi-pk11/3rd/rscache
make BUILD=build_pk11 CC="cc -D_GNU_SOURCE" build_pk11/test_packbuild > $S/rst_build.log 2>&1 || { tail -20 $S/rst_build.log; exit 1; }
./build_pk11/test_packbuild > $S/rst_pb.log 2>&1; echo "packbuild rc=$?"; grep FAIL $S/rst_pb.log | head
make -C tools cachepack CC="cc -D_GNU_SOURCE" > $S/rst_cp.log 2>&1; echo "cachepack build rc=$?"; tail -3 $S/rst_cp.log
for t in db_text value_text npc_recolall; do sh test/test_cachepack_$t.sh ~/mi-pk11 > $S/rst_$t.log 2>&1; echo "$t rc=$?"; tail -3 $S/rst_$t.log; done
