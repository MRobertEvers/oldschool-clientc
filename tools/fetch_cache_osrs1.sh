#!/usr/bin/env bash
# Put Jagex OldSchool revision 1 (OS1, the February 2013 launch build) dat2/idx
# at $REPO/cache.osrs1: OpenRS2 #241 (docs/PACK_REVCONFIG.md, "A second
# revision: OS1"). test-os1-torirsserver serves it. The dat2's size names the
# cache, as in fetch_cache_osrs243.sh.
set -euo pipefail
ROOT="${1:-$(cd "$(dirname "$0")/.." && pwd)}"
DEST="$ROOT/cache.osrs1"
DAT2="$DEST/main_file_cache.dat2"
DAT2_SIZE=42270741
if [[ -f "$DAT2" ]]; then
	sz=$(wc -c <"$DAT2" | tr -d ' ')
	if [[ "$sz" -eq "$DAT2_SIZE" && -s "$DEST/xteas.json" ]]; then
		echo "cache.osrs1 already present ($sz bytes, with xteas.json)"
		exit 0
	fi
	if [[ -z "${CACHE_OSRS1_URL:-}" ]]; then
		echo "cache.osrs1 is another cache ($sz bytes, want $DAT2_SIZE); fetching #241 over it"
	fi
fi
URL="${CACHE_OSRS1_URL:-https://archive.openrs2.org/caches/runescape/241/disk.zip}"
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
# OS1's map squares are XTEA-encrypted: the keys are OpenRS2's export for the
# same cache (#241), turned into xteas.json by 3rd/rscache/tools/xteas_from_openrs2.py,
# which checks each key against this store and writes the 145 loc files
# OpenRS2 has no key for (stored plain) as zero keys. Without xteas.json every
# encrypted map group reads as missing and `cachepack exact` fails; with the raw
# export alone the 145 plain squares have no entry and the library refuses them.
KEYS_URL="${CACHE_OSRS1_KEYS_URL:-https://archive.openrs2.org/caches/runescape/241/keys.json}"
if [[ ! -s "$DEST/xteas.json" ]]; then
	if [[ ! -s "$DEST/openrs2_keys.json" ]]; then
		echo "fetching $KEYS_URL"
		curl -fL --retry 5 --retry-delay 4 -o "$DEST/openrs2_keys.json" "$KEYS_URL"
	fi
	python3 "$ROOT/3rd/rscache/tools/xteas_from_openrs2.py" "$DEST"
fi
