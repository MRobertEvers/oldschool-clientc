set -u
cd ~/mi-pk11
B=~/mi-pk11-basecode
[ -d $B ] || git worktree add --detach $B 656c360414 >/dev/null 2>&1
make -C $B/3rd/rscache/tools cachepack CC="cc -D_GNU_SOURCE" > /tmp/pk11_basecp.log 2>&1 || { tail /tmp/pk11_basecp.log; exit 1; }
T=~/mi-pk11/build/org_base
[ -d $T ] || git -C OSRS-Content worktree add --detach $T 3c20ae2bfa >/dev/null 2>&1
CP=$B/3rd/rscache/tools/cachepack/cachepack
C=$T/osrs-content
$CP unpack osrs1 ~/mi-pk/cache.osrs1 --src $C $(for f in $C/pack/osrs1/*.packsources; do case $f in */script.*|*/spawn.*) ;; *) echo --organized $f;; esac; done) > /tmp/pk11_orgbase_osrs1.log 2>&1
echo "base osrs1 rc=$?"; grep -n "enum_680\|differ" /tmp/pk11_orgbase_osrs1.log | head -5; tail -2 /tmp/pk11_orgbase_osrs1.log
