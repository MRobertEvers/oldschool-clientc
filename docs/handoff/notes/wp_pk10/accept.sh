# accept.sh LABEL: build 4 worlds from nothing with ~/mi-pk10 code, diff vs base, checker, official, check_world_files, staleness
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk10
H=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk2/dat2hash.py
L=$1
bash $S/build.sh $L ~/mi-pk10 build_mipk10
bash $S/diff.sh base2 $L
bash $S/sem.sh base2 $L
mkdir -p $S/ident/official
[ -f $S/ident/official/osrs243.tsv ] || python3 $H hash ~/mi-pk10/cache.osrs243 $S/ident/official/osrs243.tsv
[ -f $S/ident/official/osrs1.tsv ] || python3 $H hash ~/mi-pk10/cache.osrs1 $S/ident/official/osrs1.tsv
echo "OFFICIAL osrs243: $(python3 $H diff $S/ident/official/osrs243.tsv $S/ident/$L/osrs243.client.tsv | tail -1)"
echo "OFFICIAL osrs1: $(python3 $H diff $S/ident/official/osrs1.tsv $S/ident/$L/osrs1.client.tsv | tail -1)"
cd ~/mi-pk10
python3 tools/check_world_files.py --content OSRS-Content/osrs-content osrs1 osrs243 torirs torirs_extras > /tmp/pk10_cwf.log 2>&1; echo "check_world_files rc=$? $(tail -1 /tmp/pk10_cwf.log)"
make -C src PLATFORM_OBJ_BASE=build_mipk10 TORIRSSERVER_CONTENT_DIR=$HOME/mi-pk10/OSRS-Content/osrs-content check-content-staleness > /tmp/pk10_stale.log 2>&1; echo "staleness rc=$? $(tail -2 /tmp/pk10_stale.log | head -1)"
make -C src PLATFORM_OBJ_BASE=build_mipk10 TORIRSSERVER_CONTENT_DIR=$HOME/mi-pk10/OSRS-Content/osrs-content check-pack-revconfigs > /tmp/pk10_cpr.log 2>&1; echo "check-pack-revconfigs rc=$? $(tail -2 /tmp/pk10_cpr.log | head -1)"
git -C ~/mi-pk10/OSRS-Content status --short | head -5
