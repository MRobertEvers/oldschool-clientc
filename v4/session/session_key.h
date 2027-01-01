#ifndef V4_SESSION_KEY_H
#define V4_SESSION_KEY_H

/*
 * What another run of the client needs to go on with a session: a browser's page that was loaded
 * again. As text, for whoever keeps it until then: "s0,s1,s2,s3,slot,staff,member", and four
 * numbers more if there is an older seed. It goes into no log and no report, and once the session
 * has ended it is good for nothing.
 */
#include "session/session.h"

#include <stdbool.h>
#include <stdint.h>

struct SessionKey
{
    int32_t seed[4]; /* the session's ciphers run on it, and the server compares it */
    /* The session was just asked for with this one, and `seed` is what it has from then on, if the
     * server has heard that: nobody knows it until it has answered. */
    int32_t older_seed[4];
    bool has_older_seed;
    /* What the login's answer said of the player: a session that goes on is not told again. */
    struct SessionPlayer player;
};

enum
{
    SESSION_KEY_TEXT_SIZE = 144
};

void
SessionKey_WriteText(
    struct SessionKey const* key,
    char text[SESSION_KEY_TEXT_SIZE]);
/* False: this is no key. */
bool
SessionKey_ReadText(
    char const* text,
    struct SessionKey* key);

#endif
