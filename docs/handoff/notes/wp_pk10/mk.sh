# mk.sh <target...>: one make target per invocation in ~/mi-pk10
cd ~/mi-pk10
for t in "$@"; do
  s=$(date +%s)
  make -C src -j24 PLATFORM_OBJ_BASE=build_mipk10 $t > /tmp/pk10_mk_$t.log 2>&1; rc=$?
  echo "mk $t rc=$rc $(( $(date +%s)-s ))s"
  if [ $rc != 0 ]; then grep -E ": error:|: warning: unused|: undefined|Error [0-9]" /tmp/pk10_mk_$t.log | head -30; fi
done
