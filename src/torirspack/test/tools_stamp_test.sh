#!/bin/sh
# tools_stamp_test.sh <torirspack> <scratch dir>
#
# `torirspack tools-stamp` reads the list make writes: every source on one line,
# hundreds of kilobytes of it. Each path must be stamped whole, wherever in the
# line it falls: one that was cut in two is two files that are not there, and an
# edit to the real one is never seen. So: a list far longer than one read, then
# each source edited in turn must make tools-check say stale.
set -eu
tool=$1
dir=$2
count=150
rm -rf "$dir"
mkdir -p "$dir/src"
root=$(cd "$dir" && pwd -P)
i=0
while [ $i -lt $count ]; do
    echo a > "$root/src/a_source_file_with_a_long_enough_name_$i.c"
    i=$((i + 1))
done
# Long before the stamp: a source written within 2 s of it counts as stale.
old=202001010000
touch -t $old "$root"/src/*.c
echo "$root"/src/*.c > "$dir/tools.list"

"$tool" tools-stamp "$dir/tools.stamp" "$dir/tools.list" > /dev/null
stamped=$(grep -c '^F [0-9]' "$dir/tools.stamp")
lines=$(grep -c '^F ' "$dir/tools.stamp")
[ "$stamped" = $count ] && [ "$lines" = $count ] || {
    echo "tools_stamp_test: FAIL: $stamped of $count sources stamped, in $lines rows"; exit 1; }
"$tool" tools-check "$dir/tools.stamp" > /dev/null || {
    echo "tools_stamp_test: FAIL: untouched sources are not fresh"; exit 1; }
for f in "$root"/src/*.c; do
    echo b >> "$f"
    if "$tool" tools-check "$dir/tools.stamp" > /dev/null; then
        echo "tools_stamp_test: FAIL: an edit to $f is not seen"; exit 1
    fi
    echo a > "$f"
    touch -t $old "$f"
    "$tool" tools-stamp "$dir/tools.stamp" "$dir/tools.list" > /dev/null
done
echo "tools_stamp_test: $count sources, all stamped and watched"
