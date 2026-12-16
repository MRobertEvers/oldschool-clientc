# cm.sh LABEL [extra CHECK_MAPED_ARGS]: WSL check-maped on ~/mi-pk10 (code as synced, content as checked out)
cd ~/mi-pk10
L=$1; shift
make -C src PLATFORM_OBJ_BASE=build_mipk10 TORIRSSERVER_CONTENT_DIR=$HOME/mi-pk10/OSRS-Content/osrs-content check-maped CHECK_MAPED_ARGS="--port-base 50900 $*" > /tmp/pk10_cm_$L.log 2>&1
echo "rc=$?"
tail -15 /tmp/pk10_cm_$L.log
mkdir -p /mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10/cm_$L
cp src/build_mipk10/check_maped/results.tsv /mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10/cm_$L/ 2>/dev/null || cp src/build_mipk10_opt/check_maped/results.tsv /mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10/cm_$L/ 2>/dev/null
