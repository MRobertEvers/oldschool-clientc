#ifndef V4_SESSION_H
#define V4_SESSION_H

/*
 * The server: the link, the ciphers, and packets out of bytes. It calls nobody; GameCore asks it.
 *
 *     Session_HandleNetCommand       for each record of the bus
 *     Session_StepCycles            every 20 ms
 *     Session_TakeEvent        until SESSION_NOTHING
 *     Session_NextPacket       until false
 *
 * THE LOGIN is not done here: it takes long, so it is a Task of GameCore's (game/login.c). Between
 * Session_Dial and Session_EnterGame what the server sends is not read, but kept for that Task.
 *
 * WHOLE TICKS. The bytes of one server tick can come over several frames. A tick opens with the
 * first packet that a script or the interface can see (LATCH in v3's table, net/rev/revpacket.c).
 * From it on every packet is kept until SERVER_TICK_END is here; then all of them can be taken, in
 * one frame. So no picture shows half a tick, and a script runs where it stands. What comes between
 * two ticks (a sound, a loc) can be taken at once. A revision that sends no SERVER_TICK_END has no
 * ticks to keep.
 */

#include "game/rs_session_info.h"

#include <stdbool.h>
#include <stdint.h>

struct GameProtoRevTable;
struct LoginOsrsAnswer;
struct RevPacket;
struct Session;
struct ToriRS_Network;

enum SessionEvent
{
    SESSION_NOTHING,
    /* A game stream is up: a login's, or that of a lost session taken up again. */
    SESSION_LOGGED_IN,
    /* The lost link, or the other world of a hop, is to be dialled now (Session_DialAgain). */
    SESSION_DIAL_AGAIN,
    SESSION_LOST_REFUSED, /* the login failed: Session_Network()->login_reply says why. The title
                             screen */
    SESSION_LOST_LINK,    /* SESSION_DIAL_AGAIN follows. The world and the actors go; the interface
                           * stays,       with "Connection lost" over it (Session_Reconnecting) */
    SESSION_LOST_HOP,     /* moves to another world: as LINK, and the varps go too */
    SESSION_LOST_LOGGED_OUT, /* the player left or the server ended it. All goes; the title screen
                              */
    SESSION_LOST_KICKED,     /* the same, with the title screen's words for it */
    SESSION_LOST_UPDATING,   /* the same: the servers are being updated */
    SESSION_LOST_GAVE_UP,    /* it dialled in vain. All goes; the title screen, saying so */
};

/* What the server said about the session and the account. GameCore writes it from the packets. All
 * but a lost link clears it. */
struct SessionRecords
{
    struct RS_SessionInfo info; /* its reboot timer is counted down here */
    int pid;                    /* UPDATE_PID; -1: not said */
};

/* The server that it is for, and what it is spoken to in. */
struct SessionServer
{
    struct GameProtoRevTable const* rev;
    int client_version;       /* that the login says; 0: the table's own */
    char const* host;         /* "": none, a recording is played */
    int port;                 /* 0: the platform's */
    char const* key_exponent; /* the login's */
    char const* key_modulus;
};
/* What the login block says of this client is set on Session_Network() before the login:
 * ToriRS_Network_SetArchiveCrcs, client_type; and by the platform peer_remote. */
struct Session*
Session_New(struct SessionServer const* server); /* read here and now */
/* When it is known which it is: a world of ours may have a protocol derived from Jagex's. `pack`:
 * as Revision.pack. Before the login. */
void
Session_SetRevision(
    struct Session* s,
    struct GameProtoRevTable const* rev,
    int client_version,
    char const* pack);
void
Session_Free(struct Session* s); /* NULL is fine */

/* A TORIRS_CMD_NET_* record of the command bus. */
void
Session_HandleNetCommand(
    struct Session* s,
    int type,
    void const* payload,
    int bytes);
/* All times are such cycles: no clock is read. */
void
Session_StepCycles(
    struct Session* s,
    uint64_t cycle);
/* Ask before Session_NextPacket, in every frame. */
enum SessionEvent
Session_TakeEvent(struct Session* s);
/* false: none may be taken now. The caller frees it with gameproto_free. */
bool
Session_NextPacket(
    struct Session* s,
    struct RevPacket* out);

/* ---- the login's steps (game/login.c) ---- */

struct SessionAccount
{
    char user[64];
    char secret[64];
    bool with_token; /* the secret is a one-time login token, no password */
};
/* From here on, until the game is entered or the login has failed, it is Session_IsLoggingIn. */
void
Session_Dial(
    struct Session* s,
    struct SessionAccount const* account);
/* The same account. A session whose link was lost is taken up again by its old seed, if there still
 * is one; a hop is a new login. */
void
Session_DialAgain(struct Session* s);
/* False again as soon as the link is closed. */
bool
Session_IsLoggingIn(struct Session const* s);
bool
Session_IsLinkUp(struct Session const* s);
/* What has come and was not dropped yet. The bytes stay where they are until the next record of the
 * bus. */
uint8_t const*
Session_LoginBytes(
    struct Session const* s,
    int* count);
void
Session_DropLoginBytes(
    struct Session* s,
    int count);
/* Over a link that is closed nothing is sent. */
void
Session_SendLoginBytes(
    struct Session* s,
    uint8_t const* bytes,
    int count);
/* `answer`, an OK or a RECONNECT_OK, is the first of the bytes that were not dropped. What is
 * behind it is the beginning of the game stream. SESSION_LOGGED_IN follows. */
void
Session_EnterGame(
    struct Session* s,
    int32_t const seed[4],
    struct LoginOsrsAnswer const* answer);
/* `reply`: the server's code, or TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED. SESSION_LOST_REFUSED
 * follows; but if it was a lost link that was dialled, that is dialled again after a while. */
void
Session_FailLogin(
    struct Session* s,
    int reply);
/* Nobody wants it any more. Nothing follows. */
void
Session_GiveUpLogin(struct Session* s);

/* ---- */

/* The player asks to leave; the button's own packet is sent already. The server's answer ends the
 * session, or a link lost within 5 seconds. */
void
Session_Logout(struct Session* s);
/* LOGOUT, LOGOUT_WITHREASON or LOGOUT_TRANSFER has its turn: the session ends here. Nothing behind
 * such a packet is ever handed over. */
void
Session_ServerLogout(
    struct Session* s,
    struct RevPacket const* packet);
bool
Session_IsInGame(struct Session const* s);
/* The game stream is a new session's: also after a lost link, if the server had forgotten the old
 * one. It says everything anew. */
bool
Session_IsNewLogin(struct Session const* s);
bool
Session_Reconnecting(struct Session const* s);
/* The machine slept, or the page was hidden: the server is asked whether it is still there. */
void
Session_CheckAfterSleep(
    struct Session* s,
    uint64_t ms);

struct ToriRS_Network*
Session_Network(struct Session* s);
struct SessionRecords*
Session_Records(struct Session* s);

/* Build a packet with net_out.h and send it, if there is a game stream; the cipher moves only for
 * what is sent. Needs net/net.h and net/net_out.h:
 *     SESSION_SEND(session, net_out_close_modal(net->rev, net->random_out, buf, sizeof(buf))); */
#define SESSION_SEND(session, build)                                                               \
    do                                                                                             \
    {                                                                                              \
        struct ToriRS_Network* net = Session_Network(session);                                     \
        if( net->state == TORIRS_NET_GAME )                                                        \
        {                                                                                          \
            uint8_t buf[1100];                                                                     \
            int const len_ = (build);                                                              \
            if( len_ > 0 )                                                                         \
                ToriRS_Network_SendRaw(net, buf, len_);                                            \
        }                                                                                          \
    } while( 0 )

#endif
