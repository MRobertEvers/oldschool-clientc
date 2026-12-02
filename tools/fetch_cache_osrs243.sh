#!/usr/bin/env bash
# Put Jagex OSRS 243 dat2/idx at $REPO/cache.osrs243.
# OpenRS2 #2778 is the 2026-12-01 10:15 UTC b243 cache (#2777, 2026-11-25, was
# the first 243 cache taken). The dat2's size names the cache: a cache.osrs243
# of another size is an older 243 cache, and the tree's configs and scripts no
# longer describe it.
set -euo pipefail
ROOT="${1:-$(cd "$(dirname "$0")/.." && pwd)}"
DEST="$ROOT/cache.osrs243"
DAT2="$DEST/main_file_cache.dat2"
DAT2_SIZE=253905880
if [[ -f "$DAT2" ]]; then
	sz=$(wc -c <"$DAT2" | tr -d ' ')
	if [[ "$sz" -eq "$DAT2_SIZE" ]]; then
		echo "cache.osrs243 already present ($sz bytes)"
		exit 0
	fi
	if [[ -z "${CACHE_OSRS243_URL:-}" ]]; then
		echo "cache.osrs243 is another 243 cache ($sz bytes, want $DAT2_SIZE); fetching #2778 over it"
	fi
fi
URL="${CACHE_OSRS243_URL:-https://archive.openrs2.org/caches/runescape/2778/disk.zip}"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
echo "fetching $URL"
curl -fL --retry 5 --retry-delay 4 -o "$TMP/disk.zip" "$URL"
python3 - <<PY
import zipfile, pathlib, shutil, sys
tmp = pathlib.Path("$TMP")
out = tmp / "out"
out.mkdir()
with zipfile.ZipFile(tmp / "disk.zip") as z:
    z.extractall(out)
hits = list(out.rglob("main_file_cache.dat2"))
if not hits:
    sys.exit("disk.zip has no main_file_cache.dat2")
src = hits[0].parent
dst = pathlib.Path("$DEST")
dst.mkdir(parents=True, exist_ok=True)
for p in dst.glob("main_file_cache.*"):
    p.unlink()
for p in src.glob("main_file_cache.*"):
    shutil.copy2(p, dst / p.name)
print("installed", dst, "dat2", (dst / "main_file_cache.dat2").stat().st_size)
PY
