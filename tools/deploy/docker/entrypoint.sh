#!/bin/bash
#
# Run the deploy package the way the live host does: `bin/torirsd torirsd.ini`
# from the package root (the package's run.sh; on the live host, its systemd
# unit). torirsd is the package's own supervisor (src/daemon/torirsd.c, the
# package README "The servers"): it runs the one-shot save migration
# ([before.migrate_saves]), starts the five servers in torirsd.ini's order,
# each answering on its port before the next, and on SIGTERM stops them in
# the reverse order -- the game first, whose logouts hand every character's
# save back to the account server while that is still up. When any server
# exits on its own it stops the rest and exits 1, and the container's restart
# policy starts the whole set again, as systemd's Restart=always does live.
#
# So this script only checks what the container was given and then becomes
# torirsd. Every port, path and argument is the package's (torirsd.ini);
# nothing here names a world or a revision.
set -uo pipefail

ROOT=${TORIRS_ROOT:-/opt/torirs}

say() { printf 'torirs-docker: %s\n' "$*"; }
die() { printf 'torirs-docker: %s\n' "$*" >&2; exit 1; }

# ---------------------------------------------------------------- preflight
#
# Checked here rather than left to fail later, because each of these presents
# downstream as something that looks like a different bug: a Windows package
# as a crash loop, an unwritable saves directory as characters that reset on
# every logout.
[ -d "$ROOT" ] || die "package root $ROOT is not mounted"
cd "$ROOT" || die "cannot enter $ROOT"
[ -f torirsd.ini ] || die "$ROOT has no torirsd.ini: TORIRS_DEPLOY_ROOT must be a package staged by tools/deploy/build_package.py (build-package.sh, sync-payload.sh)"
[ -x bin/torirsd ] || die "no executable $ROOT/bin/torirsd"
head -c 4 bin/torirsd | grep -q $'\x7fELF' \
    || die "$ROOT/bin/torirsd is not a Linux binary: the package was built on another OS (build it with build-package.sh)"
for d in saves logs; do
    [ -d "$d" ] || die "$ROOT/$d is not mounted"
    [ -w "$d" ] || die "$ROOT/$d is not writable by uid $(id -u)"
done
# The client cache (torirsd.ini's TORIRSSERVER_CACHE), read-WRITE, because
# io_server insists on it: it opens main_file_cache.dat2 "rb+"
# (RSCache_Dat2DiskNewFromDirectory), so on a read-only cache it says "no dat2
# cache", exits, and torirsd takes the whole set down with it. Nothing writes
# there; the mode is what the open demands. compose.yaml mounts it rw.
CACHE=$(sed -n 's/^[[:space:]]*TORIRSSERVER_CACHE[[:space:]]*=[[:space:]]*\([^[:space:]]*\).*/\1/p' torirsd.ini | head -n 1)
[ -n "$CACHE" ] || die "torirsd.ini names no TORIRSSERVER_CACHE"
[ -f "$CACHE/main_file_cache.dat2" ] || die "no client cache at $ROOT/$CACHE"
[ -w "$CACHE/main_file_cache.dat2" ] \
    || die "$ROOT/$CACHE is read-only: io_server opens it for writing; mount it read-write (TORIRS_WORLD in .env names it)"

say "root=$ROOT uid=$(id -u) $(tr '\n' ' ' < VERSION.txt 2>/dev/null)"
say "saves=$ROOT/saves ($(ls -1 saves | wc -l) entries)"

# What torirsd will run, in order; a file it refuses stops here with its reason.
bin/torirsd --check torirsd.ini || die "torirsd refuses $ROOT/torirsd.ini"

# ---------------------------------------------------------------- run
#
# torirsd's own lines (each start, stop and failed step) go to its stderr:
# the journal on the live host, `docker logs` here -- and also
# logs/torirsd.log, where the live host keeps them too. Each server's output
# is torirsd's to write, to logs/<name>.log.
#
# exec, so torirsd is the process `docker stop`'s SIGTERM reaches (compose's
# `init: true` forwards it from PID 1). Through a pipeline the signal would go
# to the shell or to tee, and the servers would be SIGKILLed at the end of the
# grace period with everyone still logged in.
exec bin/torirsd torirsd.ini 2> >(tee -a logs/torirsd.log >&2)
