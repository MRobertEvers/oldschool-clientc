# cm.sh [args]: sync and run check-maped (bash -lc), results tsv summary
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
bash $S/sync.sh >/dev/null || exit 1
cd ~/mi-pk11
make -C src PLATFORM_OBJ_BASE=build_mipk11 check-maped CHECK_MAPED_ARGS="--port-base 51000 $*" > $S/cm_last.log 2>&1
echo "rc=$?"; tail -25 $S/cm_last.log
