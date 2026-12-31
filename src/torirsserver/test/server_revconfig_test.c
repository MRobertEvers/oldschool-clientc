/*
 * The server revconfig (torirs_server_revconfig.h) and the login CRC check it
 * turns on (docs/PACK_REVCONFIG.md, phase 7).
 *
 * Three parts:
 *
 *   1. The parser: the file's grammar is strict, so an unknown section or
 *      key, a key stated twice, a missing [server] key or a value that does
 *      not read is refused, naming the line.
 *   2. The boot: TORIRSSERVER_SERVER_REVCONFIG names the file; the boot loads
 *      the pack revconfig it names for its layout hash, and a server cache
 *      whose stamp carries another pack revconfig's hash is refused.
 *   3. The login: with `[login] check_crcs = 1`, a client whose CRC block
 *      states the reference-table CRCs of the client cache the world's JS5
 *      serves logs in; one CRC changed and the login is answered 6, "game
 *      updated", with no player made. With the check off the same changed
 *      block logs in.
 *
 * Run: make -C src test-torirsserver-revconfig
 */

#include "torirsserver/torirs_server.h"
#include <assert.h>
#include "torirsserver/torirs_server_embed.h"
#include "torirsserver/torirs_server_revconfig.h"
#include "torirsserver/torirs_server_session.h"
#include "torirsserver/torirs_server_wire.h"

#include "cmd/cmdbus.h"
#include "net/login/login_osrs_block.h"
#include "net/net.h"
#include "net/net_out.h"
#include "net/rev/gameproto_revisions.h"

#include "rscache_packrevconfig.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static int g_failures;

static void
check(
    int condition,
    const char* what)
{
    printf("server-revconfig: %-66s %s\n", what, condition ? "ok" : "FAILED");
    if( !condition )
        g_failures++;
}

/* ---- 1. the parser ------------------------------------------------------- */

static int
parse(
    const char* text,
    struct ToriRSServerRevconfig* out,
    char* err,
    size_t err_size)
{
    err[0] = '\0';
    return ToriRSServer_RevconfigParse("dir/server_revconfig_t.ini", text, strlen(text), out, err,
                                       err_size);
}

static void
test_parser(void)
{
    struct ToriRSServerRevconfig rc;
    char err[2600];

    check(parse("; a comment\n[server]\npack_revconfig = pack_revconfig_t.ini ; beside it\n"
                "wire = osrs243\n\n[logout]\nno_connection_ticks = 500\nno_response_ticks=420\n"
                "[login]\n# the check\ncheck_crcs = 1\n",
                &rc, err, sizeof(err)),
          "a whole file parses");
    check(strcmp(rc.pack_revconfig, "dir/pack_revconfig_t.ini") == 0,
          "pack_revconfig resolves against the file's directory");
    check(strcmp(rc.wire, "osrs243") == 0, "[server] wire");
    check(rc.no_connection_ticks == 500 && rc.no_response_ticks == 420, "[logout] both clocks");
    check(rc.check_crcs == 1 && rc.check_crcs_stated, "[login] check_crcs = 1");

    check(parse("[server]\npack_revconfig = /abs/p.ini\nwire = osrs239\n", &rc, err, sizeof(err)),
          "[logout] and [login] are optional");
    check(strcmp(rc.pack_revconfig, "/abs/p.ini") == 0, "an absolute pack_revconfig is kept");
    check(rc.no_connection_ticks == 0 && rc.check_crcs == 0 && !rc.check_crcs_stated,
          "unstated rules stay unstated (the check off)");

    check(!parse("[server]\npack_revconfig = p.ini\nwire = osrs243\nwires = osrs243\n", &rc, err,
                 sizeof(err)) &&
              strstr(err, "unknown key 'wires' in [server]") && strstr(err, ":4:"),
          "an unknown key is refused, naming the key and the line");
    check(!parse("[server]\npack_revconfig = p.ini\nwire = osrs243\n[login]\nidle_ticks = 5\n", &rc,
                 err, sizeof(err)) &&
              strstr(err, "unknown key 'idle_ticks' in [login]"),
          "a key of another section is unknown in this one");
    check(!parse("[server]\npack_revconfig = p.ini\nwire = osrs243\n[features]\nx = 1\n", &rc, err,
                 sizeof(err)) &&
              strstr(err, "unknown section [features]"),
          "an unknown section is refused");
    check(!parse("[server]\npack_revconfig = p.ini\nwire = osrs243\nwire = osrs239\n", &rc, err,
                 sizeof(err)) &&
              strstr(err, "stated twice"),
          "a key stated twice is refused");
    check(!parse("[server]\npack_revconfig = p.ini\n", &rc, err, sizeof(err)) &&
              strstr(err, "wire is required"),
          "a file with no wire is refused");
    check(!parse("[server]\nwire = osrs243\n", &rc, err, sizeof(err)) &&
              strstr(err, "pack_revconfig is required"),
          "a file with no pack_revconfig is refused");
    check(!parse("wire = osrs243\n", &rc, err, sizeof(err)) && strstr(err, "outside any section"),
          "a key outside any section is refused");
    check(!parse("[server]\npack_revconfig = p.ini\nwire = osrs243\n[logout]\nno_response_ticks = "
                 "0\n",
                 &rc, err, sizeof(err)) &&
              strstr(err, "not a tick count"),
          "a tick count of 0 is refused");
    check(!parse("[server]\npack_revconfig = p.ini\nwire = osrs243\n[login]\ncheck_crcs = yes\n",
                 &rc, err, sizeof(err)) &&
              strstr(err, "0 or 1"),
          "check_crcs other than 0 or 1 is refused");
    check(!parse("[server]\npack_revconfig = p.ini\nwire = osrs243\nnonsense\n", &rc, err,
                 sizeof(err)) &&
              strstr(err, "not `key = value`"),
          "a line that is not key = value is refused");
}

/* ---- 2. the boot ----------------------------------------------------------- */

static char g_dir[512];

static void
put(
    const char* rel,
    const char* text)
{
    char path[1024];
    FILE* out;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    out = fopen(path, "wb");
    if( !out )
    {
        fprintf(stderr, "server-revconfig: cannot write %s\n", path);
        exit(1);
    }
    fputs(text, out);
    fclose(out);
}

/* The layout hash of the pack revconfig at `rel`, as torirspack stamps it. */
static uint64_t
layout_hash_of(const char* rel)
{
    struct RSCache_PackRevLoadOptions options;
    struct RSCache_PackRevConfig layout;
    struct RSCache_PackRevError perr;
    char path[1024];
    uint64_t hash = 0;

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    memset(&options, 0, sizeof(options));
    memset(&layout, 0, sizeof(layout));
    memset(&perr, 0, sizeof(perr));
    if( RSCache_PackRevLoad(path, &options, &layout, &perr) == RSCACHE_PACKREV_OK )
        hash = layout.hash;
    else
        fprintf(stderr, "server-revconfig: %s does not load: %s\n", path, perr.message);
    RSCache_PackRevFree(&layout);
    return hash;
}

static int
boot_with(const char* rel)
{
    char path[1024];

    snprintf(path, sizeof(path), "%s/%s", g_dir, rel);
    setenv(TORIRSSERVER_REVCONFIG_ENV, path, 1);
    ToriRSServer_RevconfigReset();
    return ToriRSServer_RevconfigBoot();
}

static void
test_boot(void)
{
    uint64_t hash_a;
    uint64_t hash_b;

    snprintf(g_dir, sizeof(g_dir), "build/server_revconfig_test");
    mkdir("build", 0755);
    mkdir(g_dir, 0755);
    /* Two pack revconfigs that differ in one pack file's content. */
    put("pack_revconfig_a.ini", "[pack]\nrevision = 243\nepoch = dat2\n[ids]\nwide = none\n"
                                "[dat2_pack:server]\nmaster_index = 255\n32 = 32_a.pack\n");
    put("32_a.pack", "0 = stamp\n1 = client_ids\n2 = fields\n");
    put("pack_revconfig_b.ini", "[pack]\nrevision = 243\nepoch = dat2\n[ids]\nwide = none\n"
                                "[dat2_pack:server]\nmaster_index = 255\n32 = 32_b.pack\n");
    put("32_b.pack", "0 = stamp\n1 = client_ids\n2 = fields\n3 = more\n");
    hash_a = layout_hash_of("pack_revconfig_a.ini");
    hash_b = layout_hash_of("pack_revconfig_b.ini");
    check(hash_a != 0 && hash_b != 0 && hash_a != hash_b,
          "two pack revconfigs load, with different layout hashes");

    put("server_revconfig_a.ini", "[server]\npack_revconfig = pack_revconfig_a.ini\n"
                                  "wire = osrs243\n[logout]\nno_connection_ticks = 77\n");
    check(boot_with("server_revconfig_a.ini"), "the boot reads a good server revconfig");
    check(ToriRSServer_Revconfig() && ToriRSServer_Revconfig()->layout_hash == hash_a,
          "and holds the layout hash of the pack revconfig it names");
    check(ToriRSServer_Revconfig() && ToriRSServer_Revconfig()->no_connection_ticks == 77,
          "and its [logout] clock");
    check(ToriRSServer_RevconfigLayoutCheck(hash_a, "server.cache", "REFUSING TO BOOT"),
          "a server cache built from that pack revconfig is accepted");
    check(!ToriRSServer_RevconfigLayoutCheck(hash_b, "server.cache", "REFUSING TO BOOT"),
          "a server cache built from ANOTHER pack revconfig is refused");
    /* A reload holds the rebuilt pair to the pack revconfig as it is NOW: an
     * editor's RUN on a world rewrites it before it builds. */
    check(ToriRSServer_RevconfigLayoutCheckNow(hash_a, "server.cache", "RELOAD REFUSED"),
          "reload: a pair of the unchanged pack revconfig is accepted");
    put("pack_revconfig_a.ini", "[pack]\nrevision = 243\nepoch = dat2\n[ids]\nwide = none\n"
                                "[dat2_pack:server]\nmaster_index = 255\n32 = 32_b.pack\n");
    check(ToriRSServer_RevconfigLayoutCheckNow(hash_b, "server.cache", "RELOAD REFUSED"),
          "reload: the pack revconfig rewritten since the boot, a pair built from it now is accepted");
    check(ToriRSServer_Revconfig() && ToriRSServer_Revconfig()->layout_hash == hash_b,
          "reload: and the process holds the file's new layout hash");
    check(!ToriRSServer_RevconfigLayoutCheckNow(hash_a, "server.cache", "RELOAD REFUSED"),
          "reload: a pair of the layout the file no longer states is refused");
    {
        char gone[1100];
        snprintf(gone, sizeof(gone), "%s/pack_revconfig_a.ini", g_dir);
        remove(gone);
    }
    check(!ToriRSServer_RevconfigLayoutCheckNow(hash_b, "server.cache", "RELOAD REFUSED"),
          "reload: a pack revconfig that no longer loads refuses the reload");
    put("pack_revconfig_a.ini", "[pack]\nrevision = 243\nepoch = dat2\n[ids]\nwide = none\n"
                                "[dat2_pack:server]\nmaster_index = 255\n32 = 32_a.pack\n");

    put("server_revconfig_key.ini", "[server]\npack_revconfig = pack_revconfig_a.ini\n"
                                    "wire = osrs243\n[logout]\nno_conection_ticks = 77\n");
    check(!boot_with("server_revconfig_key.ini") && !ToriRSServer_Revconfig(),
          "the boot refuses a file with an unknown key");
    put("server_revconfig_wire.ini", "[server]\npack_revconfig = pack_revconfig_a.ini\n"
                                     "wire = osrs999\n");
    check(!boot_with("server_revconfig_wire.ini"), "the boot refuses a wire it does not write");
    put("server_revconfig_nopack.ini", "[server]\npack_revconfig = pack_revconfig_none.ini\n"
                                       "wire = osrs243\n");
    check(!boot_with("server_revconfig_nopack.ini"),
          "the boot refuses a pack revconfig that does not load");
    put("server_revconfig_os1.ini", "[server]\npack_revconfig = pack_revconfig_a.ini\n"
                                    "wire = osrs1\n[login]\ncheck_crcs = 1\n");
    check(!boot_with("server_revconfig_os1.ini"),
          "the boot refuses check_crcs on a wire whose login carries no CRC block");
    check(!boot_with("server_revconfig_absent.ini"), "the boot refuses a file that does not read");

    unsetenv(TORIRSSERVER_REVCONFIG_ENV);
    ToriRSServer_RevconfigReset();
    check(ToriRSServer_RevconfigBoot() && !ToriRSServer_Revconfig(),
          "with no server revconfig named, the boot does nothing");
    check(ToriRSServer_RevconfigLayoutCheck(hash_b, "server.cache", "REFUSING TO BOOT"),
          "and holds no server cache to a pack revconfig");
}

/* ---- 3. the login ------------------------------------------------------- */

struct Peer
{
    struct ToriRS_Network net;
    int client_id;
};

static void
seed_fn(
    void* user,
    int32_t* seed)
{
    (void)user;
    seed[0] = 0x13571357;
    seed[1] = 0x24682468;
    seed[2] = 0x0f0f0f0f;
    seed[3] = (int32_t)0xf0f0f0f0;
}

/* The revision the next peer speaks and the pack revconfig it states:
 * osrs243 and the world's own pack name unless a test says otherwise; and
 * whether it logs in as a stock client (no ToriRS subVersion, no names). */
static const char* g_peer_rev = "osrs243";
static const char* g_peer_pack = NULL;
static int g_peer_stock = 0;

static void
peer_login(
    struct Peer* peer,
    int client_id,
    const char* name,
    const uint32_t* crc,
    int crc_count)
{
    struct GameProtoRevTable const* rev = GameProtoRev_ByName(g_peer_rev);

    assert(rev);
    memset(peer, 0, sizeof(*peer));
    peer->client_id = client_id;
    ToriRS_Network_Init(&peer->net, rev, TORIRSSERVER_RSA_PUBLIC_EXPONENT,
                        TORIRSSERVER_RSA_PUBLIC_MODULUS);
    ToriRS_Network_SetSeedFn(&peer->net, seed_fn, NULL);
    ToriRS_Network_SetPackRevconfig(&peer->net, g_peer_pack ? g_peer_pack
                                                            : ToriRSServer_WorldPackName());
    if( g_peer_stock )
        ToriRS_Network_SetLoginStock(&peer->net);
    ToriRS_Network_SetArchiveCrcs(&peer->net, crc, crc_count);
    ToriRS_Network_ConnectLogin(&peer->net, "embedded:0", name, name);
    ToriRS_Network_HandleCmd(&peer->net, TORIRS_CMD_NET_STATUS, NULL, 0);
    {
        uint8_t status = TORIRS_NET_STATUS_CONNECTED;
        ToriRS_Network_HandleCmd(&peer->net, TORIRS_CMD_NET_STATUS, &status, 1);
    }
}

static void
pump(
    struct Peer* peer,
    struct ToriRSServerEmbed* embed,
    int run_tick)
{
    struct ToriRS_CmdHeader header;
    static uint8_t payload[65536];
    static uint8_t inbound[65536];
    struct RevPacket packet;
    int got;

    while( ToriRS_Network_PopOut(&peer->net, &header, payload) )
    {
        if( header.type != TORIRS_NET_OUT_SEND_DATA )
            continue;
        ToriRSServer_EmbedWrite(embed, peer->client_id, payload, header.length);
        ToriRSServer_EmbedPump(embed, 0);
    }
    ToriRSServer_EmbedPump(embed, run_tick);
    while( (got = ToriRSServer_EmbedRead(embed, peer->client_id, inbound, (int)sizeof(inbound))) >
           0 )
        ToriRS_Network_HandleCmd(&peer->net, TORIRS_CMD_NET_RECV, inbound, got);
    while( ToriRS_Network_PopPacket(&peer->net, &packet) )
        ;
}

/* Log `name` in on a fresh embed client; 1 when it reached GAME. */
static int
login(
    struct ToriRSServerEmbed* embed,
    struct Peer* peer,
    const char* name,
    const uint32_t* crc,
    int crc_count)
{
    int client = ToriRSServer_EmbedConnect(embed);

    if( client < 0 )
    {
        fprintf(stderr, "server-revconfig: the embed refused a client\n");
        exit(1);
    }
    peer_login(peer, client, name, crc, crc_count);
    for( int round = 0; round < 80; round++ )
    {
        pump(peer, embed, round % 2 == 0);
        if( peer->net.state == TORIRS_NET_GAME )
            return 1;
    }
    return 0;
}

/* Let the embed client go, so the next login has a slot. */
static void
logout(
    struct ToriRSServerEmbed* embed,
    struct Peer* peer)
{
    ToriRSServer_EmbedDisconnect(embed, peer->client_id);
    ToriRSServer_EmbedPump(embed, 1);
}

static void
test_login(void)
{
    struct ToriRSServerEmbed* embed;
    struct ToriRSServerRevconfig rc;
    struct Peer peer;
    uint32_t served[TORIRS_NET_ARCHIVE_CRC_MAX];
    uint32_t changed[TORIRS_NET_ARCHIVE_CRC_MAX];
    int served_count;
    char err[2600];

    setenv("TORIRSSERVER_REV", "osrs243", 1);
    setenv("TORIRSSERVER_SAVES", "build/server_revconfig_test_saves", 1);
    embed = ToriRSServer_EmbedStart(NULL);
    if( !embed )
    {
        fprintf(stderr, "server-revconfig: could not start the server\n");
        exit(1);
    }

    memset(served, 0, sizeof(served));
    served_count = ToriRSServer_SessionJs5ReferenceCrcs(served, TORIRS_NET_ARCHIVE_CRC_MAX);
    check(served_count > 22, "the world's JS5 store states its reference-table CRCs");
    memcpy(changed, served, sizeof(changed));
    changed[2] ^= 0x00010000u; /* configs: one bit, in a slot written ALT2 */

    /* The check on, installed after the boot: the boot itself would want a
     * server cache to hold the file's pack revconfig to (part 2). */
    check(parse("[server]\npack_revconfig = p.ini\nwire = osrs243\n[login]\ncheck_crcs = 1\n", &rc,
                err, sizeof(err)),
          "a server revconfig with the check on");
    ToriRSServer_RevconfigInstall(&rc);

    check(login(embed, &peer, "alice", served, served_count),
          "check on: the served client cache's CRCs log in");
    check(peer.net.login_reply != OSRS_LOGINRES_CLIENT_OUT_OF_DATE,
          "and was not answered \"game updated\"");
    logout(embed, &peer);

    check(!login(embed, &peer, "bob", changed, served_count),
          "check on: one CRC changed does not log in");
    check(peer.net.login_reply == OSRS_LOGINRES_CLIENT_OUT_OF_DATE,
          "it is answered 6, \"game updated\"");
    check(!ToriRSServer_EmbedPlayer(embed, peer.client_id), "and no player was made for it");
    logout(embed, &peer);

    check(!login(embed, &peer, "carol", NULL, 0),
          "check on: a client that states no CRCs (the old block) does not log in");
    check(peer.net.login_reply == OSRS_LOGINRES_CLIENT_OUT_OF_DATE, "it is answered 6 too");
    logout(embed, &peer);

    rc.check_crcs = 0;
    ToriRSServer_RevconfigInstall(&rc);
    check(login(embed, &peer, "dave", changed, served_count),
          "check off: the changed CRCs log in (nothing reads them)");
    logout(embed, &peer);
    ToriRSServer_RevconfigReset();
    check(login(embed, &peer, "erin", NULL, 0), "no server revconfig: the old block logs in");
    logout(embed, &peer);

    /* The ToriRS agreement (login_osrs_block.h): a marked login states the
     * revision its client speaks and the pack its cache came from, and both
     * are compared with this world's, always. A JS5-filled cache has no
     * pack.stamp; this is what holds it. */
    check(login(embed, &peer, "frank", NULL, 0),
          "a marked client stating this world's osrs243 and pack logs in");
    check(ToriRSServer_WireDropTotals()[PKT_NAME_UPDATE_PID] == 0,
          "osrs243 states the login's index in its reply: UPDATE_PID is carried, not dropped");
    logout(embed, &peer);
    g_peer_rev = "osrs243_loc_npc_obj_seq_varp_varbit";
    check(!login(embed, &peer, "gina", NULL, 0),
          "a client speaking osrs243_loc_npc_obj_seq_varp_varbit does not log in to an osrs243 world");
    check(peer.net.login_reply == OSRS_LOGINRES_CLIENT_OUT_OF_DATE, "it is answered 6");
    check(!ToriRSServer_EmbedPlayer(embed, peer.client_id), "and no player was made for it");
    logout(embed, &peer);
    g_peer_rev = "osrs243";
    g_peer_pack = strcmp(ToriRSServer_WorldPackName(), "pack_revconfig_other") == 0
                      ? "pack_revconfig_osrs243"
                      : "pack_revconfig_other";
    if( strcmp(ToriRSServer_WorldPackName(), OSRS_LOGIN_PACK_NONE) == 0 )
    {
        /* The live world's case until it boots from a server cache: the
         * client states its revconfig's pack, the world has no stamp. */
        check(login(embed, &peer, "hal", NULL, 0),
              "a world booted from no server cache has no pack to compare: a client stating "
              "one logs in");
    }
    else
    {
        check(!login(embed, &peer, "hal", NULL, 0),
              "a client stating another pack revconfig does not log in to a stamped world");
        check(peer.net.login_reply == OSRS_LOGINRES_CLIENT_OUT_OF_DATE, "it is answered 6");
    }
    logout(embed, &peer);
    g_peer_pack = NULL;
    g_peer_stock = 1;
    check(login(embed, &peer, "ivy", NULL, 0),
          "a stock login (no subVersion of ours, no names) logs in to a plain osrs243 world");
    logout(embed, &peer);
    g_peer_stock = 0;

    ToriRSServer_EmbedStop(embed);
}

/* The agreement as a function: every side of it, without a second world. */
static void
test_agreement(void)
{
    const struct ToriRSServerWire* plain = ToriRSServer_WireByName("osrs243");
    const struct ToriRSServerWire* derived = ToriRSServer_WireByName("osrs243_loc_npc_obj_seq_varp_varbit");
    uint8_t body[256];
    char why[512];
    int pos;
    int len;

    assert(plain);
    assert(derived);
    for( int i = 0; i < ToriRSServer_WireCount(); i++ )
    {
        const struct ToriRSServerWire* w = ToriRSServer_WireAt(i);
        char what[160];

        snprintf(what, sizeof(what), "%s says where its client learns its index (%s)", w->name,
                 w->revision >= 239 || w->revision == 1 ? "the login reply" : "UPDATE_PID");
        check(w->local_pid ==
                  (w->revision >= 239 || w->revision == 1 ? WIRE_PID_LOGIN_REPLY : WIRE_PID_PACKET),
              what);
    }
#define BODY(text) (memcpy(body, text, sizeof(text) - 1), len = (int)sizeof(text) - 1, pos = 0)
    BODY("osrs243\0pack_a\0");
    check(ToriRSServer_LoginAgreementHolds(plain, "pack_a", 1, body, len, &pos, why, sizeof(why)),
          "agreement: the matching pair holds");
    check(pos == len, "and the reader is past both names");
    BODY("osrs243\0pack_b\0");
    check(!ToriRSServer_LoginAgreementHolds(plain, "pack_a", 1, body, len, &pos, why,
                                            sizeof(why)),
          "agreement: another pack does not hold");
    check(strcmp(why, "client said osrs243/pack_b, stamp says osrs243/pack_a") == 0,
          "and the sentence names both sides");
    BODY("osrs243_loc_npc_obj_seq_varp_varbit\0pack_a\0");
    check(!ToriRSServer_LoginAgreementHolds(plain, "pack_a", 1, body, len, &pos, why,
                                            sizeof(why)),
          "agreement: another revision does not hold");
    check(strcmp(why, "client said osrs243_loc_npc_obj_seq_varp_varbit/pack_a, stamp says osrs243/pack_a") == 0,
          "and the sentence names both sides");
    BODY("osrs243\0none\0");
    check(!ToriRSServer_LoginAgreementHolds(plain, "pack_a", 1, body, len, &pos, why,
                                            sizeof(why)),
          "agreement: a client of no pack does not hold on a packed world");
    pos = 0;
    check(ToriRSServer_LoginAgreementHolds(plain, OSRS_LOGIN_PACK_NONE, 1, body, len, &pos, why,
                                           sizeof(why)),
          "agreement: and holds on a world of no pack");
    BODY("osrs243\0pack_a\0");
    check(ToriRSServer_LoginAgreementHolds(plain, OSRS_LOGIN_PACK_NONE, 1, body, len, &pos, why,
                                           sizeof(why)),
          "agreement: a client of a pack holds on a world of no pack (no stamp to compare)");
    BODY("osrs243_loc_npc_obj_seq_varp_varbit\0pack_a\0");
    check(!ToriRSServer_LoginAgreementHolds(plain, OSRS_LOGIN_PACK_NONE, 1, body, len, &pos, why,
                                            sizeof(why)),
          "agreement: and another revision does not, on any world");
    BODY("osrs243\0pack_a");
    check(!ToriRSServer_LoginAgreementHolds(plain, "pack_a", 1, body, len, &pos, why,
                                            sizeof(why)),
          "agreement: an unterminated pack name is a refusal, not an abort");
    BODY("\0pack_a\0");
    check(!ToriRSServer_LoginAgreementHolds(plain, "pack_a", 1, body, len, &pos, why,
                                            sizeof(why)),
          "agreement: an empty revision is a refusal");
    memset(body, 'x', 100);
    body[100] = 0;
    len = 101;
    pos = 0;
    check(!ToriRSServer_LoginAgreementHolds(plain, "pack_a", 1, body, len, &pos, why,
                                            sizeof(why)),
          "agreement: an over-long name is a refusal");
    pos = 0;
    check(!ToriRSServer_LoginAgreementHolds(plain, "pack_a", 1, NULL, 0, &pos, why, sizeof(why)),
          "agreement: a marked login with no body is a refusal");
    pos = 0;
    check(ToriRSServer_LoginAgreementHolds(plain, "pack_a", 0, NULL, 0, &pos, why, sizeof(why)),
          "agreement: an unmarked login holds on plain osrs243");
    check(!ToriRSServer_LoginAgreementHolds(derived, "pack_a", 0, NULL, 0, &pos, why,
                                            sizeof(why)),
          "agreement: an unmarked login does not hold on a derived revision");
    check(strstr(why, "osrs243_loc_npc_obj_seq_varp_varbit") != NULL, "and the sentence names the derived revision");
    BODY("osrs243_loc_npc_obj_seq_varp_varbit\0pack_a\0");
    check(ToriRSServer_LoginAgreementHolds(derived, "pack_a", 1, body, len, &pos, why,
                                           sizeof(why)),
          "agreement: osrs243_loc_npc_obj_seq_varp_varbit with its pack holds on an osrs243_loc_npc_obj_seq_varp_varbit world");
#undef BODY
}

int
main(void)
{
    test_agreement();
    test_parser();
    test_boot();
    test_login();
    if( g_failures )
    {
        printf("server-revconfig: %d FAILURE(S)\n", g_failures);
        return 1;
    }
    printf("server-revconfig: all checks passed\n");
    return 0;
}
