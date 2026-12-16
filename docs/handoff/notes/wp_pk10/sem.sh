# sem.sh BASELABEL LABEL [world...]: the behaviour checker, keep/BASELABEL/<w> vs keep/LABEL/<w>
set -u
R=$HOME/mi-pk10; cd $R
BL=$1; L=$2; shift 2
WORLDS=${*:-osrs1 osrs243 torirs torirs_extras}
C=$R/OSRS-Content/osrs-content
make -C src -j24 PLATFORM_OBJ_BASE=build_mipk10 servcache-semantic > /tmp/pk10_mk_sem.log 2>&1 || { echo "FAIL build"; tail -20 /tmp/pk10_mk_sem.log; exit 1; }
for w in $WORLDS; do
  echo "== $w"
  TORIRSSERVER_SERVER_REVCONFIG=$C/pack/$w/server_revconfig_$w.ini \
  python3 tools/servcache_semantic_check.py build/keep/$BL/$w build/keep/$L/$w --content $C \
     --dumper src/build_mipk10_opt/servcache_semantic --out build/keep/sem_${BL}_${L}_$w --samples 3 > build/keep/sem_${BL}_${L}_$w.txt 2>&1
  echo "rc=$?"; grep "differ\|fields:\|difference" build/keep/sem_${BL}_${L}_$w.txt | head -20
done
