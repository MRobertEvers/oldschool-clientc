#ifndef V4_SESSION_H
#define V4_SESSION_H

/*
 * The server: the link, the login, and packets out of bytes. It calls nobody; GameCore asks it.
 *
 *     Session_HandleNetCommand       for each record of the bus
 *     Session_StepCycles            every 20 ms
 *     Session_TakeEvent        until SESSION_NOTHING
 *     Session_NextPacket       until false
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
struct RevPacket;
struct Session;
struct ToriRS_Network;

enum SessionEvent
{
    SESSION_NOTHING,
    /* A game stream is up: a login's, or that of a lost session taken up again. */
    SESSION_LOGGED_IN,
    SESSION_LOST_REFUSED,    /* the login failed: Session_Network()->login_reply says why. The title
                                screen */
    SESSION_LOST_LINK,       /* it dials again by itself. The world and the actors go; the interface
                              * stays,       with "Connection lost" over it (Session_Reconnecting) */
    SESSION_LOST_HOP,        /* moves to another world: as LINK, and the varps go too */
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
/* What the login block says of this client is set on Session_Network() before Session_Login:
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

void
Session_Login(
    struct Session* s,
    char const* user,
    char const* password);
/* With what the account server gave for this one login in the password's place. A lost link is
 * taken up again without it; if the server has forgotten the session, no dial can succeed. */
void
Session_LoginWithToken(
    struct Session* s,
    char const* user,
    char const* token);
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
