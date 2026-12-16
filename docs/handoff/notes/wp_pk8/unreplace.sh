set -e
cd ~/mi-pk/OSRS-Content/osrs-content
n=0
for f in $(git ls-files "server/scripts/*/replaces/*"); do
  t=$(echo $f | sed 's#/replaces/#/#')
  if [ -e $t ]; then echo "EXISTS $t: stopped"; exit 1; fi
  mkdir -p $(dirname $t); git mv $f $t; n=$((n+1))
done
echo moved $n
for l in pack/torirs/script.packsources pack/torirs_extras/script.packsources; do
  grep -c '/replaces/' $l; sed -n '/replaces/{=;p;}' $l | head -0
  grep -n -B2 -m1 '/replaces/' $l; tail -3 $l; LC_ALL=C sort -c $l 2>&1 | head -1 || true
done
grep -rl 'replaces/' pack fields configs/torirs configs/torirs_extras server/scripts/torirs server/scripts/torirs_extras server/scripts/*.md *.md editor docs tools 2>/dev/null | head -20
find . -type d -name replaces | head
head -5 server/scripts/torirs_extras/player/death.rs2
