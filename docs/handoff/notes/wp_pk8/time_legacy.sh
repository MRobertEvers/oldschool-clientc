# time_legacy.sh: the LEGACY revision session's builds (make maped-run-build, as the editor runs it), timed:
# first build into a fresh live dir, no change, a script edit, a spawn edit, a loc name edit. Edits reverted after.
set -u
R=$HOME/mi-pk; T=$R/OSRS-Content/osrs-content; L=$R/build/pk8/legacy; rm -rf $L; mkdir -p $L
cd $R
O="PLATFORM_OBJ_BASE=build_mipk5 OBJVERIFY_SKIP=1 TORIRSSERVER_CONTENT_DIR=$T TORIRSSERVER_CACHE_BASE=$R/cache.osrs243 MAPED_CACHE_REV=osrs243 MAPED_PACK_REVCONFIG=osrs243 TORIRSSERVER_SCRIPT_OUT=$L/live/scripts SERVPACK_OUT=$L/live/servpack MAPED_LIVE_CACHE=$L/live/cache"
make -C src -j16 PLATFORM_OBJ_BASE=build_mipk5 sscompile torirspack > /dev/null 2>&1
run() { s=$(date +%s.%N); make -C src -j2 $O maped-run-build > $L/$1.log 2>&1; echo "$1: rc=$? $(echo "$(date +%s.%N) - $s" | bc) s"; }
run first
run nochange
f=$T/server/scripts/osrs243/areas/area_lumbridge/scripts/hans.rs2
sed -i 's/Hello. What are you doing here?/Hello. What are you doing here, timing?/' $f; run script
sp=$(grep -v '^//' $T/pack/osrs243/spawn.packsources | head -1); echo "npc man 3209 3233 0" >/dev/null
printf 'man 3209 3233 0\n' >> $T/$sp; run spawn
lf=$(grep -v '^//' $T/pack/osrs243/loc.packsources | while read -r x; do grep -q '^\[blueflower\]' $T/$x 2>/dev/null && { echo $x; break; }; done)
awk 'BEGIN{p=0} /^\[blueflower\]/{p=1} /^\[/{if($0!="[blueflower]")p=0} p&&/^name=/{sub(/^name=.*/,"name=Timing flower");p=0} {print}' $T/$lf > $L/lf.tmp && cp $L/lf.tmp $T/$lf; run locname
git -C $R/OSRS-Content checkout -q -- . ; git -C $R/OSRS-Content status --short | head -3
echo "spawn file: $sp; loc file: $lf"
