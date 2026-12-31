/*
 * osrs1 at codec level: golden bytes through the generated executor
 * (src/net/rev/osrs1/osrs1_exec.c), the info-stream readers
 * (3rd/rsprot/streams/info_osrs1.c) and the login driver's opcodes.
 *
 * Every server payload below is what tools/os1_dummy_server writes for it --
 * encoded by hand from the rev-1 client's reader (LostCity's refactor,
 * jagex3/client/Client.java), not from rsprot -- and, where LostCity's
 * Engine2007 has an encoder (src/network/os1/server/codec/game), the bytes
 * that encoder writes for the same values (marked E2007). Every client payload
 * is the Java client's writer, by hand (Client.java's p1Enc sites).
 */
#include "net/login/login_os1.h"
#include "net/proto/proto_out.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "net/rev/revpacket.h"
#include "packets/if_opensub.h"
#include "packets/if_settext.h"
#include "packets/move_click_rs.h"
#include "packets/opheld1_os1.h"
#include "packets/rebuild_normal_os1.h"
#include "packets/update_stat_rs.h"
#include "packets/varp_large.h"
#include "packets/varp_small.h"
#include "rsprot_buf.h"
#include "streams/rsprot_info.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail;

#define CHECK(c, ...)                                                                              \
    do                                                                                             \
    {                                                                                              \
        if( !(c) )                                                                                 \
        {                                                                                          \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                   \
            fprintf(stderr, __VA_ARGS__);                                                          \
            fprintf(stderr, "\n");                                                                 \
            g_fail++;                                                                              \
        }                                                                                          \
    } while( 0 )

static int
unhex(char const* s, uint8_t* out)
{
    int n = 0;
    while( s[0] && s[1] )
    {
        unsigned v;
        sscanf(s, "%2x", &v);
        out[n++] = (uint8_t)v;
        s += 2;
    }
    return n;
}

static struct GameProtoRevTable const* R;

/* Decode `hex` as the server prot `name` names, by its opcode in the table. */
static int
decode(int name, char const* hex, struct RevPacket* out)
{
    static uint8_t buf[1024];
    int wire = R->packetin_wire(name);
    int len = unhex(hex, buf);
    int size;

    CHECK(wire >= 0, "no opcode for name %d", name);
    size = R->packetin_size(wire);
    CHECK(size < 0 || size == len, "name %d: %d bytes for a %d-byte opcode %d", name, len, size,
          wire);
    memset(out, 0, sizeof(*out));
    return R->parse_wire(R, wire, buf, len, out);
}

static void
test_table(void)
{
    /* Opcodes and sizes the rev-1 client's Protocol.SERVERPROT_SIZES gives. */
    static struct
    {
        int wire, size;
    } const k[] = {
        { 21, PKTIN_LENGTH_VARU16 }, /* REBUILD_NORMAL */
        { 113, PKTIN_LENGTH_VARU16 }, /* PLAYER_INFO */
        { 167, PKTIN_LENGTH_VARU16 }, /* NPC_INFO */
        { 100, PKTIN_LENGTH_VARU8 },  /* MESSAGE_GAME */
        { 147, 2 },  { 184, 7 },  { 208, 6 }, { 88, 3 },  { 180, 6 },
        { 141, 6 },  { 214, 28 }, { 246, 3 }, { 245, 14 }, { 1, 2 },
    };
    for( size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++ )
        CHECK(R->packetin_size(k[i].wire) == k[i].size, "opcode %d: size %d, want %d", k[i].wire,
              R->packetin_size(k[i].wire), k[i].size);
    /* Opcodes the build does not have frame as nothing. */
    CHECK(R->packetin_code(0) == PKT_NAME_NONE, "opcode 0 is not an osrs1 prot");
    CHECK(R->packetin_code(255) == PKT_NAME_NONE, "opcode 255 is not an osrs1 prot");
    CHECK(R->number == 1 && R->client_version == 1, "revision 1");
    CHECK(R->opcode_smart2 == 0, "one opcode byte");
    CHECK(R->login == &g_login_os1_vtable, "the os1 login driver");
    CHECK(GameProtoRev_ByName("osrs1") == R, "a manifest's rev=osrs1 names this table");
    /* Every fixed-size server prot's layout reads exactly the bytes its row
     * frames -- a modern layout under a rev-1 row (UPDATE_RUNENERGY's two-byte
     * energy against the one-byte percent Client.java reads) is refused by the
     * executor and dropped by the net layer, silently. */
    {
        static uint8_t zero[64];
        int rows = 0;

        for( int w = 0; w < 256; w++ )
        {
            struct RevPacket p;
            int size = R->packetin_size(w);

            if( R->packetin_code(w) == PKT_NAME_NONE || size < 0 )
                continue;
            CHECK(size <= (int)sizeof(zero), "opcode %d: %d bytes", w, size);
            memset(&p, 0, sizeof(p));
            CHECK(R->parse_wire(R, w, zero, size, &p) > 0, "opcode %d: refuses its %d bytes", w,
                  size);
            gameproto_free(&p);
            memset(&p, 0, sizeof(p));
            CHECK(R->parse_wire(R, w, zero, size + 1, &p) <= 0, "opcode %d: takes %d bytes", w,
                  size + 1);
            gameproto_free(&p);
            rows++;
        }
        CHECK(rows > 50, "%d fixed-size server prots", rows);
    }
    /* And every client codec writes what its row says. */
    {
        struct ProtoOutArgs a;
        uint8_t buf[512];
        int codecs = 0;

        memset(&a, 0, sizeof(a));
        a.command = "";
        a.name = "";
        a.string = "";
        a.description = "";
        a.instructions = "";
        for( int name = 1; name < PKTOUT_NAME_COUNT; name++ )
        {
            int w = R->packetout_code(name);
            int size;

            if( w < 0 || !R->encodes(name) )
                continue;
            size = R->packetout_size(w);
            if( size >= 0 )
                CHECK(R->encode(name, &a, buf, (int)sizeof(buf)) == size,
                      "client opcode %d: writes %d, its row says %d", w,
                      R->encode(name, &a, buf, (int)sizeof(buf)), size);
            codecs++;
        }
        /* 90 rows: IF_BUTTOND and OPHELDT have no rev-1 layout; the mouse,
         * camera, focus, window and friendchat-join events have no writer at
         * any revision. */
        CHECK(codecs == 80, "%d client codecs", codecs);
    }
    printf("ok - table: sizes, one opcode byte, login driver; every fixed-size prot's layout "
           "fits its row both ways\n");
}

static void
test_server(void)
{
    struct RevPacket p;

    /* E2007 RebuildNormalEncoder at (3222, 3218, 0): the first square's key
     * is cache.osrs1/xteas.json's m49_49. */
    CHECK(decode(PKT_NAME_REBUILD_NORMAL,
                 "003236003599df8a170c92429cf3d23d109366df1f8bf8d2d4cd228c5e87e09048996729ced8b5ca"
                 "41b67652d581bb43a8474aa78473330d0d8fcc294e596e488c44d7c826a49fb3855a4a175d56020d"
                 "1795309ce5981adf667c6ff70a375941b9a682f58aadb209462e7554303225d01e5a799761639215"
                 "97e470438d8b77cced8ca66e7b42aff1dbe368163c46c080ce0984b90001921201",
                 &p) > 0,
          "REBUILD_NORMAL");
    CHECK(p._map_rebuild.zonex == 402 && p._map_rebuild.zonez == 402, "rebuild zone %d,%d",
          p._map_rebuild.zonex, p._map_rebuild.zonez);
    CHECK(p._map_rebuild.local_valid && p._map_rebuild.local_x == 54 &&
              p._map_rebuild.local_z == 50 && p._map_rebuild.local_level == 0,
          "rebuild placement %d,%d,%d", p._map_rebuild.local_x, p._map_rebuild.local_z,
          p._map_rebuild.local_level);
    CHECK(p._map_rebuild.region_count == 9, "rebuild keys %d", p._map_rebuild.region_count);
    CHECK(p._map_rebuild.region_keys && p._map_rebuild.region_keys[0] == -544590439 &&
              p._map_rebuild.region_keys[3] == 1725894803,
          "rebuild first key");
    gameproto_free(&p);

    CHECK(decode(PKT_NAME_IF_OPENTOP, "2402", &p) > 0 && p._if_opentop.interface_id == 548,
          "IF_OPENTOP (E2007)");
    CHECK(decode(PKT_NAME_IF_OPENSUB, "ff000941002402", &p) > 0 &&
              p._if_opensub.target_uid == ((548 << 16) | 65) &&
              p._if_opensub.interface_id == 137 && p._if_opensub.type == 1,
          "IF_OPENSUB (E2007) %x %d %d", p._if_opensub.target_uid, p._if_opensub.interface_id,
          p._if_opensub.type);
    CHECK(decode(PKT_NAME_UPDATE_STAT, "8a8300000482", &p) > 0 && p._update_stat.stat == 3 &&
              p._update_stat.level == 10 && p._update_stat.xp == 1154,
          "UPDATE_STAT (E2007)");
    CHECK(decode(PKT_NAME_UPDATE_RUNENERGY, "64", &p) > 0 && p._update_run_energy.run_energy == 100,
          "UPDATE_RUNENERGY (E2007)");
    CHECK(decode(PKT_NAME_MESSAGE_GAME, "57656c636f6d6520746f2052756e6553636170652e00", &p) > 0 &&
              p._message_game.text && !strcmp(p._message_game.text, "Welcome to RuneScape."),
          "MESSAGE_GAME (E2007)");
    gameproto_free(&p);
    CHECK(decode(PKT_NAME_MIDI_SONG, "4c00", &p) > 0 && p._midi_song.id == 76, "MIDI_SONG (E2007)");
    CHECK(decode(PKT_NAME_MIDI_JINGLE, "008a000000", &p) > 0 && p._midi_jingle.id == 10,
          "MIDI_JINGLE (E2007) %d", p._midi_jingle.id);
    CHECK(decode(PKT_NAME_SYNTH_SOUND, "08da010000", &p) > 0 && p._synth_sound.id == 2266 &&
              p._synth_sound.loops == 1 && p._synth_sound.delay == 0,
          "SYNTH_SOUND (E2007)");
    CHECK(decode(PKT_NAME_CHAT_FILTER_SETTINGS, "0000", &p) > 0, "CHAT_FILTER_SETTINGS (E2007)");
    CHECK(decode(PKT_NAME_VARP_SMALL, "ad007f", &p) > 0 && p._varp_small.variable == 173 &&
              p._varp_small.value == 1,
          "VARP_SMALL %d=%d", p._varp_small.variable, p._varp_small.value);
    CHECK(decode(PKT_NAME_VARP_LARGE, "9901000003e8", &p) > 0 && p._varp_large.variable == 281 &&
              p._varp_large.value == 1000,
          "VARP_LARGE %d=%d", p._varp_large.variable, p._varp_large.value);
    CHECK(decode(PKT_NAME_IF_SETTEXT, "6f737273310024020100", &p) > 0 &&
              p._if_settext.component_id == ((548 << 16) | 1) && p._if_settext.text &&
              !strcmp(p._if_settext.text, "osrs1"),
          "IF_SETTEXT");
    gameproto_free(&p);
    CHECK(decode(PKT_NAME_IF_SETHIDE, "020024027f", &p) > 0 &&
              p._if_sethide.component_id == ((548 << 16) | 2) && p._if_sethide.hide == 1,
          "IF_SETHIDE");
    CHECK(decode(PKT_NAME_IF_CLOSESUB, "0224004f", &p) > 0 &&
              p._if_closesub.target_uid == ((548 << 16) | 79),
          "IF_CLOSESUB");
    CHECK(decode(PKT_NAME_UPDATE_REBOOT_TIMER, "0080", &p) > 0 && p._update_reboot_timer.ticks == 0,
          "UPDATE_REBOOT_TIMER");
    CHECK(decode(PKT_NAME_LAST_LOGIN_INFO, "0100007f", &p) > 0 &&
              p._last_login_info.last_ip == 0x7F000001,
          "LAST_LOGIN_INFO %x", p._last_login_info.last_ip);
    CHECK(decode(PKT_NAME_HINT_ARROW, "010005000000", &p) > 0 && p._hint_arrow.type == 1 &&
              p._hint_arrow.id == 5,
          "HINT_ARROW");
    printf("ok - server packets: rebuild (keys, placement), interfaces, stats, varps, chat, "
           "audio\n");
}

static RsprotInfoOp g_ops[512];
static uint8_t g_bytes[8192];

static int
read_info(int npc, char const* hex, RsprotInfoList* list)
{
    static uint8_t buf[1024];
    int len = unhex(hex, buf);

    rsprot_info_list_init(list, g_ops, 512, g_bytes, sizeof(g_bytes));
    if( npc )
        return R->npc_info_read(buf, len, NULL, NULL, list);
    return R->player_info_read(buf, len, list);
}

static int
find(RsprotInfoList const* l, int kind, int from)
{
    for( int i = from; i < l->count; i++ )
        if( l->ops[i].kind == kind )
            return i;
    return -1;
}

static void
test_info(void)
{
    RsprotInfoList l;
    int i;

    /* The first tick: the local player's appearance (op 0), nobody tracked,
     * pid 2 added two tiles east with an appearance. */
    read_info(0,
              "800008185fff024c210003007473657431736f380336033503340333033703280300000000000a012a01"
              "2101000124011a0100120100000000ffff00024e21000c00726568746f38033603350334033303370328"
              "0300000000000a012a012101000124011a0100120100000000ffff00",
              &l);
    CHECK(rsprot_info_list_complete(&l), "PLAYER_INFO tick 0 read exactly");
    i = find(&l, RSPROT_OP_ADD_NEW, 0);
    CHECK(i >= 0 && l.ops[i].value == 2, "new player pid 2");
    i = find(&l, RSPROT_OP_DELTA_XZ, 0);
    CHECK(i >= 0 && l.ops[i].delta_xz.dx == 2 && l.ops[i].delta_xz.dz == 0 &&
              l.ops[i].delta_xz.jump,
          "new player at +2,+0, jump");
    {
        int n = 0;
        char const* names[2] = { "os1test", "other" };
        int combat[2] = { 3, 12 };

        for( i = find(&l, RSPROT_OP_APPEARANCE, 0); i >= 0 && n < 2;
             i = find(&l, RSPROT_OP_APPEARANCE, i + 1), n++ )
        {
            struct PktPlayerAppearance app;
            CHECK(R->appearance_decode(l.ops[i].appearance.appearance, l.ops[i].appearance.len,
                                       &app),
                  "appearance %d decodes", n);
            CHECK(!strcmp(app.name, names[n]) && app.combat_level == combat[n],
                  "appearance %d: '%s' %d", n, app.name, app.combat_level);
            CHECK(app.skill_level == 33, "appearance %d: skill level %d", n, app.skill_level);
        }
        CHECK(n == 2, "two appearances, got %d", n);
    }
    /* Tick 5: the local player unchanged, the tracked one says something. */
    read_info(0, "00cffe017469636b203500", &l);
    CHECK(rsprot_info_list_complete(&l), "PLAYER_INFO say read exactly");
    i = find(&l, RSPROT_OP_SAY, 0);
    CHECK(i >= 0 && !strcmp(l.ops[i].say.text, "tick 5"), "say");

    /* NPC_INFO: slot 5, type 1, at -2,-3; then a walk east. */
    read_info(1, "00000a3a8003e0", &l);
    CHECK(rsprot_info_list_complete(&l), "NPC_INFO tick 0 read exactly");
    i = find(&l, RSPROT_OP_ADD_NEW, 0);
    CHECK(i >= 0 && l.ops[i].value == 5, "npc slot 5");
    i = find(&l, RSPROT_OP_NPCTYPE, 0);
    CHECK(i >= 0 && l.ops[i].value == 1, "npc type 1");
    i = find(&l, RSPROT_OP_DELTA_XZ, 0);
    CHECK(i >= 0 && l.ops[i].delta_xz.dx == -2 && l.ops[i].delta_xz.dz == -3, "npc at -2,-3");
    read_info(1, "01b0", &l);
    CHECK(rsprot_info_list_complete(&l), "NPC_INFO walk read exactly");
    i = find(&l, RSPROT_OP_WALKDIR, 0);
    CHECK(i >= 0 && l.ops[i].value == 4, "npc walks east");
    printf("ok - PLAYER_INFO / NPC_INFO: movement, newcomers, appearance, say\n");
}

static int
encode(int out_name, struct ProtoOutArgs const* a, char const* want_hex)
{
    uint8_t buf[256];
    uint8_t want[256];
    char got[600];
    int n;
    int w;

    /* The opcode byte is ISAAC-keyed; compare the payload only. */
    n = R->encode(out_name, a, buf, (int)sizeof(buf));
    w = unhex(want_hex, want);
    for( int i = 0; i < n && i < 290; i++ )
        sprintf(got + 2 * i, "%02x", buf[i]);
    got[n > 0 ? 2 * n : 0] = 0;
    CHECK(n == w && !memcmp(buf, want, (size_t)w), "client packet %d: got %s want %s", out_name,
          got, want_hex);
    return n == w;
}

static void
test_client(void)
{
    struct ProtoOutArgs a;

    /* MOVE_GAMECLICK to (3225, 3219), no waypoints: p2_alt3 z, p1 run,
     * p2 x (Client.java tryMove). */
    memset(&a, 0, sizeof(a));
    a.route_x = 3225;
    a.route_z = 3219;
    encode(PKTOUT_NAME_MOVE_GAMECLICK, &a, "130c000c99");
    /* With two waypoints: p1_alt2 dx, p1_alt3 dz each. */
    a.route_count = 2;
    a.route_dx[0] = 1;
    a.route_dz[0] = 0;
    a.route_dx[1] = 2;
    a.route_dz[1] = -1;
    a.key_combination = 1;
    encode(PKTOUT_NAME_MOVE_GAMECLICK, &a, "ff80fe81130c010c99");

    /* OPHELD1: p4_alt2 component, p2_alt3 obj, p2_alt3 slot. */
    memset(&a, 0, sizeof(a));
    a.combined_id = (149 << 16) | 0;
    a.obj = 995;
    a.sub = 5;
    encode(PKTOUT_NAME_OPHELD1, &a, "000000956303" "8500");
    /* INV_BUTTON3: p2_alt1 slot, p4_alt1 component, p2_alt3 obj. */
    encode(PKTOUT_NAME_INV_BUTTON3, &a, "0500" "00009500" "6303");

    memset(&a, 0, sizeof(a));
    a.command = "os1e2e";
    encode(PKTOUT_NAME_CLIENT_CHEAT, &a, "6f7331653265" "00");
    memset(&a, 0, sizeof(a));
    encode(PKTOUT_NAME_MAP_BUILD_COMPLETE, &a, "");
    CHECK(R->packetout_code(PKTOUT_NAME_MAP_BUILD_COMPLETE) == 197, "MAP_BUILD_COMPLETE is 197");
    CHECK(R->packetout_code(PKTOUT_NAME_MOVE_GAMECLICK) == 176, "MOVE_GAMECLICK is 176");
    printf("ok - client packets: move, opheld, inv button, cheat, map build complete\n");
}

/* The other direction, through the same osrs1 layouts: what a server encodes
 * (rsprot_exec_encode) and what it decodes from the client
 * (rsprot_exec_decode). One layout serves both, so the bytes are the goldens
 * above. */
static char*
hex_of(uint8_t const* b, int n)
{
    static char out[2048];
    for( int i = 0; i < n && i < 1000; i++ )
        sprintf(out + 2 * i, "%02x", b[i]);
    out[n > 0 ? 2 * (n < 1000 ? n : 1000) : 0] = 0;
    return out;
}

#define SERVER_ENCODES(FN, MSG, WANT)                                                              \
    do                                                                                             \
    {                                                                                              \
        uint8_t tmp_[1024];                                                                        \
        RsprotBuf b_;                                                                              \
        RsprotExec x_;                                                                             \
        rsprot_buf_wrap(&b_, tmp_, (int32_t)sizeof(tmp_));                                         \
        rsprot_exec_encode(&x_, &b_);                                                              \
        FN(&x_, &(MSG));                                                                           \
        CHECK(rsprot_exec_ok(&x_) && !b_.err && !strcmp(hex_of(tmp_, b_.wpos), (WANT)),            \
              #FN ": got %s want %s", hex_of(tmp_, b_.wpos), (WANT));                              \
    } while( 0 )

#define SERVER_DECODES(FN, MSG, HEX)                                                               \
    do                                                                                             \
    {                                                                                              \
        uint8_t in_[256];                                                                          \
        int n_ = unhex((HEX), in_);                                                                \
        RsprotBuf b_;                                                                              \
        RsprotExec x_;                                                                             \
        rsprot_buf_wrap_read(&b_, in_, n_);                                                        \
        rsprot_exec_decode(&x_, &b_);                                                              \
        FN(&x_, &(MSG));                                                                           \
        CHECK(rsprot_exec_ok(&x_) && !b_.err && b_.rpos == n_, #FN ": did not read %s exactly",    \
              (HEX));                                                                              \
    } while( 0 )

static void
test_server_direction(void)
{
    {
        MsgIfOpenSub m = { .type = 1, .interface_id = 137, .destination_combined_id = (548 << 16) | 65 };
        SERVER_ENCODES(packet_if_opensub_osrs1_out, m, "ff000941002402");
    }
    {
        MsgUpdateStatRs m = { .stat = 3, .experience = 1154, .level = 10 };
        SERVER_ENCODES(packet_update_stat_rs_osrs1_out, m, "8a8300000482");
    }
    {
        MsgVarpSmall s = { .id = 173, .value = 1 };
        MsgVarpLarge l = { .id = 281, .value = 1000 };
        MsgIfSetText t = { .combined_id = (548 << 16) | 1, .text = "osrs1" };
        SERVER_ENCODES(packet_varp_small_osrs1_out, s, "ad007f");
        SERVER_ENCODES(packet_varp_large_osrs1_out, l, "9901000003e8");
        SERVER_ENCODES(packet_if_settext_osrs1_out, t, "6f737273310024020100");
    }
    {
        /* The rebuild, keys and all: decode the golden, encode it back. */
        static char const golden[] =
            "003236003599df8a170c92429cf3d23d109366df1f8bf8d2d4cd228c5e87e09048996729ced8b5ca"
            "41b67652d581bb43a8474aa78473330d0d8fcc294e596e488c44d7c826a49fb3855a4a175d56020d"
            "1795309ce5981adf667c6ff70a375941b9a682f58aadb209462e7554303225d01e5a799761639215"
            "97e470438d8b77cced8ca66e7b42aff1dbe368163c46c080ce0984b90001921201";
        MsgRebuildNormalOs1 m;

        memset(&m, 0, sizeof(m));
        SERVER_DECODES(packet_rebuild_normal_os1_osrs1_out, m, golden);
        CHECK(m.local_x == 54 && m.local_z == 50 && m.zone_x == 402 && m.zone_z == 402 &&
                  m.xtea_count == 9 && m.keys[0][0] == -544590439,
              "rebuild fields");
        SERVER_ENCODES(packet_rebuild_normal_os1_osrs1_out, m, golden);
    }
    {
        MsgMoveClickRs m;
        MsgOpheld h;

        memset(&m, 0, sizeof(m));
        SERVER_DECODES(packet_move_click_rs_osrs1_in, m, "ff80fe81130c010c99");
        CHECK(m.route_x == 3225 && m.route_z == 3219 && m.route_count == 2 &&
                  m.route_dx[0] == 1 && m.route_dz[0] == 0 && m.route_dx[1] == 2 &&
                  m.route_dz[1] == -1 && m.key_combination == 1,
              "MOVE_GAMECLICK decoded: (%d,%d) %d waypoints run %d", m.route_x, m.route_z,
              m.route_count, m.key_combination);
        memset(&h, 0, sizeof(h));
        SERVER_DECODES(packet_opheld1_os1_osrs1_in, h, "0000009563038500");
        CHECK(h.combined_id == (149 << 16) && h.obj == 995 && h.sub == 5,
              "OPHELD1 decoded: %x %d %d", h.combined_id, h.obj, h.sub);
    }
    printf("ok - server direction: osrs1 layouts encode the goldens and decode the client's "
           "bytes\n");
}

int
main(void)
{
    R = GameProtoRev_OSRS1();
    test_table();
    test_server();
    test_info();
    test_client();
    test_server_direction();
    if( g_fail )
    {
        fprintf(stderr, "osrs1-codec: %d failure(s)\n", g_fail);
        return 1;
    }
    printf("osrs1-codec: all tests passed\n");
    return 0;
}
