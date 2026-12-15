# time243.sh: timings of the pure osrs243 paths on the clone's tree
set -u
R=$HOME/mi-pk; T=$R/OSRS-Content/osrs-content; B=$R/src/build_mipk5_opt; D=$R/build/pk8/t; rm -rf $D/p1 $D/p2; mkdir -p $D
CP=$R/3rd/rscache/tools/cachepack/cachepack
cd $R; mkdir -p $D/p1 $D/p2
t() { s=$(date +%s.%N); "$@" > $D/last.log 2>&1; rc=$?; echo "rc=$rc $(echo "$(date +%s.%N) - $s" | bc) s: $*" | sed "s#$R#~#g"; [ $rc = 0 ] || tail -5 $D/last.log; }
mkdir -p $D/scripts
:  --sources $T/pack/osrs243/script.packsources --out $D/scripts --content-root $T
:  --revconfig $T/pack/osrs243/pack_revconfig_osrs243.ini --output client --out $D/c1 --exact --rev osrs243
t $B/torirspack build $T/pack/osrs243/pack_revconfig_osrs243.ini --exact --client-out $D/p1/client --server-out $D/p1/server --state $D/p1/pack.state --scripts-dir $D/scripts
t $B/torirspack build $T/pack/osrs243/pack_revconfig_osrs243.ini --exact --client-out $D/p2/client --server-out $D/p2/server --state $D/p2/pack.state --scripts-dir $D/scripts --previous-client $D/p1/client --previous-server $D/p1/server --previous-state $D/p1/pack.state
grep -i "crc\|client.crcs\|equal\|differ" $D/last.log | head -5
du -sh $D/c1 $D/p1 $D/p2
