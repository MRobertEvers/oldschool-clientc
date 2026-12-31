/*
 * dat2 spotanim records: the rows the three forms share (spotanim_forms.h).
 * Moved from src/datatypes/dat2_config_spotanim.c, its one decode loop split
 * per opcode and its `codec_version == RS2_727` test replaced by the RS2
 * form's own rows.
 *
 * OWNED BY THE MISC AREA AGENT.
 */
#include "spotanim_forms.h"

#include "../../rsbuffer.h"
#include "../../rscache_alloc.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* Release one colour list (both sides) and zero its count. */
static void
spotanim_colour_list_release(
    int** from_list,
    int** to_list,
    int* count)
{
    RSCACHE_FREE(*from_list);
    RSCACHE_FREE(*to_list);
    *from_list = NULL;
    *to_list = NULL;
    *count = 0;
}

/*
 * One side of a colour list, allocated for `count` pairs and never fewer than
 * RSCACHE_SPOTANIM_COLOUR_SLOTS: a decoded record's first 16 slots are always
 * writable, as they were when the lists were 16-slot arrays (cachepack's
 * spotanim packer fills slots by number into a decoded empty record). The
 * count, not the capacity, says how many pairs are the record's.
 */
static int*
spotanim_list_alloc(int count)
{
    int capacity = count > RSCACHE_SPOTANIM_COLOUR_SLOTS ? count : RSCACHE_SPOTANIM_COLOUR_SLOTS;
    int* list = RSCACHE_CALLOC((size_t)capacity, sizeof(int));
    assert(list);
    return list;
}

/*
 * A count-prefixed (from, to) pair list: u8 count, then count x (u16, u16).
 *
 * Every pair is kept: the lists are reallocated for the count read (S3; they
 * used to be 16-slot arrays and dropped every pair past them). A repeated
 * opcode replaces the earlier list (last wins). A list cut short latches the
 * buffer (the driver then rejects the record); the pairs it did not reach
 * read as 0 and are released with the record.
 */
static void
spotanim_colour_list_get(
    int** from_list,
    int** to_list,
    int* count_out,
    struct RSCache_Buffer* buffer)
{
    spotanim_colour_list_release(from_list, to_list, count_out);
    int count = g1(buffer);
    int* from = spotanim_list_alloc(count);
    int* to = spotanim_list_alloc(count);
    for( int i = 0; i < count; i++ )
    {
        from[i] = g2_12(buffer);
        to[i] = g2_12(buffer);
    }
    *from_list = from;
    *to_list = to;
    *count_out = count;
}

static void
spotanim_set_defaults(struct RSCache_Dat2ConfigSpotanim* s)
{
    memset(s, 0, sizeof(*s));
    s->model = 0;
    s->anim = -1;
    s->resizeh = 128;
    s->resizev = 128;
    s->angle = 0;
    s->ambient = 0;
    s->contrast = 0;
    s->terrain_mode = 0;
    s->terrain_height = -1;
}

/* The decoder's record: defaults, and the four lists empty with their
 * capacity floor (spotanim_list_alloc). */
static void
spotanim_init(void* record)
{
    struct RSCache_Dat2ConfigSpotanim* s = (struct RSCache_Dat2ConfigSpotanim*)record;
    spotanim_set_defaults(s);
    s->recol_s = spotanim_list_alloc(0);
    s->recol_d = spotanim_list_alloc(0);
    s->retex_s = spotanim_list_alloc(0);
    s->retex_d = spotanim_list_alloc(0);
}

/* An unlisted code: today's decoder said so on stdout and stopped. */
static bool
spotanim_unknown(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    printf("Unrecognized dat2 spotanim opcode %d\n", state->code);
    return false;
}

/* `_consumed` is the stream's length when it ended on a terminator (or ran
 * out); an unknown code left it 0. */
static void
spotanim_finish(
    void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state)
{
    if( state->end == RSCACHE_OP_END_UNKNOWN )
        return;
    ((struct RSCache_Dat2ConfigSpotanim*)record)->_consumed = (int)buffer->position;
}

#define SPOTANIM_REC(record) ((struct RSCache_Dat2ConfigSpotanim*)(record))

/* ---- decode rows ------------------------------------------------------------ */

static bool
spotanim_model_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SPOTANIM_REC(record)->model = g2_12(buffer);
    SPOTANIM_REC(record)->model_opcode = 1;
    return true;
}

static bool
spotanim_model_bigsmart_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SPOTANIM_REC(record)->model = gsmart2or4null(buffer);
    SPOTANIM_REC(record)->model_opcode = 1;
    return true;
}

static bool
spotanim_model_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SPOTANIM_REC(record)->model = g4_1234(buffer);
    SPOTANIM_REC(record)->model_opcode = 3;
    return true;
}

static bool
spotanim_anim_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SPOTANIM_REC(record)->anim = g2_12(buffer);
    return true;
}

static bool
spotanim_anim_bigsmart_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    SPOTANIM_REC(record)->anim = gsmart2or4null(buffer);
    return true;
}

#define SPOTANIM_SCALAR_GET(name, member, reader)                                                 \
    static bool name(void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)  \
    {                                                                                              \
        (void)state;                                                                               \
        SPOTANIM_REC(record)->member = reader(buffer);                                             \
        return true;                                                                               \
    }

SPOTANIM_SCALAR_GET(spotanim_resizeh_get, resizeh, g2_12)
/* 2 in a wide set with `seq` (docs/PACK_REVCONFIG.md): i32, -1 none. */
SPOTANIM_SCALAR_GET(spotanim_anim_i32_get, anim, g4_1234)
SPOTANIM_SCALAR_GET(spotanim_resizev_get, resizev, g2_12)
SPOTANIM_SCALAR_GET(spotanim_angle_get, angle, g2_12)
SPOTANIM_SCALAR_GET(spotanim_ambient_get, ambient, g1)
SPOTANIM_SCALAR_GET(spotanim_contrast_get, contrast, g1)

/* Opcode 9 is a debug/content name in OldSchool. Present in caches produced by
 * third-party packing tools (cache.osrs230 has "soul_wars" on spotanim 0) and
 * absent from stock Jagex ones (cache.jan2026 does not). It has to be consumed
 * either way or the rest of the record misaligns. */
static bool
spotanim_name_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCACHE_FREE(SPOTANIM_REC(record)->name);
    SPOTANIM_REC(record)->name = gjstr(buffer);
    return true;
}

/* Opcode 10: payload-free flag. Not in RuneLite's SpotAnimLoader yet; verified
 * against cache.osrs239 where 39 records are `... 0a 00`. */
static bool
spotanim_unknown10_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    SPOTANIM_REC(record)->unknown10 = true;
    return true;
}

/* Late RS2 terrain conformance (727 SpotAnimDefinitions.method11227): 9 is a
 * payload-free preset, 11..13 modes, 14..16 a mode and a magnitude. */
static bool
spotanim_terrain_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigSpotanim* s = SPOTANIM_REC(record);
    s->terrain_opcode = state->code;
    if( state->code == 9 )
    {
        s->terrain_mode = 3;
        s->terrain_height = 8224;
    }
    else if( state->code == 11 )
        s->terrain_mode = 1;
    else if( state->code == 12 )
        s->terrain_mode = 4;
    else if( state->code == 13 )
        s->terrain_mode = 5;
    else if( state->code == 14 )
    {
        s->terrain_mode = 2;
        s->terrain_height = g1(buffer) * 256;
    }
    else if( state->code == 15 )
    {
        s->terrain_mode = 3;
        s->terrain_height = g2_12(buffer);
    }
    else
    {
        assert(state->code == 16);
        s->terrain_mode = 3;
        s->terrain_height = g4_1234(buffer);
    }
    return true;
}

/* Recolour and retexture lists are count-prefixed: a u8 count, then that many
 * (from, to) u16 pairs -- not one opcode per slot as the ranges 40..79 suggest. */
static bool
spotanim_recol_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigSpotanim* s = SPOTANIM_REC(record);
    spotanim_colour_list_get(&s->recol_s, &s->recol_d, &s->recol_count, buffer);
    return true;
}

static bool
spotanim_retex_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigSpotanim* s = SPOTANIM_REC(record);
    spotanim_colour_list_get(&s->retex_s, &s->retex_d, &s->retex_count, buffer);
    return true;
}

/* ---- encode rows ------------------------------------------------------------ */

#define SPOTANIM_CREC(record) ((const struct RSCache_Dat2ConfigSpotanim*)(record))

/* The width the record came in; `hand_built_wide`: what a record built by hand
 * (model_opcode 0) uses when its id fits a u16. */
static void
spotanim_model_put(
    const struct RSCache_Dat2ConfigSpotanim* s,
    struct RSCache_Buffer* buffer,
    bool hand_built_wide)
{
    int opcode = s->model_opcode;
    if( opcode == 0 )
        opcode = (hand_built_wide || s->model < 0 || s->model > 0xFFFF) ? 3 : 1;
    if( opcode == 3 )
    {
        p1(buffer, 3);
        p4_1234(buffer, s->model);
    }
    else
    {
        p1(buffer, 1);
        p2_12(buffer, s->model);
    }
}

static void
spotanim_model_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    spotanim_model_put(SPOTANIM_CREC(record), buffer, false);
}

static void
spotanim_model_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    spotanim_model_put(SPOTANIM_CREC(record), buffer, true);
}

#define SPOTANIM_SCALAR_PUT(name, member, writer)                                                  \
    static void name(                                                                              \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        p1(buffer, row->code);                                                                     \
        writer(buffer, SPOTANIM_CREC(record)->member);                                             \
    }

SPOTANIM_SCALAR_PUT(spotanim_anim_put, anim, p2_12)

/* The narrow 65535 none is -1 written wide, so "none" stays none. */
static void
spotanim_seq_p4(
    struct RSCache_Buffer* buffer,
    int seq)
{
    p4_1234(buffer, seq == 65535 ? -1 : seq);
}
SPOTANIM_SCALAR_PUT(spotanim_anim_i32_put, anim, spotanim_seq_p4)
SPOTANIM_SCALAR_PUT(spotanim_resizeh_put, resizeh, p2_12)
SPOTANIM_SCALAR_PUT(spotanim_resizev_put, resizev, p2_12)
SPOTANIM_SCALAR_PUT(spotanim_angle_put, angle, p2_12)
SPOTANIM_SCALAR_PUT(spotanim_ambient_put, ambient, p1)
SPOTANIM_SCALAR_PUT(spotanim_contrast_put, contrast, p1)

static void
spotanim_name_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    assert(SPOTANIM_CREC(record)->name);
    p1(buffer, row->code);
    pjstr(buffer, SPOTANIM_CREC(record)->name);
}

static void
spotanim_unknown10_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)record;
    p1(buffer, row->code);
}

static void
spotanim_colour_list_put(
    struct RSCache_Buffer* buffer,
    int code,
    int count,
    const int* from_slots,
    const int* to_slots)
{
    /* The lists hold `count` pairs; a count outside u8 does not fit the
     * prefix and the fits probe refuses the record (opstream.h, Encode). */
    if( count > 0 )
    {
        assert(from_slots);
        assert(to_slots);
    }
    p1(buffer, code);
    p1(buffer, count);
    for( int i = 0; i < count; i++ )
    {
        p2_12(buffer, from_slots[i]);
        p2_12(buffer, to_slots[i]);
    }
}

static void
spotanim_recol_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSpotanim* s = SPOTANIM_CREC(record);
    spotanim_colour_list_put(buffer, row->code, s->recol_count, s->recol_s, s->recol_d);
}

static void
spotanim_retex_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigSpotanim* s = SPOTANIM_CREC(record);
    spotanim_colour_list_put(buffer, row->code, s->retex_count, s->retex_s, s->retex_d);
}

/* ---- RS2 727 encode rows (spotanim_rs2_v1) ---------------------------------- */

/* Opcode 1 is a BigSmart (-1 or [0, INT_MAX]); a record that came in with
 * opcode 3 keeps it. A model below -1 does not fit psmart2or4null, so the
 * fits probe refuses the record (opstream.h, Encode). */
static void
spotanim_model_bigsmart_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    const struct RSCache_Dat2ConfigSpotanim* s = SPOTANIM_CREC(record);
    if( s->model_opcode == 3 )
    {
        p1(buffer, 3);
        p4_1234(buffer, s->model);
        return;
    }
    p1(buffer, 1);
    psmart2or4null(buffer, s->model);
}

static void
spotanim_anim_bigsmart_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    psmart2or4null(buffer, SPOTANIM_CREC(record)->anim);
}

/* The height opcode a mode-only terrain opcode (11..13) is preceded by when
 * the height is not the default: 15 when it fits a u16, else 16. */
static int
spotanim_terrain_height_opcode(int height)
{
    return (height >= 0 && height <= 0xFFFF) ? 15 : 16;
}

/*
 * The terrain opcode that states (mode, height) by itself, or by 11..13 after
 * a height opcode; 0 when no opcode sequence can. A recorded opcode that still
 * states the record wins, so an untouched record re-encodes as it came.
 */
static int
spotanim_terrain_opcode(const struct RSCache_Dat2ConfigSpotanim* s)
{
    int mode = s->terrain_mode;
    int height = s->terrain_height;
    int op = s->terrain_opcode;
    if( mode == 1 || mode == 4 || mode == 5 )
        return mode == 1 ? 11 : mode == 4 ? 12 : 13;
    if( mode == 2 )
        return (height >= 0 && height <= 255 * 256 && height % 256 == 0) ? 14 : 0;
    if( mode != 3 )
        return 0;
    if( height == 8224 && (op == 9 || op == 0) )
        return 9;
    if( op == 16 )
        return 16;
    return spotanim_terrain_height_opcode(height);
}

static void
spotanim_terrain_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    const struct RSCache_Dat2ConfigSpotanim* s = SPOTANIM_CREC(record);
    int op = spotanim_terrain_opcode(s);
    /* spotanim_rs2_encode_check refused every record this is 0 for. */
    assert(op != 0);
    if( op >= 11 && op <= 13 && s->terrain_height != -1 )
    {
        /* The mode opcode keeps the height an earlier opcode set. */
        int hop = spotanim_terrain_height_opcode(s->terrain_height);
        p1(buffer, hop);
        if( hop == 15 )
            p2_12(buffer, s->terrain_height);
        else
            p4_1234(buffer, s->terrain_height);
    }
    p1(buffer, op);
    if( op == 14 )
        p1(buffer, s->terrain_height / 256);
    else if( op == 15 )
        p2_12(buffer, s->terrain_height);
    else if( op == 16 )
        p4_1234(buffer, s->terrain_height);
}

/* What spotanim_rs2_v1 cannot write: a name (RS2 has no opcode for it; it
 * would be dropped), or a terrain state no opcode sequence produces. */
static bool
spotanim_rs2_encode_check(const void* record)
{
    const struct RSCache_Dat2ConfigSpotanim* s = SPOTANIM_CREC(record);
    if( RSCache_PresenceHas(&s->present, RSCACHE_SPOTANIM_FIELD_NAME) )
        return false;
    if( RSCache_PresenceHas(&s->present, RSCACHE_SPOTANIM_FIELD_TERRAIN) &&
        spotanim_terrain_opcode(s) == 0 )
        return false;
    return true;
}
