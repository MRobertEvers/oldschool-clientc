# mk.sh target...: sync and build each target, errors only
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
bash $S/sync.sh >/dev/null || exit 1
cd ~/mi-pk11
for t in "$@"; do
  make -C src -j16 PLATFORM_OBJ_BASE=build_mipk11 $t > /tmp/pk11_mk_$t.log 2>&1; rc=$?
  echo "== $t rc=$rc"; grep -E "error|Error [0-9]|undefined reference" /tmp/pk11_mk_$t.log | grep -v "^cc \|Werror" | head -30
done
