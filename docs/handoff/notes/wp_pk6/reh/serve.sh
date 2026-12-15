# serve.sh LABEL: test-devstore-serve (its Submits move a square) on the rehearsal content under the open trace.
set -u
R=$HOME/mi-pk6; cd $R; T=$R/OSRS-Content/osrs-content; L=$R/build/tests; mkdir -p $L
rm -f $L/$1.opens
s=$(date +%s)
LD_PRELOAD=$R/build/opentrace.so OPENTRACE_LOG=$L/$1.opens make -C src -j16 PLATFORM_OBJ_BASE=build_mipk6 \
  TORIRSSERVER_CONTENT_DIR=$T TORIRSSERVER_CACHE_BASE=$R/cache.osrs243 test-devstore-serve > $L/$1.log 2>&1
echo "test-devstore-serve rc=$? in $(( $(date +%s)-s )) s: $(grep -i 'check(s)\|passed\|failed' $L/$1.log | tail -2 | tr '\n' ' ')"
echo "opens traced $(wc -l < $L/$1.opens); of a dump, export or generated record file: $(grep -E '/_unpack/|configs/osrs[0-9]+/all\.[a-z]+$|\.generated\.[a-z]+$' $L/$1.opens | grep -v '\.rs2$' | awk '{print $2}' | sort -u | wc -l)"
echo SERVEDONE
