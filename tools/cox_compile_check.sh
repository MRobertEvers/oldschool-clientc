#!/bin/sh
# Compile the server scripts with ONLY the Chambers of Xeric work applied, so a
# failure is attributable.
#
# Why this exists
# ---------------
# This content tree is edited by more than one session at a time. A plain
# `make -C src torirsserver-scripts` therefore fails for reasons that have nothing to
# do with your change: during one CoX session the first error moved between
# `quest_troll.rs2:177`, `quest_troll.rs2:268`, `combat.rs2:354` and
# `flamtaer_temple.rs2:2` on identical CoX input, every one of them in a file
# with a modification timestamp inside that session's own window.
#
# `sscompile` stops at the FIRST error, so somebody else's in-flight edit hides
# whether your files are clean. This script builds a throwaway copy of the tree
# with every other session's script edits reverted to HEAD, leaving the CoX
# package as the only working-tree change.
#
# What it does NOT do
# -------------------
# It does not revert `pack/<rev>/*.names`. Those are shared name tables: reverting them
# to HEAD drops names that scripts already committed against them use, which
# breaks unrelated content (agilityarena, tbwt). The copy keeps the
# working-tree tables, so a residual error in someone else's *committed*
# script is expected and is not yours.
#
# How to read the result
# ----------------------
# The list is compiled in path order. `minigames/minigame_cox` therefore
# compiles before `quests/`, and an error first reported outside minigame_cox
# means the CoX files passed. Do not take that on faith — run with `--selftest`, which appends
# a deliberately broken proc to a CoX file and checks the compiler reports it.
# A gate that cannot fail is not a gate.
#
# Usage:  tools/cox_compile_check.sh [--selftest]

set -e

ROOT=$(cd "$(dirname "$0")/.." && pwd)
CONTENT="$ROOT/OSRS-Content/osrs-content"
# The tree's own pack folder is its revision's, pack/<rev>/ (meta.ini
# [cache] rev_name); there is no pack/ root.
REV=$(sed -n 's/^rev_name *= *//p' "$CONTENT/meta.ini")
[ -n "$REV" ] || { echo "$CONTENT/meta.ini names no [cache] rev_name" >&2; exit 2; }
WORK="${TMPDIR:-/tmp}/cox-compile-check"
ISO="$WORK/isotree"
OUT="$WORK/out"
PKG="minigames/minigame_cox"

if [ ! -x "$ROOT/src/build_opt/sscompile" ] && [ ! -x "$ROOT/src/build/sscompile" ]; then
    make -C "$ROOT/src" sscompile >/dev/null
fi
SSC="$ROOT/src/build_opt/sscompile"
[ -x "$SSC" ] || SSC="$ROOT/src/build/sscompile"

echo "staging an isolated tree in $WORK"
rm -rf "$ISO"
mkdir -p "$ISO" "$OUT"
# What the world is: every file its lists name (pack/<rev>/*.packsources: the
# scripts, the constants, the records, the spawns), wherever each file is.
# Nothing else is copied: copying the whole content dir would be 1.9G of maps
# and models for no benefit. Components come from `interfaces`, which is why a
# copy without it drops 26,951 components to 351 and produces a cascade of
# bogus "not a symbol" errors; the names come from `pack/`.
INPUTS="$WORK/inputs"
cat "$CONTENT/pack/$REV/"*.packsources | sed 's/^[[:space:]]*//; s/[[:space:]]*$//' \
    | grep -v -e '^$' -e '^//' -e '^;' -e '^#' | sort -u > "$INPUTS"
(cd "$CONTENT" && tar cf - -T "$INPUTS" meta.ini interfaces pack) | (cd "$ISO" && tar xf -)
LIST="$ISO/pack/$REV/script.packsources"

# Files the CoX work owns but which live OUTSIDE the package. Reverting these
# would silently drop the change under test: the points hook lives in the shared
# combat path, and an early version of this script reverted it and then reported
# "compiled clean" without ever having compiled the hook. Keep this list in sync
# with any CoX edit made outside minigame_cox/.
KEEP='minigame_cox|skill_combat/npc_combat\.rs2'

# Every other session's in-flight edit of a file the world's lists name goes
# back to HEAD; a new file one of them added is dropped from the copy and from
# the copy's lists.
reverted=0
for f in $(git -C "$CONTENT" diff --name-only HEAD || true); do
    rel=${f#osrs-content/}
    grep -Fxq "$rel" "$INPUTS" || continue
    echo "$rel" | grep -Eq "$KEEP" && continue
    # Through a temporary: a file HEAD does not have must not be emptied.
    git -C "$CONTENT" show "HEAD:$f" > "$WORK/head.tmp" 2>/dev/null || continue
    mv "$WORK/head.tmp" "$ISO/$rel" && reverted=$((reverted + 1))
done
removed=0
for f in $(git -C "$CONTENT" ls-files --others --exclude-standard || true); do
    rel=${f#osrs-content/}
    grep -Fxq "$rel" "$INPUTS" || continue
    echo "$rel" | grep -Eq "$KEEP" && continue
    rm -f "$ISO/$rel"
    for list in "$ISO/pack/$REV/"*.packsources; do
        grep -Fxv "$rel" "$list" > "$list.tmp" || true
        mv "$list.tmp" "$list"
    done
    removed=$((removed + 1))
done
echo "reverted $reverted in-flight script(s), removed $removed untracked"

# --content-root is the isolated tree; --pack is its own `pack/<rev>/`, whose
# id tables are every name it compiles against.
compile() {
    "$SSC" --sources "$LIST" --out "$OUT" \
        --content-root "$ISO" \
        --pack "$ISO/pack/$REV" 2>&1 | sed "s|$ISO/||"
}

if [ "$1" = "--selftest" ]; then
    target="$ISO/$(grep "$PKG/.*cox_tekton\.rs2\$" "$INPUTS" | head -1)"
    [ -f "$target" ] || { echo "FAIL: the $REV lists name no $PKG cox_tekton.rs2" >&2; exit 1; }
    cp "$target" "$WORK/selftest.bak"
    printf '\n[proc,cox_selftest_deliberate_break]\n~this_proc_does_not_exist;\n' >> "$target"
    echo "--- selftest: with a deliberate error in $PKG ---"
    if compile | grep -q "$PKG"; then
        echo "OK: the compiler reports errors in $PKG, so a clean run means something"
    else
        echo "FAIL: a broken $PKG file produced no $PKG error - this gate proves nothing"
        cp "$WORK/selftest.bak" "$target"
        exit 1
    fi
    cp "$WORK/selftest.bak" "$target"
    echo
fi

echo "--- compile ---"
result=$(compile)
echo "$result" | grep -v '^symbols:' || true
echo "$result" | grep '^symbols:' || true
echo
if echo "$result" | grep -q "$PKG"; then
    echo "RESULT: FAILED in $PKG - this one is yours."
    exit 1
fi
echo "RESULT: $PKG compiled clean."
echo "(Any error above is in another session's committed content, not CoX.)"
