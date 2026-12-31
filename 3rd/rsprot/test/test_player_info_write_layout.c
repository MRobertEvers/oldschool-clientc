/*
 * PLAYER_INFO's extended-info tail at every revision RSProt lays out for the
 * server (241, 242, 243): written by player_info_layout_write from the
 * revision's generated layout (streams/player_info_layout.c) and read back by
 * the client's generated reader for the same revision (player_info_osrs<N>,
 * from RSProx's PlayerInfoClient). The two are generated from the same
 * spec/streams/player_info.ini rows, so this is the check that the writer
 * walks them as the reader does.
 *
 * One update carries every block the server writes, so a block in the wrong
 * place, a wrong continuation bit or a wrong transform reads back as garbage
 * in that block or the ones after it. Each value is chosen so a transform
 * slip (+128, negation, byte order) changes it.
 */
#include "streams/player_info_write.h"
#include "streams/player_info_layout.h"
#include "streams/rsprot_info.h"
#include "streams/npc_info.h"
#include "streams/player_info.h"

#include "rsprot_buf.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The client's reader state: one player table, as the client's executor holds
 * it (net/proto/proto_info.c wraps the same three calls). */
static RsprotPlayerInfo g_pi;

static int g_failures;
static uint8_t g_info_bytes[1 << 16];

#define CHECK(cond, ...)                                                                   \
    do                                                                                     \
    {                                                                                      \
        fprintf(stderr, (cond) ? "  ok   " : "  FAIL ");                                   \
        fprintf(stderr, __VA_ARGS__);                                                      \
        fprintf(stderr, "\n");                                                             \
        if( !(cond) )                                                                      \
            g_failures++;                                                                  \
    } while( 0 )

#define LOCAL_INDEX 42

static int32_t
gpi_coord(int level, int x, int z)
{
    return (int32_t)(((level & 3) << 28) | ((x & 16383) << 14) | (z & 16383));
}

static int g_rev;

static int
roundtrip(struct RsprotPlayerInfoWriter* server, const struct RsprotPlayerExt* ext,
          uint8_t const* appearance, int appearance_len, struct RsprotInfoOp* ops, int cap)
{
    uint8_t bytes[4096];
    struct RsprotBuf buf;
    RsprotInfoList list;
    struct RsprotPlayerUpdate update = {
        .index = LOCAL_INDEX,
        .visible = 1,
        .coord = gpi_coord(0, 3200, 3200),
        .ext = ext,
        .appearance = appearance,
        .appearance_len = appearance_len,
    };

    rsprot_buf_wrap(&buf, bytes, sizeof(bytes));
    player_info_layout_write(&buf, server, &update, 1, player_info_v6_write(rsprot_osrs(g_rev)));
    CHECK(rsprot_buf_ok(&buf), "the packet stays within its buffer");
    rsprot_info_list_init(&list, ops, cap, g_info_bytes, (int)sizeof(g_info_bytes));
    return player_info_osrs(rsprot_osrs(g_rev))(&g_pi, bytes, (int)buf.wpos, &list);
}

static struct RsprotInfoOp const*
find_nth(struct RsprotInfoOp const* ops, int n, RsprotInfoOpKind kind, int nth)
{
    for( int i = 0; i < n; i++ )
        if( ops[i].kind == kind && nth-- == 0 )
            return &ops[i];
    return NULL;
}

static void
one_revision(void)
{
    struct RsprotPlayerInfoWriter server;
    struct RsprotInfoOp ops[64];
    /* 30 + 2047 * 18 bits = 4608 bytes; a 4096-byte array here was read
     * 512 bytes past its end for as long as the buffer let a cursor run on. */
    uint8_t init_bytes[4608];
    struct RsprotBuf init;
    struct RsprotPlayerExt ext;
    static uint8_t const appearance[] = { 0x00, 0x01, 0x83, 0xff, 0x10, 0x7f };
    static uint8_t const chat[] = { 0x11, 0x92, 0x03, 0xf4 };
    struct RsprotInfoOp const* op;
    int n;

    rsprot_buf_wrap(&init, init_bytes, sizeof(init_bytes));
    rsprot_player_info_write_init(&init, LOCAL_INDEX, gpi_coord(0, 3200, 3200));
    rsprot_player_info_reset(&g_pi, LOCAL_INDEX);
    CHECK(rsprot_buf_ok(&init) && init.wpos == 4608, "the init block fits its buffer (%d bytes)",
          (int)init.wpos);
    rsprot_player_info_init(&g_pi, init_bytes, (int)init.wpos);
    rsprot_player_info_writer_init(&server, LOCAL_INDEX, gpi_coord(0, 3200, 3200));

    memset(&ext, 0, sizeof(ext));
    ext.has_exact_move = 1;
    ext.exact_start_x = -2;
    ext.exact_start_z = 3;
    ext.exact_end_x = 4;
    ext.exact_end_z = -5;
    ext.exact_start_cycle = 7;
    ext.exact_end_cycle = 300;
    ext.exact_facing = 1280;
    ext.has_tint = 1;
    ext.tint_start_cycle = 2;
    ext.tint_end_cycle = 400;
    ext.tint_hue = 10;
    ext.tint_saturation = -20;
    ext.tint_lightness = 30;
    ext.tint_weight = 99;
    ext.has_seq = 1;
    ext.seq_id = 1234;
    ext.seq_delay = 5;
    ext.has_hit = 1;
    ext.hit_type = 1;
    ext.hit_value = 17;
    ext.hit_delay = 3;
    ext.hit_extra_count = 1;
    ext.hit_extra[0].type = 2;
    ext.hit_extra[0].value = 300;
    ext.hit_extra[0].delay = 9;
    ext.has_spotanim = 1;
    ext.spotanim_count = 1;
    ext.spotanims[0].slot = 3;
    ext.spotanims[0].id = 1500;
    ext.spotanims[0].height_delay = (92 << 16) | 25;
    ext.has_headbar = 1;
    ext.headbar_type = 0;
    ext.headbar_duration = 40;
    ext.headbar_start_delay = 6;
    ext.headbar_start_fill = 20;
    ext.headbar_end_fill = 200;
    ext.headbar_extra_count = 1;
    ext.headbar_extra[0].type = 0;
    ext.headbar_extra[0].start_delay = 9;
    ext.headbar_extra[0].start_fill = 150;
    ext.has_transparency = 1;
    ext.transparency_start_cycle = 30;
    ext.transparency_end_cycle = -1;
    ext.transparency_from = 0;
    ext.transparency_to = 255;
    ext.transparency_use_start = 1;
    ext.has_chat = 1;
    ext.chat_colour_effect = 0x0201;
    ext.chat_type = 2;
    ext.chat_data = chat;
    ext.chat_len = (int)sizeof(chat);
    ext.has_face = 1;
    rsprot_face_init(&ext.face);
    ext.face.kind = RSPROT_FACE_KIND_ANGLE;
    ext.face.angle = 1536;
    ext.has_temp_move_speed = 1;
    ext.temp_move_speed = 2;
    ext.has_move_speed = 1;
    ext.move_speed = 1;
    ext.has_name_extras = 1;
    ext.name_before = "<col=ff0000>";
    ext.name_after = "</col>";
    ext.name_after_level = " (skill 9)";
    ext.has_player_reset = 1;
    ext.player_reset = 7;

    fprintf(stderr, "osrs%d player info: every block the server writes, in one update\n", g_rev);
    n = roundtrip(&server, &ext, appearance, (int)sizeof(appearance), ops, 64);

    /* The first delay (the server's start cycle) arrives as end_cycle_delta:
     * the world names the end of the glide onto the start tile `move_end`
     * (world_cycle.c, World_UpdateExactMove). */
    op = find_nth(ops, n, RSPROT_OP_EXACT_MOVE, 0);
    CHECK(op && op->exact_move.start_x == -2 && op->exact_move.start_z == 3 &&
              op->exact_move.end_x == 4 && op->exact_move.end_z == -5 &&
              op->exact_move.end_cycle_delta == 7 && op->exact_move.start_cycle_delta == 300 &&
              op->exact_move.facing == 1280,
          "exact move (%d %d %d %d %d %d %d)", op ? op->exact_move.start_x : 0,
          op ? op->exact_move.start_z : 0, op ? op->exact_move.end_x : 0,
          op ? op->exact_move.end_z : 0, op ? op->exact_move.start_cycle_delta : 0,
          op ? op->exact_move.end_cycle_delta : 0, op ? op->exact_move.facing : 0);
    op = find_nth(ops, n, RSPROT_OP_TINT, 0);
    CHECK(op && op->tint.start_cycle_delta == 2 && op->tint.end_cycle_delta == 400 &&
              (int8_t)op->tint.hue == 10 && (int8_t)op->tint.saturation == -20 &&
              (int8_t)op->tint.lightness == 30 && (uint8_t)op->tint.weight == 99,
          "tinting (%d %d %d %d)", op ? op->tint.hue : 0, op ? op->tint.saturation : 0,
          op ? op->tint.lightness : 0, op ? op->tint.weight : 0);
    op = find_nth(ops, n, RSPROT_OP_SEQUENCE, 0);
    CHECK(op && op->sequence.sequence_id == 1234 && op->sequence.delay == 5, "sequence");
    op = find_nth(ops, n, RSPROT_OP_DAMAGE, 0);
    CHECK(op && op->damage.damage_type == 1 && op->damage.damage == 17 && op->damage.delay == 3,
          "first hitmark");
    op = find_nth(ops, n, RSPROT_OP_DAMAGE, 1);
    CHECK(op && op->damage.damage_type == 2 && op->damage.damage == 300 && op->damage.delay == 9,
          "second hitmark");
    op = find_nth(ops, n, RSPROT_OP_SPOTANIM, 0);
    CHECK(op && op->spotanim.slot == 3 && op->spotanim.spotanim_id == 1500 &&
              op->spotanim.height_delay == ((92 << 16) | 25) && !op->spotanim.loop,
          "spot anim");
    op = find_nth(ops, n, RSPROT_OP_HEADBAR, 0);
    CHECK(op && op->headbar.type == 0 && op->headbar.duration == 40 &&
              op->headbar.start_delay == 6 && op->headbar.start_fill == 20 &&
              op->headbar.end_fill == 200,
          "first headbar");
    op = find_nth(ops, n, RSPROT_OP_HEADBAR, 1);
    CHECK(op && op->headbar.start_delay == 9 && op->headbar.start_fill == 150, "second headbar");
    op = find_nth(ops, n, RSPROT_OP_APPEARANCE, 0);
    CHECK(op && op->appearance.len == (int)sizeof(appearance) &&
              memcmp(op->appearance.appearance, appearance, sizeof(appearance)) == 0,
          "appearance bytes in order");
    op = find_nth(ops, n, RSPROT_OP_TRANSPARENCY, 0);
    CHECK(op && (int16_t)op->transparency.start_cycle_delta == 30 &&
              (int16_t)op->transparency.end_cycle_delta == -1 &&
              (uint8_t)op->transparency.from == 0 && (uint8_t)op->transparency.to == 255 &&
              op->transparency.use_start,
          "transparency");
    op = find_nth(ops, n, RSPROT_OP_CHAT, 0);
    CHECK(op && op->chat.colour_effect == 0x0201 && op->chat.type == 2 &&
              op->chat.length == sizeof(chat) && memcmp(op->chat.data, chat, sizeof(chat)) == 0,
          "chat");
    op = find_nth(ops, n, RSPROT_OP_FACE_ANGLE, 0);
    CHECK(op && op->face_angle.angle == 1536 && !op->face_angle.instant, "face angle");
    op = find_nth(ops, n, RSPROT_OP_TEMP_MOVE_SPEED, 0);
    CHECK(op && op->value == 2, "temporary move speed");
    op = find_nth(ops, n, RSPROT_OP_MOVE_SPEED, 0);
    CHECK(op && op->value == 1, "move speed");
    op = find_nth(ops, n, RSPROT_OP_NAME_EXTRAS, 0);
    CHECK(op && strcmp(op->name_extras.before_name, "<col=ff0000>") == 0 &&
              strcmp(op->name_extras.after_name, "</col>") == 0 &&
              strcmp(op->name_extras.after_combat_level, " (skill 9)") == 0,
          "name extras (%s|%s|%s)", op ? op->name_extras.before_name : "-",
          op ? op->name_extras.after_name : "-", op ? op->name_extras.after_combat_level : "-");
    op = find_nth(ops, n, RSPROT_OP_RESET, 0);
    CHECK(op && op->value == 7, "player reset (%d)", op ? (int)op->value : -1);
    /* The first update after the GPI seed places the stationary local player
     * on the seed's tile: nothing else carries it. */
    op = find_nth(ops, n, RSPROT_OP_ABS_XZLEVEL, 0);
    CHECK(op && op->xz_level.x == 3200 && op->xz_level.z == 3200,
          "the first update places the local player at the seed (%d,%d)",
          op ? op->xz_level.x : -1, op ? op->xz_level.z : -1);

    /* MOVE_SPEED alone: the run orb switched off on a tick nothing else
     * changed. The extended bit must still go up, or the client keeps the old
     * speed (live 2026-11-18: walk steps covered at run speed). */
    fprintf(stderr, "osrs%d player info: a move speed with no other block\n", g_rev);
    memset(&ext, 0, sizeof(ext));
    ext.has_move_speed = 1;
    ext.move_speed = 1;
    n = roundtrip(&server, &ext, NULL, 0, ops, 64);
    op = find_nth(ops, n, RSPROT_OP_MOVE_SPEED, 0);
    CHECK(op && op->value == 1, "move speed on its own (%d)", op ? (int)op->value : -1);
    /* A line in a pattern of three colours: their bytes are behind the text,
     * and what follows it is still read from its own place. */
    fprintf(stderr, "osrs%d player info: a patterned line, and blocks after it\n", g_rev);
    {
        static uint8_t const pattern[] = { 0, 9, 35 };
        struct RsprotInfoOp more[64];
        int count;

        memset(&ext, 0, sizeof(ext));
        ext.has_chat = 1;
        ext.chat_colour_effect = 15 << 8 | 1;
        ext.chat_pattern = pattern;
        ext.chat_data = chat;
        ext.chat_len = (int)sizeof(chat);
        ext.has_face = 1;
        rsprot_face_init(&ext.face);
        ext.face.kind = RSPROT_FACE_KIND_ANGLE;
        ext.face.angle = 512;
        ext.has_seq = 1;
        ext.seq_id = 1234;
        ext.has_move_speed = 1;
        ext.move_speed = 2;
        ext.has_spotanim = 1;
        ext.spotanim_count = 1;
        ext.spotanims[0].id = 1500;
        count = roundtrip(&server, &ext, appearance, (int)sizeof(appearance), more, 64);
        op = find_nth(more, count, RSPROT_OP_CHAT, 0);
        CHECK(
            op && op->chat.colour_effect == (15 << 8 | 1) && op->chat.length == sizeof(chat) &&
                memcmp(op->chat.data, chat, sizeof(chat)) == 0 && op->chat.pattern_count == 3 &&
                memcmp(op->chat.pattern, pattern, sizeof(pattern)) == 0,
            "the line and its pattern");
        op = find_nth(more, count, RSPROT_OP_FACE_ANGLE, 0);
        CHECK(op && op->face_angle.angle == 512, "face angle beside it");
        op = find_nth(more, count, RSPROT_OP_SEQUENCE, 0);
        CHECK(op && op->sequence.sequence_id == 1234, "sequence beside it");
        op = find_nth(more, count, RSPROT_OP_MOVE_SPEED, 0);
        CHECK(op && op->value == 2, "move speed beside it");
        op = find_nth(more, count, RSPROT_OP_SPOTANIM, 0);
        CHECK(op && op->spotanim.spotanim_id == 1500, "spot anim beside it");
        op = find_nth(more, count, RSPROT_OP_APPEARANCE, 0);
        CHECK(op && op->appearance.len == (int)sizeof(appearance), "appearance beside it");
    }
    /* ...and a stationary player with extended info did not move: the
     * reference clears its moved flag and queues nothing (class109.method3799).
     * A placement here snapped a player still drawing its last step onto the
     * server tile whenever the run orb was toggled. */
    CHECK(find_nth(ops, n, RSPROT_OP_ABS_XZLEVEL, 0) == NULL,
          "a later stationary update carries no position");

}

int
main(void)
{
    static int const revs[] = { 241, 242, 243 };

    for( size_t i = 0; i < sizeof(revs) / sizeof(revs[0]); i++ )
    {
        g_rev = revs[i];
        assert(player_info_v6_write(rsprot_osrs(g_rev)));
        assert(player_info_osrs(rsprot_osrs(g_rev)));
        one_revision();
    }
    if( g_failures )
    {
        fprintf(stderr, "player-info-layout: %d failure(s)\n", g_failures);
        return 1;
    }
    fprintf(stderr, "player-info-layout: all checks passed (241, 242, 243)\n");
    return 0;
}
