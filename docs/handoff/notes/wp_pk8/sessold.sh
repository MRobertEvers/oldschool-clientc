# sessold.sh pairs|store [world]: a session folder from before pk8 opened by pk8.
set -u
MODE=$1; W=${2:-torirs}
R=$HOME/mi-pk; OLD=$R/build/w656; D=$R/build/pk8sess/$MODE; rm -rf $D; mkdir -p $D/live
[ -d $R/build/pk8tree/old ] || git -C $R/OSRS-Content worktree add -q --detach $R/build/pk8tree/old 3c20ae2bfa
make -C $OLD/src -j16 PLATFORM_OBJ_BASE=build_mipk8b torirsmaped torirsmapedctl torirspack sscompile > $D/old_tools.log 2>&1 || { echo "old tools failed"; exit 1; }
[ -e $OLD/cache.osrs243 ] || ln -s $R/cache.osrs243 $OLD/cache.osrs243
set -- $(python3 $R/tools/free_ports.py 3); MP=$1; GP=$2; JP=$3
store=""; [ $MODE = store ] && store="TORIRSMAPED_DEVSTORE=1"
start() { # start <repo> <objbase>
  env $store MAKEFLAGS="PLATFORM_OBJ_BASE=$2" TORIRSSERVER_DEV=1 TORIRSMAPED_LIVE_SERVER_BIN=$1/src/${2}_opt/torirsserver \
    TORIRSMAPED_LIVE_PLAY_BIN= TORIRSMAPED_LIVE_IO_BIN= TORIRSMAPED_LIVE_GAME_PORT=$GP TORIRSMAPED_LIVE_JS5_PORT=$JP \
    $1/src/${2}_opt/torirsmaped $MP --content-dir $D/content --repo-root $1 --live-dir $D/live \
    --pack-revconfig pack_revconfig_$W.ini >> $D/maped.log 2>&1 &
  PID=$!
  n=0; until grep -q "serving" $D/maped.log 2>/dev/null; do n=$((n+1)); [ $n -gt 60 ] && break; sleep 1; done
}
# 1. Before: the old editor server and tools on the old content build the session's first generation.
cp -al $R/build/pk8tree/old/osrs-content $D/content
start $OLD build_mipk8b
$OLD/src/build_mipk8b_opt/torirsmapedctl --port $MP build packs 3600 > $D/old_build.log 2>&1
echo "old build rc=$? ($(ls $D/live/pair 2>/dev/null | tr '\n' ' ') $(ls $D/live/.devstore* $D/live/devstore 2>/dev/null | head -3 | tr '\n' ' '))"
kill $PID; wait $PID 2>/dev/null
# 2. After: the same session folder, the new editor server and tools on the new content.
rm -rf $D/content; cp -al $R/OSRS-Content/osrs-content $D/content
: > $D/maped.log
start $R build_mipk5
s=$(date +%s)
$R/src/build_mipk5_opt/torirsmapedctl --port $MP run 3600 > $D/new_run.log 2>&1
echo "new RUN rc=$? in $(( $(date +%s)-s )) s: $(grep '^RUN done' $D/new_run.log | cut -c1-260)"
grep -h "not followed\|from nothing\|the build from the base\|reads everything\|was refused\|refus" $D/live/logs/*.log 2>/dev/null | sort -u | head -6
n=0; until $R/src/build_mipk5_opt/torirsmapedctl --port $MP live-status 2>/dev/null | grep -q "^live: state 2"; do
  n=$((n+1)); [ $n -gt 300 ] && break; sleep 1; done
$R/src/build_mipk5_opt/torirsmapedctl --port $MP live-status 2>/dev/null | grep "^live: state" | tail -1
grep -h "server cache\|content loaded\|refused\|WITH ERRORS" $D/live/logs/server.log 2>/dev/null | cut -c1-200 | head -5
$R/src/build_mipk5_opt/torirsmapedctl --port $MP live-detach > /dev/null 2>&1
kill $PID; wait $PID 2>/dev/null
