S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
bash $S/sync.sh || exit 1
cd ~/mi-pk11/src
make PLATFORM_OBJ_BASE=build_mipk11 test-torirspack > $S/o_test-torirspack.log 2>&1; echo "test-torirspack rc=$?"; grep -E "client-ids:|FAILED" $S/o_test-torirspack.log | head
cd ~/mi-pk11
echo "== sem base a4"; bash $S/sem.sh base a4
echo "== a5 (backstop) torirs torirs_extras"; bash $S/build.sh a5 OSRS-Content/osrs-content torirs torirs_extras
bash $S/diff.sh base a5 2>/dev/null | grep -v "osrs1\|osrs243"
echo "== organized unpack"; bash $S/org.sh a5
