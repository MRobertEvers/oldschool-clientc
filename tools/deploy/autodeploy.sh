#!/usr/bin/env bash
# autodeploy.sh: deploy the latest v3 code and content to this host's world,
# started by the website (src/websiteserver/website_deploy.h) when a staff web
# login asks -- from the Deploy page, or through an agent token it approved.
#
#   autodeploy.sh start   what the website runs (TORIRS_DEPLOY_CMD): writes
#                         status "queued" and hands `run` to systemd as its own
#                         transient unit, torirs-autodeploy, then returns. The
#                         deploy restarts torirs.service, which holds the
#                         website and anything it started; this unit is not in it.
#   autodeploy.sh run     the deploy itself:
#     1. one at a time (flock ~/torirs/deploy.lock, which build.sh by hand
#        should take too: `flock ~/torirs/deploy.lock ~/torirs/build.sh`)
#     2. nobody playing, unless TORIRS_DEPLOY_KICK=1
#     3. the checkout: on v3, no tracked changes, fast-forward to origin/v3;
#        OSRS-Content checked out at the commit v3 records (its gitlink)
#     4. nothing to do when that commit and content are already live
#     5. ~/torirs/build.sh -> ~/torirs/build-<commit>.log; refused on a failed
#        exit, any "error:" or "WARNING" line, a stage whose VERSION.txt is not
#        this commit, or a stage missing directories or >5% of live's files
#     6. players checked again (the build takes minutes), saves backed up to
#        ~/torirs/saves.bak-<date>-<commit>
#     7. ~/torirs/deploy.sh -> ~/torirs/deploy-<commit>.log (rsync + restart);
#        a log or backup name already taken gets -<stamp>, never overwritten.
#        The restarted world's torirsd runs its [before.*] steps before any
#        server -- the one-shot save migration, `--migrate-saves saves`, which
#        rewrites id-form saves by name the first time and stops at
#        saves/save-format.txt after (live/logs/migrate_saves.log); step 6's
#        backup is the saves as they were before it
#     8. live/VERSION.txt names the commit, torirs.service is active, the site
#        answers on 127.0.0.1:8088
#
# It writes, for the website to read (website_deploy.h):
#   $TORIRS_DEPLOY_STATE/status.txt   key=value: state step message by client
#                                     from target started started_epoch finished
#   $TORIRS_DEPLOY_STATE/current.log  this run's whole log (a link to run-<stamp>.log)
#
# Environment (the website sets the first four):
#   TORIRS_DEPLOY_BY       the staff web login that asked
#   TORIRS_DEPLOY_CLIENT   "site", or the agent's client_id
#   TORIRS_DEPLOY_KICK     1 = restart even with players on
#   TORIRS_DEPLOY_STATE    the state directory (default ~/torirs/live/logs/deploy)
#   TORIRS_DEPLOY_REPO     the checkout (~/Documents/git_repos/oldschool-clientc)
#   TORIRS_BUILD_SH, TORIRS_DEPLOY_SH   (~/torirs/build.sh, ~/torirs/deploy.sh)
#   TORIRS_LIVE            (~/torirs/live)
#   TORIRS_STAGE           (deploy.sh's own STAGE= line)
#   TORIRS_DEPLOY_BRANCH   (v3)
#   TORIRS_GAME_PORT       (43594)
#   TORIRS_DEPLOY_LOGDIR   build/deploy logs and saves backups (~/torirs)
set -uo pipefail

MODE=${1:-}
REPO=${TORIRS_DEPLOY_REPO:-$HOME/Documents/git_repos/oldschool-clientc}
BUILD_SH=${TORIRS_BUILD_SH:-$HOME/torirs/build.sh}
DEPLOY_SH=${TORIRS_DEPLOY_SH:-$HOME/torirs/deploy.sh}
LIVE=${TORIRS_LIVE:-$HOME/torirs/live}
STATE=${TORIRS_DEPLOY_STATE:-$LIVE/logs/deploy}
BRANCH=${TORIRS_DEPLOY_BRANCH:-v3}
GAME_PORT=${TORIRS_GAME_PORT:-43594}
SITE_URL=${TORIRS_DEPLOY_SITE_URL:-http://127.0.0.1:8088/}
LOCK=${TORIRS_DEPLOY_LOCK:-$HOME/torirs/deploy.lock}
# Where build-<commit>.log, deploy-<commit>.log and saves.bak-* go.
LOGDIR=${TORIRS_DEPLOY_LOGDIR:-$HOME/torirs}
BY=${TORIRS_DEPLOY_BY:-shell}
CLIENT=${TORIRS_DEPLOY_CLIENT:-shell}
KICK=${TORIRS_DEPLOY_KICK:-0}
UNIT=torirs-autodeploy

mkdir -p "$STATE"

# --- status.txt -------------------------------------------------------------
S_STATE=queued S_STEP="" S_MESSAGE="" S_FROM="" S_TARGET="" S_FINISHED=""
S_STARTED=$(date '+%Y-%m-%d %H:%M:%S %Z')
S_EPOCH=$(date +%s)

clean() { printf '%s' "$1" | tr '\r\n' '  ' | cut -c1-250; }

status() {
    local tmp="$STATE/status.tmp.$$"
    {
        echo "state=$S_STATE"
        echo "step=$(clean "$S_STEP")"
        echo "message=$(clean "$S_MESSAGE")"
        echo "by=$(clean "$BY")"
        echo "client=$(clean "$CLIENT")"
        echo "from=$S_FROM"
        echo "target=$S_TARGET"
        echo "started=$S_STARTED"
        echo "started_epoch=$S_EPOCH"
        echo "finished=$S_FINISHED"
    } > "$tmp" && mv -f "$tmp" "$STATE/status.txt"
}

live_field() { sed -n "s/^$1=//p" "$LIVE/VERSION.txt" 2>/dev/null | head -1; }

# --- start: hand off to systemd and return ------------------------------------
if [ "$MODE" = start ]; then
    if command -v systemctl >/dev/null && systemctl --user is-active -q "$UNIT" 2>/dev/null; then
        echo "autodeploy: $UNIT is already running"
        exit 1
    fi
    # The checkout this script lives in is what the deploy pulls; bash reads a
    # script as it runs, so run a copy kept outside it.
    RUN_COPY="$STATE/autodeploy.run.sh"
    cp -f "$0" "$RUN_COPY" && chmod 755 "$RUN_COPY"
    S_FROM=$(live_field commit)
    S_STEP="waiting to start"
    status
    if command -v systemd-run >/dev/null; then
        if ! systemd-run --user --unit="$UNIT" --collect --quiet \
                --setenv=TORIRS_DEPLOY_BY="$BY" --setenv=TORIRS_DEPLOY_CLIENT="$CLIENT" \
                --setenv=TORIRS_DEPLOY_KICK="$KICK" --setenv=TORIRS_DEPLOY_STATE="$STATE" \
                --setenv=TORIRS_DEPLOY_STARTED="$S_STARTED" --setenv=TORIRS_DEPLOY_EPOCH="$S_EPOCH" \
                /bin/bash "$RUN_COPY" run; then
            S_STATE=failed S_MESSAGE="systemd-run could not start $UNIT (is one still running?)"
            S_FINISHED=$(date '+%Y-%m-%d %H:%M:%S %Z')
            status
            exit 1
        fi
    else
        # No systemd (a dev Mac): detached, but still a child of whatever
        # runs the website.
        TORIRS_DEPLOY_STARTED="$S_STARTED" TORIRS_DEPLOY_EPOCH="$S_EPOCH" \
            nohup /bin/bash "$RUN_COPY" run >/dev/null 2>&1 &
    fi
    echo "autodeploy: started ($UNIT)"
    exit 0
fi

if [ "$MODE" != run ]; then
    echo "usage: $0 start|run" >&2
    exit 2
fi

# --- run ---------------------------------------------------------------------
S_STARTED=${TORIRS_DEPLOY_STARTED:-$S_STARTED}
S_EPOCH=${TORIRS_DEPLOY_EPOCH:-$S_EPOCH}
STAMP=$(date +%Y%m%d-%H%M%S)
RUN_LOG="$STATE/run-$STAMP.log"
: > "$RUN_LOG"
ln -sfn "run-$STAMP.log" "$STATE/current.log"
exec >>"$RUN_LOG" 2>&1
# Keep the last 30 runs' logs.
ls -1t "$STATE"/run-*.log 2>/dev/null | tail -n +31 | xargs -r rm -f

# A file name under $LOGDIR that is not taken: an earlier deploy's log or
# backup of the same commit is never overwritten.
fresh() { if [ -e "$LOGDIR/$1$2" ]; then echo "$LOGDIR/$1-$STAMP$2"; else echo "$LOGDIR/$1$2"; fi; }

FINISHED=0
say() { echo "[$(date '+%H:%M:%S')] $*"; }
step() { S_STATE=running S_STEP="$1"; status; say "== $1"; }
finish() {
    S_STATE=$1 S_MESSAGE=$2 S_FINISHED=$(date '+%Y-%m-%d %H:%M:%S %Z')
    FINISHED=1
    status
    say "$1: $2"
    exit "$([ "$1" = done ] && echo 0 || echo 1)"
}
trap '[ "$FINISHED" = 1 ] || { S_STATE=failed; S_MESSAGE="stopped unexpectedly during: $S_STEP"; S_FINISHED=$(date "+%Y-%m-%d %H:%M:%S %Z"); status; }' EXIT

S_FROM=$(live_field commit)
say "deploy of $BRANCH asked by $BY via $CLIENT (kick players: $KICK); live is ${S_FROM:-unknown}"

step "taking the deploy lock"
exec 9>"$LOCK"
if ! flock -n 9; then
    finish refused "Another build or deploy holds $LOCK. Try again when it is done."
fi

players_online() {
    ss -Htn state established "( sport = :$GAME_PORT )" 2>/dev/null | wc -l | tr -d ' '
}
check_players() {
    local n
    n=$(players_online)
    say "connections on the game port: $n"
    if [ "$n" != 0 ] && [ "$KICK" != 1 ]; then
        finish refused "$n connection(s) on the game port: someone is playing. Ask again with kick_players=1 to restart anyway."
    fi
}

step "checking for players"
check_players

step "fetching $BRANCH"
cd "$REPO" || finish failed "No checkout at $REPO."
export GIT_TERMINAL_PROMPT=0
HEAD_BRANCH=$(git symbolic-ref --short -q HEAD || echo "(detached)")
[ "$HEAD_BRANCH" = "$BRANCH" ] || finish failed "The checkout is on $HEAD_BRANCH, not $BRANCH. Fix it by hand."
DIRTY=$(git status --porcelain --untracked-files=no --ignore-submodules=all)
[ -z "$DIRTY" ] || finish failed "The checkout has uncommitted changes to tracked files: $(echo "$DIRTY" | head -5 | tr '\n' ' ')"
# --no-recurse-submodules: a plain fetch also fetches every OSRS-Content commit
# any new v3 commit ever pinned, and fails on one that was never pushed (12-15's
# a9ef76d7b and 97be3dac9 pin 64aa176c8f, which no remote has). The content
# step below fetches the one commit v3 names now.
timeout 300 git fetch --no-recurse-submodules origin "$BRANCH" || finish failed "git fetch origin $BRANCH failed."
git merge --ff-only "origin/$BRANCH" || finish failed "The checkout's $BRANCH does not fast-forward to origin/$BRANCH."
TARGET=$(git rev-parse --short=10 HEAD)
S_TARGET=$TARGET
say "code: $(git log -1 --format='%h %s' HEAD)"

step "checking out the content v3 names"
CONTENT=$(git rev-parse HEAD:OSRS-Content) || finish failed "v3 records no OSRS-Content commit."
(
    cd OSRS-Content || exit 1
    CDIRTY=$(git status --porcelain --untracked-files=no)
    [ -z "$CDIRTY" ] || { echo "content has uncommitted changes: $CDIRTY"; exit 3; }
    git cat-file -e "$CONTENT^{commit}" 2>/dev/null || timeout 300 git fetch origin || exit 1
    git cat-file -e "$CONTENT^{commit}" 2>/dev/null || { echo "content $CONTENT is not on origin"; exit 4; }
    git -c advice.detachedHead=false checkout --detach "$CONTENT"
) || finish failed "Could not check out OSRS-Content $CONTENT (not pushed? local changes?)."
CONTENT_SHORT=${CONTENT:0:10}
say "content: $CONTENT_SHORT"

LIVE_CONTENT=$(live_field content)
if [ -n "$S_FROM" ] && [ "${TARGET:0:9}" = "${S_FROM:0:9}" ] && [ "${CONTENT_SHORT:0:9}" = "${LIVE_CONTENT:0:9}" ]; then
    finish done "Nothing to deploy: commit $TARGET with content $CONTENT_SHORT is already live."
fi

step "building $TARGET (about 5-7 minutes)"
BUILD_LOG=$(fresh "build-${TARGET:0:9}" .log)
say "build log: $BUILD_LOG"
"$BUILD_SH" > "$BUILD_LOG" 2>&1
RC=$?
tail -n 5 "$BUILD_LOG"
[ $RC = 0 ] || { tail -n 40 "$BUILD_LOG"; finish failed "build.sh exited $RC; see $BUILD_LOG."; }
BAD=$(grep -n "error:\|WARNING" "$BUILD_LOG" | head -10)
[ -z "$BAD" ] || { echo "$BAD"; finish failed "The build log has error/WARNING lines (first: $(echo "$BAD" | head -1)); see $BUILD_LOG."; }

step "checking the stage"
STAGE=${TORIRS_STAGE:-$(sed -n 's/^STAGE=//p' "$DEPLOY_SH" | head -1)}
STAGE=${STAGE/#\~/$HOME}
[ -f "$STAGE/VERSION.txt" ] || finish failed "No $STAGE/VERSION.txt after the build."
STAGED=$(sed -n 's/^commit=//p' "$STAGE/VERSION.txt")
[ "${STAGED:0:9}" = "${TARGET:0:9}" ] || finish failed "The stage is commit $STAGED, not $TARGET."
# The content tree's folders are not compared: their shape is the content
# commit's (a layout change moves them), and build_package.py refuses a stage
# missing any folder the server opens. Nor is build-web/v4, the beta client's
# page: it is put there by hand (v4/platform/web/make_folder.py) and deploy.sh
# leaves it alone. Everything else must still be there.
MISSING=$(comm -23 \
    <(cd "$LIVE" && find . -maxdepth 3 -type d ! -path './saves*' ! -path './logs*' ! -path './content/osrs-content/*' ! -path './build-web/v4*' | sort) \
    <(cd "$STAGE" && find . -maxdepth 3 -type d | sort))
[ -z "$MISSING" ] || finish failed "The stage lacks directories live has (a part of the build failed?): $(echo "$MISSING" | head -5 | tr '\n' ' ')"
LIVE_FILES=$(cd "$LIVE" && find . -path ./saves -prune -o -path ./logs -prune -o -path ./build-web/v4 -prune -o -type f -print | wc -l)
STAGE_FILES=$(cd "$STAGE" && find . -type f | wc -l)
say "files: live $LIVE_FILES, stage $STAGE_FILES"
[ $((STAGE_FILES * 100)) -ge $((LIVE_FILES * 95)) ] || finish failed "The stage has $STAGE_FILES files, live $LIVE_FILES: more than 5% fewer."

step "checking for players again"
check_players

step "backing up the saves"
BACKUP=$(fresh "saves.bak-$(date +%F)-${TARGET:0:9}" "")
cp -a "$LIVE/saves" "$BACKUP" || finish failed "Could not back up the saves to $BACKUP."
say "saves: $BACKUP"

step "restarting the world on $TARGET"
DEPLOY_LOG=$(fresh "deploy-${TARGET:0:9}" .log)
"$DEPLOY_SH" > "$DEPLOY_LOG" 2>&1
RC=$?
cat "$DEPLOY_LOG"
[ $RC = 0 ] || finish failed "deploy.sh exited $RC; see $DEPLOY_LOG. The saves before it are in $BACKUP."

step "checking the world is up"
NOW=$(live_field commit)
[ "${NOW:0:9}" = "${TARGET:0:9}" ] || finish failed "live/VERSION.txt says $NOW after the deploy, not $TARGET."
systemctl --user is-active -q torirs.service || finish failed "torirs.service is not active after the restart."
CODE=000
for _ in $(seq 1 60); do
    CODE=$(curl -s -o /dev/null -m 5 -w '%{http_code}' "$SITE_URL" || true)
    case "$CODE" in 200|302|303) break ;; esac
    sleep 2
done
case "$CODE" in 200|302|303) ;; *) finish failed "The site answers $CODE at $SITE_URL after the restart." ;; esac
say "site: $CODE"

finish done "Live: commit $TARGET, content $CONTENT_SHORT (was ${S_FROM:-unknown}). Saves before it: $BACKUP."
