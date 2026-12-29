#!/bin/sh
# statics.sh <binutils prefix> <32-bit client .exe>: how much memory of its own the image has,
# .data and .bss, held against STATIC_MB. Windows counts every byte of them as the process's
# from its start, touched or not: what one feature needs is allocated when that is used.
#
# STATIC_MB is what the client has today and a little. Lower it with every saving.
set -eu
STATIC_MB=${STATIC_MB:-1.55}

[ $# -eq 2 ] || { echo "usage: statics.sh <i686-w64-mingw32-> <client.exe>"; exit 2; }
"$1objdump" -h "$2" | awk '$2 == ".data" || $2 == ".bss" { print $3 }' | {
    sum=0
    while read -r hex; do sum=$((sum + 0x$hex)); done
    [ "$sum" -gt 0 ] || { echo "check-mem64-statics: FAIL: no .data or .bss in $2"; exit 1; }
    awk -v sum="$sum" -v most="$STATIC_MB" 'BEGIN { mb = sum / 1048576; ok = mb <= most
        printf "check-mem64-statics: %s: %.2f MB of .data and .bss, %.2f allowed\n", ok ? "PASS" : "FAIL", mb, most; exit !ok }'
} || {
    echo "The largest:"
    "$1nm" -S --size-sort "$2" | awk '$3 ~ /[bBdD]/ { print $2, $4 }' | tail -12
    exit 1
}
