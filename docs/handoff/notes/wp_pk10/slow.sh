# slow.sh TARGET...: the slow tier, one target at a time (ports 50900+). Logs in ~/mi-pk10/build/tests/slow_<t>.log
set -u
R=$HOME/mi-pk10; cd $R; T=$R/OSRS-Content/osrs-content; L=$R/build/tests; mkdir -p $L
O="PLATFORM_OBJ_BASE=build_mipk10 TORIRSSERVER_CONTENT_DIR=$T TORIRSSERVER_CACHE_BASE=$R/cache.osrs243"
for t in "$@"; do
  s=$(date +%s); make -C src $O check-maped CHECK_MAPED_ARGS="--port-base 50900 --only $t --timeout 2700" > $L/slow_$t.log 2>&1
  echo "$t rc=$? in $(( $(date +%s)-s )) s: $(grep 'check-maped:' $L/slow_$t.log | tail -1)"
done
