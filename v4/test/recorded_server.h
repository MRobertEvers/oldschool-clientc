/*
 * A server for a test: it answers the login and sends a real recording's packets
 * (net/rsprox_recording.h). What it sends waits in `bytes` until the test gives it to the client,
 * in pieces of any size. Included by the tests that need one.
 */
#ifndef V4_TEST_RECORDED_SERVER_H
#define V4_TEST_RECORDED_SERVER_H

#include "cmd/cmdbus.h"
#include "game/core.h"
#include "game/game_core.h"
#include "mem/torirs_mem.h"
#include "net/isaac.h"
#include "net/net.h"
#include "net/rev/revpacket.h"
#include "net/rsprox_recording.h"
#include "revision/revision.h"
#include "session/session.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
/* Files of revision 243, with ':' between them; $V4_RECORDINGS names others. One that does not
 * begin with '/' is under $HOME. */
#define RECORDINGS                                                                                 \
    ".rsprox-index-cache/bin/idx4737.bin:.rsprox-index-cache/bin/idx4727.bin:"                     \
    ".rsprox-index-cache/bin/idx4694.bin"

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define OK(...)                                                                                    \
    do                                                                                             \
    {                                                                                              \
        printf("ok   " __VA_ARGS__);                                                               \
        printf("\n");                                                                              \
    } while( 0 )

static struct RsproxRecording g_rec;

struct Server
{
    struct GameCore* core; /* the client: its session and its login are enough */
    struct Isaac* cipher;
    /* A server reads the seed out of the login block; here it is looked up in the client: in its
     * login Task, for as long as there is one. */
    int32_t const* client_seed;
    bool must_start_ciphers;
    uint8_t from_client[8192];
    int from_client_count;
    int connects;
    int sent_in_game;   /* bytes: a keepalive is one */
    uint8_t sent[4096]; /* the last of them: byte n is at n % sizeof(sent) */
    int logged_in_as;   /* the login's opcode: 16 or 18. 0: not yet */

    uint8_t* bytes;
    int count;
    int given;
    int capacity;
};

static void
seed_fn(
    void* user,
    int32_t* seed)
{
    seed[0] = 1234;
    seed[1] = 5678;
    ((struct Server*)user)->client_seed = seed;
}

static void
server_start(
    struct Server* r,
    struct GameCore* core)
{
    memset(r, 0, sizeof(*r));
    r->core = core;
    r->cipher = isaac_new(NULL, 0);
    ToriRS_Network_SetSeedFn(GameCore_GetNetwork(core), seed_fn, r);
}

static void
server_stop(struct Server* r)
{
    isaac_free(r->cipher);
    ToriMem_Free(ToriMem_Process(), r->bytes);
}

static void
send_bytes(
    struct Server* r,
    uint8_t const* bytes,
    int count)
{
    if( r->count + count > r->capacity )
    {
        r->capacity = (r->count + count) * 2;
        r->bytes = ToriMem_Realloc(ToriMem_Process(), r->bytes, (size_t)r->capacity);
    }
    if( count > 0 )
        memcpy(r->bytes + r->count, bytes, (size_t)count);
    r->count += count;
}

static int
server_waiting(struct Server const* r)
{
    return r->count - r->given;
}

/* At most `count` bytes reach the client, in records of the bus. */
static void
server_give(
    struct Server* r,
    int count)
{
    while( count > 0 && server_waiting(r) > 0 )
    {
        int n = server_waiting(r) < count ? server_waiting(r) : count;

        if( n > TORIRS_CMD_MAX_PAYLOAD )
            n = TORIRS_CMD_MAX_PAYLOAD;
        GameCore_HandleNetCommand(r->core, TORIRS_CMD_NET_RECV, r->bytes + r->given, n);
        r->given += n;
        count -= n;
    }
    if( server_waiting(r) == 0 )
        r->count = r->given = 0;
}

static void
link_status(
    struct Server* r,
    int32_t status)
{
    GameCore_HandleNetCommand(r->core, TORIRS_CMD_NET_STATUS, &status, (int)sizeof(status));
}

static void
start_ciphers(struct Server* r)
{
    struct Session* const session = r->core->session;
    int32_t const* const client =
        Session_IsInGame(session) ? GameCore_GetNetwork(r->core)->prev_seed : r->client_seed;
    int seed[4];

    for( int i = 0; i < 4; i++ )
        seed[i] = client[i] + 50;
    r->must_start_ciphers = false;
    isaac_seed(r->cipher, seed, 4);
}

/* What the client has sent. A login is answered; the game stream is only counted. */
static void
serve(struct Server* r)
{
    struct ToriRS_CmdHeader header;
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    while( ToriRS_Network_PopOut(GameCore_GetNetwork(r->core), &header, payload) )
    {
        if( header.type == TORIRS_NET_OUT_CONNECT )
        {
            r->connects++;
            r->from_client_count = 0;
            r->logged_in_as = 0;
            r->count = r->given = 0;
            link_status(r, TORIRS_NET_STATUS_CONNECTED);
        }
        else if( header.type == TORIRS_NET_OUT_DISCONNECT )
            r->count = r->given = 0;
        else if( r->logged_in_as )
            for( int i = 0; i < header.length; i++ )
                r->sent[r->sent_in_game++ % sizeof(r->sent)] = payload[i];
        else
        {
            CHECK(r->from_client_count + header.length <= (int)sizeof(r->from_client));
            memcpy(r->from_client + r->from_client_count, payload, header.length);
            r->from_client_count += header.length;
        }
        if( r->logged_in_as || r->from_client_count == 0 )
            continue;
        if( r->from_client[0] == 14 )
        {
            uint8_t const session_id[9] = { 0 };

            r->from_client_count = 0;
            send_bytes(r, session_id, 9);
        }
        else if(
            r->from_client_count >= 3 &&
            r->from_client_count == 3 + (r->from_client[1] << 8 | r->from_client[2]) )
        {
            uint8_t ok[2 + 34] = { 2, 37 };

            ok[9] = (uint8_t)(g_rec.local_player_index >> 8);
            ok[10] = (uint8_t)g_rec.local_player_index;
            ok[11] = 1;
            r->logged_in_as = r->from_client[0];
            r->must_start_ciphers = true;
            send_bytes(r, ok, (int)sizeof(ok));
        }
    }
}

static void
send_packet(
    struct Server* r,
    int opcode,
    uint8_t const* payload,
    int length)
{
    struct GameProtoRevTable const* rev = r->core->protocol;
    int const size = rev->packetin_size(opcode);
    uint8_t head[4];
    int n = 0;

    if( r->must_start_ciphers )
        start_ciphers(r);

    if( rev->opcode_smart2 && opcode >= 0x80 )
        head[n++] = (uint8_t)((opcode >> 8 | 0x80) + isaac_next(r->cipher));
    head[n++] = (uint8_t)(opcode + isaac_next(r->cipher));
    if( size == PKTIN_LENGTH_VARU16 )
        head[n++] = (uint8_t)(length >> 8);
    if( size == PKTIN_LENGTH_VARU16 || size == PKTIN_LENGTH_VARU8 )
        head[n++] = (uint8_t)length;
    else
        CHECK(size == length);
    send_bytes(r, head, n);
    send_bytes(r, payload, length);
}

/* One of a fixed length, all zeros but the first two bytes. */
static void
send_named(
    struct Server* r,
    enum GameProtoPktName name,
    int first,
    int second)
{
    struct GameProtoRevTable const* rev = r->core->protocol;
    int const opcode = rev->packetin_wire(name);
    uint8_t payload[64] = { (uint8_t)first, (uint8_t)second };

    CHECK(opcode >= 0);
    CHECK(rev->packetin_size(opcode) >= 0);
    CHECK(rev->packetin_size(opcode) <= (int)sizeof(payload));
    send_packet(r, opcode, payload, rev->packetin_size(opcode));
}

/* PKT_NAME_NONE: RSProx's own mark, which no server sends. */
static enum GameProtoPktName
frame_name(int frame)
{
    if( g_rec.frames[frame].opcode == RSPROX_RECORDING_PACKET_GROUP_END )
        return PKT_NAME_NONE;
    CHECK(g_rec.frames[frame].opcode != RSPROX_RECORDING_RECONNECT);
    return RsproxRecording_Rev(&g_rec)->packetin_code(g_rec.frames[frame].opcode);
}

static void
send_frame(
    struct Server* r,
    int frame)
{
    struct RsproxRecordingFrame const* f = &g_rec.frames[frame];

    if( frame_name(frame) != PKT_NAME_NONE )
        send_packet(r, f->opcode, g_rec.data + f->offset, (int)f->length);
}

/* The first frame of a tick. */
static int
tick_start(int tick)
{
    int i = 0;

    while( i < g_rec.frame_count && g_rec.frames[i].tick < tick )
        i++;
    return i;
}

static void
send_tick(
    struct Server* r,
    int tick)
{
    for( int i = tick_start(tick); i < tick_start(tick + 1); i++ )
        send_frame(r, i);
}

/* Opens the `index`th recording into g_rec. False: there are no more. */
static bool
recording_open(int index)
{
    char const* list = getenv("V4_RECORDINGS");
    char path[1024];
    char err[256];
    int length;

    if( !list )
        list = RECORDINGS;
    for( ; index > 0 && list; index-- )
    {
        list = strchr(list, ':');
        list = list ? list + 1 : NULL;
    }
    if( !list || !list[0] )
        return false;
    length = (int)strcspn(list, ":");
    snprintf(
        path,
        sizeof(path),
        "%s%s%.*s",
        list[0] == '/' ? "" : getenv("HOME"),
        list[0] == '/' ? "" : "/",
        length,
        list);
    if( RsproxRecording_OpenFile(&g_rec, path, err, sizeof(err)) != 0 ||
        RsproxRecording_Index(&g_rec, RsproxRecording_Rev(&g_rec), err, sizeof(err)) != 0 )
    {
        printf("FAIL %s: %s\n", path, err);
        exit(1);
    }
    return true;
}

#endif
