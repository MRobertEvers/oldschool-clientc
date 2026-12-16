# repl_all.sh LABEL [TP]: torirs's pair on a tree copy where, for every config type, the first revision file
# (scripts/<feature>/osrs243/...) of pack/torirs/<type>.packsources is listed from its world copy
# (server/scripts/torirs/replaces/...), as the editor writes it. Pair kept in build/pk8rep/LABEL.
set -u
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl
R=$HOME/mi-pk; D=$R/build/pk8rep; L=$1; B=${2:-$R/src/build_mipk5_opt}
mkdir -p $D; rm -rf $D/tree $D/$L
cp -al $R/OSRS-Content/osrs-content $D/tree; T=$D/tree
: > $D/$L.moved
if [ "${MOVE:-1}" = 1 ]; then
for l in $T/pack/torirs/*.packsources; do
  t=$(basename $l .packsources); case $t in script|spawn) continue;; esac
  f=$(grep -v '^//' $l | grep '^server/scripts/osrs243/' | grep -v '\.rs2$' | head -1)
  [ -n "$f" ] || continue
  w=server/scripts/torirs/replaces/${f#server/scripts/osrs243/}
  mkdir -p $T/$(dirname $w); cp $T/$f $T/$w
  sed "s#^$f\$#$w#" $l > $l.new && rm $l && mv $l.new $l
  echo "$t $f" >> $D/$L.moved
done
fi
cd $R
mkdir -p $D/$L/scripts
$B/sscompile --sources $T/pack/torirs/script.packsources --out $D/$L/scripts $(python3 tools/revconfig_new.py --content $T make-args torirs scripts) --content-root $T > $D/$L.ssc.log 2>&1
$B/torirspack build $T/pack/torirs/pack_revconfig_torirs.ini --exact --client-out $D/$L/client --server-out $D/$L/server --state $D/$L/pack.state --scripts-dir $D/$L/scripts > $D/$L.log 2>&1
echo "$L build rc=$? ($(wc -l < $D/$L.moved) type(s) moved)"
python3 $S/wp_pk2/dat2hash.py hash $D/$L/client $D/$L.client.tsv > /dev/null
python3 $S/wp_pk2/dat2hash.py hash $D/$L/server $D/$L.server.tsv > /dev/null
