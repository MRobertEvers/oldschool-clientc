# resolve2.sh: re-resolve both revisions against the rehearsal content into the committed table paths,
# then an organize dry run of each must change nothing (idempotent: the tables are the tree's).
set -u
R=$HOME/mi-pk6; cd $R; T=$R/OSRS-Content/osrs-content; W=$R/build/apply
python3 tools/organize_apply.py resolve --content $T --rev osrs243 --require-homes --out tools/organize_data/resolved.tsv 2>&1 | grep "record(s)\|problem(s)"
python3 tools/organize_apply.py resolve --content $T --rev osrs1 --require-homes --mapping tools/organize_data/osrs1 --out tools/organize_data/osrs1/resolved.tsv 2>&1 | grep "record(s)\|problem(s)"
echo "resolved sources: osrs243 $(cut -f5 tools/organize_data/resolved.tsv | sort | uniq -c | tr '\n' ' ') osrs1 $(cut -f5 tools/organize_data/osrs1/resolved.tsv | sort | uniq -c | tr '\n' ' ')"
