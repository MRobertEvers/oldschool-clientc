S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
bash $S/sync.sh || exit 1
cd ~/mi-pk11
git -C OSRS-Content log --oneline -1
make -C src PLATFORM_OBJ_BASE=build_mipk11 check-maped CHECK_MAPED_ARGS="--port-base 51000" > $S/acc_cm.log 2>&1; echo "check-maped rc=$?"; grep -E "^check-maped: [0-9]+ targets|UNEXPECTED" $S/acc_cm.log | head
for t in test-torirspack-incremental-quick test-devstore-serve maped-live-e2e maped-live-e2e-extras maped-live-e2e-revision maped-live-e2e-play maped-live-e2e-accounts maped-session-play; do
  make -C src PLATFORM_OBJ_BASE=build_mipk11 check-maped CHECK_MAPED_ARGS="--port-base 51000 --only $t" > $S/acc_$t.log 2>&1; echo "$t rc=$?"; grep -E "^check-maped: [0-9]+ targets" $S/acc_$t.log
done
make -C src PLATFORM_OBJ_BASE=build_mipk11 check-content-staleness > $S/acc_stale.log 2>&1; echo "staleness rc=$?"; tail -3 $S/acc_stale.log
python3 tools/check_world_files.py --content OSRS-Content/osrs-content | tail -2
