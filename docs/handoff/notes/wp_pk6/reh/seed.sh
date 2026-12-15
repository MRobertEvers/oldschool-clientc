# seed.sh LABEL: a session's first build on the rehearsal content, traced (pk5's seed.sh, pk6 paths):
# the revision's (maped-run-build) and a world's (maped-world-pair torirs). Logs/opens in ~/mi-pk6/build/sess/LABEL.
set -u
R=$HOME/mi-pk6; cd $R
T=$R/OSRS-Content/osrs-content; L=$R/build/sess/$1
if [ -e $L ]; then echo "$L exists: new label"; exit 1; fi
mkdir -p $L/rev $L/world/pair
O="PLATFORM_OBJ_BASE=build_mipk6 OBJVERIFY_SKIP=1 TORIRSSERVER_CONTENT_DIR=$T TORIRSSERVER_CACHE_BASE=$R/cache.osrs243"
s=$(date +%s)
LD_PRELOAD=$R/build/opentrace.so OPENTRACE_LOG=$L/rev.opens make -C src -j2 $O maped-run-build \
  TORIRSSERVER_SCRIPT_OUT=$L/rev/scripts SERVPACK_OUT=$L/rev/servpack MAPED_LIVE_CACHE=$L/rev/cache \
  MAPED_CACHE_REV=osrs243 MAPED_PACK_REVCONFIG=osrs243 > $L/rev.log 2>&1
echo "revision session build rc=$? in $(( $(date +%s)-s )) s"; grep -i "error\|fail\|refus" $L/rev.log | head -8
s=$(date +%s)
LD_PRELOAD=$R/build/opentrace.so OPENTRACE_LOG=$L/world.opens make -C src $O maped-world-pair \
  MAPED_PACK_REVCONFIG=torirs MAPED_PAIR_OUT=$L/world/pair/1 > $L/world.log 2>&1
echo "world session build rc=$? in $(( $(date +%s)-s )) s"; grep -i "error\|fail\|refus" $L/world.log | head -8
for k in rev world; do
  echo "$k: opens traced $(wc -l < $L/$k.opens); of a dump, export or generated record file: $(grep -E '/_unpack/|configs/osrs[0-9]+/all\.[a-z]+$|\.generated\.[a-z]+$' $L/$k.opens 2>/dev/null | grep -v '\.rs2$' | awk '{print $2}' | sort -u | wc -l)"
done
