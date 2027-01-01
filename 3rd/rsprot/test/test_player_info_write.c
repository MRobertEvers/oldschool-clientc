/*
 * PLAYER_INFO v5 round-trip.
 *
 * The decoder below is a transcription of RSProt's own reference client
 * (osrs-239-desktop/src/test/.../info/PlayerInfoClient.kt) — the same file the
 * encoder was written against, but read in the opposite direction and written
 * independently of it. That is what makes this a test rather than a restatement:
 * it walks the four bit sections the way a client does, tracks the same
 * `skipped` counter, and asserts the same two things the client asserts —
 * that every section ends with `skipped == 0`, and that the extended-info
 * blocks it was promised are the ones that arrive.
 *
 * What it cannot check is whether the FORMAT is right; only a real client can
 * say that. What it does check is that the encoder is self-consistent with the
 * one written statement of the format, which is where off-by-ones in the skip
 * runs and misaligned bit sections live — and those are the failures that
 * produce a stream decoding into the wrong players rather than an error.
 *
 * THE LIMIT OF THAT, demonstrated: this test passed while the encoder wrote an
 * ABSOLUTE coordinate into a field the client adds as a DELTA. A round-trip
 * proves a value survives the bits; it cannot prove the value meant the right
 * thing, because both ends of the round trip are this file's own reading. Only
 * a real client caught it, as a world that built and then went black once the
 * player had been displaced off the loaded scene.
 *
 * Nothing in this repo was masking it. The C client REFUSES PLAYER_INFO at
 * revision 239 (osrs239_parse.c returns -1 rather than decode a moved layout),
 * and the classic rev-230 decoder is a different codec — its local-player op 3
 * is `2 bits level, 7 bits scene x, 7 bits scene z`, an absolute placement
 * inside the scene, not a 30-bit delta. There is no shared reader in which one
 * semantics could paper over the other.
 *
 *     make -C src test-wire-player-info
 */

#include "streams/player_info_write.h"
#include "streams/npc_info_write.h"
#include "streams/rsprot_info.h"
#include "streams/npc_info.h"
#include "streams/player_info.h"

#include "rsprot_buf.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The client's reader state: one player table, as the client's executor holds
 * it (net/proto/proto_info.c wraps the same three calls). */
static RsprotPlayerInfo g_pi;

static int g_failures;

/* The client's 239 readers: the revision's own stream entry points over the
 * player table g_pi, as the client's executor binds them. */
static void
osrs239_playerinfo_set_local(int local_index)
{
    rsprot_player_info_reset(&g_pi, local_index);
}

static void
osrs239_playerinfo_init(uint8_t const* data, int len)
{
    rsprot_player_info_init(&g_pi, data, len);
}

static int
osrs239_player_info_read(uint8_t const* data, int len, RsprotInfoList* out)
{
    return player_info_osrs239(&g_pi, data, len, out);
}

static int
osrs239_npc_info_read(uint8_t const* data, int len, RsprotInfoList* out)
{
    return npc_info_small_v5_osrs239(data, len, NULL, NULL, out);
}

/* The readers write a list; these hand the test its ops, with the strings
 * in one arena the next read reuses. */
static uint8_t g_info_bytes[1 << 16];

static int
osrs239_player_info_read_ops(uint8_t const* data, int len, struct RsprotInfoOp* ops, int cap)
{
    RsprotInfoList list;

    rsprot_info_list_init(&list, ops, cap, g_info_bytes, (int)sizeof(g_info_bytes));
    return osrs239_player_info_read(data, len, &list);
}

static int
osrs239_npc_info_read_ops(uint8_t const* data, int len, struct RsprotInfoOp* ops, int cap)
{
    RsprotInfoList list;

    rsprot_info_list_init(&list, ops, cap, g_info_bytes, (int)sizeof(g_info_bytes));
    return osrs239_npc_info_read(data, len, &list);
}


#define CHECK(cond, ...)                                                                   \
    do                                                                                     \
    {                                                                                      \
        if( !(cond) )                                                                      \
        {                                                                                  \
            fprintf(stderr, "  FAIL ");                                                    \
            fprintf(stderr, __VA_ARGS__);                                                  \
            fprintf(stderr, "\n");                                                         \
            g_failures++;                                                                  \
        }                                                                                  \
        else                                                                               \
        {                                                                                  \
            fprintf(stderr, "  ok   ");                                                    \
            fprintf(stderr, __VA_ARGS__);                                                  \
            fprintf(stderr, "\n");                                                         \
        }                                                                                  \
    } while( 0 )

static void
check_appearance_headicon_index(void)
{
    CHECK(rsprot_appearance_headicon_index(0) == -1, "empty icon mask writes -1");
    CHECK(rsprot_appearance_headicon_index(1) == 0, "first prayer bit writes index 0");
    CHECK(rsprot_appearance_headicon_index(1 << 5) == 5, "prayer bit 5 writes index 5");
    CHECK(
        rsprot_appearance_headicon_index((1 << 2) | (1 << 6)) == 2,
        "one-index wire form deterministically chooses the first active bit");
}

#define SLOTS RSPROT_INFO_PLAYER_SLOTS
#define LOCAL_INDEX 42

/* readStationary: 2-bit type selecting the run width. */
static int
read_stationary(struct RsprotBuf* buf)
{
    int type = rsprot_gbits(buf, 2);
    switch( type )
    {
    case 0:
        return 0;
    case 1:
        return rsprot_gbits(buf, 5);
    case 2:
        return rsprot_gbits(buf, 8);
    default:
        return rsprot_gbits(buf, 11);
    }
}

struct Decoded
{
    int local_index;
    int32_t init_coord;
    int init_low_res_entries;

    int hi_res_seen;
    int hi_res_extended;
    int32_t hi_res_coord;
    int hi_res_teleported;
    int hi_res_opcode;
    int hi_res_direction;

    int low_res_skipped;   /* players covered by section 4 */
    int section_underrun;  /* a section ended with skipped != 0 */

    int ext_flag;
    int ext_hit_count;
    int ext_hit_type;
    int ext_hit_value;
    int ext_hit_delay;
    int ext_hit_slots;
    int ext_temp_move_speed;
    int ext_appearance_len;
    uint8_t ext_appearance[256];
};

static int
read_smart1or2(struct RsprotBuf* buf)
{
    int first = rsprot_g1(buf);

    if( first < 128 )
        return first;
    return ((first << 8) | rsprot_g1(buf)) - 32768;
}

static void
decode_extended(struct RsprotBuf* buf, struct Decoded* out)
{
    int flag = rsprot_g1(buf);

    if( flag & 0x8 )
        flag |= rsprot_g1(buf) << 8;
    if( flag & 0x800 )
        flag |= rsprot_g1(buf) << 16;
    out->ext_flag = flag;

    /* Golden client field order: hitmarks precede traversal and appearance. */
    if( flag & 0x40000 )
    {
        out->ext_hit_count = (128 - rsprot_g1(buf)) & 0xff;
        if( out->ext_hit_count > 0 )
        {
            out->ext_hit_type = read_smart1or2(buf);
            out->ext_hit_value = read_smart1or2(buf);
            out->ext_hit_delay = read_smart1or2(buf);
            out->ext_hit_slots = read_smart1or2(buf);
        }
    }
    if( flag & 0x1000 )
        out->ext_temp_move_speed = (int)(int8_t)rsprot_g1(buf);
    if( flag & 0x20 )
    {
        out->ext_appearance_len = (128 - rsprot_g1(buf)) & 0xff;
        for( int i = 0;
             i < out->ext_appearance_len && i < (int)sizeof(out->ext_appearance);
             i++ )
            out->ext_appearance[i] = (uint8_t)((rsprot_g1(buf) - 128) & 0xff);
    }
}

static void
decode_init(struct RsprotBuf* buf, struct Decoded* out)
{
    rsprot_buf_bit_begin(buf);
    out->init_coord = rsprot_gbits(buf, 30);
    out->init_low_res_entries = 0;
    for( int idx = 1; idx < SLOTS; idx++ )
    {
        if( idx == out->local_index )
            continue;
        (void)rsprot_gbits(buf, 18);
        out->init_low_res_entries++;
    }
    rsprot_buf_bit_end(buf);
}

/**
 * One section of the bit stream.
 *
 * `entries` is how many players the client would iterate here. Returns the
 * number it consumed; a section that ends mid-run sets `section_underrun`,
 * which is precisely the client-side exception this test exists to prevent.
 */
static int
decode_section(
    struct RsprotBuf* buf,
    int entries,
    struct Decoded* out,
    int high_resolution)
{
    int skipped = 0;
    int consumed = 0;

    rsprot_buf_bit_begin(buf);
    for( int i = 0; i < entries; i++ )
    {
        consumed++;
        if( skipped > 0 )
        {
            skipped--;
            continue;
        }
        if( rsprot_gbits(buf, 1) == 0 )
        {
            skipped = read_stationary(buf);
            continue;
        }
        if( high_resolution )
        {
            int extended = rsprot_gbits(buf, 1);
            int opcode = rsprot_gbits(buf, 2);
            out->hi_res_seen++;
            out->hi_res_extended = extended;
            out->hi_res_opcode = opcode;
            if( opcode == 3 )
            {
                int far = rsprot_gbits(buf, 1);
                out->hi_res_teleported = 1;
                out->hi_res_coord = far ? rsprot_gbits(buf, 30) : rsprot_gbits(buf, 12);
            }
            else if( opcode == 0 )
            {
                out->hi_res_teleported = 0;
            }
            else if( opcode == 1 )
            {
                out->hi_res_direction = rsprot_gbits(buf, 3);
            }
            else if( opcode == 2 )
            {
                out->hi_res_direction = rsprot_gbits(buf, 4);
            }
        }
    }
    if( skipped != 0 )
        out->section_underrun = 1;
    rsprot_buf_bit_end(buf);
    return consumed;
}

/**
 * The same walk, but reading the crowd from section 3 -- which is where the
 * client looks from the second tick onward, once it has set a cycle bit on
 * everyone it skipped. Its own function rather than a flag, so the two orders
 * are visibly different things.
 */
static void
decode_tick_late(struct RsprotBuf* buf, struct Decoded* out, int expect_extended)
{
    int const low_res_count = SLOTS - 1 - 1;

    decode_section(buf, 1, out, 1);
    decode_section(buf, 0, out, 1);
    out->low_res_skipped = decode_section(buf, low_res_count, out, 0);
    decode_section(buf, 0, out, 0);

    if( expect_extended )
        decode_extended(buf, out);
}

static void
decode_tick(struct RsprotBuf* buf, struct Decoded* out, int expect_extended)
{
    int const low_res_count = SLOTS - 1 - 1;

    /* Section 1: high resolution, active. One entry — the local player. */
    decode_section(buf, 1, out, 1);
    /* Sections 2 and 3 are empty but still open a reader each. */
    decode_section(buf, 0, out, 1);
    decode_section(buf, 0, out, 0);
    /* Section 4: low resolution, active. */
    out->low_res_skipped = decode_section(buf, low_res_count, out, 0);

    if( expect_extended )
        decode_extended(buf, out);
}

struct GpiClientProbe
{
    int present[SLOTS];
    int x[SLOTS], z[SLOTS], level[SLOTS], speed[SLOTS], jump[SLOTS];
    int appearance[SLOTS];
};

static int32_t gpi_coord(int level, int x, int z)
{ return (int32_t)(((level & 3) << 28) | ((x & 16383) << 14) | (z & 16383)); }

static void
check_gpi_tick(struct RsprotPlayerInfoWriter* server, struct RsprotPlayerUpdate* updates,
               int count, struct GpiClientProbe* client)
{
    uint8_t bytes[8192];
    struct RsprotBuf buf;
    struct RsprotInfoOp ops[128];
    int target = -1;
    rsprot_buf_wrap(&buf,bytes,sizeof(bytes));
    player_info_osrs239_write(&buf,server,updates,count);
    CHECK(rsprot_buf_ok(&buf),"multi-player packet stays within its buffer");
    int n = osrs239_player_info_read_ops(bytes,(int)buf.wpos,ops,128);
    for( int i=0; i<n; ++i )
    {
        struct RsprotInfoOp* op=&ops[i];
        if( op->kind==RSPROT_OP_SET_LOCAL_PLAYER ) target=server->local_index;
        else if( op->kind==RSPROT_OP_ADD_NEW )
        { target=(int)op->value; client->present[target]=1; }
        else if( op->kind==RSPROT_OP_REMOVE_PID ) client->present[op->value]=0;
        else if( op->kind==RSPROT_OP_ABS_XZLEVEL && target>=0 )
        {
            client->x[target]=op->xz_level.x;
            client->z[target]=op->xz_level.z;
            client->level[target]=op->xz_level.level;
            client->speed[target]=op->xz_level.move_speed;
            client->jump[target]=op->xz_level.jump;
        }
        else if( op->kind==RSPROT_OP_APPEARANCE )
        {
            if( target>=0 ) client->appearance[target]=op->appearance.appearance[0];
        }
    }
}

static void
check_multiplayer_actual_decoder(void)
{
    struct RsprotPlayerInfoWriter server;
    struct GpiClientProbe client={0};
    struct RsprotPlayerExt run={.has_temp_move_speed=1,.temp_move_speed=2};
    uint8_t bytes[8192], look[]={11,22,33};
    struct RsprotBuf buf;
    struct RsprotPlayerUpdate updates[3]={
        {.index=LOCAL_INDEX,.visible=1,.coord=gpi_coord(0,3200,3200),.appearance=look,.appearance_len=1},
        {.index=7,.visible=1,.coord=gpi_coord(2,9001,9305),.appearance=look+1,.appearance_len=1},
        {.index=1900,.visible=1,.coord=gpi_coord(0,3203,3202),.appearance=look+2,.appearance_len=1}
    };
    rsprot_buf_wrap(&buf,bytes,sizeof(bytes));
    rsprot_player_info_write_init(&buf,LOCAL_INDEX,updates[0].coord);
    osrs239_playerinfo_set_local(LOCAL_INDEX);
    osrs239_playerinfo_init(bytes,(int)buf.wpos);
    rsprot_player_info_writer_init(&server,LOCAL_INDEX,updates[0].coord);
    client.present[LOCAL_INDEX]=1;
    check_gpi_tick(&server,updates,3,&client);
    CHECK(client.present[7] && client.present[1900],"actual client admits both sparse remote player indices");
    CHECK(client.x[7]==9001 && client.z[7]==9305 && client.level[7]==2,
          "promotion applies nested coarse-region change before fine coordinates");
    CHECK(client.appearance[7]==22 && client.appearance[1900]==33 && client.appearance[LOCAL_INDEX]==11,
          "extended appearance order follows all four bit sections");
    for( int i=0; i<3; ++i ) { updates[i].appearance=NULL; updates[i].appearance_len=0; }
    updates[1].coord=gpi_coord(2,9002,9305); updates[1].movement=RSPROT_GPI_WALK; updates[1].movement_value=4;
    updates[2].coord=gpi_coord(0,3203,3200); updates[2].movement=RSPROT_GPI_RUN; updates[2].movement_value=2; updates[2].ext=&run;
    check_gpi_tick(&server,updates,3,&client);
    CHECK(client.x[7]==9002 && client.z[1900]==3200 && client.speed[1900]==2,
          "remote WALK and two-tile RUN decode with explicit run traversal");
    updates[1].movement=RSPROT_GPI_NOMOVE;
    updates[2].coord=gpi_coord(0,3203,3197);
    updates[2].movement=RSPROT_GPI_TELEPORT;
    updates[2].movement_value=gpi_coord(0,0,-3);
    check_gpi_tick(&server,updates,3,&client);
    CHECK(client.z[1900]==3197 && client.speed[1900]==2 && !client.jump[1900],
          "large coordinate displacement with explicit RUN queues locomotion");
    updates[0].coord=gpi_coord(0,3200,3199); updates[0].movement=RSPROT_GPI_WALK; updates[0].movement_value=1;
    updates[1].movement=RSPROT_GPI_NOMOVE;
    updates[2].visible=0; updates[2].coord=gpi_coord(1,14000,14300); updates[2].ext=NULL;
    check_gpi_tick(&server,updates,3,&client);
    CHECK(!client.present[1900] && client.present[7] && client.z[LOCAL_INDEX]==3199,
          "removal does not reprocess the slot in this packet's low-resolution pass");
    updates[0].movement=RSPROT_GPI_NOMOVE;
    updates[1].visible=0;
    updates[2].visible=1; updates[2].coord=gpi_coord(1,14004,14301); updates[2].movement=RSPROT_GPI_NOMOVE;
    updates[2].appearance=look+2; updates[2].appearance_len=1;
    check_gpi_tick(&server,updates,3,&client);
    CHECK(!client.present[7] && client.present[1900] && client.x[1900]==14004 &&
          client.z[1900]==14301 && client.level[1900]==1,
          "same tick removal/re-entry across regions keeps each client's GPI coherent");
    updates[1].coord=gpi_coord(0,100,100);
    updates[2].appearance=NULL; updates[2].appearance_len=0;
    check_gpi_tick(&server,updates,3,&client);
    updates[1].visible=1; updates[1].coord=gpi_coord(0,104,102);
    updates[1].appearance=look+1; updates[1].appearance_len=1;
    check_gpi_tick(&server,updates,3,&client);
    CHECK(client.present[7] && client.x[7]==104 && client.z[7]==102 && client.level[7]==0,
          "offscreen coarse updates survive until a later promotion");
    check_gpi_tick(&server,updates,1,&client);
    CHECK(!client.present[7] && !client.present[1900],"absent world players are demoted without ghost entries");
    for( int tick=0; tick<20; ++tick ) check_gpi_tick(&server,updates,1,&client);
    CHECK(client.present[LOCAL_INDEX] && client.x[LOCAL_INDEX]==3200 && client.z[LOCAL_INDEX]==3199,
          "stationary multi-player cycle flags stay synchronized over repeated packets");
}

int
main(void)
{
    check_appearance_headicon_index();
    static uint8_t storage[16 * 1024];
    struct RsprotBuf buf;
    struct Decoded got;
    /* A coord the packing cannot accidentally reproduce: distinct level, x
     * and z, none of them zero and none a multiple of the others. */
    int32_t const coord = (1 << 28) | (3222 << 14) | 3218;
    uint8_t appearance[64];

    for( int i = 0; i < (int)sizeof(appearance); i++ )
        appearance[i] = (uint8_t)(i * 7 + 1);

    fprintf(stderr, "wire-player-info: npc tail sentinel threshold\n");
    /* The v5 codec uses a 16-bit per-client index and a 28-bit lookahead. */
    CHECK(!rsprot_npc_info_tail_needs_sentinel(45, 1),
          "bit 45 + one-byte mask stays below the 28-bit guard");
    CHECK(!rsprot_npc_info_tail_needs_sentinel(45, 3),
          "bit 45 + three-byte tail stays below the 28-bit guard");
    CHECK(!rsprot_npc_info_tail_needs_sentinel(48, 3),
          "a byte-aligned three-byte tail remains below the 28-bit guard");
    CHECK(rsprot_npc_info_tail_needs_sentinel(48, 4),
          "a byte-aligned four-byte tail reaches the 28-bit guard");

    fprintf(stderr, "wire-player-info: npc entering-view payload\n");
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    rsprot_buf_bit_begin(&buf);
    rsprot_pbits(&buf, 8, 0);          /* old high-resolution count */
    rsprot_pbits(&buf, 16, 321);       /* per-client instance slot */
    rsprot_pbits(&buf, 1, 1);          /* spawn cycle follows */
    rsprot_pbits(&buf, 32, 0x12345678);
    rsprot_pbits(&buf, 1, 1);          /* transformation follows */
    rsprot_pbits(&buf, 6, 63);         /* dx = -1 */
    rsprot_pbits(&buf, 3, 6);          /* golden facing table -> yaw 0 */
    rsprot_pbits(&buf, 6, 2);          /* dz = 2 */
    rsprot_pbits(&buf, 1, 1);          /* force jump */
    rsprot_pbits(&buf, 14, 0);         /* bounded placeholder type */
    rsprot_pbits(&buf, 16, 0xffff);    /* protect the byte-aligned update tail */
    rsprot_buf_bit_end(&buf);
    rsprot_p1(&buf, 0x1);             /* NPC transformation update */
    rsprot_p2_21_add128(&buf, 25003);      /* unsigned LE/add replacement type */
    {
        struct RsprotInfoOp ops[32];
        struct RsprotInfoOp const* delta = NULL;
        struct RsprotInfoOp const* facing = NULL;
        struct RsprotInfoOp const* spawn = NULL;
        struct RsprotInfoOp const* add = NULL;
        struct RsprotInfoOp const* type = NULL;
        struct RsprotInfoOp const* replacement = NULL;
        int op_count = osrs239_npc_info_read_ops(storage, (int)buf.wpos, ops, 32);

        for( int i = 0; i < op_count; i++ )
        {
            if( ops[i].kind == RSPROT_OP_DELTA_XZ ) delta = &ops[i];
            if( ops[i].kind == RSPROT_OP_FACE_ANGLE ) facing = &ops[i];
            if( ops[i].kind == RSPROT_OP_SPAWN_CYCLE ) spawn = &ops[i];
            if( ops[i].kind == RSPROT_OP_ADD_NEW ) add = &ops[i];
            if( ops[i].kind == RSPROT_OP_NPCTYPE ) type = &ops[i];
            if( ops[i].kind == RSPROT_OP_CHANGE_TYPE ) replacement = &ops[i];
        }
        CHECK(add && add->value == 321,
              "npc entering-view slot remains the bounded client-local instance id");
        CHECK(type && type->value == 0,
              "npc entering-view type remains a bounded 14-bit placeholder");
        CHECK(replacement && replacement->change_type.npc_type == 25003,
              "npc transformation installs a same-packet 16-bit config id");
        CHECK(delta && delta->delta_xz.dx == -1 && delta->delta_xz.dz == 2 &&
                  delta->delta_xz.jump,
              "npc entering-view delta keeps the jump bit");
        CHECK(facing && facing->face_angle.angle == 0 && facing->face_angle.instant,
              "npc entering-view direction maps through the 239 yaw table");
        CHECK(spawn && (uint32_t)spawn->value == 0x12345678u,
              "npc entering-view consumes and carries the optional 32-bit spawn cycle");
    }

    fprintf(stderr, "wire-player-info: npc mixed extended tail\n");
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    rsprot_buf_bit_begin(&buf);
    rsprot_pbits(&buf, 8, 0);
    rsprot_pbits(&buf, 16, 322);
    rsprot_pbits(&buf, 1, 0);       /* no spawn cycle */
    rsprot_pbits(&buf, 1, 1);       /* extended tail follows */
    rsprot_pbits(&buf, 6, 0);
    rsprot_pbits(&buf, 3, 0);
    rsprot_pbits(&buf, 6, 0);
    rsprot_pbits(&buf, 1, 0);
    rsprot_pbits(&buf, 14, 3106);
    rsprot_pbits(&buf, 16, 0xffff); /* protect the byte tail from the add loop */
    rsprot_buf_bit_end(&buf);
    rsprot_p1(&buf, 0x40);         /* continuation + exact */
    rsprot_p1(&buf, 0xda);         /* continuation + ops/name/level */
    rsprot_p1(&buf, 0x10);         /* BAS change */
    rsprot_p4_4321(&buf, 91);      /* combat level */
    rsprot_p1_neg(&buf, 0x15);    /* visible op bits */
    rsprot_p1_sub128(&buf, -1);      /* exact start dx */
    rsprot_p1(&buf, 2);            /* exact start dz */
    rsprot_p1_add128(&buf, 3);       /* exact end dx */
    rsprot_p1(&buf, -4);           /* exact end dz */
    rsprot_p2_21_add128(&buf, 4);       /* phase-one cycle */
    rsprot_p2_12_add128(&buf, 10);      /* final cycle */
    rsprot_p2_12_add128(&buf, 768);     /* direct yaw */
    rsprot_p4_4321(&buf, 0x4044);  /* walk + run + ready */
    rsprot_p2_21_add128(&buf, 1001);
    rsprot_p2_21_add128(&buf, 1002);
    rsprot_p2_12(&buf, 1003);
    rsprot_pjstr(&buf, "Wire name");
    {
        struct RsprotInfoOp ops[48];
        struct RsprotInfoOp const* exact = NULL;
        struct RsprotInfoOp const* visible = NULL;
        struct RsprotInfoOp const* level = NULL;
        struct RsprotInfoOp const* bas = NULL;
        struct RsprotInfoOp const* name = NULL;
        int op_count = osrs239_npc_info_read_ops(storage, (int)buf.wpos, ops, 48);

        for( int i = 0; i < op_count; i++ )
        {
            if( ops[i].kind == RSPROT_OP_EXACT_MOVE ) exact = &ops[i];
            if( ops[i].kind == RSPROT_OP_VISIBLE_OPS ) visible = &ops[i];
            if( ops[i].kind == RSPROT_OP_LEVEL_CHANGE ) level = &ops[i];
            if( ops[i].kind == RSPROT_OP_BAS_CHANGE ) bas = &ops[i];
            if( ops[i].kind == RSPROT_OP_NAME_CHANGE ) name = &ops[i];
        }
        CHECK(level && level->value == 91, "npc combat-level override survives");
        CHECK(visible && visible->value == 0x15, "npc visible-op mask survives");
        CHECK(exact && exact->exact_move.relative && exact->exact_move.start_x == -1 &&
                  exact->exact_move.start_z == 2 && exact->exact_move.end_x == 3 &&
                  exact->exact_move.end_z == -4 && exact->exact_move.end_cycle_delta == 4 &&
                  exact->exact_move.start_cycle_delta == 10 &&
                  exact->exact_move.facing == 768 && exact->exact_move.facing_is_yaw,
              "npc relative exact move preserves transforms and yaw");
        CHECK(bas && bas->bas_change.walkanim == 1001 &&
                  bas->bas_change.runanim == 1002 && bas->bas_change.readyanim == 1003,
              "npc BAS override preserves walk/run/ready sequences");
        CHECK(name && name->name_change.name &&
                  strcmp(name->name_change.name, "Wire name") == 0,
              "npc name override remains aligned after preceding masks");
    }

    /*
     * Literal hitmark + headbar tail, spelled in raw bytes rather than through
     * this tree's own transform helpers.
     *
     * The npc and player headbar blocks carry the same six fields and disagree
     * on two of the three byte transforms, and until 2026-08-21 every one of
     * the four sites here had the pair swapped. Four consistent mistakes
     * round-trip perfectly, so a writer-against-reader test could not see it;
     * the golden client saw it at once, read a count of 1 as 127, ran off the
     * end of a 32-byte NPC_INFO and threw `RuntimeException: 600,32`.
     *
     * So the count and the target fill are written as the literal bytes the
     * deob's own accessors demand -- `Statics.method10109` reads the count
     * with `method13137` (`0 - b`) and the target fill with `method13166`
     * (`128 - b`) -- and a decoder that reverts to the player's transforms
     * fails here instead of in front of a client.
     */
    fprintf(stderr, "wire-player-info: literal npc hitmark + headbar tail\n");
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    rsprot_buf_bit_begin(&buf);
    rsprot_pbits(&buf, 8, 1);       /* one tracked npc */
    rsprot_pbits(&buf, 1, 1);       /* it has something to say */
    rsprot_pbits(&buf, 2, 0);       /* no movement, extended tail follows */
    rsprot_pbits(&buf, 16, 0xffff); /* protect the byte tail from the add loop */
    rsprot_buf_bit_end(&buf);
    rsprot_p1(&buf, 0x40);         /* flag byte 0: continuation only */
    rsprot_p1(&buf, 0x08);         /* flag byte 1: continuation only */
    rsprot_p1(&buf, 0x28);         /* flag byte 2: HITMARKS + continuation */
    rsprot_p1(&buf, 0x01);         /* flag byte 3: HEADBARS */
    rsprot_p1(&buf, 0x81);         /* hitmark count 1, p1Alt1 (deob: b - 128) */
    rsprot_p1(&buf, 28);           /* smart type */
    rsprot_p1(&buf, 8);            /* smart value */
    rsprot_p1(&buf, 0);            /* smart delay */
    rsprot_p1(&buf, 4);            /* smart slot limit */
    rsprot_p1(&buf, 0xff);         /* headbar count 1, p1Alt2 (deob: 0 - b) */
    rsprot_p1(&buf, 0);            /* smart type */
    rsprot_p1(&buf, 1);            /* smart duration */
    rsprot_p1(&buf, 0);            /* smart start delay */
    rsprot_p1(&buf, 0x9e);         /* start fill 30, p1Alt1 (deob: b - 128) */
    rsprot_p1(&buf, 0x74);         /* target fill 12, p1Alt3 (deob: 128 - b) */
    {
        struct RsprotInfoOp ops[32];
        struct RsprotInfoOp const* hit = NULL;
        struct RsprotInfoOp const* bar = NULL;
        int op_count = osrs239_npc_info_read_ops(storage, (int)buf.wpos, ops, 32);

        for( int i = 0; i < op_count; i++ )
        {
            if( ops[i].kind == RSPROT_OP_DAMAGE ) hit = &ops[i];
            if( ops[i].kind == RSPROT_OP_HEADBAR ) bar = &ops[i];
        }
        CHECK(hit && hit->damage.damage_type == 28 && hit->damage.damage == 8,
              "npc hitmark type/value survive the literal tail");
        CHECK(bar && !bar->headbar.remove && bar->headbar.type == 0 &&
                  bar->headbar.duration == 1 && bar->headbar.start_fill == 30 &&
                  bar->headbar.end_fill == 12,
              "npc headbar count/fills use the npc transforms, not the player's");
    }

    /* Literal layouts from RSProt's revision-239 Face encoder.  These do not
     * round-trip through another implementation: the first fixture proves the
     * PlayerFacingEncoder p1Alt2 header and Loc payload, the second proves the
     * NpcFaceEncoder p1Alt1 header and Entity payload. */
    fprintf(stderr, "wire-player-info: literal player/npc face blocks\n");
    {
        struct RsprotFace face;
        static uint8_t const player_loc[] = { 0xf8, 0x8c, 0x96, 0x8c, 0x92, 0x11 };
        static uint8_t const npc_player[] = { 0x80, 0x02, 0x00, 0x01, 0x00 };

        rsprot_face_init(&face);
        face.kind = RSPROT_FACE_KIND_LOC;
        face.x = 3222;
        face.z = 3218;
        rsprot_buf_wrap(&buf, storage, sizeof(storage));
        rsprot_face_write_player(&buf, &face);
        CHECK(buf.wpos == sizeof(player_loc) &&
                  memcmp(storage, player_loc, sizeof(player_loc)) == 0,
              "player Face.Loc is literal p1Alt2 + smart coords + packed size");

        rsprot_face_init(&face);
        face.kind = RSPROT_FACE_KIND_ENTITY;
        face.entity_type = RSPROT_FACE_TARGET_PLAYER;
        face.entity_index = 1; /* pool pid 0 is wire index 1 */
        rsprot_buf_wrap(&buf, storage, sizeof(storage));
        rsprot_face_write_npc(&buf, &face);
        CHECK(buf.wpos == sizeof(npc_player) &&
                  memcmp(storage, npc_player, sizeof(npc_player)) == 0,
              "npc Face.Entity maps pool slot zero to GPI slot one");
    }

    fprintf(stderr, "wire-player-info: init block\n");
    memset(&got, 0, sizeof(got));
    got.local_index = LOCAL_INDEX;
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    rsprot_player_info_write_init(&buf, LOCAL_INDEX, coord);
    {
        size_t written = buf.wpos;
        /* 30 bits + 2046 * 18 bits = 36858 bits = 4608 bytes (rounded up). */
        CHECK(written == 4608, "init block is %zu bytes (30 + 2046*18 bits)", written);
        rsprot_buf_wrap_read(&buf, storage, written);
        decode_init(&buf, &got);
        CHECK(got.init_coord == coord, "init coord round-trips (%d)", got.init_coord);
        CHECK(got.init_low_res_entries == SLOTS - 2,
              "init carries %d low-resolution entries (2047 slots minus local)",
              got.init_low_res_entries);
        osrs239_playerinfo_set_local(LOCAL_INDEX);
        osrs239_playerinfo_init(storage, (int)written);
    }

    fprintf(stderr, "wire-player-info: tick with teleport + appearance\n");
    memset(&got, 0, sizeof(got));
    got.local_index = LOCAL_INDEX;
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    player_info_osrs239_write_local(&buf, LOCAL_INDEX, RSPROT_GPI_TELEPORT, coord, 0, appearance,
                             sizeof(appearance), NULL);
    {
        size_t written = buf.wpos;

        rsprot_buf_wrap_read(&buf, storage, written);
        decode_tick(&buf, &got, 1);
        CHECK(!got.section_underrun, "no bit section ends mid-skip-run");
        CHECK(got.hi_res_seen == 1, "exactly one high-resolution update (%d)",
              got.hi_res_seen);
        CHECK(got.hi_res_extended == 1, "the high-resolution update flags extended info");
        CHECK(got.hi_res_teleported == 1, "the position is stated as a delta");
        CHECK(got.hi_res_coord == coord, "coord delta round-trips (%d)",
              got.hi_res_coord);
        CHECK(got.low_res_skipped == SLOTS - 2,
              "section 4 covers all %d low-resolution players", got.low_res_skipped);
        CHECK(got.ext_flag == 0x20, "extended-info flag is APPEARANCE (0x%02x)",
              got.ext_flag);
        CHECK(got.ext_appearance_len == (int)sizeof(appearance),
              "appearance length round-trips (%d)", got.ext_appearance_len);
        CHECK(memcmp(got.ext_appearance, appearance, sizeof(appearance)) == 0,
              "appearance bytes round-trip through the +128 obfuscation");
    }

    fprintf(stderr, "wire-player-info: tick with no extended info\n");
    memset(&got, 0, sizeof(got));
    got.local_index = LOCAL_INDEX;
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    player_info_osrs239_write_local(&buf, LOCAL_INDEX, RSPROT_GPI_NOMOVE, 0, 0, NULL, 0, NULL);
    {
        size_t written = buf.wpos;

        rsprot_buf_wrap_read(&buf, storage, written);
        decode_tick(&buf, &got, 0);
        CHECK(!got.section_underrun, "no bit section ends mid-skip-run");
        CHECK(got.hi_res_seen == 0, "a stationary player with no ext is skipped");
        CHECK(got.hi_res_extended == 0, "no extended-info bit when nothing is attached");
        CHECK(got.low_res_skipped == SLOTS - 2, "section 4 still covers every low-res slot");
    }

    fprintf(stderr, "wire-player-info: walk and run opcodes\n");
    memset(&got, 0, sizeof(got));
    got.local_index = LOCAL_INDEX;
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    player_info_osrs239_write_local(&buf, LOCAL_INDEX, RSPROT_GPI_WALK, 7, 0, NULL, 0, NULL);
    {
        size_t written = buf.wpos;
        rsprot_buf_wrap_read(&buf, storage, written);
        decode_tick(&buf, &got, 0);
        CHECK(!got.section_underrun, "walk leaves every section aligned");
        CHECK(got.hi_res_opcode == 1 && got.hi_res_direction == 7,
              "walk opcode/direction survive (op=%d dir=%d)", got.hi_res_opcode,
              got.hi_res_direction);
    }

    /* An inner-ring endpoint uses WALK geometry even when the actor is
     * running. RuneLite keys its method2600 local repath off this independent
     * traversal value, not off the two-bit movement opcode. */
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    {
        struct RsprotPlayerExt ext;
        struct RsprotInfoOp ops[64];
        struct RsprotInfoOp const* move = NULL;
        int op_count;

        memset(&ext, 0, sizeof(ext));
        ext.has_temp_move_speed = 1;
        ext.temp_move_speed = 2;
        player_info_osrs239_write_local(
            &buf, LOCAL_INDEX, RSPROT_GPI_WALK, 2, 0, NULL, 0, &ext);
        op_count = osrs239_player_info_read_ops(storage, (int)buf.wpos, ops, 64);
        for( int i = 0; i < op_count; i++ )
            if( ops[i].kind == RSPROT_OP_ABS_XZLEVEL )
                move = &ops[i];
        CHECK(move && move->xz_level.has_move_speed &&
                  move->xz_level.move_speed == RSPROT_TRAVERSAL_RUN &&
                  !move->xz_level.jump,
              "WALK geometry independently carries RUN traversal for corner repath");
    }

    fprintf(stderr, "wire-player-info: drawable hitmark block\n");
    memset(&got, 0, sizeof(got));
    got.local_index = LOCAL_INDEX;
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    {
        struct RsprotPlayerExt ext;

        memset(&ext, 0, sizeof(ext));
        ext.has_hit = 1;
        ext.hit_type = 28;
        ext.hit_value = 73;
        player_info_osrs239_write_local(
            &buf, LOCAL_INDEX, RSPROT_GPI_NOMOVE, 0, 0, NULL, 0, &ext);
    }
    {
        size_t written = buf.wpos;
        rsprot_buf_wrap_read(&buf, storage, written);
        decode_tick(&buf, &got, 1);
        CHECK(!got.section_underrun, "hitmark leaves every section aligned");
        CHECK(got.ext_flag == 0x40808,
              "hitmark extended flag carries both continuation bytes (0x%x)",
              got.ext_flag);
        CHECK(got.ext_hit_count == 1, "one hitmark is encoded (%d)", got.ext_hit_count);
        CHECK(got.ext_hit_type == 28 && got.ext_hit_value == 73,
              "hitmark type/value survive (%d/%d)", got.ext_hit_type,
              got.ext_hit_value);
        CHECK(got.ext_hit_delay == 0, "hitmark lands immediately (delay %d)",
              got.ext_hit_delay);
        CHECK(got.ext_hit_slots == 4,
              "golden Actor.method3560 receives four drawable slots, got %d",
              got.ext_hit_slots);
    }
    fprintf(stderr, "wire-player-info: headbar block\n");
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    {
        struct RsprotPlayerExt ext;
        struct RsprotInfoOp ops[64];
        struct RsprotInfoOp const* bar = NULL;
        int op_count;

        memset(&ext, 0, sizeof(ext));
        ext.has_headbar = 1;
        ext.headbar_type = 0;
        ext.headbar_duration = 1;
        ext.headbar_start_delay = 0;
        ext.headbar_start_fill = 30;
        ext.headbar_end_fill = 18;
        player_info_osrs239_write_local(
            &buf, LOCAL_INDEX, RSPROT_GPI_NOMOVE, 0, 0, NULL, 0, &ext);
        op_count = osrs239_player_info_read_ops(storage, (int)buf.wpos, ops, 64);
        for( int i = 0; i < op_count; i++ )
            if( ops[i].kind == RSPROT_OP_HEADBAR )
                bar = &ops[i];
        CHECK(bar && !bar->headbar.remove && bar->headbar.type == 0 &&
                  bar->headbar.duration == 1 && bar->headbar.start_fill == 30 &&
                  bar->headbar.end_fill == 18,
              "headbar type/duration/fills survive the v239 tail");
        /*
         * And the literal bytes, because the round trip above passes just as
         * happily when the writer and the reader make the same mistake -- see
         * the npc fixture below for what that cost. The player block's count
         * and target fill are the OTHER two transforms: class109.method3804
         * reads them with `method13164` (b - 128) and `method13137` (0 - b).
         */
        {
            static uint8_t const golden[] = { 0x81, 0x00, 0x01, 0x00, 0x9e, 0xee };
            size_t const written = buf.wpos;
            int found = 0;

            for( size_t i = 0; i + sizeof(golden) <= written; i++ )
                if( memcmp(storage + i, golden, sizeof(golden)) == 0 )
                    found = 1;
            CHECK(found,
                  "player headbar block is p1Alt1 count, smart type/duration/delay, "
                  "p1Alt1 start fill, p1Alt2 target fill");
        }
    }
    memset(&got, 0, sizeof(got));
    got.local_index = LOCAL_INDEX;
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    {
        struct RsprotPlayerExt ext;

        memset(&ext, 0, sizeof(ext));
        ext.has_temp_move_speed = 1;
        ext.temp_move_speed = 2;
        player_info_osrs239_write_local(
            &buf, LOCAL_INDEX, RSPROT_GPI_RUN, 8, 0, NULL, 0, &ext);
    }
    {
        size_t written = buf.wpos;
        struct RsprotInfoOp ops[64];
        struct RsprotInfoOp const* move = NULL;
        int op_count;

        rsprot_buf_wrap_read(&buf, storage, written);
        decode_tick(&buf, &got, 1);
        CHECK(!got.section_underrun, "run leaves every section aligned");
        CHECK(got.hi_res_opcode == 2 && got.hi_res_direction == 8,
              "run opcode/direction survive (op=%d dir=%d)", got.hi_res_opcode,
              got.hi_res_direction);
        CHECK(got.hi_res_extended == 1, "run stages a traversal override");
        CHECK(got.ext_flag == 0x1008,
              "run extended flag is TEMP_MOVE_SPEED plus continuation (0x%x)",
              got.ext_flag);
        CHECK(got.ext_temp_move_speed == 2,
              "run traversal value is 2 (%d)", got.ext_temp_move_speed);

        op_count = osrs239_player_info_read_ops(storage, (int)written, ops, 64);
        for( int i = 0; i < op_count; i++ )
            if( ops[i].kind == RSPROT_OP_ABS_XZLEVEL )
                move = &ops[i];
        CHECK(move != NULL, "C rev-239 decoder stages the run destination");
        CHECK(move && move->xz_level.has_move_speed &&
                  move->xz_level.move_speed == RSPROT_TRAVERSAL_RUN &&
                  !move->xz_level.jump,
              "C rev-239 decoder attaches run traversal to the queued step");
    }

    fprintf(stderr, "wire-player-info: mixed dropped-field tail\n");
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    {
        static uint8_t const chat_data[] = { 0x11, 0x22, 0x33 };
        static uint8_t const chat_pattern[] = { 7, 35 };
        struct RsprotPlayerExt ext;
        struct RsprotInfoOp ops[96];
        struct RsprotInfoOp const* hit = NULL;
        struct RsprotInfoOp const* face = NULL;
        struct RsprotInfoOp const* chat = NULL;
        struct RsprotInfoOp const* spot = NULL;
        struct RsprotInfoOp const* spot2 = NULL;
        struct RsprotInfoOp const* exact = NULL;
        struct RsprotInfoOp const* tint = NULL;
        int op_count;

        memset(&ext, 0, sizeof(ext));
        ext.has_hit = 1;
        ext.hit_type = 28;
        ext.hit_value = 41;
        ext.hit_delay = 6;
        ext.hit_slots = 3;
        ext.has_face = 1;
        rsprot_face_init(&ext.face);
        ext.face.kind = RSPROT_FACE_KIND_ANGLE;
        ext.face.angle = 1536;
        ext.face.instant = 1;
        ext.face.walk_mode = 1;
        ext.has_spotanim = 1;
        ext.spotanim_count = 2;
        ext.spotanims[0].slot = 2;
        ext.spotanims[0].id = 777;
        ext.spotanims[0].height_delay = (24 << 16) | 9;
        ext.spotanims[1].slot = 0;
        ext.spotanims[1].id = 2146;
        ext.spotanims[1].height_delay = 0;
        ext.has_chat = 1;
        ext.chat_colour_effect = (14 << 8) | 2;
        ext.chat_pattern = chat_pattern;
        ext.chat_type = 1;
        ext.chat_data = chat_data;
        ext.chat_len = (int)sizeof(chat_data);
        ext.has_seq = 1;
        ext.seq_id = 1234;
        ext.seq_delay = 5;
        ext.has_exact_move = 1;
        ext.exact_start_x = -2;
        ext.exact_start_z = 3;
        ext.exact_end_x = 4;
        ext.exact_end_z = -5;
        ext.exact_start_cycle = 7;
        ext.exact_end_cycle = 11;
        ext.exact_facing = 1280;
        /* The recorded corruption tint (RSProx, ToA Path of Apmeken). Its
         * block sits between CHAT and the blocks after it, so a writer that
         * put it anywhere else misaligns the sequence and exact move. */
        ext.has_tint = 1;
        ext.tint_start_cycle = 0;
        ext.tint_end_cycle = 600;
        ext.tint_hue = 0;
        ext.tint_saturation = 6;
        ext.tint_lightness = 24;
        ext.tint_weight = 112;
        player_info_osrs239_write_local(
            &buf, LOCAL_INDEX, RSPROT_GPI_NOMOVE, 0, 1, NULL, 0, &ext);

        op_count = osrs239_player_info_read_ops(storage, (int)buf.wpos, ops, 96);
        for( int i = 0; i < op_count; i++ )
        {
            if( ops[i].kind == RSPROT_OP_DAMAGE ) hit = &ops[i];
            if( ops[i].kind == RSPROT_OP_FACE_ANGLE ) face = &ops[i];
            if( ops[i].kind == RSPROT_OP_CHAT ) chat = &ops[i];
            if( ops[i].kind == RSPROT_OP_SPOTANIM )
            {
                if( spot ) spot2 = &ops[i];
                else spot = &ops[i];
            }
            if( ops[i].kind == RSPROT_OP_EXACT_MOVE ) exact = &ops[i];
            if( ops[i].kind == RSPROT_OP_TINT ) tint = &ops[i];
        }
        CHECK(tint && tint->tint.start_cycle_delta == 0 && tint->tint.end_cycle_delta == 600 &&
                  tint->tint.hue == 0 && tint->tint.saturation == 6 &&
                  tint->tint.lightness == 24 && tint->tint.weight == 112,
              "tinting start/end/hue/saturation/lightness/weight survive (%d %d %d %d %d %d)",
              tint ? tint->tint.start_cycle_delta : -1, tint ? tint->tint.end_cycle_delta : -1,
              tint ? tint->tint.hue : -99, tint ? tint->tint.saturation : -99,
              tint ? tint->tint.lightness : -99, tint ? tint->tint.weight : -99);
        CHECK(hit && hit->damage.delay == 6 && hit->damage.slots == 3,
              "hitmark delay/slot limit survive (%d/%d)",
              hit ? hit->damage.delay : -1,
              hit ? hit->damage.slots : -1);
        CHECK(face && face->face_angle.angle == 1536 && face->face_angle.instant &&
                  face->face_angle.modern && face->face_angle.movement_mode == 1,
              "direct instant face angle and movement policy survive");
        CHECK(chat && chat->chat.length == 3 &&
                  memcmp(chat->chat.data, chat_data, sizeof(chat_data)) == 0,
              "reversed chat payload is restored before the text is decoded");
        CHECK(
            chat && chat->chat.colour_effect == ((14 << 8) | 2) && chat->chat.pattern_count == 2 &&
                memcmp(chat->chat.pattern, chat_pattern, sizeof(chat_pattern)) == 0,
            "a line's pattern follows its text");
        CHECK(spot && spot->spotanim.slot == 2 && spot->spotanim.spotanim_id == 777 &&
                  spot->spotanim.height_delay == ((24 << 16) | 9),
              "spotanim slot/id/height/delay survive");
        CHECK(spot2 && spot2->spotanim.slot == 0 && spot2->spotanim.spotanim_id == 2146,
              "a second graphic in another slot rides the same block");
        CHECK(exact && exact->exact_move.relative && exact->exact_move.start_x == -2 &&
                  exact->exact_move.start_z == 3 && exact->exact_move.end_x == 4 &&
                  exact->exact_move.end_z == -5 && exact->exact_move.end_cycle_delta == 7 &&
                  exact->exact_move.start_cycle_delta == 11 && exact->exact_move.facing == 1280 &&
                  exact->exact_move.facing_is_yaw,
              "relative exact-move deltas/cycles/facing survive");
    }

    fprintf(stderr, "wire-player-info: tinting cleared the way Jagex clears it\n");
    {
        struct RsprotPlayerExt ext;
        struct RsprotInfoOp ops[32];
        struct RsprotInfoOp const* tint = NULL;
        int op_count;

        memset(&ext, 0, sizeof(ext));
        ext.has_tint = 1;
        ext.tint_hue = 255;
        ext.tint_saturation = 255;
        ext.tint_lightness = 255;
        ext.tint_weight = 0;
        rsprot_buf_wrap(&buf, storage, sizeof(storage));
        player_info_osrs239_write_local(&buf, LOCAL_INDEX, RSPROT_GPI_NOMOVE, 0, 1, NULL, 0, &ext);
        op_count = osrs239_player_info_read_ops(storage, (int)buf.wpos, ops, 32);
        for( int i = 0; i < op_count; i++ )
            if( ops[i].kind == RSPROT_OP_TINT )
                tint = &ops[i];
        /* 255 reads back as the signed byte -1, "leave the channel", and the
         * weight 0 that is "no tint" (class149.method5142). */
        CHECK(tint && tint->tint.end_cycle_delta == 0 && tint->tint.hue == -1 &&
                  tint->tint.saturation == -1 && tint->tint.lightness == -1 &&
                  tint->tint.weight == 0,
              "the clear (0, 0, 255, 255, 255, 0) reads as -1 channels and weight 0");
    }

    /* The Inferno jump as Jagex sends it (RSProx 3299 tick 10693): a teleport
     * onto the landing tile and an exact move from the take-off tile in the
     * same update. The exact move cancels the move (class109.method3804,
     * field1582); a teleport on its own does not. The second tick teleports
     * back so the decoder's coordinate is where the later ticks expect it. */
    fprintf(stderr, "wire-player-info: an exact move cancels the same update's teleport\n");
    {
        struct RsprotPlayerExt ext;
        struct RsprotInfoOp ops[32];
        struct RsprotInfoOp const* move = NULL;
        int op_count;

        memset(&ext, 0, sizeof(ext));
        ext.has_exact_move = 1;
        ext.exact_start_x = 0;
        ext.exact_start_z = -11;
        ext.exact_end_x = 0;
        ext.exact_end_z = 0;
        ext.exact_start_cycle = 15;
        ext.exact_end_cycle = 255;
        ext.exact_facing = 1024;
        rsprot_buf_wrap(&buf, storage, sizeof(storage));
        player_info_osrs239_write_local(&buf, LOCAL_INDEX, RSPROT_GPI_TELEPORT, 11, 1, NULL, 0, &ext);
        op_count = osrs239_player_info_read_ops(storage, (int)buf.wpos, ops, 32);
        for( int i = 0; i < op_count; i++ )
            if( ops[i].kind == RSPROT_OP_ABS_XZLEVEL )
                move = &ops[i];
        CHECK(move && move->xz_level.route_only,
              "a teleport with an exact move only sets route[0]");

        move = NULL;
        rsprot_buf_wrap(&buf, storage, sizeof(storage));
        player_info_osrs239_write_local(
            &buf, LOCAL_INDEX, RSPROT_GPI_TELEPORT, (-11) & 0x3fff, 1, NULL, 0, NULL);
        op_count = osrs239_player_info_read_ops(storage, (int)buf.wpos, ops, 32);
        for( int i = 0; i < op_count; i++ )
            if( ops[i].kind == RSPROT_OP_ABS_XZLEVEL )
                move = &ops[i];
        CHECK(move && !move->xz_level.route_only, "a teleport on its own still moves");
    }

    fprintf(stderr, "wire-player-info: a later tick (crowd moves to section 3)\n");
    memset(&got, 0, sizeof(got));
    got.local_index = LOCAL_INDEX;
    rsprot_buf_wrap(&buf, storage, sizeof(storage));
    player_info_osrs239_write_local(&buf, LOCAL_INDEX, RSPROT_GPI_NOMOVE, 0, 1, appearance,
                             sizeof(appearance), NULL);
    {
        size_t written = buf.wpos;
        rsprot_buf_wrap_read(&buf, storage, written);
        decode_tick_late(&buf, &got, 1);
        CHECK(!got.section_underrun, "no bit section ends mid-skip-run");
        CHECK(got.hi_res_seen == 1, "still exactly one high-resolution update");
        CHECK(got.hi_res_opcode == 0, "stationary extended info uses NOMOVE, not teleport");
        CHECK(got.low_res_skipped == SLOTS - 2,
              "section 3 now covers all %d low-resolution players",
              got.low_res_skipped);
        CHECK(got.ext_flag == 0x20, "appearance still follows the bit sections");
    }

    check_multiplayer_actual_decoder();

    if( g_failures )
        fprintf(stderr, "wire-player-info: %d failure(s)\n", g_failures);
    else
        fprintf(stderr, "wire-player-info: all tests passed\n");
    return g_failures ? 1 : 0;
}
