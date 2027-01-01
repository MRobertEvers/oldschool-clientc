/*
 * Which slot a login's character goes into. See torirs_server_claim.h.
 */

#include "torirs_server_claim.h"
#include <assert.h>

#include "torirs_server.h"
#include "torirs_server_save.h"
#include "torirs_server_session.h"

#include <stdio.h>
#include <string.h>

/* The same time wherever the two differ. */
static int
seeds_equal(
    const int32_t a[4],
    const int32_t b[4])
{
    volatile uint32_t difference = 0;

    for( int i = 0; i < 4; i++ )
        difference |= (uint32_t)a[i] ^ (uint32_t)b[i];
    return difference == 0;
}

/*
 * Why the GAMERECONNECT of `session` is refused by `key`, for the server's own
 * log -- the client is told nothing -- or NULL where it matches: the rule of
 * torirs_server_session_key.h.
 *
 * Who may try comes before what they try. A reconnect from another web login
 * is refused with its seed unread, so it neither learns anything about the
 * seed nor spends a try: nobody outside the player's own web login can use
 * the limit to keep the player out.
 */
static const char*
find_key_refusal(
    struct ToriRSServerSessionKey* key,
    const struct ToriRSServer* srv,
    const struct ToriRSServerSession* session,
    long now_ms)
{
    if( srv->gate )
    {
        if( !key->web_login[0] || strcmp(key->web_login, session->web_login) != 0 )
            return "comes from another web login than its session";
    }
    else if( srv->check_passwords && !key->seed_is_system_random )
        return "is for a session whose key is not taken here";

    if( !srv->check_passwords || key->seed_is_system_random )
    {
        if( seeds_equal(key->seed, session->presented_seed) )
            return NULL;
        /* The login did not say what the shown one is: the limit holds for it. */
        if( !key->has_shown_seed )
            return "presents another key";
    }

    if( key->wrong_seeds > 0 &&
        now_ms - key->wrong_since_ms >= TORIRSSERVER_SESSION_KEY_WRONG_FORGET_MS )
    {
        key->wrong_seeds--;
        key->wrong_since_ms = now_ms;
    }
    if( key->wrong_seeds >= TORIRSSERVER_SESSION_KEY_WRONG_MAX )
        return "comes after too many wrong keys";
    if( seeds_equal(key->seed, session->presented_seed) ||
        (key->has_shown_seed && seeds_equal(key->shown_seed, session->presented_seed)) )
        return NULL;
    if( key->wrong_seeds++ == 0 )
        key->wrong_since_ms = now_ms;
    return "presents another key";
}

/* The player in the world as the character at `save_path`, played by another
 * session than `session` or by none since its link was lost; NULL for none. */
static struct ToriRSServerPlayer*
find_online_character(
    struct ToriRSServer* srv,
    const struct ToriRSServerSession* session,
    const char* save_path)
{
    for( int pid = 0; pid < srv->player_count; pid++ )
    {
        struct ToriRSServerPlayer* online = &srv->players[pid];

        if( !online->active || online->session == session )
            continue;
        if( !online->session && !online->detached )
            continue;
        if( strcmp(ToriRSServer_SavePath(online->account_name), save_path) == 0 )
            return online;
    }
    return NULL;
}

/* The record of the character at `save_path` that has left; NULL for none. */
static struct ToriRSServerClaimDeparted*
find_departed_character(
    struct ToriRSServerClaims* claims,
    const char* save_path)
{
    for( int i = 0; i < TORIRSSERVER_CLAIM_DEPARTED_MAX; i++ )
        if( claims->departed[i].save_path[0] &&
            strcmp(claims->departed[i].save_path, save_path) == 0 )
            return &claims->departed[i];
    return NULL;
}

/* A departed character can be had back: recently gone, and its slot free. */
static int
departed_is_reclaimable(
    const struct ToriRSServerClaimDeparted* record,
    const struct ToriRSServer* srv,
    long now_ms)
{
    return now_ms - record->left_ms <= TORIRSSERVER_CLAIM_WINDOW_MS &&
           !srv->players[record->pid].active;
}

/* A session of the character begins or ends: the keys of earlier ones are over. */
static void
forget_departed_character(
    struct ToriRSServerClaims* claims,
    const char* save_path)
{
    struct ToriRSServerClaimDeparted* record = find_departed_character(claims, save_path);

    if( record )
        memset(record, 0, sizeof(*record));
}

void
ToriRSServer_ClaimKeepKey(
    struct ToriRSServerPlayer* player,
    const struct ToriRSServerSession* session)
{
    struct ToriRSServerSessionKey* key;

    assert(player);
    assert(session);
    key = &player->session_key;
    memset(key, 0, sizeof(*key));
    memcpy(key->seed, session->seed, sizeof(key->seed));
    snprintf(key->web_login, sizeof(key->web_login), "%s", session->web_login);
    key->seed_is_system_random = session->seed_is_system_random;
    if( session->reconnect )
    {
        memcpy(key->shown_seed, session->presented_seed, sizeof(key->shown_seed));
        key->has_shown_seed = 1;
    }
}

void
ToriRSServer_ClaimForgetShownSeed(struct ToriRSServerPlayer* player)
{
    assert(player);
    player->session_key.has_shown_seed = 0;
    memset(player->session_key.shown_seed, 0, sizeof(player->session_key.shown_seed));
}

void
ToriRSServer_ClaimNoteDeparted(
    struct ToriRSServerClaims* claims,
    const struct ToriRSServerPlayer* player,
    long now_ms)
{
    struct ToriRSServerClaimDeparted* record;
    char save_path[1024];

    assert(claims);
    assert(player);
    /* A selftest player has no session and so no key to reclaim with. */
    if( !player->session )
        return;

    snprintf(save_path, sizeof(save_path), "%s", ToriRSServer_SavePath(player->account_name));
    forget_departed_character(claims, save_path);
    record = &claims->departed[claims->next];
    claims->next = (claims->next + 1) % TORIRSSERVER_CLAIM_DEPARTED_MAX;
    snprintf(record->save_path, sizeof(record->save_path), "%s", save_path);
    record->key = player->session_key;
    record->pid = player->pid;
    record->left_ms = now_ms;
}

int
ToriRSServer_ClaimAllowed(
    struct ToriRSServerClaims* claims,
    struct ToriRSServer* srv,
    const struct ToriRSServerSession* session,
    const char* name,
    long now_ms)
{
    /* The session's own name for it: what ToriRSServer_ClaimSlot will read. */
    char display_name[sizeof(session->display_name)];
    char save_path[1024];
    struct ToriRSServerPlayer* online;
    struct ToriRSServerClaimDeparted* record;
    const char* refusal = "has no session to reclaim";

    assert(claims);
    assert(srv);
    assert(session);
    assert(session->reconnect);
    assert(name);
    snprintf(display_name, sizeof(display_name), "%s", name);
    snprintf(save_path, sizeof(save_path), "%s", ToriRSServer_SavePath(display_name));
    if( save_path[0] )
    {
        online = find_online_character(srv, session, save_path);
        record = online ? NULL : find_departed_character(claims, save_path);
        if( online )
            refusal = find_key_refusal(&online->session_key, srv, session, now_ms);
        else if( record && departed_is_reclaimable(record, srv, now_ms) )
            refusal = find_key_refusal(&record->key, srv, session, now_ms);
    }
    if( refusal )
        fprintf(stderr, "torirsserver: reconnect for %s %s; refusing\n", display_name, refusal);
    return !refusal;
}

int
ToriRSServer_ClaimSlot(
    struct ToriRSServerClaims* claims,
    struct ToriRSServer* srv,
    const struct ToriRSServerSession* session,
    long now_ms,
    struct ToriRSServerPlayer** out_evict,
    struct ToriRSServerPlayer** out_attach)
{
    char save_path[1024];
    struct ToriRSServerPlayer* online;
    struct ToriRSServerClaimDeparted* record;
    int pid;

    assert(claims);
    assert(srv);
    assert(session);
    assert(out_evict);
    *out_evict = NULL;
    if( out_attach )
        *out_attach = NULL;

    snprintf(save_path, sizeof(save_path), "%s", ToriRSServer_SavePath(session->display_name));
    /* A name that sanitises to nothing has no save and so no identity. */
    if( !save_path[0] )
        return session->reconnect ? TORIRSSERVER_CLAIM_REFUSE : TORIRSSERVER_CLAIM_ANY_SLOT;

    if( session->reconnect &&
        !ToriRSServer_ClaimAllowed(claims, srv, session, session->display_name, now_ms) )
        return TORIRSSERVER_CLAIM_REFUSE;

    /*
     * Online in another session. A fresh login takes it over -- its password
     * was checked, or this world checks none, and refusing it would only
     * strand a player whose old socket has not closed yet. A reconnect holds
     * that session's key, and comes back in its slot.
     *
     * A player whose connection went is still online (detached): the session
     * it played on is over, but the character is in the world until the idle
     * logout. A reconnect holding that session's key from a client that kept
     * its state is the reference's "reconnect a new socket with player in the
     * world" -- the same player, re-attached, nothing reloaded.
     */
    online = find_online_character(srv, session, save_path);
    if( online )
    {
        if( out_attach && session->reconnect && !session->client_fresh )
        {
            fprintf(
                stderr,
                "torirsserver: %s reconnected; re-attaching (pid %d%s)\n",
                online->display_name,
                online->pid,
                online->detached ? ", was detached" : "");
            *out_attach = online;
            return online->pid;
        }
        fprintf(
            stderr,
            "torirsserver: %s %s; dropping the old session (pid %d)\n",
            online->display_name,
            session->reconnect ? "reconnected" : "logged in again",
            online->pid);
        *out_evict = online;
        return session->reconnect ? online->pid : TORIRSSERVER_CLAIM_ANY_SLOT;
    }

    /* Gone already: the record is spent with this answer, whichever it is. */
    record = find_departed_character(claims, save_path);
    pid = session->reconnect ? record->pid : TORIRSSERVER_CLAIM_ANY_SLOT;
    forget_departed_character(claims, save_path);
    return pid;
}
