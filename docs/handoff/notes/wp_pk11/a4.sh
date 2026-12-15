S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
bash $S/sync.sh || exit 1
cd ~/mi-pk11
C=OSRS-Content/osrs-content
python3 tools/world_tables.py layouts --content $C --base ~/mi-pk/cache.osrs243 || exit 1
git -C OSRS-Content status --short | grep -v "^ D\|^D " | head -20
TRACE=$HOME/mi-pk11/build/opentrace11.so bash $S/build.sh a4 $C
bash $S/diff.sh base a4
bash $S/official.sh a4
for w in osrs1 osrs243 torirs torirs_extras; do echo "$w opens of old places: $(grep -E '\.compack|\.names|/tables/' $S/ident/a4/$w.opens 2>/dev/null | grep -v '/interfaces/\|/worldmap/\|/textures/\|/maps/\|port/' | awk '{print $2}' | sort -u | wc -l)"; done
