# the tables step on the PK9 content base, committed
set -e
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
bash $S/sync.sh 2>&1 | tail -1
cd ~/mi-pk11/OSRS-Content
[ -z "$(git status --porcelain | head -1)" ] || { echo "content not clean"; git status --short | head; exit 1; }
git branch -f pk11-a-oldbase a545fc534a
git checkout -q -B claude/maped-redesign-pk11 fe3c716402
cd ~/mi-pk11
python3 tools/world_tables.py ids --content OSRS-Content/osrs-content --out /tmp/ids_before 2>&1 | tail -2 || true
python3 tools/world_tables.py apply --step tables --content OSRS-Content/osrs-content --base $HOME/mi-pk/cache.osrs243 2>&1 | tail -12
python3 $S/fixenum.py OSRS-Content/osrs-content
bash $S/cstat.sh
