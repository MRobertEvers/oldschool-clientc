#ifndef V4_SESSION_H
#define V4_SESSION_H

/*
 * The server: the link, the ciphers, and packets out of bytes. It calls nobody; GameCore asks it.
 *
 *     Session_HandleNetCommand       for each record of the bus
 *     Session_AdvanceToCycle            every 20 ms
 *     Session_TakeEvent        until SESSION_NOTHING
 *     Session_TakePacket       until false
 *
 * THE LOGIN is not done here: it takes long, so it is a Task of GameCore's (game/login.h). Between
 * Session_Connect and Session_EnterGame what the server sends is not read, but kept for that Task.
 * The seeds and the keys stay here, and from Session_Connect on the account too.
 *
 * WHOLE TICKS. The bytes of one server tick can come over several frames. A tick opens with the
 * first packet that a script or the interface can see (LATCH in v3's table, net/rev/revpacket.c).
 * From it on every packet is kept until SERVER_TICK_END is here; then all of them can be taken, in
 * one frame. So no picture shows half a tick, and a script runs where it stands. What comes between
 * two ticks (a sound, a loc) can be taken at once. A revision that sends no SERVER_TICK_END has no
 * ticks to keep.
 *
 * Inside is v3's network (net/net.h). Of the revisions it knows the one whose table it is given.
 */

#include "game/rs_session_info.h"
#include "session/map_files.h"

#include <stdbool.h>
#include <stdint.h>

struct GameProtoRevTable;
struct Isaac;
struct RevPacket;
struct Session;
struct SessionKey;
struct ToriRS_Network;

enum SessionEvent
{
    SESSION_NOTHING,
    /* A game stream is up: a login's, or that of a lost session taken up again. */
    SESSION_LOGGED_IN,
    /* The lost link, or the other world of a hop, is to be dialled now (Session_Reconnect). */
    SESSION_RECONNECT_NOW,
    SESSION_LOGIN_FAILED,     /* the login failed: Session_LoginReply says why. The title screen */
    SESSION_CONNECTION_LOST,  /* SESSION_RECONNECT_NOW follows. All stays as it is, with "Connection
                               * lost"  over it (Session_IsReconnecting), until SESSION_LOGGED_IN:
                               * then the world  and the actors go, for they are sent anew */
    SESSION_WORLD_HOP,        /* moves to another world: as LINK, and the varps go too */
    SESSION_LOGGED_OUT,       /* the player left or the server ended it. All goes; the title screen
                               */
    SESSION_KICKED,           /* the same, with the title screen's words for it */
    SESSION_SERVER_UPDATING,  /* the same: the servers are being updated */
    SESSION_RECONNECT_FAILED, /* it dialled in vain. All goes; the title screen, saying so */
    /* The server does not give the lost session back, and there is no password for a new one
     * (Session_ResumeFromKey). Session_LoginReply says why. All goes; the title screen */
    SESSION_RECONNECT_REFUSED,
};

/* What the server said about the session and the account. GameCore writes it from the packets. All
 * but a lost link clears it. */
struct SessionServerInfo
{
    struct RS_SessionInfo info; /* its reboot timer is counted down here */
    int pid;                    /* UPDATE_PID; -1: not said */
};

/* What the last login's answer said of the player. A lost session that is taken up again says
 * nothing of it, and an end of the session leaves it. */
struct SessionPlayer
{
    int slot; /* -1: nobody has logged in; in 2004 a packet says it (SessionServerInfo.pid) */
    int staff_mod_level; /* 2: a moderator */
    bool member;
};

/* What a login says of this client. */
struct SessionClient
{
    int type;     /* 10: a desktop; 7, 8: a phone. The server opens the toplevel by it */
    int platform; /* 0: none; 2: Android; 3: Apple */
    bool low_memory;
};

/* The server that it is for, and what it is spoken to in. */
struct SessionServer
{
    struct GameProtoRevTable const* rev; /* the client's version, which the login says, is in it */
    char const* pack;                    /* as Revision.pack: the login says it. "": none */
    char const* host;                    /* "": none, a recording is played */
    int port;                            /* 0: the platform's */
    char const* key_exponent;            /* the login's */
    char const* key_modulus;
};
struct Session*
Session_New(struct SessionServer const* server); /* read here and now */
/* Of the cache's nine archives of 2004, which its login says. Before the login. */
void
Session_SetChecksums(
    struct Session* s,
    int32_t const checksums[9]);
/* Before the login. */
void
Session_SetClient(
    struct Session* s,
    struct SessionClient const* client);
/* Words of the system's random generator: the seeds of all logins are made of them. Before the
 * first login. A session that is played again is given none. */
void
Session_SetRandom(
    struct Session* s,
    uint32_t const words[8]);
void
Session_Free(struct Session* s); /* NULL is fine */

/* A TORIRS_CMD_NET_* record of the command bus. */
void
Session_HandleNetCommand(
    struct Session* s,
    int type,
    void const* payload,
    int bytes);
/* Once a step: keepalive, timeouts and the reboot timer. All times are counted in cycles of 20
 * ms; no clock is read. */
void
Session_AdvanceToCycle(
    struct Session* s,
    uint64_t cycle);
/* Ask before Session_TakePacket, in every frame. */
enum SessionEvent
Session_TakeEvent(struct Session* s);
/* The next packet of a server tick that has arrived completely; the caller frees it with
 * gameproto_free. False: none now. */
bool
Session_TakePacket(
    struct Session* s,
    struct RevPacket* out);

/* ---- the login's steps (game/login.h) ----
 *
 * There are three kinds of login, and what the client says in each is its own. Their other steps
 * are the same. */

struct SessionAccount
{
    char user[64];
    char secret[64];
    bool with_token; /* the secret is a one-time login token, no password */
};
/* Connects to the server and starts a login. Session_IsLoggingIn from now on, until the game is
 * entered or the login has failed. */
void
Session_Connect(
    struct Session* s,
    struct SessionAccount const* account);
/* The same account. While a link is lost (Session_IsReconnecting) that session is asked for again:
 * see the requests below. Else it is a new login, and so is a hop. */
void
Session_Reconnect(struct Session* s);
/* ---- a session of an earlier run of the client (session/session_key.h) ----
 *
 * Old School's alone, from osrs222 on: it asks for a lost session by the key of that. The older
 * ones ask with the password, which nobody keeps. */

bool
Session_CanResumeFromKey(struct Session const* s);
/* The link of that session counts as lost from now on: SESSION_RECONNECT_NOW follows, and what
 * comes after a lost link (Session_IsReconnecting). But the server is told that this client has
 * nothing of the session, so it sends everything as at a login; and if it refuses, nobody logs in
 * by himself: SESSION_RECONNECT_REFUSED. */
void
Session_ResumeFromKey(
    struct Session* s,
    char const* user,
    struct SessionKey const* key);
/* That of the running session: another one after each login, and after each time that a lost link
 * was taken up again. Also while a lost one is asked for, once Session_SendOsrsLoginRequest has
 * sent its new seed. False: there is none, or this revision knows none. */
bool
Session_FindKey(
    struct Session const* s,
    struct SessionKey* key);
/* Whose session it is, as the login said it. */
char const*
Session_GetUser(struct Session const* s);

/* False as soon as the connection is closed. */
bool
Session_IsLoggingIn(struct Session const* s);
/* The bytes of the login that have come and were not dropped yet. Valid until the next command
 * of the bus. */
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
/* The requests: the account and this client, with a new seed for the ciphers. With the RSA step in
 * it, 0.7 ms on a Moto X.
 *
 * Old School's, from osrs222 on. `session_id`: the server's. A lost session shows its old seed in
 * place of the password, once: when a server has seen it, the next attempt is a new login. */
void
Session_SendOsrsLoginRequest(
    struct Session* s,
    uint64_t session_id);
/* Old School's of February 2013, and 2004's. A lost session is asked for by another opcode, with
 * the password as ever: so it is asked for in every attempt, and the answer says whether the server
 * still had it. */
void
Session_SendOsrs1LoginRequest(struct Session* s);
void
Session_SendLostCityHello(struct Session* s); /* not in rs225. It says a part of the name */
void
Session_SendLostCityLoginRequest(
    struct Session* s,
    uint64_t server_seed);
/* The answer of a server that lets the player in. */
struct SessionAccepted
{
    int bytes;    /* how long it is */
    bool resumed; /* the lost session goes on. Nothing is said of the player */
    struct SessionPlayer player;
    /* osrs222 and later, of a session that goes on: the player table, among the login's bytes. */
    uint8_t const* player_info;
    int player_info_bytes;
};
/* The server has accepted the login. Its reply is the first of the bytes that were not dropped,
 * and the game stream begins behind it. The event SESSION_LOGGED_IN follows. */
void
Session_EnterGame(
    struct Session* s,
    struct SessionAccepted const* accepted);
/* There was no connection, or it was closed: no code of a server's. */
#define SESSION_REPLY_NO_CONNECTION (-100)
/* The login has failed. `reply`: the server's code, or SESSION_REPLY_NO_CONNECTION. The event
 * SESSION_LOGIN_FAILED follows; but while a lost connection is being made again, the next attempt
 * follows instead. If the server has seen the old session's key, that asks for a new session. */
void
Session_FailLogin(
    struct Session* s,
    int reply);
/* Closes the connection of a login that nobody wants any more. No event follows. */
void
Session_AbortLogin(struct Session* s);

/* ---- */

/* The player leaves; the button's own packet is sent already. The server's reply ends the
 * session, or a lost connection within 5 seconds. */
void
Session_Logout(struct Session* s);
/* LOGOUT, LOGOUT_WITHREASON or LOGOUT_TRANSFER: ends the session. No packet behind it is handed
 * over. */
void
Session_HandleLogoutPacket(
    struct Session* s,
    struct RevPacket const* packet);
bool
Session_IsInGame(struct Session const* s);
/* Whether this game stream belongs to a new session, and not to a lost one that was resumed:
 * then the server sends everything again. During a login: whether the login asks for a new
 * session. */
bool
Session_IsNewLogin(struct Session const* s);

/* The connection was lost and is being made again; the world stays on the screen with
 * "Connection lost". */
bool
Session_IsReconnecting(struct Session const* s);
/* The computer slept, or the page was hidden, for so long: the server is asked whether the
 * connection still stands. */
void
Session_AddSleepTime(
    struct Session* s,
    uint64_t ms);

/* Why the last login failed. */
int
Session_LoginReply(struct Session const* s);
struct SessionPlayer
Session_Player(struct Session const* s);

/* What the server's packets said of the session: reboot timer, pid. GameCore writes it. */
struct SessionServerInfo*
Session_GetServerInfo(struct Session* s);

/* v3's network. Only for the other end of it: the platform's sockets and the replay
 * (GameCore_GetNetwork). Nobody in game/ reads it. */
struct ToriRS_Network*
Session_Network(struct Session* s);

/* ---- packets to the server ---- */

/* What one is written with (net/net_out.h). */
struct SessionWriter
{
    struct GameProtoRevTable const* rev;
    struct Isaac* opcode_cipher; /* each opcode takes a step of it */
};
struct SessionWriter const*
Session_Writer(struct Session const* s);
/* A map file that a 225 server sent with the game's packets, once each and only complete ones.
 * The caller frees its bytes (ToriMem_Net). False: none. */
bool
Session_TakeMapFile(
    struct Session* s,
    struct MapFile* file);
/* In the game. */
void
Session_SendPacket(
    struct Session* s,
    uint8_t const* bytes,
    int count);

/* Build a packet with net_out.h and send it, if there is a game stream; the cipher moves only for
 * what is sent. Needs net/net_out.h:
 *     SESSION_SEND(session, net_out_close_modal(net->rev, net->random_out, buf, sizeof(buf))); */
#define SESSION_SEND(session, build)                                                               \
    do                                                                                             \
    {                                                                                              \
        if( Session_IsInGame(session) )                                                            \
        {                                                                                          \
            struct SessionWriter const* const net = Session_Writer(session);                       \
            uint8_t buf[1100];                                                                     \
            int const len_ = (build);                                                              \
            if( len_ > 0 )                                                                         \
                Session_SendPacket(session, buf, len_);                                            \
        }                                                                                          \
    } while( 0 )

#endif
