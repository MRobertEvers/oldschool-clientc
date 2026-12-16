S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
cd ~/mi-pk11-basecode
for c in cache.osrs1 cache.osrs243; do [ -e $c ] || ln -s $(readlink -f ~/mi-pk11/$c) $c; done
R=$HOME/mi-pk11-basecode OBJ=build_base bash $S/build.sh base2 ~/mi-pk11/build/cbase2/osrs-content
