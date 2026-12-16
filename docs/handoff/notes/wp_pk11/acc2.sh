S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
bash $S/sync.sh || exit 1
cd ~/mi-pk11
python3 tools/gen_clan_crystals.py --content OSRS-Content/osrs-content > /tmp/pk11_cc.log 2>&1; echo "clan crystals rc=$?"; tail -2 /tmp/pk11_cc.log; git -C OSRS-Content status --short
python3 tools/settings/gen_settings_player_vars.py --content OSRS-Content/osrs-content --check; echo "settings rc=$?"
make -C src PLATFORM_OBJ_BASE=build_mipk11 check-content-staleness > $S/acc_stale.log 2>&1; echo "staleness rc=$?"; tail -4 $S/acc_stale.log
for t in test-torirspack-incremental-quick test-devstore-serve; do
  make -C src PLATFORM_OBJ_BASE=build_mipk11 check-maped CHECK_MAPED_ARGS="--port-base 51000 --only $t --logs $HOME/mi-pk11/build/cmlogs_$t" > $S/acc_$t.log 2>&1; echo "$t rc=$?"; grep -E "^check-maped: [0-9]+ targets:" $S/acc_$t.log
done
