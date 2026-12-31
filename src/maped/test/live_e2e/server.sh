#!/bin/sh
# The live session's "game server" for the end to end (run.sh): the editor
# server's LIVE_ATTACH launch (and RUN's, with the session down) starts this as
# `<server_bin> <port> --rev <rev>` with the environment it gives a real
# torirsserver: TORIRSSERVER_CONTENT / _CACHE, and on a world the generation
# it built (TORIRSSERVER_SERVER_CACHE=<live>/devstore/gen/<n>/server,
# TORIRSSERVER_SERVER_REVCONFIG); on a tree session _SCRIPTS / _PACK_DIR.
#
# What it starts is $LIVE_E2E_DIR/server_mode's word:
#   bot   (the default) a scriptrun whose one bot ($LIVE_E2E_BOT, bot.lua) is
#         ALREADY logged in when a RUN lands, with the control link on the
#         session's game port, so the reload reaches the very world the bot plays
#         in. Paced at LIVE_E2E_TICK_MS a tick (a live server's clock is 600)
#         so a build that takes minutes is a few hundred ticks of its patience.
#   real  the real torirsserver ($LIVE_E2E_SERVER_BIN) on the same arguments
#         and environment: what Restart world boots for a person, with nobody
#         logged in.
port="$1"
: "${LIVE_E2E_REPO:?}" "${LIVE_E2E_DIR:?}" "${LIVE_E2E_OBJ:=build_opt}" "${LIVE_E2E_TICK_MS:=200}"
: "${LIVE_E2E_BOT:=src/maped/test/live_e2e/bot.lua}"
mode=$(cat "$LIVE_E2E_DIR/server_mode" 2>/dev/null || echo bot)
if [ "$mode" = real ]; then
    exec "${LIVE_E2E_SERVER_BIN:-$LIVE_E2E_REPO/src/$LIVE_E2E_OBJ/torirsserver}" "$@"
fi
cd "$LIVE_E2E_REPO" || exit 2
mkdir -p "$LIVE_E2E_DIR/session"
TORIRS_SCRIPTRUN_WIRELOG="$LIVE_E2E_DIR/wire.log" \
exec "$LIVE_E2E_REPO/src/$LIVE_E2E_OBJ/torirsserver" --scriptrun "$LIVE_E2E_BOT" \
    --bots 1 --name srun --ticks 60000 --tick-ms "$LIVE_E2E_TICK_MS" --control-port "$port" \
    --session "$LIVE_E2E_DIR/session" --fixture test/quests/fixtures/fresh_lumbridge.ini \
    >> "$LIVE_E2E_DIR/scriptrun.log" 2>&1
