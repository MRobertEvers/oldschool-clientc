#include "telemetry/telemetry.h"
#include "net.h"
#include "mem/torirs_mem.h"
#include "torirs_env.h"

#include "cmd/cmdbus.h"
#include "net/net_capture.h"
#include "net/torirs_control.h"
#include "net/login/login_osrs_block.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "log/torirs_log.h"

/* --- login-driver dispatch: rev->login vtable (xrsps) vs classic loginproto.c.
 * Every login touch point below goes through these so the drive/drain loops are
 * generation-blind. */

static int
login_is_active(struct ToriRS_Network* net)
{
    return net->rev->login ? net->login_generic != NULL : net->loginproto != NULL;
}

/*
 * Carry the server's rejection byte across as soon as the handshake has
 * read it.
 *
 * Not on the poll that returns LOGINPROTO_ERROR, which is where this used
 * to happen: a server that rejects and closes in the same breath gets its
 * status-driven disconnect in first, and the code is still sitting on the
 * handshake handle when the login screen goes looking for it. What the
 * player then reads is "error connecting to server" over a server that
 * said exactly why -- reply 6, say, which means the client is out of date
 * and no amount of retrying will help.
 *
 * The revisions with their own handshake (osrs239 and friends) never set
 * the generic field at all, so before this they had no way to reach the
 * reply table: every refusal they met read as a transport failure.
 *
 * Only ever overwrites with a real code, so the CONNECT_FAILED assumption
 * that connect_login arms stands until a server actually answers.
 */
static void
login_reply_latch(struct ToriRS_Network* net)
{
    int code = -1;

    if( net->rev->login )
    {
        if( net->rev->login->reply_code && net->login_generic )
            code = net->rev->login->reply_code(net->login_generic);
    }
    else if( net->loginproto )
        code = net->loginproto->reply_code;

    if( code >= 0 )
        net->login_reply = code;
}

static int
login_poll(struct ToriRS_Network* net)
{
    return net->rev->login ? net->rev->login->poll(net->login_generic)
                           : loginproto_poll(net->loginproto);
}

static int
login_send(struct ToriRS_Network* net, uint8_t* out, int cap)
{
    return net->rev->login ? net->rev->login->send(net->login_generic, out, cap)
                           : loginproto_send(net->loginproto, out, cap);
}

static int
login_recv(struct ToriRS_Network* net, uint8_t const* data, int size)
{
    return net->rev->login ? net->rev->login->recv(net->login_generic, data, size)
                           : loginproto_recv(net->loginproto, (uint8_t*)data, size);
}

static void
login_free(struct ToriRS_Network* net)
{
    if( net->rev->login )
    {
        if( net->login_generic )
            net->rev->login->free_(net->login_generic);
        net->login_generic = NULL;
    }
    else if( net->loginproto )
    {
        loginproto_free(net->loginproto);
        net->loginproto = NULL;
    }
}

void
ToriRS_Network_Init(
    struct ToriRS_Network* net,
    struct GameProtoRevTable const* rev,
    char const* rsa_exp_hex,
    char const* rsa_mod_hex)
{
    assert(net && rev);
    memset(net, 0, sizeof(*net));
    net->state = TORIRS_NET_DISCONNECTED;
    net->rev = rev;
    net->random_in = isaac_new(NULL, 0);
    net->random_out = isaac_new(NULL, 0);
    net->conn_status = TORIRS_NET_STATUS_DISCONNECTED;
    net->local_index = -1;
    net->staff_mod_level = 0;
    net->member = 0;
    CmdRing_Init(&net->out);

    if( rsa_exp_hex && rsa_mod_hex )
        net->rsa_ready = (rsa_init(&net->rsa, rsa_exp_hex, rsa_mod_hex) == 0);
}

void
ToriRS_Network_MarkReplay(struct ToriRS_Network* net)
{
    assert(net);
    net->replay = 1;
}

int
ToriRS_Network_IsReplay(struct ToriRS_Network const* net)
{
    assert(net);
    return net->replay;
}

void
ToriRS_Network_Enable(struct ToriRS_Network* net)
{
    assert(net);
    net->enabled = 1;
}

int
ToriRS_Network_Enabled(struct ToriRS_Network const* net)
{
    assert(net);
    return net->enabled;
}

void
ToriRS_Network_SetPackRevconfig(
    struct ToriRS_Network* net,
    char const* name)
{
    assert(net);
    assert(name);
    assert(name[0]);
    assert(strlen(name) < sizeof(net->pack_revconfig));
    assert(strlen(name) < OSRS_LOGIN_AGREEMENT_NAME_MAX);
    snprintf(net->pack_revconfig, sizeof(net->pack_revconfig), "%s", name);
}

void
ToriRS_Network_SetLoginStock(struct ToriRS_Network* net)
{
    assert(net);
    net->login_stock = 1;
}

void
ToriRS_Network_SetArchiveCrcs(
    struct ToriRS_Network* net,
    uint32_t const* crc,
    int count)
{
    assert(net);
    assert(count >= 0);
    assert(count <= TORIRS_NET_ARCHIVE_CRC_MAX);
    memset(net->archive_crc, 0, sizeof(net->archive_crc));
    if( count > 0 )
    {
        assert(crc);
        memcpy(net->archive_crc, crc, sizeof(crc[0]) * (size_t)count);
    }
    net->archive_crc_count = count;
}

void
ToriRS_Network_SetSeedFn(
    struct ToriRS_Network* net,
    loginproto_seed_fn seed_fn,
    void* user)
{
    assert(net);
    net->seed_fn = seed_fn;
    net->seed_user = user;
    if( net->loginproto )
        loginproto_set_seed_fn(net->loginproto, seed_fn, user);
}

void
ToriRS_Network_SetMapDataSink(
    struct ToriRS_Network* net,
    ToriRS_Network_MapDataSink sink,
    void* user)
{
    assert(net);
    net->map_data_sink = sink;
    net->map_data_user = user;
}

/* LostCity 225's map files: the sink's, not the queue's. */
static int
is_map_data(int packet_type)
{
    return packet_type == PKT_NAME_DATA_LAND || packet_type == PKT_NAME_DATA_LOC ||
           packet_type == PKT_NAME_DATA_LAND_DONE || packet_type == PKT_NAME_DATA_LOC_DONE;
}

/* A queue item, from the network's packet pool when it holds one. */
static struct RevPacketItem*
packet_item_new(struct ToriRS_Network* net)
{
    struct RevPacketItem* item = net->packet_pool.free_items;
    if( item )
    {
        net->packet_pool.free_items = item->next_nullable;
        net->packet_pool.free_item_count--;
        return item;
    }
    item = ToriMem_Alloc(ToriMem_Net(), sizeof(*item));
    assert(item);
    return item;
}

/* The item's packet has been freed or handed on by now. */
static void
packet_item_release(struct ToriRS_Network* net, struct RevPacketItem* item)
{
    if( !NET_PACKET_POOL_ON || net->packet_pool.free_item_count >= NET_PACKET_POOL_ITEMS_KEEP )
    {
        ToriMem_Free(ToriMem_Net(), item);
        return;
    }
    item->next_nullable = net->packet_pool.free_items;
    net->packet_pool.free_items = item;
    net->packet_pool.free_item_count++;
}

static void
packet_pool_free(struct ToriRS_Network* net)
{
    while( net->packet_pool.free_items )
    {
        struct RevPacketItem* const item = net->packet_pool.free_items;
        net->packet_pool.free_items = item->next_nullable;
        ToriMem_Free(ToriMem_Net(), item);
    }
    ToriMem_Free(ToriMem_Net(), net->packet_pool.payload);
    memset(&net->packet_pool, 0, sizeof(net->packet_pool));
}

static void
free_packet_list(struct ToriRS_Network* net)
{
    struct RevPacketItem* item = net->packets_head;
    while( item )
    {
        struct RevPacketItem* next = item->next_nullable;
        gameproto_free(&item->packet);
        packet_item_release(net, item);
        item = next;
    }
    net->packets_head = NULL;
    net->packets_tail = NULL;
    net->group_open = 0;
    net->group_left = 0;
}

void
ToriRS_Network_Free(struct ToriRS_Network* net)
{
    if( !net )
        return;
    login_free(net);
    if( net->packet_buffer.data )
        packetbuffer_reset(&net->packet_buffer);
    free_packet_list(net);
    /* After the two above: both hand what they release to the pool. */
    packet_pool_free(net);
    net->packet_buffer.pool = NULL;
    if( net->random_in )
        isaac_free(net->random_in);
    if( net->random_out )
        isaac_free(net->random_out);
    net->random_in = NULL;
    net->random_out = NULL;
}

static void
loginproto_drive(struct ToriRS_Network* net);

static void
push_out(
    struct ToriRS_Network* net,
    uint32_t type,
    uint8_t const* data,
    int len)
{
    CmdRing_Push(&net->out, type, data, (uint16_t)len);
}

/*
 * A handshake ended without reaching the game.
 *
 * If it was a seed reconnect, the seed goes with it: the server either has no
 * session under that key any more (logged out and saved, its slot reused, or
 * -- over the embedded transport -- a whole new server started for the
 * redial) or never had one. Presenting it again can only be refused again, so
 * the next attempt goes out as a fresh login with the password, which is what
 * the osrs239 driver sends when it has no seed. Without this the link watch
 * retried the dead key until it gave up.
 */
static void
login_failed(struct ToriRS_Network* net)
{
    if( net->state == TORIRS_NET_LOGIN && net->reconnect && net->has_prev_seed )
    {
        TORIRS_LOG("net: the reconnect was not accepted; the next attempt logs in afresh\n");
        net->has_prev_seed = 0;
    }
    net->reconnect = 0;
    net->state = TORIRS_NET_DISCONNECTED;
}

static void
connect_login(
    struct ToriRS_Network* net,
    char const* host,
    char const* username,
    char const* password,
    int reconnect)
{
    assert(net);

    net->reconnect = reconnect;
    /*
     * Assume the socket is the thing that failed, until the protocol says
     * otherwise.
     *
     * A handshake that reaches a server and is refused overwrites this with
     * the server's own byte. One that never gets that far leaves it standing,
     * which is the only way the screen can tell "your password is wrong" from
     * "there was nothing at that address" -- and the second is the one a
     * player is far more likely to hit.
     */
    net->login_reply = TORIRS_NET_LOGIN_REPLY_CONNECT_FAILED;
    strncpy(net->host, host ? host : "", sizeof(net->host) - 1);
    strncpy(net->username, username ? username : "", sizeof(net->username) - 1);
    strncpy(net->password, password ? password : "", sizeof(net->password) - 1);

    login_free(net);

    if( net->rev->login )
    {
        /* Generation-specific handshake (the revision's login vtable). */
        net->login_generic = net->rev->login->new_(net, net->username, net->password);
        assert(net->login_generic);
    }
    else
    {
        net->loginproto = loginproto_new(
            net->random_in, net->random_out, &net->rsa, net->rev, net->username, net->password);
        assert(net->loginproto);
        if( net->seed_fn )
            loginproto_set_seed_fn(net->loginproto, net->seed_fn, net->seed_user);
        /* Whether the opcode actually changes is the revision's call, not this
         * one's -- see rev->reconnect_kind. */
        loginproto_set_reconnect(net->loginproto, net->reconnect);
        loginproto_set_low_memory(net->loginproto, net->lowmem);
    }

    net->state = TORIRS_NET_LOGIN;
    /* TORIRS_LOGIN_DEBUG=1: the client's side of a login attempt, printed
     * before the socket is dialled -- so a login that never reaches a server
     * is distinguishable from one that was never attempted. Paired with the
     * ui_click trace in ui/uitree_interact.c. */
    if( ToriTelemetry_DebugEnv("TORIRS_LOGIN_DEBUG") )
        fprintf(stderr, "login_debug: connect host='%s' user='%s' (%d) pass=%d reconnect=%d\n",
            net->host, net->username, (int)strlen(net->username),
            (int)strlen(net->password), reconnect);
    push_out(net, TORIRS_NET_OUT_CONNECT, (uint8_t const*)net->host, (int)strlen(net->host));

    /* Run SEND_CONNECT now (v0 drove the login machine from game_poll before
     * the first drain): emits the connect opcode and arms await_recv_cnt so
     * the first inbound bytes are consumed rather than dropped. */
    loginproto_drive(net);
}

void
ToriRS_Network_Hop(struct ToriRS_Network* net)
{
    assert(net);
    net->hop = 1;
}

int
ToriRS_Network_Reconnect(struct ToriRS_Network* net)
{
    int fresh;

    assert(net);
    if( !net->host[0] )
        return 0;
    fresh = net->hop;
    net->hop = 0;

    /* Drop whatever is left of the dead session first: a half-read frame in
     * the packet buffer would otherwise be prefixed onto the new stream, and
     * the parsed FIFO holds packets addressed to a world that is about to be
     * rebuilt. */
    login_free(net);
    if( net->packet_buffer.data )
        packetbuffer_reset(&net->packet_buffer);
    free_packet_list(net);

    /* Copies, because ConnectLogin writes these same fields — strncpy onto
     * its own source is not a thing to rely on. */
    {
        char host[sizeof(net->host)];
        char user[sizeof(net->username)];
        char pass[sizeof(net->password)];

        memcpy(host, net->host, sizeof(host));
        memcpy(user, net->username, sizeof(user));
        memcpy(pass, net->password, sizeof(pass));
        connect_login(net, host, user, pass, /* reconnect */ !fresh);
    }
    return 1;
}

void
ToriRS_Network_ConnectLogin(
    struct ToriRS_Network* net,
    char const* host,
    char const* username,
    char const* password)
{
    int resume;

    assert(net);
    resume = net->resume_armed;
    net->resume_armed = 0;
    net->resume_in_flight = resume;
    net->login_auth_type = 0;
    connect_login(net, host, username, password, /* reconnect */ resume);
}

void
ToriRS_Network_ConnectLoginToken(
    struct ToriRS_Network* net,
    char const* host,
    char const* username,
    char const* token)
{
    assert(net);
    assert(token);
    /* No resume: a token is spent on first use, and a seed reconnect never
     * reads the password slot anyway. */
    net->resume_armed = 0;
    net->resume_in_flight = 0;
    net->login_auth_type = 2;
    connect_login(net, host, username, token, /* reconnect */ 0);
}

int
ToriRS_Network_ArmResume(
    struct ToriRS_Network* net,
    int32_t const seed[4],
    int local_index)
{
    assert(net);
    assert(seed);
    if( net->rev->reconnect_kind != NET_RECONNECT_SEED )
    {
        TORIRS_LOG("net: %s has no seed reconnect; the resumed session logs in afresh\n",
                   net->rev->name ? net->rev->name : "this revision");
        return 0;
    }
    memcpy(net->prev_seed, seed, sizeof(net->prev_seed));
    net->has_prev_seed = 1;
    net->local_index = local_index;
    net->resume_armed = 1;
    return 1;
}

int
ToriRS_Network_TakeResumeRefused(struct ToriRS_Network* net)
{
    assert(net);
    if( !net->resume_in_flight || net->state != TORIRS_NET_DISCONNECTED )
        return 0;
    net->resume_in_flight = 0;
    net->has_prev_seed = 0;
    net->local_index = -1;
    net->staff_mod_level = 0;
    net->member = 0;
    return 1;
}

void
ToriRS_Network_Logout(struct ToriRS_Network* net)
{
    assert(net);
    /* Tell the transport the connection is over. The peer's FIN-driven
     * bookkeeping (a server that persists a character on disconnect) has to
     * run before anything re-establishes the session. */
    push_out(net, TORIRS_NET_OUT_DISCONNECT, NULL, 0);
    login_free(net);
    if( net->packet_buffer.data )
        packetbuffer_reset(&net->packet_buffer);
    free_packet_list(net);
    net->state = TORIRS_NET_DISCONNECTED;
}

void
ToriRS_Network_SendRaw(
    struct ToriRS_Network* net,
    uint8_t const* data,
    int len)
{
    assert(net);
    if( len > 0 && data )
    {
        if( torirs_env_net_debug() )
            TORIRS_LOG("net: -> %d bytes (first 0x%02x)\n", len, data[0]);
        push_out(net, TORIRS_NET_OUT_SEND_DATA, data, len);
    }
}

static void
push_parsed_packet(
    struct ToriRS_Network* net,
    struct RevPacket const* packet);

/* Flush login outbound bytes, then act on the poll result (port of v0
 * loginproto_drive): on success free the login machine and arm the packet
 * buffer for the game stream — fixing v0's missing packetbuffer_init. */
static void
loginproto_drive(struct ToriRS_Network* net)
{
    uint8_t scratch[4096];
    int poll_result;
    int bytes;

    if( !login_is_active(net) )
        return;

    poll_result = login_poll(net);
    login_reply_latch(net);

    while( (bytes = login_send(net, scratch, sizeof(scratch))) > 0 )
        ToriRS_Network_SendRaw(net, scratch, bytes);

    if( poll_result == LOGINPROTO_SUCCESS )
    {
        /*
         * The local player's index, before the login handle is freed.
         *
         * Revision 239 deleted UPDATE_PID: LoginResponse.Ok carries the index
         * and nothing else on the wire ever restates it. Everything downstream
         * already keys on `esync.local_pid`, which UPDATE_PID sets, so the
         * handshake states it as one — rather than a second path into the same
         * field that could disagree with the first. A revision whose vtable
         * leaves `local_index` NULL keeps using the packet.
         *
         * Without this the client has no local player at all: PLAYER_INFO v5 is
         * keyed on the index, so every high-resolution record lands on a slot
         * the client does not believe is itself.
         */
        if( net->rev->login && net->rev->login->local_index )
        {
            int index = net->rev->login->local_index(net->login_generic);

            if( index >= 0 )
            {
                struct RevPacket packet;

                /* The v5 player stream is keyed on this index and its init
                 * block skips exactly this slot, so the entity reader has to
                 * know it before the login REBUILD arrives. */
                if( net->rev->player_info_set_local )
                    net->rev->player_info_set_local(index);

                memset(&packet, 0, sizeof(packet));
                packet.packet_type = PKT_NAME_UPDATE_PID;
                packet._update_pid.local_player_index = index;
                push_parsed_packet(net, &packet);
            }
        }
        /*
         * A reconnect's player table, after the index and before the handle
         * that holds the block is freed.
         *
         * Order is the whole of it: player_info_set_local wipes the
         * table to install the index, so seeding first would seed nothing.
         * On a fresh login there is no block here — REBUILD_LOGIN carries it
         * instead — and the hook returns NULL.
         */
        if( net->rev->login && net->rev->login->reconnect_block )
        {
            int block_len = 0;
            uint8_t const* block = net->rev->login->reconnect_block(net->login_generic,
                                                                    &block_len);

            if( block && block_len > 0 && net->rev->player_info_init )
                net->rev->player_info_init(block, block_len);
        }
        net->reconnect = 0;
        net->resume_in_flight = 0;
        login_free(net);
        packetbuffer_init(&net->packet_buffer, net->random_in, net->rev);
        net->packet_buffer.pool = &net->packet_pool;
        /* A new game stream: no group is open on it. */
        net->group_open = 0;
        net->group_left = 0;
        net->game_stream_serial++;
        net->state = TORIRS_NET_GAME;
    }
    else if( poll_result == LOGINPROTO_ERROR )
        login_failed(net);
}

static int
loginproto_drain(
    struct ToriRS_Network* net,
    uint8_t const* buffer,
    int size)
{
    int remaining = size;
    int consumed;

    do
    {
        consumed = login_recv(net, buffer, remaining);
        buffer += consumed;
        remaining -= consumed;
        loginproto_drive(net);
    } while( consumed > 0 && remaining > 0 && net->state == TORIRS_NET_LOGIN );

    return size - remaining;
}

static void
push_parsed_packet(
    struct ToriRS_Network* net,
    struct RevPacket const* packet)
{
    struct RevPacketItem* item = packet_item_new(net);
    item->packet = *packet;
    item->held = net->group_open;
    item->next_nullable = NULL;
    if( net->packets_tail )
        net->packets_tail->next_nullable = item;
    else
        net->packets_head = item;
    net->packets_tail = item;
}

/* TORIRS_NET_CAPTURE: every framed server packet, as a recording. */
static struct NetCapture g_net_capture;

static void
net_process_packets(struct ToriRS_Network* net)
{
    if( !packetbuffer_ready(&net->packet_buffer) )
        return;

    /* A control frame (torirs_control.h), not a packet: onto the same FIFO,
     * so it runs in its place among the packets around it -- before the
     * REBUILD a live reload sends after it. */
    if( packetbuffer_is_control(&net->packet_buffer) )
    {
        struct RevPacket packet;
        struct TorirsControlFrame* frame = ToriMem_Alloc(ToriMem_Net(), sizeof(*frame));

        assert(frame);
        frame->type = packetbuffer_control_type(&net->packet_buffer);
        frame->length = packetbuffer_size(&net->packet_buffer);
        frame->payload = packetbuffer_take_data(&net->packet_buffer);
        if( torirs_env_net_debug() )
            TORIRS_LOG("net: <- control %s size=%d\n", torirs_control_type_name(frame->type),
                       frame->length);
        memset(&packet, 0, sizeof(packet));
        packet.packet_type = PKT_NAME_NONE;
        packet._control = frame;
        push_parsed_packet(net, &packet);
        packetbuffer_reset(&net->packet_buffer);
        return;
    }

    {
        struct RevPacket packet;
        int wire = packetbuffer_packet_type(&net->packet_buffer);
        enum GameProtoPktName name = (enum GameProtoPktName)net->rev->packetin_code(wire);

        memset(&packet, 0, sizeof(packet));
        net_capture_server(&g_net_capture, "TORIRS_NET_CAPTURE", net->rev, wire,
                           packetbuffer_data(&net->packet_buffer),
                           packetbuffer_size(&net->packet_buffer));
        if( torirs_env_net_debug() )
            TORIRS_LOG("net: <- wire=%d name=%d size=%d\n",
                wire,
                (int)name,
                packetbuffer_size(&net->packet_buffer));
        if( name == PKT_NAME_NONE )
        {
            /* Both "not in the rev table" and "in it with no decoder" land here
             * — the framer already sized the packet either way, so the drop is
             * clean. Once per opcode is enough to notice it: SERVER_TICK_END
             * alone would otherwise print every tick, which buries the arrival
             * of a packet actually worth wiring up. */
            static uint8_t warned[256];

            if( wire >= 0 && wire < 256 && !warned[wire] )
            {
                warned[wire] = 1;
                TORIRS_LOG("net: no decoder for wire opcode %d (%s) — dropped\n",
                    wire, net->rev->name);
            }
        }
        else
        {
            /* Every revision decodes by wire opcode through its generated
             * executor (src/net/rev/<rev>/<rev>_exec.c), which sets
             * `packet_type` itself. */
            uint8_t* pdata = packetbuffer_data(&net->packet_buffer);
            int psize = packetbuffer_size(&net->packet_buffer);
            int parsed;

            assert(net->rev->parse_wire);
            parsed = net->rev->parse_wire(net->rev, wire, pdata, psize, &packet);
            if( parsed > 0 && packet.packet_type == PKT_NAME_PACKET_GROUP_START )
            {
                /* Groups do not nest; one that opens inside another is a
                 * stream out of step. */
                assert(!net->group_open);
                if( packet._packet_group_start.length > 0 )
                {
                    net->group_open = 1;
                    net->group_left = packet._packet_group_start.length;
                }
            }
            if( parsed > 0 && is_map_data(packet.packet_type) )
            {
                /* Handed over now, in arrival order: the REBUILD_NORMAL whose
                 * files these are is already ahead of them in the queue, and
                 * waits on them. */
                if( net->map_data_sink )
                    net->map_data_sink(net->map_data_user, &packet);
                gameproto_free(&packet);
            }
            else if( parsed > 0 )
            {
                /* Owned payloads transfer to the queued copy; the stack one
                 * is abandoned here and never read again. */
                push_parsed_packet(net, &packet);
            }
            else
            {
                /* A parser that allocated before deciding the packet was
                 * malformed -- or not its own -- still owns what it
                 * allocated, and nothing downstream will ever see this
                 * packet to free it. */
                gameproto_free(&packet);
            }
        }
    }
    packetbuffer_reset(&net->packet_buffer);
}

static int
gameproto_drain(
    struct ToriRS_Network* net,
    uint8_t const* data,
    int size)
{
    int remaining = size;
    int consumed;

    do
    {
        consumed = packetbuffer_read(&net->packet_buffer, (uint8_t*)data, remaining);
        data += consumed;
        remaining -= consumed;
        /* Counted before the packet is processed: the group's header opens
         * the group in net_process_packets, so its own bytes are not. */
        if( net->group_open )
            net->group_left -= consumed;
        net_process_packets(net);
        if( net->group_open && net->group_left <= 0 )
        {
            /* All of it is in: the members go out together. */
            assert(net->group_left == 0);
            net->group_open = 0;
            for( struct RevPacketItem* it = net->packets_head; it; it = it->next_nullable )
                it->held = 0;
        }
    } while( consumed > 0 && remaining > 0 );

    return size - remaining;
}

static void
net_drain(
    struct ToriRS_Network* net,
    uint8_t const* data,
    int size)
{
    int remaining = size;
    int consumed;

    do
    {
        consumed = 0;
        switch( net->state )
        {
        case TORIRS_NET_LOGIN:
            consumed = loginproto_drain(net, data, remaining);
            break;
        case TORIRS_NET_GAME:
            consumed = gameproto_drain(net, data, remaining);
            break;
        case TORIRS_NET_DISCONNECTED:
            break;
        }
        data += consumed;
        remaining -= consumed;
    } while( consumed > 0 && remaining > 0 );
}

void
ToriRS_Network_HandleCmd(
    struct ToriRS_Network* net,
    uint32_t cmd_type,
    uint8_t const* data,
    int len)
{
    assert(net);

    switch( cmd_type )
    {
    case TORIRS_CMD_NET_RECV:
        if( len > 0 && data )
            net_drain(net, data, len);
        break;
    case TORIRS_CMD_NET_STATUS:
        if( len >= (int)sizeof(int32_t) )
        {
            int32_t status;
            memcpy(&status, data, sizeof(status));
            net->conn_status = status;
            if( status == TORIRS_NET_STATUS_DISCONNECTED ||
                status == TORIRS_NET_STATUS_FAILED )
            {
                /* The transport lost the connection. If the handshake had
                 * already read a verdict, that is the better explanation. */
                login_reply_latch(net);
                login_failed(net);
            }
        }
        break;
    case TORIRS_CMD_NET_CONNECT:
        /* Producer-only echo; ConnectLogin drives the real transition. */
        break;
    default:
        break;
    }
}

int
ToriRS_Network_PopPacket(
    struct ToriRS_Network* net,
    struct RevPacket* out)
{
    struct RevPacketItem* item;

    assert(net && out);
    item = net->packets_head;
    if( !item || item->held )
        return 0;

    net->packets_head = item->next_nullable;
    if( !net->packets_head )
        net->packets_tail = NULL;

    *out = item->packet; /* heap fields transfer to the caller */
    packet_item_release(net, item);
    return 1;
}

int
ToriRS_Network_HasPacket(struct ToriRS_Network const* net)
{
    assert(net);
    return net->packets_head && !net->packets_head->held;
}

int
ToriRS_Network_PopOut(
    struct ToriRS_Network* net,
    struct ToriRS_CmdHeader* header,
    uint8_t* payload)
{
    assert(net && header && payload);
    return CmdRing_Pop(&net->out, header, payload);
}
