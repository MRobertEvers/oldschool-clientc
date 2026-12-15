# count_dropped.sh: which stated client opcodes a labelled revision's build leaves out today (stated_only), by type
# and opcode -- measured in the throwaway worktree ~/mi-pk10b (patched cp_order.c), content pk10b
set -e
cd ~/mi-pk10b && git checkout -q -- 3rd/rscache/tools/cachepack/cp_order.c
python3 - <<'PY'
p="3rd/rscache/tools/cachepack/cp_order.c"; s=open(p).read()
a="""            if( !used[i] )
                continue;
            if( f + (uint32_t)toks[i].len + 1 > capacity )"""
assert s.count(a)==1
s=s.replace(a,"""            if( !used[i] )
            {
                fprintf(stderr, "pk10-dropped %s %d\\n", cp_type(type_id)->name, toks[i].code);
                continue;
            }
            if( f + (uint32_t)toks[i].len + 1 > capacity )""")
open(p,"w").write(s)
PY
make -C src -j24 PLATFORM_OBJ_BASE=build_mipk10b torirspack > /tmp/pk10_cnt.log 2>&1 || { tail -5 /tmp/pk10_cnt.log; exit 1; }
T=$HOME/mi-pk10/OSRS-Content/osrs-content; D=$HOME/mi-pk10/build/cnt; rm -rf $D; mkdir -p $D
git -C ~/mi-pk10/OSRS-Content checkout -q pk10b
B=src/build_mipk10b_opt/torirspack
for w in osrs243 osrs1; do mkdir -p $D/$w;
  $B build $T/pack/$w/pack_revconfig_$w.ini --exact --client-out $D/$w/client --server-out $D/$w/server --state $D/$w/pack.state > $D/$w.log 2>&1 || true
  echo "== $w: $(tail -1 $D/$w.log | cut -c1-100)"; grep -h "pk10-dropped" $D/$w.log | sort | uniq -c
done
rm -rf $D/osrs243 $D/osrs1
git -C ~/mi-pk10b checkout -q -- 3rd/rscache/tools/cachepack/cp_order.c
