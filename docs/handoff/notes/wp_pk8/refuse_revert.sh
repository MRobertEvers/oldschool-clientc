# refuse_revert.sh LABEL: hand-edit blueflower's client name, Submit (refused), put it back, Submit.
D=$(dirname $0)/drive8.py; T=~/mi-pk/build/pk8agent/content/repo/osrs-content
f=server/scripts/osrs243/general/configs/flower.loc; cd ~/mi-pk/build/pk8agent
P=$(pgrep -f "^[^ ]*build_mipk5_opt/torirspack serve.*osrs243@693d8add"); [ -n "$P" ] && prlimit --pid $P --core=unlimited:unlimited
rm -f ~/mi-pk/core.*
awk 'BEGIN{p=0} /^\[/{p=($0=="[blueflower]")} p&&/^name=/{print "name=Timing flower";p=0;next} {print}' /tmp/pk8_flower.keep > $T/$f
python3 $D $1 submit 600 | sed -n 2,3p | cut -c1-200
cp /tmp/pk8_flower.keep $T/$f; [ -n "$2" ] && printf "man 3212 323$2 0\n" >> $T/server/scripts/osrs243/areas/area_quidamortem/configs/quidamortem.spawn
python3 $D $1 submit 300 | sed -n 2,3p | cut -c1-300
sleep 2
C=$(ls -t ~/mi-pk/core* 2>/dev/null | head -1)
[ -n "$C" ] && gdb -batch -ex bt ~/mi-pk/src/build_mipk5_opt/torirspack $C 2>&1 | grep -E '^#' | cut -c1-250
