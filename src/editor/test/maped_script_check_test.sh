#!/bin/sh
# The Check job's tool (editor/builder/builder_ssc_main.c) end to end over a
# SYNTHETIC tree with a stand-in sscompile (no OSRS-Content, no compiler):
# an unsaved script the server left in <work>/puts is staged over the tree's
# and its error is a job line with the stage-relative path; the put is gone
# afterwards; the next run reads the disk's script again and is clean; a work
# dir inside the content tree is refused. Then a WORLD (--world): the tree's
# walk never enters its `.revision` folder, so a broken script of the world's
# own is not compiled; with --world the tool compiles exactly the world's
# script.packsources, with the world's packs, and its error is a job line; the
# stage holds exactly the files the world's lists name (the dbtable a record
# list names from configs/ included: before 2026-12-14 it was not under the
# stage and no column resolved); an unsaved put over a world script is staged
# where the list reads it; a file under the world's own folders no list names
# is a warning ("in no revconfig") and a list line whose file is gone an
# error; a world with no script.packsources is refused.
#
#   maped_script_check_test.sh <maped_script_check> <scratch-dir> [<sh_script_exe>]
#
# The third argument, on Windows: a program that runs the script named like
# itself without .exe (platform/test/sh_script_exe.c), copied beside the fake
# so the tool starts an .exe, as CreateProcess needs.
set -u
tool="$1"
t="$2"
shim="${3:-}"
fails=0
checks=0

check() {
    checks=$((checks + 1))
    if [ "$1" != 0 ]; then
        fails=$((fails + 1))
        echo "FAIL: $2"
    fi
}

rm -rf "$t"
mkdir -p "$t/content/server/scripts/osrs243/areas/x/scripts" "$t/content/pack/t" "$t/content/configs/t" \
    "$t/work/puts/osrs243/areas/x/scripts"
# The tree's pack folder is its revision's, pack/<rev_name>/ (meta.ini).
printf '[cache]\nrev_name = t\n' > "$t/content/meta.ini"
printf '[opnpc1,hans]\nmes("a");\n' > "$t/content/server/scripts/osrs243/areas/x/scripts/hans.rs2"
printf '[opnpc1,hans]\nmes2("a");\n' > "$t/work/puts/osrs243/areas/x/scripts/hans.rs2"
# The revision is checked as a world: exactly what its list names.
printf 'server/scripts/osrs243/areas/x/scripts/hans.rs2\n' > "$t/content/pack/t/script.packsources"
cat > "$t/fake_sscompile" <<'EOF'
#!/bin/sh
# sscompile --sources <list> --content-root <root>: an error for every `mes2`
# in the list's `.rs2` lines, each read under <root> (the --src walk is kept
# in the stand-in only to show the tool never uses it).
# Every argument is kept in <stage's parent>/args for the test.
src=""; sources=""; root=""
args="$*"
while [ $# -gt 0 ]; do
    case "$1" in
        --src) src=$2; shift ;;
        --sources) sources=$2; shift ;;
        --content-root) root=$2; shift ;;
    esac
    shift
done
if [ -n "$sources" ]; then
    echo "$args" > "$root/args"
    files=$(grep '\.rs2$' "$sources" | grep -v '^//' | sed "s#^#$root/#")
else
    echo "$args" > "$src/../args"
    files=$(find "$src" -name '*.rs2' | while read -r f; do
        d=$(dirname "$f"); marked=0
        while [ "$d" != "$src" ]; do [ -e "$d/.revision" ] && marked=1; d=$(dirname "$d"); done
        [ $marked = 0 ] && echo "$f"; done)
fi
bad=0; n=0
for f in $files; do
    n=$((n + 1))
    if grep -q mes2 "$f"; then echo "$f:2: unknown command mes2"; bad=1; fi
done
echo "sscompile: $n compiled, 0 reused"
exit $bad
EOF
chmod +x "$t/fake_sscompile"
ssc="$t/fake_sscompile"
if [ -n "$shim" ]; then
    cp "$shim" "$t/fake_sscompile.exe"
    ssc="$t/fake_sscompile.exe"
fi

out=$("$tool" "$ssc" "$t/content" "$t/work")
code=$?
[ "$code" = 1 ]
check $? "an unsaved script with an error exits 1 (exit $code)"
echo "$out" | grep -qx 'osrs243/areas/x/scripts/hans.rs2:2: unknown command mes2'
check $? "its error is a line with the stage-relative path"
grep -q -- "--sources $t/work/world_t/pack/t/script.packsources " "$t/work/world_t/args"
check $? "the revision compiles its list (staged under its root), never a walk"
echo "$out" | grep -qx 'check: 1 unsaved script(s) over the stage'
check $? "the put is said"
echo "$out" | tail -n 1 | grep -q '^check: 1 error(s), 0 warning(s), '
check $? "the last line is the summary"
[ -z "$(find "$t/work/puts" -type f)" ]
check $? "the put is gone once staged"

out=$("$tool" "$ssc" "$t/content" "$t/work")
code=$?
[ "$code" = 0 ]
check $? "the next run reads the disk's script and is clean (exit $code)"
echo "$out" | tail -n 1 | grep -q '^check: ok, '
check $? "and says ok"

out=$("$tool" "$ssc" "$t/content" "$t/content/work")
code=$?
[ "$code" = 2 ]
check $? "a work dir inside the content tree is refused (exit $code)"
echo "$out" | grep -q 'inside the content tree'
check $? "and says why"
[ ! -e "$t/content/work" ]
check $? "and nothing is written there"

# ---- a world ----
mkdir -p "$t/content/server/scripts/tw/x/scripts" "$t/content/pack/tw" "$t/content/configs/tw" \
    "$t/work/puts/tw/x/scripts"
echo tw > "$t/content/server/scripts/tw/.revision"
echo tw > "$t/content/configs/tw/.revision"
printf '[proc,tw_x]\nmes2("world");\n' > "$t/content/server/scripts/tw/x/scripts/x.rs2"
printf '[t]\ncolumn=a,int\n' > "$t/content/configs/tw/t.dbtable"
# Every list a world has, empty but for the two this test names files in.
for l in spawn underlay overlay idk inv loc enum npc obj param seq spotanim varbit varp varc hitsplat \
    healthbar struct mapelement dbrow; do
    printf '// nothing\n' > "$t/content/pack/tw/$l.packsources"
done
printf '// tw compiles the official script, then its own.\nserver/scripts/osrs243/areas/x/scripts/hans.rs2\nserver/scripts/tw/x/scripts/x.rs2\n' \
    > "$t/content/pack/tw/script.packsources"
printf 'configs/tw/t.dbtable\n' > "$t/content/pack/tw/dbtable.packsources"

out=$("$tool" "$ssc" "$t/content" "$t/work")
code=$?
[ "$code" = 0 ]
check $? "without --world only the revision's list is compiled, not the world's script: clean (exit $code)"

out=$("$tool" "$ssc" "$t/content" "$t/work" --world tw --pack "$t/content/pack/t" \
    --pack "$t/content/configs/tw")
code=$?
[ "$code" = 1 ]
check $? "with --world tw the world's own broken script is compiled and fails (exit $code)"
echo "$out" | grep -qx 'tw/x/scripts/x.rs2:2: unknown command mes2'
check $? "its error is a line relative to server/scripts"
echo "$out" | grep -q "^check: world tw: compiling exactly $t/content/pack/tw/script.packsources"
check $? "the job says which list it compiles"
grep -q -- "--sources $t/work/world_tw/pack/tw/script.packsources " "$t/work/world_tw/args"
check $? "sscompile is given the world's script.packsources, staged under its root"
cmp -s "$t/content/pack/tw/dbtable.packsources" "$t/work/world_tw/pack/tw/dbtable.packsources"
check $? "with the record lists beside it"
grep -q -- "--content-root $t/work/world_tw " "$t/work/world_tw/args"
check $? "read under the world's stage, never the content tree"
grep -q -- "--pack $t/content/pack/t --pack $t/content/configs/tw" "$t/work/world_tw/args"
check $? "against the world's packs, in order"
# The tool resolves the tree; Git Bash's pwd -W says it the way a Windows
# program does (C:/...), pwd -P elsewhere.
real_content="$(cd "$t/content" && { pwd -W 2>/dev/null || pwd -P; })"
grep -q -- "--component-root $real_content" "$t/work/world_tw/args"
check $? "with the tree's interfaces"
echo "$out" | grep -q 'osrs243/areas/x/scripts/hans.rs2'
check $((1 - $?)) "the official script, fixed on disk, is compiled clean"
[ -f "$t/work/world_tw/configs/tw/t.dbtable" ]
check $? "the dbtable dbtable.packsources names is staged under the world root, where the list's line reads it"
echo "$out" | grep -q 'check: world tw: its lists checked against its own folders (0 error(s))'
check $? "the world's lists are checked: nothing wrong"

printf '[proc,tw_x]\nmes("world");\n' > "$t/work/puts/tw/x/scripts/x.rs2"
out=$("$tool" "$ssc" "$t/content" "$t/work" --world tw --pack "$t/content/pack/t")
code=$?
[ "$code" = 0 ]
check $? "an unsaved fix of the world's script is staged where the list reads it (exit $code)"
echo "$out" | grep -qx 'check: 1 unsaved script(s) over the stage'
check $? "and is said"

# A file of the world's that no list names, and a list line whose file is gone.
printf '[proc,tw_y]\nmes("y");\n' > "$t/content/server/scripts/tw/x/scripts/y.rs2"
printf 'server/scripts/tw/x/scripts/z.rs2\n' >> "$t/content/pack/tw/script.packsources"
out=$("$tool" "$ssc" "$t/content" "$t/work" --world tw --pack "$t/content/pack/t")
code=$?
[ "$code" = 1 ]
check $? "a list line whose file is gone fails the Check (exit $code)"
echo "$out" | grep -q '^pack/tw/script.packsources:4: server/scripts/tw/x/scripts/z.rs2 does not exist'
check $? "it is an error at the list's line"
echo "$out" | grep -q '^server/scripts/tw/x/scripts/y.rs2:1: warning: in no revconfig: pack/tw/script.packsources does not name it'
check $? "a file of the world's own no list names is a warning: in no revconfig"
printf '// unlisted: server/scripts/tw/x/scripts/y.rs2 kept for a later quest\n' >> "$t/content/pack/tw/script.packsources"
out=$("$tool" "$ssc" "$t/content" "$t/work" --world tw --pack "$t/content/pack/t")
echo "$out" | grep -q 'y.rs2:1: warning: in no revconfig'
check $((1 - $?)) "a list's // unlisted: line says the file is meant: no warning"

out=$("$tool" "$ssc" "$t/content" "$t/work" --world nope --pack "$t/content/pack/t")
code=$?
[ "$code" = 2 ]
check $? "a world with no script.packsources is refused (exit $code)"
echo "$out" | grep -q 'has no .*pack/nope/script.packsources'
check $? "and says which list is missing"

echo "maped_script_check_test: $checks checks, $fails failed"
[ "$fails" = 0 ]
