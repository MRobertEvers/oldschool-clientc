# move.sh NAME REV ARGS...: organize_folders plan+apply on the rehearsal content for one revision.
# Plans in ~/mi-pk6/build/fold/NAME_REV (kept).
set -u
R=$HOME/mi-pk6; cd $R
N=$1; REV=$2; shift 2
T=$R/OSRS-Content/osrs-content; P=$R/build/fold/${N}_$REV
if [ -e $P ]; then echo "$P exists"; exit 1; fi
python3 tools/organize_folders.py plan --content $T --rev $REV "$@" --repo $R --out $P | head -1
[ -s $P/moves.tsv ] || { echo "plan failed"; exit 1; }
grep -q "^problem" $P/report.txt && { echo "PROBLEMS:"; grep "^problem" $P/report.txt; exit 1; }
python3 tools/organize_folders.py apply --content $T --plan $P
