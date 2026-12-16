#!/bin/sh
# The Check job's tool (editor/builder/builder_ssc_main.c) end to end over a
# SYNTHETIC tree with a stand-in sscompile (no OSRS-Content, no compiler):
# an unsaved script the server left in <work>/puts (by its content path) is
# staged over the tree's and its error is a job line with its content path
# (the stage mirrors the content tree's paths); the put is gone
# afterwards; the next run reads the disk's script again and is clean; a work
# dir inside the content tree is refused. Then a WORLD (--world): the tree's
# list never names the world's own script, so a broken script of the world's
# own is not compiled; with --world the tool compiles exactly the world's
# script.packsources, with the world's packs, and its error is a job line; the
# stage holds exactly the files the world's lists name (the dbtable a record
# list names included, so its columns resolve); an unsaved put over a world
# script is staged where the list reads it; a file in the world's own place
# (scripts/<feature>/<world>/) no list names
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
mkdir -p "$t/content/scripts/areas/area_x/t" "$t/content/pack/t" "$t/work/puts/scripts/areas/area_x/t"
# The tree's pack folder is its revision's, pack/<rev_name>/ (meta.ini); its
# worlds are the revision t and the world tw.
printf '[cache]\nrev_name = t\n\n[worlds]\nlist = t tw\n' > "$t/content/meta.ini"
printf '[opnpc1,hans]\nmes("a");\n' > "$t/content/scripts/areas/area_x/t/hans.rs2"
printf '[opnpc1,hans]\nmes2("a");\n' > "$t/work/puts/scripts/areas/area_x/t/hans.rs2"
# The revision is checked as a world: exactly what its list names.
printf 'scripts/areas/area_x/t/hans.rs2\n' > "$t/content/pack/t/script.packsources"
cat > "$t/fake_sscompile" <<'EOF'
#!/bin/sh
# sscompile --sources <list> --content-root <root>: an error for every `mes2`
# in the list's `.rs2` lines, each read under <root>.
# Every argument is kept in <stage's parent>/args for the test.
sources=""; root=""
args="$*"
while [ $# -gt 0 ]; do
    case "$1" in
        --sources) sources=$2; shift ;;
        --content-root) root=$2; shift ;;
    esac
    shift
done
[ -n "$sources" ] || { echo "the stand-in sscompile reads only --sources" >&2; exit 3; }
echo "$args" > "$root/args"
files=$(grep '\.rs2$' "$sources" | grep -v '^//' | sed "s#^#$root/#")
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
echo "$out" | grep -qx 'scripts/areas/area_x/t/hans.rs2:2: unknown command mes2'
check $? "its error is a line with the script's content path"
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
mkdir -p "$t/content/scripts/areas/area_x/tw" "$t/content/pack/tw" "$t/work/puts/scripts/areas/area_x/tw"
printf '[proc,tw_x]\nmes2("world");\n' > "$t/content/scripts/areas/area_x/tw/x.rs2"
printf '[t]\ncolumn=a,int\n' > "$t/content/scripts/areas/area_x/tw/t.dbtable"
# Every list a world has, empty but for the two this test names files in.
for l in spawn underlay overlay idk inv loc enum npc obj param seq spotanim varbit varp varc hitsplat \
    healthbar struct mapelement dbrow; do
    printf '// nothing\n' > "$t/content/pack/tw/$l.packsources"
done
printf '// tw compiles the revision script, then its own.\nscripts/areas/area_x/t/hans.rs2\nscripts/areas/area_x/tw/x.rs2\n' \
    > "$t/content/pack/tw/script.packsources"
printf 'scripts/areas/area_x/tw/t.dbtable\n' > "$t/content/pack/tw/dbtable.packsources"

out=$("$tool" "$ssc" "$t/content" "$t/work")
code=$?
[ "$code" = 0 ]
check $? "without --world only the revision's list is compiled, not the world's script: clean (exit $code)"

out=$("$tool" "$ssc" "$t/content" "$t/work" --world tw --pack "$t/content/pack/tw")
code=$?
[ "$code" = 1 ]
check $? "with --world tw the world's own broken script is compiled and fails (exit $code)"
echo "$out" | grep -qx 'scripts/areas/area_x/tw/x.rs2:2: unknown command mes2'
check $? "its error is a line with the script's content path"
echo "$out" | grep -q "^check: world tw: compiling exactly $t/content/pack/tw/script.packsources"
check $? "the job says which list it compiles"
grep -q -- "--sources $t/work/world_tw/pack/tw/script.packsources " "$t/work/world_tw/args"
check $? "sscompile is given the world's script.packsources, staged under its root"
cmp -s "$t/content/pack/tw/dbtable.packsources" "$t/work/world_tw/pack/tw/dbtable.packsources"
check $? "with the record lists beside it"
grep -q -- "--content-root $t/work/world_tw " "$t/work/world_tw/args"
check $? "read under the world's stage, never the content tree"
grep -q -- "--pack $t/content/pack/tw" "$t/work/world_tw/args"
check $? "against the world's own pack folder (its id tables)"
# The tool resolves the tree; Git Bash's pwd -W says it the way a Windows
# program does (C:/...), pwd -P elsewhere.
real_content="$(cd "$t/content" && { pwd -W 2>/dev/null || pwd -P; })"
grep -q -- "--component-root $real_content" "$t/work/world_tw/args"
check $? "with the tree's interfaces"
echo "$out" | grep -q 'scripts/areas/area_x/t/hans.rs2'
check $((1 - $?)) "the revision's script, fixed on disk, is compiled clean"
[ -f "$t/work/world_tw/scripts/areas/area_x/tw/t.dbtable" ]
check $? "the dbtable dbtable.packsources names is staged under the world root, where the list's line reads it"
echo "$out" | grep -q 'check: world tw: its lists checked against its own folders (0 error(s))'
check $? "the world's lists are checked: nothing wrong"

printf '[proc,tw_x]\nmes("world");\n' > "$t/work/puts/scripts/areas/area_x/tw/x.rs2"
out=$("$tool" "$ssc" "$t/content" "$t/work" --world tw --pack "$t/content/pack/t")
code=$?
[ "$code" = 0 ]
check $? "an unsaved fix of the world's script is staged where the list reads it (exit $code)"
echo "$out" | grep -qx 'check: 1 unsaved script(s) over the stage'
check $? "and is said"

# A file of the world's that no list names, and a list line whose file is gone.
printf '[proc,tw_y]\nmes("y");\n' > "$t/content/scripts/areas/area_x/tw/y.rs2"
printf 'scripts/areas/area_x/tw/z.rs2\n' >> "$t/content/pack/tw/script.packsources"
out=$("$tool" "$ssc" "$t/content" "$t/work" --world tw --pack "$t/content/pack/t")
code=$?
[ "$code" = 1 ]
check $? "a list line whose file is gone fails the Check (exit $code)"
echo "$out" | grep -q '^pack/tw/script.packsources:4: scripts/areas/area_x/tw/z.rs2 does not exist'
check $? "it is an error at the list's line"
echo "$out" | grep -q '^scripts/areas/area_x/tw/y.rs2:1: warning: in no revconfig: pack/tw/script.packsources does not name it'
check $? "a file of the world's own no list names is a warning: in no revconfig"
printf '// unlisted: scripts/areas/area_x/tw/y.rs2 kept for a later quest\n' >> "$t/content/pack/tw/script.packsources"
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
