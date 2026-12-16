# official.sh LABEL: the built osrs243/osrs1 clients vs Jagex's caches, every group
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk11
H=$S/../wp_pk2/dat2hash.py
mkdir -p $S/ident/official
for r in osrs243 osrs1; do
  [ -f $S/ident/official/$r.tsv ] || python3 $H hash $HOME/mi-pk/cache.$r $S/ident/official/$r.tsv
  echo "$r vs official: $(python3 $H diff $S/ident/official/$r.tsv $S/ident/$1/$r.client.tsv | tail -1)"
done
