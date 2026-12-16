S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
bash $S/mk.sh torirspack >/dev/null
cd ~/mi-pk11; D=build/tmp/o1_$(date +%s); mkdir -p $D
./src/build_mipk11_opt/torirspack build OSRS-Content/osrs-content/pack/osrs1/pack_revconfig_osrs1.ini --exact --client-out $D/c --server-out $D/s --state $D/st 2>&1 | grep -v '^  *[0-9]' | head -30
