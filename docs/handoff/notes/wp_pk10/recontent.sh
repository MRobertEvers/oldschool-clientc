# recontent.sh: re-make the pk10 content commits on integration's content (fe3c716402), with the merged tools
set -e
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10
W=/mnt/c/Users/mrobe/Documents/git_repos/oldschool-clientc
cd ~/mi-pk10/OSRS-Content
git fetch -q $W/.git/modules/OSRS-Content claude/maped-redesign
git checkout -q -B pk10b FETCH_HEAD
git log --oneline -1
cd osrs-content
python3 $S/move15.py > /tmp/pk10_move2.txt; grep -c . /tmp/pk10_move2.txt; grep "^COPY\|^DELETE\|^NAMES\|^PACK" /tmp/pk10_move2.txt
python3 $S/names_fix.py
git rm -q pack/osrs243/server_client_keys.txt
cd ~/mi-pk10
for w in osrs243 torirs torirs_extras osrs1; do make -C src PLATFORM_OBJ_BASE=build_mipk10 TORIRSSERVER_CONTENT_DIR=$HOME/mi-pk10/OSRS-Content/osrs-content pack-revconfig-$w > /tmp/pk10_regen_$w.log 2>&1 || { echo "regen $w FAILED"; tail -5 /tmp/pk10_regen_$w.log; exit 1; }; done
cd OSRS-Content && git status --short | head -40
