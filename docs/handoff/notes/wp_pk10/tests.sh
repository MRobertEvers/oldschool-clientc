# tests.sh: on the rehearsal content (~/mi-pk10/OSRS-Content at rehearsal/content): check-maped (ports 50900+),
# the incremental quick tier, the devstore codec/store tests; one at a time. Logs in ~/mi-pk10/build/tests/.
set -u
R=$HOME/mi-pk10; cd $R; T=$R/OSRS-Content/osrs-content; L=$R/build/tests; mkdir -p $L
O="PLATFORM_OBJ_BASE=build_mipk10 TORIRSSERVER_CONTENT_DIR=$T TORIRSSERVER_CACHE_BASE=$R/cache.osrs243"
s=$(date +%s); make -C src $O check-maped CHECK_MAPED_ARGS="--port-base 50900" > $L/cm.log 2>&1
echo "check-maped rc=$? in $(( $(date +%s)-s )) s: $(grep 'check-maped:' $L/cm.log | tail -2 | tr '\n' ' ')"
grep -E "^(FAIL|UNEXPECTED)|UNEXPECTED" $L/cm.log | grep -v " 0 UNEXPECTED" | head -20
if [ ! -e $R/build/inc ]; then cp -a $T $R/build/inc; fi
s=$(date +%s); make -C src -j16 $O test-torirspack-incremental-quick INCREMENTAL_CHECK_ARGS="$R/build/inc $R/build/inc_scratch" > $L/quick.log 2>&1
echo "incremental quick rc=$? in $(( $(date +%s)-s )) s"; grep "^FAIL\|torirspack incremental" $L/quick.log | tail -8
for t in test-devstore-codec test-devstore-store; do
  s=$(date +%s); make -C src -j16 $O $t > $L/$t.log 2>&1; echo "$t rc=$? in $(( $(date +%s)-s )) s: $(grep -i 'pass\|fail' $L/$t.log | tail -2 | tr '\n' ' ')"
done

s=$(date +%s); make -C src $O check-maped CHECK_MAPED_ARGS="--port-base 50900 --only test-devstore-serve --timeout 2700" > $L/serve.log 2>&1
echo "devstore-serve rc=$? in $(( $(date +%s)-s )) s: $(grep 'check-maped:' $L/serve.log | tail -1)"
bash /mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10/slow.sh maped-live-e2e maped-live-e2e-extras maped-live-e2e-revision maped-live-e2e-play maped-live-e2e-accounts maped-session-play
echo ALLDONE
