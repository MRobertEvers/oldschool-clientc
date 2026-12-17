#!/usr/bin/env bash
#
# Build the deploy package for Linux the way the live host does, in the
# builder image, so the host needs no toolchain of its own:
#
#   python3 tools/deploy/build_package.py --server-cache
#
# with --world TORIRS_WORLD, which .env.example sets to build_package.py's own
# default, the current revision. That is the live world: the current revision's cache and the live layout
# (pack/torirs) built by `torirspack build` into one stamped pair, the five
# servers, torirsd and torirsd.ini, the browser client, the slice of the
# content the server opens (docs/WEB_SERVERS.md, docs/PACK_REVCONFIG.md "The
# live world is its own pack revconfig", the live build command).
#
#   ./build-package.sh [REPO] [STAGE] [-- more build_package.py arguments]
#
# Defaults come from .env beside this script (TORIRS_WORLD, TORIRS_REPO,
# TORIRS_STAGE, TORIRS_PACKAGE_ARGS). The package is staged as
# STAGE/torirs-<world>/; then
#
#   ./sync-payload.sh && docker compose restart
#
# puts it under the running container. The image is not rebuilt and does not
# need to be -- it holds no binary (see Dockerfile).
#
# REPO is a Linux checkout of its own, like the live host's: a plain clone
# (not a worktree or a --shared clone, whose .git points outside the one
# directory mounted here) with OSRS-Content checked out and the revision's
# cache (cache.<world>/, which git does not carry) at its root. Not a Windows
# checkout under /mnt/c: its src/build* hold MinGW objects that build_package.py
# would link into a Linux binary, and every file read crosses the 9p mount.
set -euo pipefail

HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
# shellcheck disable=SC1091
[ -f "$HERE/.env" ] && set -a && . "$HERE/.env" && set +a

say() { printf 'build-package: %s\n' "$*"; }
die() { printf 'build-package: %s\n' "$*" >&2; exit 1; }

REPO=${TORIRS_REPO:-}
STAGE=${TORIRS_STAGE:-}
if [ $# -gt 0 ] && [ "$1" != "--" ]; then REPO=$1; shift; fi
if [ $# -gt 0 ] && [ "$1" != "--" ]; then STAGE=$1; shift; fi
[ "${1:-}" = "--" ] && shift
JOBS=${TORIRS_BUILD_JOBS:-$(nproc)}
WORLD=${TORIRS_WORLD:-}

[ -n "$WORLD" ] || die "no world: set TORIRS_WORLD in .env"
[ -n "$REPO" ] || die "no repo path: pass one, or set TORIRS_REPO in .env"
REPO=$(cd "$REPO" && pwd) || die "$REPO does not exist"
[ -f "$REPO/tools/deploy/build_package.py" ] || die "$REPO does not look like the repo"
[ -d "$REPO/OSRS-Content/osrs-content" ] || die "$REPO/OSRS-Content is not checked out (git submodule update --init OSRS-Content)"
case "$REPO" in
    /mnt/*) die "$REPO is a Windows drive: build from a Linux clone of its own (see the top of this script)" ;;
esac
[ -d "$REPO/.git" ] || die "$REPO/.git is not a directory (a worktree?): build from a plain clone"
[ -n "$STAGE" ] || die "no stage directory: pass one, or set TORIRS_STAGE in .env"
mkdir -p "$STAGE"
STAGE=$(cd "$STAGE" && pwd)

say "building the builder image"
docker build -f "$HERE/Dockerfile.builder" -t torirs-builder:latest "$HERE"

# As the caller's uid, so the repo's objects and the stage stay the caller's.
# HOME is somewhere writable for that uid; EM_CACHE keeps emscripten's ports
# and sysroot in the repo's build/, built once and reused by the next package.
# ${TORIRS_PACKAGE_ARGS} is word-split on purpose: it is a list of arguments
# (e.g. --gate https://torirs.example.com --auth oauth --ws-host torirs.example.com).
say "build_package.py --server-cache --world $WORLD in $REPO -> $STAGE (-j$JOBS)"
# shellcheck disable=SC2086
docker run --rm \
    -v "$REPO":/repo \
    -v "$STAGE":/stage \
    -w /repo \
    -u "$(id -u):$(id -g)" \
    -e HOME=/tmp \
    -e EM_CACHE=/repo/build/emcache \
    torirs-builder:latest \
    python3 tools/deploy/build_package.py --server-cache --world "$WORLD" \
        --out /stage --no-zip -j "$JOBS" ${TORIRS_PACKAGE_ARGS:-} "$@"

# The package the build staged, checked rather than assumed.
PKG=$STAGE/torirs-$WORLD
[ -f "$PKG/torirsd.ini" ] || die "no $PKG/torirsd.ini after the build"
head -c 4 "$PKG/bin/torirsd" | grep -q $'\x7fELF' || die "$PKG/bin/torirsd is not an ELF binary"
say "staged $PKG:"
sed 's/^/    /' "$PKG/VERSION.txt"
say "done -- './sync-payload.sh && docker compose restart' to run it"
