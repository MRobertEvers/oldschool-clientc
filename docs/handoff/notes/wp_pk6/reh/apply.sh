# apply.sh: docs/ORGANIZE.md part 3 steps 1-3 and 5 on the rehearsal content (~/mi-pk6/OSRS-Content, branch
# rehearsal/content). Logs in ~/mi-pk6/build/apply/.
set -u
R=$HOME/mi-pk6; cd $R
T=$R/OSRS-Content/osrs-content; W=$R/build/apply; mkdir -p $W
CP=3rd/rscache/tools/cachepack/cachepack
[ -f $W/effective.tsv ] || cp $HOME/mi-pk/build/pk5apply/effective.tsv $W/effective.tsv
echo "== 1. resolve"
python3 tools/organize_apply.py resolve --content $T --rev osrs243 --require-homes --out $W/resolved.osrs243.tsv > $W/resolve243.log 2>&1; echo "osrs243 rc=$?: $(head -1 $W/resolve243.log) / $(tail -1 $W/resolve243.log)"
python3 tools/organize_apply.py resolve --content $T --rev osrs1 --require-homes --mapping tools/organize_data/osrs1 --out $W/resolved.osrs1.tsv > $W/resolve1.log 2>&1; echo "osrs1 rc=$?: $(head -1 $W/resolve1.log) / $(tail -1 $W/resolve1.log)"
cmp -s $W/resolved.osrs243.tsv tools/organize_data/resolved.tsv && echo "osrs243 table == committed" || echo "osrs243 table DIFFERS from committed"
cmp -s $W/resolved.osrs1.tsv tools/organize_data/osrs1/resolved.tsv && echo "osrs1 table == committed" || echo "osrs1 table DIFFERS from committed"
echo "== 2. organize"
$CP organize $T/pack/osrs243/pack_revconfig_osrs243.ini --resolved $W/resolved.osrs243.tsv --missed=effective --effective $W/effective.tsv --report $W/r243 > $W/org243.log 2>&1; echo "osrs243 rc=$?: $(grep '^organize:' $W/org243.log)"
$CP organize $T/pack/osrs1/pack_revconfig_osrs1.ini --resolved $W/resolved.osrs1.tsv --missed=effective --effective $W/effective.tsv --report $W/r1 > $W/org1.log 2>&1; echo "osrs1 rc=$?: $(grep '^organize:' $W/org1.log)"
echo "missed: $(cat $W/r243/organize.missed.tsv $W/r1/organize.missed.tsv | grep -vc '^type')  errors: $(cat $W/r243/organize.errors $W/r1/organize.errors | wc -l)"
echo "lists naming _unpack: $(grep -l _unpack $T/pack/*/*.packsources | wc -l)"
echo "left in the dump folders: $(ls -A $T/server/scripts/osrs243/_unpack $T/server/scripts/osrs1/_unpack | tr '\n' ' ')"
echo "== 3. the unpack writes nothing"
for rev in osrs243 osrs1; do
  $CP unpack $rev cache.$rev --src $T $(for f in $T/pack/$rev/*.packsources; do case $f in */script.*|*/spawn.*) ;; *) echo --organized $f;; esac; done) > $W/unpack_$rev.log 2>&1
  echo "$rev unpack rc=$?: $(grep -i 'value difference\|Done\|FAILED\|refused' $W/unpack_$rev.log | tail -2 | tr '\n' ' ') dump files: $(ls $T/server/scripts/$rev/_unpack | grep -c '^all\.') origin: $(test -f $T/pack/$rev/unpack.origin && echo yes)"
done
echo "== git status (content)"
cd $R/OSRS-Content && git status --short | awk '{print $1}' | sort | uniq -c
echo APPLYDONE
