# final.sh: acceptance on the merged state (code = branch head, content = pk10b), then the WSL tests
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10
bash $S/sync.sh
git -C ~/mi-pk10/OSRS-Content checkout -q pk10b && git -C ~/mi-pk10/OSRS-Content log --oneline -1
rm -rf ~/mi-pk10/build/keep/n3 $S/ident/n3
bash $S/accept.sh n4
python3 $S/copycheck.py ~/mi-pk10/OSRS-Content/osrs-content ~/mi-pk10/build/keep/base2 ~/mi-pk10/build/keep/n4
cd ~/mi-pk10; T=$HOME/mi-pk10/OSRS-Content/osrs-content; L=$HOME/mi-pk10/build/tests; mkdir -p $L
O="PLATFORM_OBJ_BASE=build_mipk10 TORIRSSERVER_CONTENT_DIR=$T TORIRSSERVER_CACHE_BASE=$HOME/mi-pk10/cache.osrs243"
s=$(date +%s); make -C src $O check-maped CHECK_MAPED_ARGS="--port-base 50900" > $L/cm2.log 2>&1
echo "check-maped rc=$? in $(( $(date +%s)-s )) s: $(grep 'check-maped:' $L/cm2.log | tail -1)"
grep "UNEXPECTED" $L/cm2.log | grep -v " 0 UNEXPECTED" | head
for t in test-world-copies; do
  s=$(date +%s); make -C src $O check-maped CHECK_MAPED_ARGS="--port-base 50900 --only $t --timeout 2700" > $L/slow_$t.log 2>&1
  echo "$t rc=$? in $(( $(date +%s)-s )) s: $(grep 'check-maped:' $L/slow_$t.log | tail -1)"
done
grep -h "^ok \|^FAIL\|world copies:" src/build_mipk10_opt/check_maped/t_test-world-copies.log | head -40
rm -rf build/inc build/inc_scratch; cp -a $T build/inc
s=$(date +%s); make -C src -j16 $O test-torirspack-incremental-quick INCREMENTAL_CHECK_ARGS="$HOME/mi-pk10/build/inc $HOME/mi-pk10/build/inc_scratch" > $L/quick2.log 2>&1
echo "incremental quick rc=$? in $(( $(date +%s)-s )) s"; grep "^FAIL\|torirspack incremental" $L/quick2.log | tail -8
bash $S/slow.sh maped-live-e2e maped-live-e2e-extras maped-live-e2e-revision maped-live-e2e-play maped-live-e2e-accounts maped-session-play
for t in test-devstore-codec test-devstore-store; do
  s=$(date +%s); make -C src -j16 $O $t > $L/$t.log 2>&1; echo "$t rc=$? in $(( $(date +%s)-s )) s: $(grep -i 'checks' $L/$t.log | tail -1)"
done
s=$(date +%s); make -C src $O check-maped CHECK_MAPED_ARGS="--port-base 50900 --only test-devstore-serve --timeout 2700" > $L/serve2.log 2>&1
echo "devstore-serve rc=$? in $(( $(date +%s)-s )) s: $(grep 'check-maped:' $L/serve2.log | tail -1)"
echo FINALDONE
