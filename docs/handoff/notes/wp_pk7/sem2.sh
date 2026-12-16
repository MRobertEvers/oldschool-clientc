# sem2.sh BASE LABEL [world...]: the behaviour checker, build/pk7keep/BASE/<w> vs build/pk7keep/LABEL/<w>
set -u
cd ~/mi-pk
B=$1; L=$2; shift 2
WORLDS=${*:-torirs torirs_extras}
C=$HOME/mi-pk/OSRS-Content/osrs-content
make -C src -j16 PLATFORM_OBJ_BASE=build_mipk5 servcache-semantic > /tmp/pk7_mk_sem.log 2>&1 || { echo "FAIL build"; exit 1; }
for w in $WORLDS; do
  echo "== $w"
  TORIRSSERVER_SERVER_REVCONFIG=$C/pack/$w/server_revconfig_$w.ini \
  python3 tools/servcache_semantic_check.py build/pk7keep/$B/$w build/pk7keep/$L/$w --content $C \
     --dumper src/build_mipk5_opt/servcache_semantic --out build/pk7keep/sem_${L}_$w --samples 3 > build/pk7keep/sem_${L}_$w.txt 2>&1
  echo "rc=$?"; grep "differ\|fields:\|difference" build/pk7keep/sem_${L}_$w.txt
done
