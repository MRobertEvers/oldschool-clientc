#!/usr/bin/env bash
#
# Copy the staged package (build-package.sh) into the deployment the container
# runs, the way the live host's deploy.sh copies its stage into its live
# directory: everything but saves/ and logs/.
#
#   ./sync-payload.sh            # uses .env
#
# Run it after build-package.sh, then `docker compose restart`.
#
# Why the container does not run the stage itself: build_package.py deletes
# its stage and builds it again from nothing, for minutes, and a world running
# from it would lose its files under it. The deployment is a separate copy
# that changes only here, in one rsync, while the world is restarted right
# after.
#
# Both are on the distro's own disk, never /mnt/c. /mnt/c is a 9p mount and the
# world's boot reads a great many small files: measured on the Windows box,
# same binaries, same content, a payload on /mnt/c had not finished booting
# after 8 minutes; on ext4 it booted in seconds.
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck disable=SC1091
[ -f "$HERE/.env" ] && set -a && . "$HERE/.env" && set +a

say() { printf 'sync-payload: %s\n' "$*"; }
die() { printf 'sync-payload: %s\n' "$*" >&2; exit 1; }

WORLD=${TORIRS_WORLD:-}
STAGE=${TORIRS_STAGE:-}
DST=${TORIRS_DEPLOY_ROOT:-}
[ -n "$WORLD" ] || die "no world: set TORIRS_WORLD in .env"
[ -n "$STAGE" ] || die "no stage: set TORIRS_STAGE in .env"
[ -n "$DST" ] || die "no deployment root: set TORIRS_DEPLOY_ROOT in .env"
command -v rsync >/dev/null 2>&1 || die "rsync is not installed (apt-get install rsync)"

SRC=$STAGE/torirs-$WORLD
[ -f "$SRC/torirsd.ini" ] || die "$SRC has no torirsd.ini: not a finished package -- run build-package.sh"
# compose.yaml mounts cache.$WORLD read-write by this name.
[ -f "$SRC/cache.$WORLD/main_file_cache.dat2" ] || die "$SRC has no cache.$WORLD/"
head -c 4 "$SRC/bin/torirsd" | grep -q $'\x7fELF' || die "$SRC/bin/torirsd is not a Linux binary"

mkdir -p "$DST"

# saves/ and logs/ are excluded deliberately: they are bind-mounted over the
# top of this tree from TORIRS_SAVES_DIR and TORIRS_LOGS_DIR, so copying them
# here would only create a second, stale set that nothing reads and everyone
# mistakes for the real one.
say "$SRC -> $DST"
rsync -a --delete \
      --exclude '/saves/' \
      --exclude '/logs/' \
      "$SRC/" "$DST/"

# The two bind mounts land INSIDE this tree, and the tree is mounted read-only,
# so the mountpoints have to exist here already: runc cannot mkdir them under a
# read-only parent and fails the container with "create mountpoint ...:
# read-only file system", which names the saves path and reads like a
# permissions problem rather than a missing directory.
mkdir -p "$DST/saves" "$DST/logs"

say "payload is $(du -sh "$DST" | cut -f1):"
sed 's/^/    /' "$DST/VERSION.txt"
say "done -- 'docker compose restart' to run it"
