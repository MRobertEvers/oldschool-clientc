S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
cd ~/mi-pk11
python3 $S/fixenum.py OSRS-Content/osrs-content
bash $S/org.sh a6
bash $S/build.sh a6 OSRS-Content/osrs-content osrs1
bash $S/diff.sh base a6 2>/dev/null | grep osrs1
bash $S/official.sh a6 2>/dev/null | grep osrs1
