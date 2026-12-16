# sem.sh LABEL [world...]: the behaviour checker, build/pk4keep/base/<w> (the kept base) vs build/pk4keep/LABEL/<w>
set -u
cd ~/mi-pk
L=$1; shift
WORLDS=${*:-osrs1 osrs243 torirs torirs_extras}
C=$HOME/mi-pk/build/pk4tree/base
make -C src -j16 PLATFORM_OBJ_BASE=build_mipk5 servcache-semantic > /tmp/pk5_mk_sem.log 2>&1 || { echo "FAIL build"; tail -20 /tmp/pk4_mk_sem.log; exit 1; }
for w in $WORLDS; do
  echo "== $w"
  TORIRSSERVER_SERVER_REVCONFIG=$C/pack/$w/server_revconfig_$w.ini \
  python3 tools/servcache_semantic_check.py build/pk4keep/base/$w build/pk5keep/$L/$w --content $C \
     --dumper src/build_mipk5_opt/servcache_semantic --out build/pk5keep/sem_${L}_$w --samples 3 > build/pk5keep/sem_${L}_$w.txt 2>&1
  echo "rc=$?"; grep "differ\|fields:\|difference" build/pk5keep/sem_${L}_$w.txt
done
