#!/bin/sh
# What stands under "where:" in a report of a crash on Windows, with names:
#
#   v4/platform/win32/name_crash.sh died-123-456.txt v4/build/win32/torirs4.exe
#
# The .exe is the one of that very build, with its debug information.
set -eu
[ $# -eq 2 ] || { echo "usage: name_crash.sh <died-*.txt> <torirs4.exe with debug information>"; exit 2; }
if i686-w64-mingw32-objdump -f "$2" | grep -q pei-i386; then PREFIX=i686-w64-mingw32-; else PREFIX=x86_64-w64-mingw32-; fi
BASE=0x$("${PREFIX}objdump" -p "$2" | awk '$1 == "ImageBase" { print $2 }')
tr -d '\r' <"$1" | while IFS= read -r line; do
    case $line in
    *torirs4*.exe+0x* | *machine_test*.exe+0x*)
        at=$(printf '0x%x' $((BASE + ${line##*+})))
        printf '%s  %s\n' "$line" "$("${PREFIX}addr2line" -f -i -s -e "$2" "$at" | paste -s -d ' ' -)"
        ;;
    *) printf '%s\n' "$line" ;;
    esac
done
