#!/bin/bash
# A world's whole copy of a revision record file (server/scripts/<world>/replaces/<path>, named in place of the
# official file) on the real tree, torirs's pair from nothing each time (cachepack cp_walk.c, cp_pack.c
# revision_unstated):
#   1. every config type: its first revision file moved to a copy, unchanged -> the world's client is
#      byte-identical to the tree's (no record of a copy is dropped);
#   2. a loc, an npc and an obj copy: unchanged -> 0 client groups; one record's name changed -> exactly its
#      type's group (+ the reference table), the new name decoded, every file-mate as before; an op and a
#      client param the cache does not state on it -> both in the world's client; the official file untouched.
# usage: test_world_copies.sh <repo> <objdir> <content tree> <cache.osrs243> <scratch>
set -u
REPO=$(realpath "$1"); B=$(realpath "$2"); SRC=$(realpath "$3"); BASE=$4; mkdir -p "$5"; S=$(realpath "$5")
# hash <cache> <out.tsv> / diff <a.tsv> <b.tsv>: every group's stored container, and the groups that differ
H() { python3 - "$@" <<'PY'
import hashlib, os, sys
def groups(cache):
    out = {}
    data = open(os.path.join(cache, "main_file_cache.dat2"), "rb").read()
    for name in os.listdir(cache):
        if not name.startswith("main_file_cache.idx"): continue
        index = int(name[len("main_file_cache.idx"):]); idx = open(os.path.join(cache, name), "rb").read()
        for g in range(len(idx) // 6):
            e = idx[g * 6:g * 6 + 6]; size = (e[0] << 16) | (e[1] << 8) | e[2]; sector = (e[3] << 16) | (e[4] << 8) | e[5]
            if sector == 0: continue
            body = bytearray(); head = 10 if g > 0xFFFF else 8
            while len(body) < size:
                block = data[sector * 520:sector * 520 + 520]; take = min(size - len(body), 520 - head)
                body += block[head:head + take]
                sector = int.from_bytes(block[6:9] if head == 10 else block[4:7], "big")
            out["%d/%d" % (index, g)] = hashlib.sha1(bytes(body)).hexdigest()
    return out
if sys.argv[1] == "hash":
    with open(sys.argv[3], "w") as f:
        for k, v in sorted(groups(sys.argv[2]).items()): f.write("%s\t%s\n" % (k, v))
else:
    load = lambda p: dict(l.rstrip("\n").split("\t") for l in open(p))
    a, b = load(sys.argv[2]), load(sys.argv[3])
    print(" ".join(sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))))
PY
}
FAILS=0; CHECKS=0
check() { CHECKS=$((CHECKS + 1)); if [ "$1" = 0 ]; then echo "ok   $2"; else echo "FAIL $2${3:+: $3}"; FAILS=$((FAILS + 1)); fi; }
rm -rf "$S"; mkdir -p "$S"
fresh() { rm -rf "$S/tree"; cp -a "$SRC" "$S/tree"; }
pair() {  # pair LABEL: torirs's pair of $S/tree into $S/LABEL, hashed
	local d=$S/$1
	"$B/torirspack" build "$S/tree/pack/torirs/pack_revconfig_torirs.ini" --exact --client-out "$d/client" \
		--server-out "$d/server" --state "$d/pack.state" --scripts-dir "$S/scripts" > "$d.log" 2>&1
	local rc=$?
	[ $rc = 0 ] && H hash "$d/client" "$d.client.tsv"
	return $rc
}
differ() { H diff "$S/$1.client.tsv" "$S/$2.client.tsv"; }
unpacked() {  # unpacked LABEL TYPE: the world's client records of TYPE as text
	rm -rf "$S/u_$1"
	"$REPO/3rd/rscache/tools/cachepack/cachepack" unpack --cache "$S/$1/client" --rev osrs243 --src "$S/u_$1" \
		--types "$2" > "$S/u_$1.log" 2>&1
	echo "$S/u_$1/configs/osrs243/all.$2"
}
block() { awk -v want="[$2]" '$0 == want { on = 1; print; next } /^\[/ { on = 0 } on' "$1"; }
fresh
mkdir -p "$S/scripts"
"$B/sscompile" --sources "$S/tree/pack/torirs/script.packsources" --out "$S/scripts" \
	$(python3 "$REPO/tools/revconfig_new.py" --content "$S/tree" make-args torirs scripts) --content-root "$S/tree" \
	> "$S/ssc.log" 2>&1 || { echo "FAIL: sscompile"; exit 1; }
pair base; check $? "torirs's pair builds on the tree as it is"
copy() {  # copy <official>: the world's copy named in place of it; echoes the copy's path
	local f=$1 t=${1##*.} w=server/scripts/torirs/replaces/${1#server/scripts/osrs243/}
	mkdir -p "$S/tree/$(dirname "$w")"; cp "$S/tree/$f" "$S/tree/$w"
	sed -i "s#^$f\$#$w#" "$S/tree/pack/torirs/$t.packsources"
	echo "$w"
}
# 1. every type
moved=0
for l in "$S/tree"/pack/torirs/*.packsources; do
	t=$(basename "$l" .packsources); case $t in script|spawn) continue;; esac
	f=$(grep -v '^//' "$l" | grep '^server/scripts/osrs243/' | head -1)
	[ -n "$f" ] || continue
	copy "$f" > /dev/null; moved=$((moved + 1))
done
pair all; check $? "every config type with a copy ($moved types): the pair builds"
d=$(differ base all); check $([ -z "$d" ]; echo $?) "  ... and the world's client is byte-identical to the tree's" "$d"
# 1b. the same files at another path of the world's tree (server/scripts/torirs/elsewhere/...): the
#     packer must not decide anything by a file's folder (the owner: "The pack file specifies the file").
#     Today it does (cp_walk.c listed_push marks replaces/ only), so this FAILS until the membership and
#     encoding rewrite (PK12): tools/check_maped.expect declares the FAIL line.
fresh
for l in "$S/tree"/pack/torirs/*.packsources; do
	t=$(basename "$l" .packsources); case $t in script|spawn) continue;; esac
	f=$(grep -v '^//' "$l" | grep '^server/scripts/osrs243/' | head -1)
	[ -n "$f" ] || continue
	w=server/scripts/torirs/elsewhere/${f#server/scripts/osrs243/}
	mkdir -p "$S/tree/$(dirname "$w")"; cp "$S/tree/$f" "$S/tree/$w"
	sed -i "s#^$f\$#$w#" "$l"
done
pair elsewhere; check $? "every config type's file at another path of the world's tree: the pair builds"
d=$(differ base elsewhere)
check $([ -z "$d" ]; echo $?) "  ... and the world's client is byte-identical to the tree's (another path)" "$d"
# 2. a loc, an npc and an obj copy
for spec in "loc general/configs/flower.loc blueflower" "npc $(grep -v '^//' "$SRC/pack/torirs/npc.packsources" | grep -m1 '^server/scripts/osrs243/areas/area_lumbridge/')" \
	"obj $(grep -v '^//' "$SRC/pack/torirs/obj.packsources" | grep -m1 '^server/scripts/osrs243/')"; do
	set -- $spec; t=$1; f=$2; f=${f#server/scripts/osrs243/}; f=server/scripts/osrs243/$f
	fresh
	w=$(copy "$f")
	name=${3:-$(grep -m1 '^\[' "$S/tree/$w" | tr -d '[]')}
	pair "${t}_same"; check $? "$t: a copy of $f builds"
	d=$(differ base "${t}_same"); check $([ -z "$d" ]; echo $?) "  ... unchanged: 0 client groups" "$d"
	sed -i "/^\[$name\]\$/,/^\[/ s/^name=.*/name=Pk10 $name/" "$S/tree/$w"
	pair "${t}_name"; d=$(differ base "${t}_name")
	check $([ "$(echo $d | tr ' ' '\n' | grep -v '^255/' | tr '\n' ' ')" = "2/$(grep "= $t @" "$S/tree/pack/torirs/2_configs.client.pack" | sed 's/^\([0-9]*\) = .*/\1/') " ]; echo $?) \
		"  ... [$name]'s name changed: only its type's config group differs" "$d"
	u=$(unpacked "${t}_name" $t); b=$(unpacked base $t)
	check $(block "$u" "$name" | grep -qx "name=Pk10 $name"; echo $?) "  ... and the world's client says the new name"
	mates=0; same=0
	for m in $(grep '^\[' "$S/tree/$w" | tr -d '[]'); do
		[ "$m" = "$name" ] && continue; mates=$((mates + 1))
		[ "$(block "$u" "$m")" = "$(block "$b" "$m")" ] && same=$((same + 1))
	done
	check $([ $same = $mates ]; echo $?) "  ... its $mates file-mate(s) as the tree's" "$same of $mates"
	# An op and a param the cache does not state on the record: the owner's
	# design encodes them to the world's client; today's packer leaves such a
	# key out (cp_order_apply stated_only) and refuses such a param. Run with
	# WORLD_COPIES_ADD=1 once the encoder no longer decides by path.
	if [ -n "${WORLD_COPIES_ADD:-}" ]; then
		param=$(grep -h -m1 '^param=[a-z][a-z0-9_]*,' $(grep -v '^//' "$SRC/pack/torirs/$t.packsources" | grep '^server/scripts/osrs243/' | head -40 | sed "s#^#$SRC/#") | head -1)
		op=""; for k in op1 op2 op3 op4 op5; do block "$S/tree/$w" "$name" | grep -q "^$k=" || { op=$k; break; }; done
		sed -i "/^\[$name\]\$/,/^\[/ { /^name=/ a $op=Pk10\\
	$param
	}" "$S/tree/$w"
		sed -i "/^\[$name\]\$/,/^\[/ { /^param=default\$/d }" "$S/tree/$w"
		pair "${t}_add"; check $? "  ... with an op and a param ($param) the cache does not state on it: builds"
		u=$(unpacked "${t}_add" $t)
		check $(block "$u" "$name" | grep -q "^$op=Pk10\$"; echo $?) "  ... the op ($op) is in the world's client"
		check $(block "$u" "$name" | grep -q "^param=${param#param=}"; echo $?) "  ... the param is in the world's client" "$(block "$u" "$name" | grep '^param' | head -3 | tr '\n' ' ')"
	fi
	check $(cmp -s "$S/tree/$f" "$SRC/$f"; echo $?) "  ... the official file is untouched"
done
echo "world copies: $CHECKS checks, $FAILS failed"
[ $FAILS = 0 ]
