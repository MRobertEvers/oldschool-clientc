# tests.sh: on the organized content (~/mi-pk/OSRS-Content at the pin): check-maped, the incremental quick tier,
# the devstore codec/store/serve tests; one at a time.
set -u
cd ~/mi-pk
s=$(date +%s); make -C src PLATFORM_OBJ_BASE=build_mipk5 check-maped CHECK_MAPED_ARGS="--port-base 50700" > /tmp/pk7_cm.log 2>&1
echo "check-maped rc=$? in $(( $(date +%s)-s )) s: $(grep 'check-maped:' /tmp/pk7_cm.log)"; grep -i "UNEXPECTED\b" /tmp/pk7_cm.log | grep -v "0 UNEXPECTED" | head
rm -rf build/pk7tree/inc build/pk7tree/inc_scratch; cp -a OSRS-Content/osrs-content build/pk7tree/inc
rm -rf build/pk7tree/inc/server/pack build/pk7tree/inc/server/scripts/build build/pk7tree/inc/server/scripts/osrs1/build
s=$(date +%s); make -C src -j16 PLATFORM_OBJ_BASE=build_mipk5 TORIRSSERVER_CONTENT_DIR=$HOME/mi-pk/OSRS-Content/osrs-content \
  test-torirspack-incremental-quick INCREMENTAL_CHECK_ARGS="$HOME/mi-pk/build/pk7tree/inc $HOME/mi-pk/build/pk7tree/inc_scratch" > /tmp/pk7_quick.log 2>&1
echo "incremental quick rc=$? in $(( $(date +%s)-s )) s"; grep "^ok\|^FAIL\|torirspack incremental" /tmp/pk7_quick.log | tail -25
for t in test-devstore-codec test-devstore-store test-devstore-serve; do
  s=$(date +%s); make -C src -j16 PLATFORM_OBJ_BASE=build_mipk5 $t > /tmp/pk7_$t.log 2>&1; echo "$t rc=$? in $(( $(date +%s)-s )) s: $(grep -i "pass\|fail" /tmp/pk7_$t.log | tail -2 | tr '\n' ' ')"
done
echo TESTSDONE
rm -rf build/pk7tree/inc build/pk7tree/inc_scratch
for t in maped-live-e2e maped-live-e2e-extras maped-live-e2e-revision maped-live-e2e-play maped-live-e2e-accounts maped-session-play; do
  bash /mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk7/one.sh $t | grep "rc="
  tail -2 src/build_mipk5_opt/check_maped/t_$t.log | head -1
done
echo ALLDONE
