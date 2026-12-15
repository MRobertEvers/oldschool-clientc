# org.sh LABEL: cachepack unpack --organized <every list> on a scratch copy of the content; nothing written, 0 value differences
set -u
L=$1
cd ~/mi-pk11
T=~/mi-pk11/build/org_$L; rm -rf $T; mkdir -p $T
cp -a OSRS-Content/osrs-content/. $T/
git -C OSRS-Content diff --quiet 2>/dev/null; true
CP=3rd/rscache/tools/cachepack/cachepack
make -C 3rd/rscache/tools cachepack CC="cc -D_GNU_SOURCE" > /tmp/pk11_cp.log 2>&1 || { tail /tmp/pk11_cp.log; exit 1; }
( cd $T && find . -type f -newer meta.ini -o -type f -print0 | head -0 ) 
(cd $T && find . -type f -print0 | sort -z | xargs -0 sha1sum) > /tmp/pk11_org_before_$L.txt
for rev in osrs243 osrs1; do
  [ $rev = osrs243 ] && C=~/mi-pk/cache.osrs243 || C=~/mi-pk/cache.osrs1
  $CP unpack $rev $C --src $T $(for f in $T/pack/$rev/*.packsources; do case $f in */script.*|*/spawn.*) ;; *) echo --organized $f;; esac; done) > /tmp/pk11_org_$rev.log 2>&1
  echo "$rev rc=$?"; grep -iE "value difference|written|wrote|new, |error|refus" /tmp/pk11_org_$rev.log | head -8
done
(cd $T && find . -type f -print0 | sort -z | xargs -0 sha1sum) > /tmp/pk11_org_after_$L.txt
echo "files changed or added:"; diff /tmp/pk11_org_before_$L.txt /tmp/pk11_org_after_$L.txt | grep '^>' | head -20
