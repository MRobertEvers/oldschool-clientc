#!/bin/zsh
# Every recording of v4/compare/recordings.txt against v3, four side by side:
#   v4/tools/compare_all.sh v4/build/mine/torirs4 [domains]
#   v4/tools/compare_all.sh --v3-ways [domains]
# The first time v3 has to play them too (a minute); after that it takes some seconds.
#
# Without domains: those in which v4 is as v3. In cs2 and ui it is not, for v3 has faults there. So --v3-ways
# makes a copy of v4 in v4/build/v3_ways, with v4/compare/v3_ways.patch, which does each of them as v3 does:
# that client has to be equal in all domains. It reads the size of v3's canvas in v3's log, so v3 has to have
# played before: run it without --v3-ways first.
#
# With --v3-ways the two of a phone are not equal in ui and cs2 yet. idx4398: in ticks 1 and 2, in which v3's canvas
# grows. idx4397: as that one, and from tick 227 on the chat box was last built one cycle (20 ms) later than in v3
# (varc 65 and 1112), by which an arrow of the tutorial blinks (614:4). Who is right is not known.
cd "$(dirname "$0")/../.."
ROOT=$PWD
CLIENT=$1
DOMAINS=${2:-varps,varserv,invs,stats,players,ptable,npcs,zones,scene}
if [ "$1" = --v3-ways ]; then
    WAYS=$ROOT/v4/build/v3_ways
    CLIENT=$WAYS/v4/build/ways/torirs4
    DOMAINS=${2:-varps,varserv,invs,stats,ui,cs2,players,ptable,npcs,zones,scene}
    for name in $(grep -v '^#' v4/compare/recordings.txt | awk 'NF { print $1 }'); do
        if [ ! v4/build/compare/v3/$name.log -nt build/v3_reference/src/torirs_ref ]; then
            echo "compare_all: v3 has not played $name since it was built: run compare_all.sh without --v3-ways first"
            exit 1
        fi
    done
    mkdir -p $WAYS
    for entry in $(ls); do
        [ $entry = v4 ] || ln -sfn $ROOT/$entry $WAYS/$entry
    done
    # -c without -t: what the patch changed is copied again, and make sees by its time that it is new.
    rsync -rlpc --delete --exclude build v4/ $WAYS/v4/ || exit 1
    if ! patch -s -N -p1 -d $WAYS/v4 <v4/compare/v3_ways.patch; then
        echo "compare_all: v4/compare/v3_ways.patch does not apply to v4 as it is now: nothing was compared"
        exit 1
    fi
    rm -f $CLIENT
    if ! make -C $WAYS/v4 -j4 B=ways >$WAYS/make.log 2>&1; then
        grep -E 'error:|Undefined' $WAYS/make.log | head
        echo "compare_all: v4 with v3's ways does not build, see $WAYS/make.log: nothing was compared"
        exit 1
    fi
fi
# v3 makes its window 1066x523, and scripts lay out by its size.
export V4_CLIENT="$CLIENT --manifest manifests/manifest_osrs243_replay.ini --renderer null --window 1066x523 --unlocked --digest --replay {recording}"
export V4_DOMAINS=$DOMAINS
export V3_LOGS=$ROOT/v4/build/compare/v3
grep -v '^#' v4/compare/recordings.txt | awk 'NF { print $3, $1 }' | sort -rn | awk '{ print $2 }' |
    xargs -P 4 -I{} sh -c 'python3 v4/tools/compare.py v3 "env TORIRS_V3_LOG=$V3_LOGS/{}.log $V4_CLIENT" --domains $V4_DOMAINS --recording {} 2>&1 | grep "^compare" | cut -c1-200'
# Two differ there, and why is known, so all their ticks once more without that domain. idx4578: a loc with an empty
# model stands all the same, as in the real client. idx4632: another top is opened, for which v3 runs every onLoad
# again (v3_ways.patch, the first), and that of 116:25, script 381, writes varbit 9657.
[ -n "$2" ] || [ "$1" = --v3-ways ] || for pair in idx4578.bin:zones idx4632.bin:varps; do
    python3 v4/tools/compare.py v3 "$V4_CLIENT" --domains $(echo $DOMAINS | sed "s/${pair#*:},*//") \
        --recording ${pair%:*} 2>&1 | grep "^compare" | cut -c1-200
done
