/*
 * The login's answer is the first thing a session hears.
 *
 * Until it has gone the client reads the LOGIN stream: whatever byte comes
 * first is taken for the response code, and any other writer's packet ends the
 * login with "Unexpected server response" -- every time, for as long as the
 * save stays as it is. The world loads the character before it answers
 * (ToriRSServer_WorldLogin), so everything the load runs has to keep off the
 * wire. Who found out was a character saved aboard a boat: rebuilding the deck
 * writes varbits, and four VARP_SMALLs went out ahead of LoginResponse.Ok
 * (2026-12-31).
 *
 * Here the real embedded server and the real client login machine: each state
 * a save can carry logs in fresh and by GAMERECONNECT, the first byte the
 * client is sent has to be that login's answer, the client has to reach the
 * game, and the character has to stand where the save means.
 *
 * Run: make -C src test-torirsserver-login-answer-first
 */

#include "cmd/cmdbus.h"
#include "net/login/login_osrs_block.h"
#include "net/net.h"
#include "net/net_out.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/pktnames.h"
#include "torirsserver/torirs_server.h"
#include "torirsserver/torirs_server_content.h"
#include "torirsserver/torirs_server_embed.h"
#include "torirsserver/torirs_server_mapinstance.h"
#include "torirsserver/torirs_server_scene.h"
#include "torirsserver/torirs_server_session.h"
#include "torirsserver/torirs_server_vessel.h"
#include "torirsserver/torirs_server_wire.h"
#include "torirsserver/torirs_server_world_internal.h"
#include <sys/stat.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SAVES "build/login_answer_first_test_saves"
/* A varp id is two bytes on the wire. */
#define VARP_IDS 65536

static int g_failures;

static void
check(
    int condition,
    const char* state,
    const char* what)
{
    printf("login-answer-first: %-22s %-52s %s\n", state, what, condition ? "ok" : "FAILED");
    if( !condition )
        g_failures++;
}

/* The tests are built as the server is, without assert(): what a step cannot
 * go on without ends the run here. */
static void
require(
    int condition,
    const char* what)
{
    if( condition )
        return;
    printf("login-answer-first: cannot go on: %s\n", what);
    exit(1);
}

struct Peer
{
    struct ToriRS_Network net;
    int client_id;
    /** The first byte the server sent behind its hello, -1 before it. */
    int answer;
    /** The hello (a zero and eight bytes of session id) is behind. */
    int hello;
    /** The index the client was told is itself, to come back with. */
    int local_index;
    /** What it was told of each varp: the login has to state them all. */
    int32_t varps[VARP_IDS];
};

static int32_t g_seed_next[4];

static void
seed_from_next(
    void* user,
    int32_t* seed)
{
    (void)user;
    memcpy(seed, g_seed_next, sizeof(g_seed_next));
}

static void
peer_begin(
    struct Peer* peer,
    int client_id,
    int32_t first_word)
{
    require(client_id >= 0, "the embed refused a client");
    memset(peer, 0, sizeof(*peer));
    peer->client_id = client_id;
    peer->answer = -1;
    ToriRS_Network_Init(
        &peer->net,
        GameProtoRev_OSRS243(),
        TORIRSSERVER_RSA_PUBLIC_EXPONENT,
        TORIRSSERVER_RSA_PUBLIC_MODULUS);
    ToriRS_Network_SetPackRevconfig(&peer->net, ToriRSServer_WorldPackName());
    g_seed_next[0] = first_word;
    g_seed_next[1] = first_word ^ 0x5a5a5a5a;
    g_seed_next[2] = first_word + 0x01010101;
    g_seed_next[3] = ~first_word;
    ToriRS_Network_SetSeedFn(&peer->net, seed_from_next, NULL);
}

static void
peer_dial(
    struct Peer* peer,
    const char* name)
{
    uint8_t status = TORIRS_NET_STATUS_CONNECTED;

    ToriRS_Network_ConnectLogin(&peer->net, "embedded:0", name, name);
    ToriRS_Network_HandleCmd(&peer->net, TORIRS_CMD_NET_STATUS, &status, 1);
}

/** Each side's output into the other's input, until nothing moves for a while. */
static void
settle(
    struct Peer* peer,
    struct ToriRSServerEmbed* embed)
{
    struct ToriRS_CmdHeader header;
    static uint8_t payload[65536];
    static uint8_t inbound[65536];
    int got;

    for( int round = 0; round < 120; round++ )
    {
        struct RevPacket packet;

        while( ToriRS_Network_PopOut(&peer->net, &header, payload) )
        {
            if( header.type != TORIRS_NET_OUT_SEND_DATA )
                continue;
            ToriRSServer_EmbedWrite(embed, peer->client_id, payload, header.length);
            ToriRSServer_EmbedPump(embed, 0);
        }
        ToriRSServer_EmbedPump(embed, round % 2 == 0);
        while( (got = ToriRSServer_EmbedRead(
                    embed, peer->client_id, inbound, (int)sizeof(inbound))) > 0 )
        {
            if( !peer->hello )
                peer->hello = 1;
            else if( peer->answer < 0 )
                peer->answer = inbound[0];
            ToriRS_Network_HandleCmd(&peer->net, TORIRS_CMD_NET_RECV, inbound, got);
        }
        while( ToriRS_Network_PopPacket(&peer->net, &packet) )
        {
            if( packet.packet_type == PKT_NAME_UPDATE_PID )
                peer->local_index = packet._update_pid.local_player_index;
            else if(
                packet.packet_type == PKT_NAME_REBUILD_NORMAL ||
                packet.packet_type == PKT_NAME_REBUILD_REGION )
            {
                /* The scene is built: the login waits for this word. */
                static uint8_t built[16];
                int len = net_out_map_build_complete(
                    peer->net.rev, peer->net.random_out, built, (int)sizeof(built));

                require(len > 0, "no MAP_BUILD_COMPLETE");
                ToriRSServer_EmbedWrite(embed, peer->client_id, built, len);
            }
            else if( packet.packet_type == PKT_NAME_VARP_SMALL )
                peer->varps[packet._varp_small.variable] = packet._varp_small.value;
            else if( packet.packet_type == PKT_NAME_VARP_LARGE )
                peer->varps[packet._varp_large.variable] = packet._varp_large.value;
        }
    }
}

/** `::text`, as a staff client sends it. */
static void
cheat(
    struct ToriRSServerEmbed* embed,
    const struct Peer* peer,
    const char* text)
{
    struct ToriRSServer* world = ToriRSServer_EmbedWorld(embed);
    char line[64];
    int len = snprintf(line, sizeof(line), "%s\n", text);

    ToriRSServer_WorldSetActive(world, ToriRSServer_EmbedPlayer(embed, peer->client_id));
    handle_cheat(world, (const uint8_t*)line, len);
}

/** Write the save at `path` again with each line that starts with a `from[i]`
 *  replaced by `to[i]`. */
static void
save_edit(
    const char* source,
    const char* path,
    const char* const* from,
    const char* const* to,
    int count)
{
    static char lines[4096][512];
    int line_count = 0;
    FILE* f = fopen(source, "r");

    require(f != NULL, source);
    while( line_count < 4096 && fgets(lines[line_count], sizeof(lines[0]), f) )
        line_count++;
    require(line_count < 4096, "a save of 4096 lines");
    fclose(f);
    f = fopen(path, "w");
    require(f != NULL, path);
    for( int i = 0; i < line_count; i++ )
    {
        const char* line = lines[i];

        for( int e = 0; e < count; e++ )
            if( strncmp(lines[i], from[e], strlen(from[e])) == 0 )
                line = to[e];
        fputs(line, f);
    }
    fclose(f);
}

enum Place
{
    PLACE_ASHORE,
    PLACE_ABOARD
};

/** The peer has just dialled: what it was sent, and where it stands. */
static void
check_login(
    struct Peer* peer,
    struct ToriRSServerEmbed* embed,
    const char* state,
    int answer,
    enum Place place)
{
    struct ToriRSServer* world;
    struct ToriRSServerPlayer* player;
    struct ToriRSServerVessel* boat;
    int untold = 0;
    char line[96];

    settle(peer, embed);
    snprintf(line, sizeof(line), "the first byte is the answer %d (got %d)", answer, peer->answer);
    check(peer->answer == answer, state, line);
    check(peer->net.state == TORIRS_NET_GAME, state, "the client reached the game");
    world = ToriRSServer_EmbedWorld(embed);
    player = ToriRSServer_EmbedPlayer(embed, peer->client_id);
    require(player != NULL, "the login took no slot");
    boat = ToriRSServer_VesselAtTile(world, player->x, player->z);
    snprintf(
        line,
        sizeof(line),
        "stands %s at %d,%d,%d",
        place == PLACE_ABOARD ? "aboard" : "ashore",
        player->x,
        player->z,
        player->level);
    if( place == PLACE_ABOARD )
        check(
            boat && boat->owner_uid == player->pid + 1 && boat->cargo_slot == 1 &&
                !ToriRSServer_SceneWalkBlocked(player->level, player->x, player->z),
            state,
            line);
    else
        check(
            !boat && !ToriRSServer_MapInstanceFind(player->x, player->z) && player->x < 6400 &&
                !ToriRSServer_SceneWalkBlocked(player->level, player->x, player->z) &&
                !ToriRSServer_VesselTileSailable(player->level, player->x, player->z),
            state,
            line);
    for( int slot = 0; slot < TORIRSSERVER_VARP_SLOTS; slot++ )
    {
        int varp = ToriRSServer_VarpAtSlot(slot);
        const struct ToriRSServerVarpDef* def = varp < 0 ? NULL : ToriRSServer_ContentVarp(varp);

        if( def && def->transmit && varp < VARP_IDS &&
            peer->varps[varp] != ToriRSServer_Varp(player, varp) )
            untold++;
    }
    snprintf(line, sizeof(line), "the client was told every varp (%d not)", untold);
    check(untold == 0, state, line);
}

/** The client ends and dials again: a new login, then a GAMERECONNECT. */
static void
check_both_logins(
    struct Peer* peer,
    struct ToriRSServerEmbed* embed,
    const char* name,
    const char* state,
    enum Place place)
{
    static int32_t seed = 0x22220000;
    char label[64];
    int32_t key[4];
    int index;

    peer_begin(peer, ToriRSServer_EmbedConnect(embed), seed++);
    peer_dial(peer, name);
    snprintf(label, sizeof(label), "%s, login", state);
    check_login(peer, embed, label, OSRS_LOGINRES_OK, place);

    memcpy(key, peer->net.prev_seed, sizeof(key));
    index = peer->local_index;
    ToriRSServer_EmbedDisconnect(embed, peer->client_id);
    peer_begin(peer, ToriRSServer_EmbedConnect(embed), seed++);
    ToriRS_Network_ArmResume(&peer->net, key, index);
    peer_dial(peer, name);
    snprintf(label, sizeof(label), "%s, reconnect", state);
    check_login(peer, embed, label, OSRS_LOGINRES_RECONNECT_OK, place);
}

int
main(void)
{
    static struct Peer peer;
    static const char* const boats[] = { "raft", "skiff", "sloop" };
    struct ToriRSServerEmbed* embed;

    setvbuf(stdout, NULL, _IOLBF, 0);
    mkdir("build", 0755);
    mkdir(SAVES, 0755);
    setenv("TORIRSSERVER_REV", "osrs243", 1);
    setenv("TORIRSSERVER_SAVES", SAVES, 1);
    setenv("TORIRSSERVER_STAFF_LEVEL", "2", 1);
    setenv("TORIRSSERVER_SKIP_WELCOME", "1", 1);
    /* A scripted client says nothing between the steps: the idle clocks are
     * put out of reach (reconnect_claim_test.c). */
    setenv("TORIRSSERVER_TIMEOUT_NO_RESPONSE_TICKS", "1000000", 1);
    setenv("TORIRSSERVER_TIMEOUT_NO_CONNECTION_TICKS", "1000000", 1);
    embed = ToriRSServer_EmbedStart(NULL);
    if( !embed )
    {
        fprintf(stderr, "login-answer-first: could not start the server\n");
        return 1;
    }

    /* Somebody past the tutorial, standing in Lumbridge. The embed's first
     * client is open from the start; every later one is a new connection. */
    {
        static const char* const from[] = { "name = " };
        static const char* const to[] = { "name = anna\n" };

        save_edit("test/quests/fixtures/fresh_lumbridge.ini", SAVES "/anna.ini", from, to, 1);
    }
    ToriRSServer_EmbedDisconnect(embed, 0);
    check_both_logins(&peer, embed, "anna", "on land", PLACE_ASHORE);

    /* Aboard one's own boat, and the client ends. */
    for( int tier = 1; tier <= 3; tier++ )
    {
        char text[32];
        struct ToriRSServerPlayer* player = ToriRSServer_EmbedPlayer(embed, peer.client_id);

        snprintf(text, sizeof(text), "vesselspawn %d", tier);
        cheat(embed, &peer, text);
        cheat(embed, &peer, "vesselboard");
        require(
            ToriRSServer_VesselAtTile(ToriRSServer_EmbedWorld(embed), player->x, player->z) != NULL,
            "::vesselboard boarded nothing");
        ToriRSServer_EmbedDisconnect(embed, peer.client_id);
        check_both_logins(&peer, embed, "anna", boats[tier - 1], PLACE_ABOARD);
        /* Ashore again: the next tier is this player's slot 1 anew. */
        cheat(embed, &peer, "vesselgoto 3222 3218 0");
        settle(&peer, embed);
        ToriRSServer_EmbedDisconnect(embed, peer.client_id);
        {
            static const char* const from[] = { "aboard = ", "boat1 = ", "varp_sailing_boat_1" };
            static const char* const to[] = { "aboard = 0 0 0\n", "", "" };

            if( tier < 3 )
                save_edit(SAVES "/anna.ini", SAVES "/anna.ini", from, to, 3);
        }
        peer_begin(&peer, ToriRSServer_EmbedConnect(embed), 0x33330000 + tier);
        peer_dial(&peer, "anna");
        settle(&peer, embed);
    }

    /* Aboard, but the boat's place is no sea and the shore is no land: the
     * character comes ashore at the nearest dry tile. */
    cheat(embed, &peer, "vesselspawn 3");
    cheat(embed, &peer, "vesselboard");
    ToriRSServer_EmbedDisconnect(embed, peer.client_id);
    {
        static const char* const from[] = { "x = ", "z = ", "boat1 = " };
        static const char* const to[] = { "x = 3072\n",
                                          "z = 3160\n",
                                          "boat1 = 3 412480 411968 0 110 1 6 0 0\n" };

        save_edit(SAVES "/anna.ini", SAVES "/anna.ini", from, to, 3);
        save_edit(SAVES "/anna.ini", SAVES "/bert.ini", from, to, 3);
    }
    peer_begin(&peer, ToriRSServer_EmbedConnect(embed), 0x44440001);
    peer_dial(&peer, "anna");
    check_login(&peer, embed, "no berth, login", OSRS_LOGINRES_OK, PLACE_ASHORE);
    {
        int32_t key[4];
        int index = peer.local_index;

        memcpy(key, peer.net.prev_seed, sizeof(key));
        ToriRSServer_EmbedDisconnect(embed, peer.client_id);
        {
            static const char* const from[] = { "name = ", "display_name = " };
            static const char* const to[] = { "name = anna\n", "display_name = anna\n" };

            save_edit(SAVES "/bert.ini", SAVES "/anna.ini", from, to, 2);
        }
        peer_begin(&peer, ToriRSServer_EmbedConnect(embed), 0x44440002);
        ToriRS_Network_ArmResume(&peer.net, key, index);
        peer_dial(&peer, "anna");
        check_login(&peer, embed, "no berth, reconnect", OSRS_LOGINRES_RECONNECT_OK, PLACE_ASHORE);
    }

    /* With the bank open. */
    cheat(embed, &peer, "bank");
    settle(&peer, embed);
    ToriRSServer_EmbedDisconnect(embed, peer.client_id);
    check_both_logins(&peer, embed, "anna", "from the bank", PLACE_ASHORE);

    /* In one's house: an instance, released at the logout. */
    cheat(embed, &peer, "poh");
    settle(&peer, embed);
    ToriRSServer_EmbedDisconnect(embed, peer.client_id);
    check_both_logins(&peer, embed, "anna", "from a house", PLACE_ASHORE);

    /* A save that names a square of the instance pool nobody holds. */
    ToriRSServer_EmbedDisconnect(embed, peer.client_id);
    {
        static const char* const from[] = { "x = ", "z = ", "level = " };
        static const char* const to[] = { "x = 6500\n", "z = 100\n", "level = 0\n" };

        save_edit(SAVES "/anna.ini", SAVES "/anna.ini", from, to, 3);
    }
    check_both_logins(&peer, embed, "anna", "a gone instance", PLACE_ASHORE);

    ToriRSServer_EmbedStop(embed);
    if( g_failures )
    {
        printf("login-answer-first: %d FAILURE(S)\n", g_failures);
        return 1;
    }
    printf("login-answer-first: all checks passed\n");
    return 0;
}
