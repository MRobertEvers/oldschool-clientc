#!/bin/sh
# A folder to be copied onto a Windows machine, for a trial:   v4/platform/win32/make_trial.sh FOLDER
#
# In it are both lanes' programs, stripped, and what the client of revision 289 reads. It builds both lanes first.
# It writes over what it made there before, and takes nothing away. The same programs with their debug information go
# into FOLDER_debug_info, for name_crash.sh: they stay here.
set -eu
[ $# -eq 1 ] || { echo "usage: make_trial.sh FOLDER"; exit 2; }
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../.." && pwd)
FOLDER=$1
make -C "$HERE" -j3 LANE=win32 check-image
make -C "$HERE" -j3 LANE=win64 check-image
mkdir -p "$FOLDER/manifests" "${FOLDER}_debug_info"
# The two that the manifest names, and no other.
for file in rs289lc/client_revconfig_rs289lc.ini rs245_2lc/client_revconfig_rs245_2lc_ui.ini; do
    mkdir -p "$FOLDER/revconfig/$(dirname "$file")"
    cp "$ROOT/revconfig/$file" "$FOLDER/revconfig/$file"
done
for name in torirs4 machine_test; do
    cp "$ROOT/v4/build/win32/$name.exe" "${FOLDER}_debug_info/${name}_32.exe"
    cp "$ROOT/v4/build/win64/$name.exe" "${FOLDER}_debug_info/${name}_64.exe"
    i686-w64-mingw32-strip -o "$FOLDER/${name}_32.exe" "$ROOT/v4/build/win32/$name.exe"
    x86_64-w64-mingw32-strip -o "$FOLDER/${name}_64.exe" "$ROOT/v4/build/win64/$name.exe"
done
# With the line ends of Windows: Notepad on XP shows none else, and its cmd.exe may stumble.
for file in START_HERE.txt run_tests.bat server.txt manifests/289_template.ini; do
    awk '{ printf "%s\r\n", $0 }' "$HERE/trial/$file" > "$FOLDER/$file"
done
du -sh "$FOLDER"
