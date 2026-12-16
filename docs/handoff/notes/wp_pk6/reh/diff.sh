# diff.sh BASELABEL LABEL: client and server group differences per world
S=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk6/reh
H=/mnt/c/Users/mrobe/AppData/Local/Temp/claude/c8d9a7b9919f0bb8/b8178dfc-e47a-5920-be15-66c9b6d8e610/scratchpad/impl/wp_pk2/dat2hash.py
for w in osrs1 osrs243 torirs torirs_extras; do
  echo "$w client: $(python3 $H diff $S/ident/$1/$w.client.tsv $S/ident/$2/$w.client.tsv | tail -1)"
  echo "$w server: $(python3 $H diff $S/ident/$1/$w.server.tsv $S/ident/$2/$w.server.tsv | grep index | awk '{print $2"/"$4}' | tr -d : | tr '\n' ' ')"
  if [ -f $S/ident/$2/$w.opens ]; then echo "$w opens of a dump, export or generated record file: $(grep -E '/_unpack/|configs/osrs[0-9]+/all\.[a-z]+$|\.generated\.[a-z]+$' $S/ident/$2/$w.opens | grep -v '\.rs2$' | awk '{print $2}' | sort -u | wc -l)"; fi
done
