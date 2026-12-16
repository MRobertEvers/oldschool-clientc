# runtargets.sh LABEL TARGET...: each make target on ~/mi-pk9 (content ~/mi-pk9/OSRS-Content), logs in ~/mi-pk9/build/t_LABEL/
set -u
R=$HOME/mi-pk9; cd $R; L=$R/build/t_$1; shift; mkdir -p $L
T=$R/OSRS-Content/osrs-content
for t in "$@"; do
  s=$(date +%s)
  timeout 1800 make -C src PLATFORM_OBJ_BASE=build_mipk9 OBJVERIFY_SKIP=1 TORIRSSERVER_CONTENT_DIR=$T TORIRSSERVER_CACHE_BASE=$R/cache.osrs243 $t > $L/$t.log 2>&1
  rc=$?
  echo "$t rc=$rc $(( $(date +%s)-s ))s | $(grep -v '^make\|^cc \|^gcc ' $L/$t.log | grep -v '^\s*$' | tail -2 | tr '\n' ' ' | cut -c1-260)"
done
echo RUNDONE
