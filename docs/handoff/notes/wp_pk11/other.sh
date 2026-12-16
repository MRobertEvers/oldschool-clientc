S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
bash $S/sync.sh >/dev/null || exit 1
cd ~/mi-pk11/src
for t in "$@"; do
  make PLATFORM_OBJ_BASE=build_mipk11 $t > $S/o_$t.log 2>&1; echo "$t rc=$?"
done
