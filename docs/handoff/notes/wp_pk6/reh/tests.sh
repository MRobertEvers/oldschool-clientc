# tests.sh: on the rehearsal content (~/mi-pk6/OSRS-Content at rehearsal/content): check-maped (ports 50800+),
# the incremental quick tier, the devstore codec/store tests; one at a time. Logs in ~/mi-pk6/build/tests/.
set -u
R=$HOME/mi-pk6; cd $R; T=$R/OSRS-Content/osrs-content; L=$R/build/tests; mkdir -p $L
O="PLATFORM_OBJ_BASE=build_mipk6 TORIRSSERVER_CONTENT_DIR=$T TORIRSSERVER_CACHE_BASE=$R/cache.osrs243"
s=$(date +%s); make -C src $O check-maped CHECK_MAPED_ARGS="--port-base 50800" > $L/cm.log 2>&1
echo "check-maped rc=$? in $(( $(date +%s)-s )) s: $(grep 'check-maped:' $L/cm.log | tail -2 | tr '\n' ' ')"
grep -E "^(FAIL|UNEXPECTED)|UNEXPECTED" $L/cm.log | grep -v " 0 UNEXPECTED" | head -20
if [ ! -e $R/build/inc ]; then cp -a $T $R/build/inc; fi
s=$(date +%s); make -C src -j16 $O test-torirspack-incremental-quick INCREMENTAL_CHECK_ARGS="$R/build/inc $R/build/inc_scratch" > $L/quick.log 2>&1
echo "incremental quick rc=$? in $(( $(date +%s)-s )) s"; grep "^FAIL\|torirspack incremental" $L/quick.log | tail -8
for t in test-devstore-codec test-devstore-store; do
  s=$(date +%s); make -C src -j16 $O $t > $L/$t.log 2>&1; echo "$t rc=$? in $(( $(date +%s)-s )) s: $(grep -i 'pass\|fail' $L/$t.log | tail -2 | tr '\n' ' ')"
done
echo TESTSDONE
