# time_pair.sh LABEL: the pair path's Submits after a first build in build/pk8/LABEL (generation N follows N-1):
# no change, a script edit, a spawn edit, a loc name edit (a labelled revision: refused). Edits reverted after.
set -u
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk8
R=$HOME/mi-pk; T=$R/OSRS-Content/osrs-content; D=$R/build/pk8/$1
last=$(ls $D/pair | sort -n | tail -1)
sub() { n=$((last + 1)); out=$(bash $S/submit243.sh $1 $n $last); echo "$2: $(echo "$out" | head -1)"; grep -q "^submit rc=0" <<<"$out" && [ -d $D/pair/$n ] && last=$n; grep "no change\|refus\|differ\|crc" $D/submit_$n.log | head -3; }
sub $1 nochange
f=$T/server/scripts/osrs243/areas/area_lumbridge/scripts/hans.rs2
sed -i 's/Hello. What are you doing here?/Hello. What are you doing here, timing?/' $f; sub $1 script
printf 'man 3209 3233 0\n' >> $T/server/scripts/osrs243/areas/area_quidamortem/configs/quidamortem.spawn; sub $1 spawn
lf=server/scripts/osrs243/general/configs/flower.loc
awk 'BEGIN{p=0} /^\[blueflower\]/{p=1} /^\[/{if($0!="[blueflower]")p=0} p&&/^name=/{sub(/^name=.*/,"name=Timing flower");p=0} {print}' $T/$lf > $D/lf.tmp && cp $D/lf.tmp $T/$lf; sub $1 locname
git -C $R/OSRS-Content/osrs-content checkout -q -- server/scripts/osrs243/areas/area_lumbridge/scripts/hans.rs2 server/scripts/osrs243/areas/area_quidamortem/configs/quidamortem.spawn server/scripts/osrs243/general/configs/flower.loc; git -C $R/OSRS-Content status --short | head -3
sub $1 reverted
