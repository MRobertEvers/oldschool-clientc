#ifndef TORIRS_SERVER_SESSION_KEY_H
#define TORIRS_SERVER_SESSION_KEY_H

/*
 * What a GAMERECONNECT must match to be handed a character (torirs_server_claim.h).
 *
 * Made from the login's session, kept on the player it was seated as, and with
 * the record of a player that has left. It is honoured
 *
 *   - behind the sign-in gate (ToriRSServer.gate): from the web login that the
 *     session was played under, which the gate's ticket names;
 *   - on a world that checks passwords and has no gate: for a session whose
 *     login carried TORIRS_CONTROL_LOGIN_SYSTEM_SEED;
 *   - on a development world, which checks no password: always.
 *
 * A client whose reconnect is refused logs in with its password.
 */

#include <stdint.h>

/** How many wrong seeds one key takes, and how long until it takes one more.
 *  Not for a seed that is the system's random bytes, where it could only keep
 *  the player themselves out. */
#define TORIRSSERVER_SESSION_KEY_WRONG_MAX 8
#define TORIRSSERVER_SESSION_KEY_WRONG_FORGET_MS (60L * 1000L)

struct ToriRSServerSessionKey
{
    /** The cipher seed of the session. */
    int32_t seed[4];
    /**
     * The seed that this session showed for its own reconnect. It has the
     * character back as well until the client is first heard from: a page that
     * is reloaded before it was told of its reconnect knows no newer one.
     */
    int32_t shown_seed[4];
    int has_shown_seed;
    /** The web login of the session's connection at the gate; "" for a
     *  connection that passed none. */
    char web_login[64];
    /** The login carried TORIRS_CONTROL_LOGIN_SYSTEM_SEED. */
    int seed_is_system_random;
    /** Wrong seeds presented and not yet forgotten, and since when. */
    int wrong_seeds;
    long wrong_since_ms;
};

#endif
