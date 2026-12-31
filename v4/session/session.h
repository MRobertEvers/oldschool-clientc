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
 * THE LOGIN is not done here: it takes long, so it is a Task of GameCore's (game/login.h). Between
 * Session_Dial and Session_EnterGame what the server sends is not read, but kept for that Task. The
 * seeds and the keys stay here, and from Session_Dial on the account too.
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
struct ToriRS_Network;

enum SessionEvent
{
    SESSION_NOTHING,
    /* A game stream is up: a login's, or that of a lost session taken up again. */
    SESSION_LOGGED_IN,
    /* The lost link, or the other world of a hop, is to be dialled now (Session_DialAgain). */
    SESSION_DIAL_AGAIN,
    SESSION_LOST_REFUSED, /* the login failed: Session_LoginReply says why. The title screen */
    SESSION_LOST_LINK,    /* SESSION_DIAL_AGAIN follows. All stays as it is, with "Connection lost"
                           * over it (Session_Reconnecting), until SESSION_LOGGED_IN: then the world
                           * and the actors go, for they are sent anew */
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

/* What the last login's answer said of the player. A lost session that is taken up again says
 * nothing of it, and an end of the session leaves it. */
struct SessionPlayer
{
    int slot; /* -1: nobody has logged in; in 2004 a packet says it (SessionRecords.pid) */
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
/* From here on, until the game is entered or the login has failed, it is Session_IsLoggingIn. */
void
Session_Dial(
    struct Session* s,
    struct SessionAccount const* account);
/* The same account. While a link is lost (Session_Reconnecting) that session is asked for again:
 * see the requests below. Else it is a new login, and so is a hop. */
void
Session_DialAgain(struct Session* s);
/* False again as soon as the link is closed. */
bool
Session_IsLoggingIn(struct Session const* s);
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
    int bytes;           /* how long it is */
    bool taken_up_again; /* the lost session goes on. Nothing is said of the player */
    struct SessionPlayer player;
    /* osrs222 and later, of a session that goes on: the player table, among the login's bytes. */
    uint8_t const* player_info;
    int player_info_bytes;
};
/* The answer is the first of the bytes that were not dropped. What is behind it is the beginning of
 * the game stream. SESSION_LOGGED_IN follows. */
void
Session_EnterGame(
    struct Session* s,
    struct SessionAccepted const* accepted);
/* There was no connection, or it was closed: no code of a server's. */
#define SESSION_REPLY_NO_CONNECTION (-100)
/* `reply`: the server's code, or SESSION_REPLY_NO_CONNECTION. SESSION_LOST_REFUSED follows; but if
 * it was a lost link that was dialled, that is dialled again after a while. */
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
 * one. It says everything anew. While a login is on its way: it asks for no lost session. */
bool
Session_IsNewLogin(struct Session const* s);
bool
Session_Reconnecting(struct Session const* s);
/* The machine slept, or the page was hidden: the server is asked whether it is still there. */
void
Session_CheckAfterSleep(
    struct Session* s,
    uint64_t ms);

/* Why the last login failed. */
int
Session_LoginReply(struct Session const* s);
struct SessionPlayer
Session_Player(struct Session const* s);
struct SessionRecords*
Session_Records(struct Session* s);

/* v3's network, for its other end alone: v3's sockets, which take it as it is, and what stands in
 * for a server (GameCore_Network). Nobody in game/ reads it. */
struct ToriRS_Network*
Session_Network(struct Session* s);

/* ---- packets to the server ---- */

/* What one is written with (net/net_out.h). */
struct SessionWriter
{
    struct GameProtoRevTable const* rev;
    struct Isaac* random_out; /* each opcode takes a step of it */
};
struct SessionWriter const*
Session_Writer(struct Session const* s);
/* A map that came with the packets of 225: whole ones, once each. False: there is none. The bytes
 * are the caller's then, ToriMem_Net's. */
bool
Session_NextMapFile(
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
