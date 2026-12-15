# seed.sh TREE LABEL: a session's first build on TREE, traced (opens of configs/, _unpack/, .generated.):
# the revision's (maped-run-build: the script pack, the server pack, the client cache) and a world's
# (maped-world-pair torirs). Logs and opens in ~/mi-pk/build/pk7sess/LABEL.
set -u
cd ~/mi-pk
T=$(cd $1 && pwd); L=$HOME/mi-pk/build/pk7sess/$2
rm -rf $L; mkdir -p $L/rev $L/world/pair
O="PLATFORM_OBJ_BASE=build_mipk5 OBJVERIFY_SKIP=1 TORIRSSERVER_CONTENT_DIR=$T TORIRSSERVER_CACHE_BASE=$HOME/mi-pk/cache.osrs243"
make -C src -j16 PLATFORM_OBJ_BASE=build_mipk5 sscompile torirspack > /dev/null 2>&1
make -C 3rd/rscache/tools cachepack > /dev/null 2>&1
s=$(date +%s)
LD_PRELOAD=$HOME/mi-pk/build/pk7_opentrace.so OPENTRACE_LOG=$L/rev.opens make -C src -j2 $O maped-run-build \
  TORIRSSERVER_SCRIPT_OUT=$L/rev/scripts SERVPACK_OUT=$L/rev/servpack MAPED_LIVE_CACHE=$L/rev/cache \
  MAPED_CACHE_REV=osrs243 MAPED_PACK_REVCONFIG=osrs243 > $L/rev.log 2>&1
echo "revision session build rc=$? in $(( $(date +%s)-s )) s"; grep -i "error\|fail\|refus" $L/rev.log | head -8
s=$(date +%s)
LD_PRELOAD=$HOME/mi-pk/build/pk7_opentrace.so OPENTRACE_LOG=$L/world.opens make -C src $O maped-world-pair \
  MAPED_PACK_REVCONFIG=torirs MAPED_PAIR_OUT=$L/world/pair/1 > $L/world.log 2>&1
echo "world session build rc=$? in $(( $(date +%s)-s )) s"; grep -i "error\|fail\|refus" $L/world.log | head -8
for k in rev world; do
  echo "$k: opens of an export or a generated record file: $(grep -E 'configs/osrs[0-9]+/all\.[a-z]+$|\.generated\.[a-z]+$' $L/$k.opens 2>/dev/null | grep -v '\.rs2$' | awk '{print $2}' | sort -u | wc -l)"
  grep -E 'configs/osrs[0-9]+/all\.[a-z]+$|\.generated\.[a-z]+$' $L/$k.opens 2>/dev/null | grep -v '\.rs2$' | awk '{print $2}' | sort -u | head -5
done
