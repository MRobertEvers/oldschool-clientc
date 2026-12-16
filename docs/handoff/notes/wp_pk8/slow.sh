# slow.sh [targets]: the slow tier one at a time (one.sh), then SLOWDONE
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk8
bash $S/sync.sh
cd ~/mi-pk
for t in ${*:-maped-live-e2e-revision maped-live-e2e maped-live-e2e-extras maped-live-e2e-play maped-live-e2e-accounts maped-session-play test-torirspack-seed}; do
  bash $S/one.sh $t 3600 | grep "rc="
  grep "live-e2e\[\|live-e2e-play:\|live-e2e-accounts:\|sessions-play:\|seed-check:" src/build_mipk5_opt/check_maped/t_$t.log | grep "FAILED\|passed\|failed" | tail -6
done
df -h / | tail -1
echo SLOWDONE
