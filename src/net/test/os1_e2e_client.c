/*
 * The osrs1 end-to-end run, client side: the client's own JS5 client and
 * network layer against a live osrs1 server (tools/os1_dummy_server, which
 * `make test-os1-e2e` starts on a free port), over real sockets.
 *
 *   os1_e2e_client <port> <rsa_exp_hex> <rsa_mod_hex>
 *
 * What it drives is the client's code, unchanged: Js5Client with the rev-1
 * handshake (5 bytes) primes the 255/255 master index and an archive's
 * reference table and fetches a group; ToriRS_Network with
 * GameProtoRev_OSRS1() logs in through login_os1.c, frames every server
 * packet with the osrs1 table and decodes it through the generated executor;
 * PLAYER_INFO / NPC_INFO go through the revision's own readers
 * (player_info_osrs1 / npc_info_osrs1); client packets are encoded by the
 * executor (proto_encode) and sent.
 *
 * What it does NOT drive is the game client's world model (app/, game/): that
 * needs the osrs1 cache profile and UI config the graphical boot runs on. In
 * its place this keeps the smallest model the ops can be checked against --
 * the local player's tile (REBUILD_NORMAL's placement, then its movement),
 * the players and npcs added and walked -- and asserts on that.
 */
#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "js5/js5.h"
#include "js5/js5_rscache.h"
#include "net/net.h"
#include "net/proto/proto_out.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "net/rev/revpacket.h"
#include "platform/sockstream.h"
#include "streams/rsprot_info.h"

#include "cmd/cmdbus.h"

#include <dat2disk.h>

#include <arpa/inet.h>
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CHECK(c, ...)                                                                              \
    do                                                                                             \
    {                                                                                              \
        if( !(c) )                                                                                 \
        {                                                                                          \
            fprintf(stderr, "os1_e2e: FAIL %s:%d: ", __FILE__, __LINE__);                          \
            fprintf(stderr, __VA_ARGS__);                                                          \
            fprintf(stderr, "\n");                                                                 \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

static uint64_t
now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000u + (uint64_t)t.tv_nsec / 1000000u;
}

static void
nap(void)
{
    struct timespec d = { 0, 2000000L };
    nanosleep(&d, NULL);
}

/* ------------------------------------------------------------------ */
/* JS5                                                                 */
/* ------------------------------------------------------------------ */

static void
run_js5(int port)
{
    char target[] = "/tmp/os1-e2e-js5-XXXXXX";
    struct RSCache_Dat2Disk* disk;
    struct Js5RscacheStorage storage;
    struct Js5StorageOps ops;
    struct Js5Config config;
    struct Js5Client* client;
    struct Js5Progress progress;
    uint64_t deadline;
    char cmd[256];

    CHECK(mkdtemp(target), "mkdtemp");
    disk = RSCache_Dat2DiskNewSparseFromDirectory(target);
    CHECK(disk, "sparse cache");
    memset(&storage, 0, sizeof(storage));
    CHECK(Js5RscacheStorageInit(&storage, disk, target), "storage");
    CHECK(sockstream_init() == 0, "sockstream");

    Js5ConfigInit(&config);
    config.host = "127.0.0.1";
    config.primary_port = (uint16_t)port;
    config.fallback_port = (uint16_t)port;
    config.revision = 1u;
    config.reconnect_delay_ms = 0u;
    config.local_scan_budget = 64u;
    config.max_response_bytes = 8u * 1024u * 1024u;
    config.background_fill = false;
    /* Config (2): a small reference table and a group the boot needs. */
    Js5ArchiveSelectionSet(&config.archives, 2, true, false, false);
    ops = Js5RscacheStorageOperations();
    client = Js5ClientNew(&config, NULL, NULL, &ops, &storage);
    CHECK(client, "Js5ClientNew");
    (void)Js5ClientRequestGroup(client, 2, 10, JS5_PRIORITY_URGENT);
    deadline = now_ms() + 30000u;
    while( now_ms() < deadline )
    {
        CHECK(Js5ClientTick(client, now_ms()) >= 0, "js5 failed: error %d",
              (int)Js5ClientLastError(client));
        if( Js5ClientMetadataReady(client) && Js5ClientGroupReady(client, 2, 10) )
            break;
        nap();
    }
    Js5ClientGetProgress(client, &progress);
    CHECK(progress.handshake_status == 0, "js5 handshake status %d", progress.handshake_status);
    CHECK(Js5ClientMetadataReady(client), "js5: 255/255 and the archive's table never installed");
    CHECK(Js5ClientGroupReady(client, 2, 10), "js5: group 2/10 never arrived");
    printf("ok - js5: rev-1 handshake, 255/255, reference table 2, group 2/10 (%llu bytes, %u crc "
           "failures)\n",
           (unsigned long long)progress.bytes_received, progress.crc_failures);
    Js5ClientFree(client);
    Js5RscacheStorageClear(&storage);
    RSCache_Dat2DiskFree(disk);
    snprintf(cmd, sizeof(cmd), "rm -rf '%s'", target);
    if( system(cmd) != 0 )
        fprintf(stderr, "os1_e2e: could not remove %s\n", target);
}

/* ------------------------------------------------------------------ */
/* The game connection                                                 */
/* ------------------------------------------------------------------ */

static int g_sock = -1;

static void
pump_out(struct ToriRS_Network* net, int port)
{
    struct ToriRS_CmdHeader h;
    static uint8_t payload[TORIRS_CMD_MAX_PAYLOAD];

    while( ToriRS_Network_PopOut(net, &h, payload) )
    {
        if( h.type == TORIRS_NET_OUT_CONNECT )
        {
            struct sockaddr_in a;
            int one = 1;

            g_sock = socket(AF_INET, SOCK_STREAM, 0);
            CHECK(g_sock >= 0, "socket");
            memset(&a, 0, sizeof(a));
            a.sin_family = AF_INET;
            a.sin_port = htons((uint16_t)port);
            a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
            CHECK(connect(g_sock, (struct sockaddr*)&a, sizeof(a)) == 0, "connect: %s",
                  strerror(errno));
            setsockopt(g_sock, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
            fcntl(g_sock, F_SETFL, fcntl(g_sock, F_GETFL) | O_NONBLOCK);
        }
        else if( h.type == TORIRS_NET_OUT_SEND_DATA )
        {
            uint32_t off = 0;
            while( off < h.length )
            {
                ssize_t n = send(g_sock, payload + off, h.length - off, 0);
                if( n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) )
                {
                    nap();
                    continue;
                }
                CHECK(n > 0, "send: %s", strerror(errno));
                off += (uint32_t)n;
            }
        }
        else if( h.type == TORIRS_NET_OUT_DISCONNECT )
        {
            if( g_sock >= 0 )
                close(g_sock);
            g_sock = -1;
        }
    }
}

/* Returns 0 once the server has closed the connection. */
static int
pump_in(struct ToriRS_Network* net)
{
    uint8_t buf[16384];
    ssize_t n;

    if( g_sock < 0 )
        return 0;
    n = recv(g_sock, buf, sizeof(buf), 0);
    if( n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) )
        return 1;
    if( n <= 0 )
        return 0;
    ToriRS_Network_HandleCmd(net, TORIRS_CMD_NET_RECV, buf, (int)n);
    return 1;
}

static void
send_packet(struct ToriRS_Network* net, int out_name, struct ProtoOutArgs const* a)
{
    uint8_t buf[512];
    int n = proto_encode(net->rev, net->random_out, buf, sizeof(buf), out_name, a);

    CHECK(n > 0, "encode client packet %d", out_name);
    ToriRS_Network_SendRaw(net, buf, n);
}

/* ------------------------------------------------------------------ */
/* The smallest model the info ops are checked against                */
/* ------------------------------------------------------------------ */

static int const k_dx[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
/* ClientEntity.moveCode: 0 is north-west, z grows northward. */
static int const k_dz[8] = { 1, 1, 1, 0, 0, -1, -1, -1 };

struct Model
{
    int base_x, base_z;
    int have_rebuild;
    int lx, lz, level; /* the local player, absolute */
    int have_local;
    /* players / npcs by id: absolute tile, 0 = absent */
    int px[2048], pz[2048], pin[2048];
    int nx[32768], nz[32768], nin[32768], ntype[32768];
    int ptracked[2048], pcount;
    int ntracked[2048], ncount;
    int player_says;
    int player_appearances;
};

static struct Model M;

static RsprotInfoOp g_ops[8192];
static uint8_t g_bytes[65536];

static void
step(int* x, int* z, int dir)
{
    *x += k_dx[dir & 7];
    *z += k_dz[dir & 7];
}

static void
apply_player_info(struct ToriRS_Network* net, uint8_t const* data, int len)
{
    RsprotInfoList list;
    int newlist[2048];
    int newcount = 0;
    int cur = -1; /* -2 = local */
    int n;

    rsprot_info_list_init(&list, g_ops, 8192, g_bytes, sizeof(g_bytes));
    n = net->rev->player_info_read(data, len, &list);
    CHECK(rsprot_info_list_complete(&list), "PLAYER_INFO (%d bytes) did not read exactly", len);
    for( int i = 0; i < n; i++ )
    {
        RsprotInfoOp const* op = &list.ops[i];

        switch( op->kind )
        {
        case RSPROT_OP_SET_LOCAL_PLAYER:
            cur = -2;
            break;
        case RSPROT_OP_LOCAL_XZLEVEL:
            M.lx = M.base_x + op->xz_level.x;
            M.lz = M.base_z + op->xz_level.z;
            M.level = op->xz_level.level;
            M.have_local = 1;
            break;
        case RSPROT_OP_WALKDIR:
        case RSPROT_OP_RUNDIR:
            if( cur == -2 )
                step(&M.lx, &M.lz, (int)op->value);
            else if( cur >= 0 )
                step(&M.px[cur], &M.pz[cur], (int)op->value);
            break;
        case RSPROT_OP_COUNT_RESET:
            break;
        case RSPROT_OP_ADD_OLD:
            cur = M.ptracked[op->value];
            newlist[newcount++] = cur;
            break;
        case RSPROT_OP_CLEAR_OLD:
            M.pin[M.ptracked[op->value]] = 0;
            break;
        case RSPROT_OP_ADD_NEW:
            cur = (int)op->value;
            newlist[newcount++] = cur;
            M.pin[cur] = 1;
            break;
        case RSPROT_OP_DELTA_XZ:
            M.px[cur] = M.lx + op->delta_xz.dx;
            M.pz[cur] = M.lz + op->delta_xz.dz;
            break;
        case RSPROT_OP_SET_EXT:
            cur = newlist[op->value];
            break;
        case RSPROT_OP_APPEARANCE:
        {
            struct PktPlayerAppearance app;

            CHECK(net->rev->appearance_decode(op->appearance.appearance, op->appearance.len, &app),
                  "appearance block did not decode");
            M.player_appearances++;
            printf("     appearance for %s: name '%s' combat %d\n",
                   cur == -2 ? "the local player" : "a player", app.name, app.combat_level);
            break;
        }
        case RSPROT_OP_SAY:
            M.player_says++;
            break;
        default:
            break;
        }
    }
    memcpy(M.ptracked, newlist, sizeof(int) * (size_t)newcount);
    M.pcount = newcount;
}

static void
apply_npc_info(struct ToriRS_Network* net, uint8_t const* data, int len)
{
    RsprotInfoList list;
    int newlist[2048];
    int newcount = 0;
    int cur = -1;
    int n;

    rsprot_info_list_init(&list, g_ops, 8192, g_bytes, sizeof(g_bytes));
    n = net->rev->npc_info_read(data, len, NULL, NULL, &list);
    CHECK(rsprot_info_list_complete(&list), "NPC_INFO (%d bytes) did not read exactly", len);
    for( int i = 0; i < n; i++ )
    {
        RsprotInfoOp const* op = &list.ops[i];

        switch( op->kind )
        {
        case RSPROT_OP_ADD_OLD:
            cur = M.ntracked[op->value];
            newlist[newcount++] = cur;
            break;
        case RSPROT_OP_CLEAR_OLD:
            M.nin[M.ntracked[op->value]] = 0;
            break;
        case RSPROT_OP_ADD_NEW:
            cur = (int)op->value;
            newlist[newcount++] = cur;
            M.nin[cur] = 1;
            break;
        case RSPROT_OP_NPCTYPE:
            M.ntype[cur] = (int)op->value;
            break;
        case RSPROT_OP_DELTA_XZ:
            M.nx[cur] = M.lx + op->delta_xz.dx;
            M.nz[cur] = M.lz + op->delta_xz.dz;
            break;
        case RSPROT_OP_WALKDIR:
        case RSPROT_OP_RUNDIR:
            step(&M.nx[cur], &M.nz[cur], (int)op->value);
            break;
        default:
            break;
        }
    }
    memcpy(M.ntracked, newlist, sizeof(int) * (size_t)newcount);
    M.ncount = newcount;
}

/*
 * OS1_E2E_AUDIT=1: one `audit:` line per id-bearing packet the server sent
 * (interfaces, clientscripts, varps, objs, locs, songs, ...), for checking
 * what the server's content asks of this client against what its cache has.
 */
static void
audit_packet(struct RevPacket const* p)
{
    switch( p->packet_type )
    {
    case PKT_NAME_IF_OPENTOP:
        printf("audit: if_opentop %d\n", p->_if_opentop.interface_id);
        break;
    case PKT_NAME_IF_OPENSUB:
        printf("audit: if_opensub %d into %d:%d\n", p->_if_opensub.interface_id,
               p->_if_opensub.target_uid >> 16, p->_if_opensub.target_uid & 0xffff);
        break;
    case PKT_NAME_RUNCLIENTSCRIPT:
        printf("audit: runclientscript %d\n", p->_runclientscript->script_id);
        break;
    case PKT_NAME_VARP_SMALL:
        printf("audit: varp %d\n", p->_varp_small.variable);
        break;
    case PKT_NAME_VARP_LARGE:
        printf("audit: varp %d\n", p->_varp_large.variable);
        break;
    case PKT_NAME_IF_SETEVENTS:
        printf("audit: if_setevents %d:%d\n", p->_if_setevents.component_id >> 16,
               p->_if_setevents.component_id & 0xffff);
        break;
    case PKT_NAME_IF_SETTEXT:
        printf("audit: if_settext %d:%d\n", p->_if_settext.component_id >> 16,
               p->_if_settext.component_id & 0xffff);
        break;
    case PKT_NAME_IF_SETOBJECT:
        printf("audit: obj %d (if_setobject %d:%d)\n", p->_if_setobject.obj_id,
               p->_if_setobject.component_id >> 16, p->_if_setobject.component_id & 0xffff);
        break;
    case PKT_NAME_IF_SETMODEL:
        printf("audit: if_setmodel %d:%d\n", p->_if_setmodel.component_id >> 16,
               p->_if_setmodel.component_id & 0xffff);
        break;
    case PKT_NAME_IF_SETANIM:
        printf("audit: seq %d (if_setanim)\n", p->_if_setanim.anim_id);
        break;
    case PKT_NAME_IF_SETNPCHEAD:
        printf("audit: npc %d (if_setnpchead)\n", p->_if_setnpchead.npc_id);
        break;
    case PKT_NAME_UPDATE_INV_FULL:
        printf("audit: inv %d into %d:%d\n", p->_update_inv_full.inv_id,
               p->_update_inv_full.component_id >> 16, p->_update_inv_full.component_id & 0xffff);
        for( int i = 0; i < p->_update_inv_full.size; i++ )
            if( p->_update_inv_full.obj_ids[i] > 0 )
                printf("audit: obj %d (inv)\n", p->_update_inv_full.obj_ids[i] - 1);
        break;
    case PKT_NAME_UPDATE_INV_PARTIAL:
        printf("audit: inv %d into %d:%d\n", p->_update_inv_partial.inv_id,
               p->_update_inv_partial.component_id >> 16,
               p->_update_inv_partial.component_id & 0xffff);
        for( int i = 0; i < p->_update_inv_partial.count; i++ )
            if( p->_update_inv_partial.entries[i].obj_id > 0 )
                printf("audit: obj %d (inv)\n", p->_update_inv_partial.entries[i].obj_id - 1);
        break;
    case PKT_NAME_MIDI_SONG:
        printf("audit: song %d\n", p->_midi_song.id);
        break;
    case PKT_NAME_SYNTH_SOUND:
        printf("audit: synth %d\n", p->_synth_sound.id);
        break;
    case PKT_NAME_LOC_ADD_CHANGE:
        printf("audit: loc %d\n", p->_loc_add_change.loc_id);
        break;
    case PKT_NAME_OBJ_ADD:
        printf("audit: obj %d (ground)\n", p->_obj_add.obj_id);
        break;
    case PKT_NAME_MESSAGE_GAME:
        printf("audit: message \"%s\"\n", p->_message_game.text ? p->_message_game.text : "");
        break;
    default:
        break;
    }
}

/*
 * Against this repo's own game server (torirsserver --rev osrs1 over
 * cache.osrs1), which `make test-os1-torirsserver` starts: no scripted world
 * to compare against, so the checks are the ones any rev-1 session must pass.
 *
 *   - the login answers 2 with a slot, and the first packet is REBUILD_NORMAL
 *     placing the local player;
 *   - every PLAYER_INFO / NPC_INFO reads exactly (the reader CHECKs it), the
 *     local player is where the rebuild put it;
 *   - a MOVE_GAMECLICK two tiles east walks it there over the next ticks;
 *   - the logout button (`logout_com`, the combined id) is answered with
 *     LOGOUT and the server closes the connection;
 *   - every packet framed by the rev-1 table (an unknown opcode or a wrong
 *     size closes the stream, which fails the logout check).
 */
static int
run_torirsserver(int port, char const* rsa_exp, char const* rsa_mod, int logout_com)
{
    struct ToriRS_Network net;
    int counts[PKT_NAME_COUNT];
    int total = 0;
    int player_infos = 0;
    int npc_infos = 0;
    int moved_at = -1;
    int logout_at = -1;
    int spawn_x = 0;
    int spawn_z = 0;
    int dest_x = 0;
    int dest_z = 0;
    int reached = 0;
    int saw_logout = 0;
    int closed = 0;
    int const audit = getenv("OS1_E2E_AUDIT") != NULL;
    uint64_t deadline;

    memset(counts, 0, sizeof(counts));
    run_js5(port);

    ToriRS_Network_Init(&net, GameProtoRev_OSRS1(), rsa_exp, rsa_mod);
    CHECK(net.rsa_ready, "rsa key");
    {
        char host[64];
        snprintf(host, sizeof(host), "127.0.0.1:%d", port);
        ToriRS_Network_ConnectLogin(&net, host, "os1srv", "password");
    }
    pump_out(&net, port);

    deadline = now_ms() + 60000u;
    while( now_ms() < deadline )
    {
        struct RevPacket packet;
        int open = pump_in(&net);

        pump_out(&net, port);
        while( ToriRS_Network_PopPacket(&net, &packet) )
        {
            total++;
            if( packet.packet_type > 0 && packet.packet_type < PKT_NAME_COUNT )
                counts[packet.packet_type]++;
            if( audit )
                audit_packet(&packet);
            if( packet.packet_type == PKT_NAME_REBUILD_NORMAL )
            {
                struct ProtoOutArgs a;

                CHECK(total <= 2, "REBUILD_NORMAL is packet %d; the client takes the first "
                      "packet after the login reply to be it", total);
                CHECK(packet._map_rebuild.local_valid, "REBUILD_NORMAL without the placement");
                M.base_x = (packet._map_rebuild.zonex - 6) * 8;
                M.base_z = (packet._map_rebuild.zonez - 6) * 8;
                M.lx = M.base_x + packet._map_rebuild.local_x;
                M.lz = M.base_z + packet._map_rebuild.local_z;
                M.level = packet._map_rebuild.local_level;
                M.have_local = 1;
                M.have_rebuild = 1;
                spawn_x = M.lx;
                spawn_z = M.lz;
                printf("ok - login: reply 2, slot %d\n", net.local_index);
                printf("ok - REBUILD_NORMAL: zone (%d,%d), %d keys, local player at (%d,%d,%d)\n",
                       packet._map_rebuild.zonex, packet._map_rebuild.zonez,
                       packet._map_rebuild.region_count, M.lx, M.lz, M.level);
                memset(&a, 0, sizeof(a));
                send_packet(&net, PKTOUT_NAME_MAP_BUILD_COMPLETE, &a);
            }
            else if( packet.packet_type == PKT_NAME_PLAYER_INFO )
            {
                CHECK(M.have_rebuild, "PLAYER_INFO before REBUILD_NORMAL");
                apply_player_info(&net, packet._player_info.data, packet._player_info.length);
                player_infos++;
                if( player_infos == 1 )
                    printf("ok - PLAYER_INFO 1 (%d bytes): local player at (%d,%d,%d), %d "
                           "appearance(s)\n",
                           packet._player_info.length, M.lx, M.lz, M.level,
                           M.player_appearances);
                if( player_infos == 3 && moved_at < 0 )
                {
                    struct ProtoOutArgs a;

                    CHECK(M.lx == spawn_x && M.lz == spawn_z,
                          "the local player drifted to (%d,%d) before any walk", M.lx, M.lz);
                    dest_x = spawn_x + 2;
                    dest_z = spawn_z;
                    memset(&a, 0, sizeof(a));
                    a.route_x = dest_x;
                    a.route_z = dest_z;
                    a.route_count = 0;
                    send_packet(&net, PKTOUT_NAME_MOVE_GAMECLICK, &a);
                    memset(&a, 0, sizeof(a));
                    send_packet(&net, PKTOUT_NAME_NO_TIMEOUT, &a);
                    memset(&a, 0, sizeof(a));
                    a.command = "os1e2e";
                    send_packet(&net, PKTOUT_NAME_CLIENT_CHEAT, &a);
                    moved_at = player_infos;
                    printf("     sent MOVE_GAMECLICK to (%d,%d)\n", dest_x, dest_z);
                }
                else if( moved_at >= 0 && !reached )
                {
                    printf("     tick +%d: local player at (%d,%d)\n", player_infos - moved_at,
                           M.lx, M.lz);
                    if( M.lx == dest_x && M.lz == dest_z )
                        reached = player_infos - moved_at;
                    CHECK(player_infos - moved_at <= 8, "the walk did not arrive in 8 ticks");
                }
                if( reached && logout_at < 0 && player_infos >= moved_at + reached + 2 )
                {
                    struct ProtoOutArgs a;

                    memset(&a, 0, sizeof(a));
                    a.combined_id = logout_com;
                    send_packet(&net, PKTOUT_NAME_IF_BUTTON, &a);
                    logout_at = player_infos;
                    printf("     sent IF_BUTTON %d:%d (logout)\n", logout_com >> 16,
                           logout_com & 0xffff);
                }
            }
            else if( packet.packet_type == PKT_NAME_NPC_INFO )
            {
                apply_npc_info(&net, packet._npc_info.data, packet._npc_info.length);
                npc_infos++;
            }
            else if( packet.packet_type == PKT_NAME_LOGOUT )
            {
                saw_logout = 1;
            }
            gameproto_free(&packet);
        }
        if( !open )
        {
            closed = 1;
            break;
        }
        nap();
    }

    printf("ok - session: %d packets decoded (%d PLAYER_INFO, %d NPC_INFO, %d npcs tracked)\n",
           total, player_infos, npc_infos, M.ncount);
    if( audit )
        for( int i = 0; i < M.ncount; i++ )
            printf("audit: npc %d (npc_info)\n", M.ntype[M.ntracked[i]]);
    for( int i = 1; i < PKT_NAME_COUNT; i++ )
        if( counts[i] )
            printf("     PKT_NAME %3d x%d\n", i, counts[i]);
    CHECK(net.local_index > 0, "login reply slot %d", net.local_index);
    CHECK(M.have_rebuild, "no REBUILD_NORMAL");
    CHECK(player_infos >= 3, "PLAYER_INFO x%d", player_infos);
    CHECK(reached, "the walk never arrived at (%d,%d); local player at (%d,%d)", dest_x, dest_z,
          M.lx, M.lz);
    printf("ok - walk: (%d,%d) -> (%d,%d) in %d tick(s)\n", spawn_x, spawn_z, dest_x, dest_z,
           reached);
    CHECK(logout_at >= 0, "never got as far as the logout");
    CHECK(saw_logout, "no LOGOUT after the logout button");
    CHECK(closed, "the server did not close the connection after LOGOUT");
    printf("ok - logout: LOGOUT, then the server closed the connection\n");
    ToriRS_Network_Free(&net);
    printf("os1-torirsserver: client checks passed\n");
    return 0;
}

int
main(int argc, char** argv)
{
    struct ToriRS_Network net;
    int port;
    int counts[PKT_NAME_COUNT];
    int total = 0;
    int player_infos = 0;
    int npc_infos = 0;
    int sent_moves = 0;
    uint64_t deadline;

    if( argc == 3 && !strcmp(argv[1], "--js5-only") )
    {
        /* The JS5 half alone, against any server: run_e2e.py points it at
         * this repo's own js5_server serving cache.osrs1 as revision 1. */
        run_js5(atoi(argv[2]));
        printf("os1-e2e: js5 checks passed\n");
        return 0;
    }
    if( argc == 6 && !strcmp(argv[1], "--torirsserver") )
        return run_torirsserver(atoi(argv[2]), argv[3], argv[4], atoi(argv[5]));
    if( argc != 4 )
    {
        fprintf(stderr, "usage: %s <port> <rsa_exp_hex> <rsa_mod_hex>\n"
                        "       %s --js5-only <port>\n"
                        "       %s --torirsserver <port> <rsa_exp_hex> <rsa_mod_hex> <logout_com>\n",
                argv[0], argv[0], argv[0]);
        return 2;
    }
    port = atoi(argv[1]);
    memset(counts, 0, sizeof(counts));

    run_js5(port);

    ToriRS_Network_Init(&net, GameProtoRev_OSRS1(), argv[2], argv[3]);
    CHECK(net.rsa_ready, "rsa key");
    {
        char host[64];
        snprintf(host, sizeof(host), "127.0.0.1:%d", port);
        ToriRS_Network_ConnectLogin(&net, host, "os1test", "password");
    }
    pump_out(&net, port);

    deadline = now_ms() + 30000u;
    while( now_ms() < deadline )
    {
        struct RevPacket packet;
        int open = pump_in(&net);

        pump_out(&net, port);
        while( ToriRS_Network_PopPacket(&net, &packet) )
        {
            total++;
            if( packet.packet_type > 0 && packet.packet_type < PKT_NAME_COUNT )
                counts[packet.packet_type]++;
            if( packet.packet_type == PKT_NAME_REBUILD_NORMAL )
            {
                struct ProtoOutArgs a;

                CHECK(packet._map_rebuild.local_valid, "REBUILD_NORMAL without the placement");
                M.base_x = (packet._map_rebuild.zonex - 6) * 8;
                M.base_z = (packet._map_rebuild.zonez - 6) * 8;
                M.lx = M.base_x + packet._map_rebuild.local_x;
                M.lz = M.base_z + packet._map_rebuild.local_z;
                M.level = packet._map_rebuild.local_level;
                M.have_local = 1;
                M.have_rebuild = 1;
                printf("ok - REBUILD_NORMAL: zone (%d,%d), %d keys, local player at (%d,%d,%d)\n",
                       packet._map_rebuild.zonex, packet._map_rebuild.zonez,
                       packet._map_rebuild.region_count, M.lx, M.lz, M.level);
                CHECK(packet._map_rebuild.region_count == 9, "keys: %d",
                      packet._map_rebuild.region_count);
                memset(&a, 0, sizeof(a));
                send_packet(&net, PKTOUT_NAME_MAP_BUILD_COMPLETE, &a);
            }
            else if( packet.packet_type == PKT_NAME_PLAYER_INFO )
            {
                apply_player_info(&net, packet._player_info.data, packet._player_info.length);
                player_infos++;
            }
            else if( packet.packet_type == PKT_NAME_NPC_INFO )
            {
                apply_npc_info(&net, packet._npc_info.data, packet._npc_info.length);
                npc_infos++;
                if( npc_infos == 2 && !sent_moves )
                {
                    struct ProtoOutArgs a;

                    memset(&a, 0, sizeof(a));
                    a.route_x = M.lx + 3;
                    a.route_z = M.lz + 1;
                    a.route_count = 0;
                    send_packet(&net, PKTOUT_NAME_MOVE_GAMECLICK, &a);
                    memset(&a, 0, sizeof(a));
                    a.command = "os1e2e";
                    send_packet(&net, PKTOUT_NAME_CLIENT_CHEAT, &a);
                    memset(&a, 0, sizeof(a));
                    send_packet(&net, PKTOUT_NAME_NO_TIMEOUT, &a);
                    sent_moves = 1;
                }
            }
            gameproto_free(&packet);
        }
        if( !open )
            break;
        nap();
    }

    printf("ok - login: state %d, %d packets decoded (%d PLAYER_INFO, %d NPC_INFO)\n", net.state,
           total, player_infos, npc_infos);
    for( int i = 1; i < PKT_NAME_COUNT; i++ )
        if( counts[i] )
            printf("     PKT_NAME %3d x%d\n", i, counts[i]);
    CHECK(M.have_rebuild, "no REBUILD_NORMAL");
    CHECK(counts[PKT_NAME_IF_OPENTOP] == 1, "IF_OPENTOP");
    CHECK(counts[PKT_NAME_IF_OPENSUB] >= 1, "IF_OPENSUB");
    CHECK(counts[PKT_NAME_UPDATE_STAT] == 21, "UPDATE_STAT x21: %d", counts[PKT_NAME_UPDATE_STAT]);
    CHECK(counts[PKT_NAME_MESSAGE_GAME] >= 1, "MESSAGE_GAME");
    CHECK(player_infos >= 3, "PLAYER_INFO x%d", player_infos);
    CHECK(npc_infos >= 3, "NPC_INFO x%d", npc_infos);
    CHECK(M.lx == 3222 && M.lz == 3218 && M.level == 0, "local player at (%d,%d,%d)", M.lx, M.lz,
          M.level);
    CHECK(M.pcount == 1 && M.pin[2] && M.px[2] == 3224 && M.pz[2] == 3218,
          "the other player: tracked %d, at (%d,%d)", M.pcount, M.px[2], M.pz[2]);
    CHECK(M.player_appearances == 2, "appearances: %d", M.player_appearances);
    CHECK(M.ncount == 1 && M.nin[5] && M.ntype[5] == 1, "the npc: tracked %d type %d", M.ncount,
          M.ntype[5]);
    printf("ok - world: local player (%d,%d,%d); player 2 at (%d,%d); npc 5 (type %d) at (%d,%d) "
           "after %d steps; %d says\n",
           M.lx, M.lz, M.level, M.px[2], M.pz[2], M.ntype[5], M.nx[5], M.nz[5], npc_infos - 1,
           M.player_says);
    {
        /* The npc walks east four, west four, from (3220,3215). */
        int steps = npc_infos - 1;
        int cycle = steps % 8;
        int x = 3220 + (steps / 8) * 0 + (cycle <= 4 ? cycle : 8 - cycle);
        CHECK(M.nx[5] == x && M.nz[5] == 3215, "npc at (%d,%d), expected (%d,3215)", M.nx[5],
              M.nz[5], x);
    }
    ToriRS_Network_Free(&net);
    printf("os1-e2e: all checks passed\n");
    return 0;
}
