# chk.sh: check_world_files and the staleness checks on the rehearsal content.
set -u
R=$HOME/mi-pk11; cd $R; T=$R/OSRS-Content/osrs-content
python3 tools/check_world_files.py --content $T 2>&1 | tail -1; echo "check_world_files rc=${PIPESTATUS[0]}"
make -C src PLATFORM_OBJ_BASE=build_mipk11 OBJVERIFY_SKIP=1 TORIRSSERVER_CONTENT_DIR=$T check-content-staleness > $R/build/staleness.log 2>&1
echo "check-content-staleness rc=$? ($(wc -l < $R/build/staleness.log) log lines)"; grep -i "stale\|error\|differ" $R/build/staleness.log | head -5
