/*
 * Direct tests for the obj fixes made after the canonical-forms migration.
 *
 * test_obj_forms.c holds the forms to a verbatim copy of the pre-forms code
 * and carves one narrow exemption per fix ("EXEMPTION (<id>)"). This file
 * tests each fix on its own, against what the code must do rather than what
 * the old code did. The ids are the ones those exemptions use:
 *
 *   O1  before rev 237 no int-model opcode (44-54), before 239 no 160: a
 *       record whose value needs one is refused (encode returns 0).
 *   O2  the worn-model offset byte is always written; an offset outside a
 *       byte (or non-zero where the layout has no offset byte) is refused.
 *   O3  every RS2 form encodes its own layout, and decode -> encode -> decode
 *       is lossless for every form (fixed-seed records, raw ops included,
 *       and random streams that decode whole). No RS2 cache exists here, so
 *       the RS2 encoders are proven by round trip only.
 *   O4  dat1: an op spelled "hidden" still reads NULL, and re-encodes as
 *       spelled.
 *   O5  dat1 EncodeBound bounds every write, repeated string opcodes too;
 *       dat2 EncodeBound bounds the kept raw ops.
 *   O6  repeated allocating opcodes free what they replace: the live
 *       allocation count returns to where it was (counting allocator).
 *   O7  dat1: past RSCACHE_DAT1_OBJ_OPCODES_MAX opcodes the record fails to
 *       decode instead of losing the tail of its order.
 *   U   unknown opcodes: dat2 stops the record short of its input (as the
 *       seq fix); dat1 DecodeOne returns NULL on malformed data instead of
 *       asserting, and ListNewDecode returns NULL.
 *
 * Sanitizers (own BUILD dir; a command-line CFLAGS replaces the makefile's):
 *
 *   make -C 3rd/rscache BUILD=build_objfix_asan \
 *     CFLAGS="-std=c11 -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
 *             -Iinclude -Isrc -I. -I../bzip -I../miniz -I../xteas -I../ini -Wall -Wextra \
 *             -Wno-unused-parameter -Wno-pointer-sign" build_objfix_asan/test_obj_fixes
 *   ./build_objfix_asan/test_obj_fixes   # no "runtime error", no leak
 */
#define _POSIX_C_SOURCE 200809L

#include "rscache_test.h"

#include "datatypes/dat1_config_obj.h"
#include "datatypes/dat2_config_obj.h"
#include "datatypes/dat2_entity_ops.h"
#include "forms/obj/obj_forms.h"
#include "forms/parts/opstream.h"
#include "rsbuffer.h"
#include "rscache.h"
#include "rscache_alloc.h"
#include "rscache_presence.h"
#include "rscache_profile.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- a counting allocator (O6) -------------------------------------------- */

static long g_live = 0;

static void*
count_malloc(
    size_t size,
    void* user)
{
    (void)user;
    void* p = malloc(size);
    if( p )
        g_live++;
    return p;
}

static void*
count_calloc(
    size_t count,
    size_t size,
    void* user)
{
    (void)user;
    void* p = calloc(count, size);
    if( p )
        g_live++;
    return p;
}

static void*
count_realloc(
    void* ptr,
    size_t size,
    void* user)
{
    (void)user;
    void* p = realloc(ptr, size);
    if( p && !ptr )
        g_live++;
    return p;
}

static void
count_free(
    void* ptr,
    void* user)
{
    (void)user;
    if( ptr )
        g_live--;
    free(ptr);
}

/* ---- harness --------------------------------------------------------------- */

static uint64_t g_rng = 0x0B1F1C5u;

static uint32_t
rnd(void)
{
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 7;
    g_rng ^= g_rng << 17;
    return (uint32_t)(g_rng >> 11);
}

static int
rnd_range(
    int lo,
    int hi)
{
    return lo + (int)(rnd() % (uint32_t)((int64_t)hi - lo + 1));
}

static bool
rnd_bool(void)
{
    return rnd() & 1;
}

static char*
rnd_string(void)
{
    int len = rnd_range(0, 3) == 0 ? 0 : rnd_range(1, 20);
    char* s = RSCACHE_MALLOC((size_t)len + 1);
    assert(s);
    for( int i = 0; i < len; i++ )
        s[i] = (char)rnd_range(1, 255);
    s[len] = '\0';
    return s;
}

static char*
dup_string(const char* text)
{
    char* s = RSCACHE_MALLOC(strlen(text) + 1);
    assert(s);
    strcpy(s, text);
    return s;
}

static bool
str_equal(
    const char* a,
    const char* b)
{
    if( !a || !b )
        return a == b;
    return strcmp(a, b) == 0;
}

static bool
ints_equal(
    const int* a,
    const int* b,
    int n)
{
    for( int i = 0; i < n; i++ )
    {
        if( a[i] != b[i] )
            return false;
    }
    return true;
}

/* ---- the forms ------------------------------------------------------------- */

/* What each dat2 form's layout carries, for building records it can write. */
struct FormSpec
{
    const struct RSCache_OpForm* form;
    const char* profile;
    enum
    {
        MODEL_U16,
        MODEL_I32,
        MODEL_VARUINT
    } model;
    bool osrs;
    int stack_max;          /* 1, or 2 from rev 239 */
    bool stack0_opcode;     /* RS2 0xA5 */
    int pair_max;           /* 40/41 count */
    int wear_lo, wear_hi;   /* 13/14 */
    int shift_lo, shift_hi; /* 42 / 134 */
    int type_lo, type_hi;   /* 96 */
};

static const struct FormSpec k_specs[] = {
    { &obj_osrs_v1, "osrs236", MODEL_U16, true, 1, false, 255, -128, 127, -128, 127, 0, 0 },
    { &obj_osrs_v2, "osrs237", MODEL_I32, true, 1, false, 255, -128, 127, -128, 127, 0, 0 },
    { &obj_osrs_v3, "osrs238", MODEL_I32, true, 1, false, 255, -128, 127, -128, 127, 0, 0 },
    { &obj_osrs_v4, "osrs239", MODEL_I32, true, 2, false, 255, -128, 127, -128, 127, 0, 0 },
    { &obj_osrs_v5, "osrs241", MODEL_I32, true, 2, false, 255, -128, 127, -128, 127, 0, 0 },
    { &obj_rs2_v1, "rs530", MODEL_U16, false, 1, false, 255, 0, 0, 0, 0, -128, 127 },
    { &obj_rs2_v2, "rs634", MODEL_U16, false, 1, false, 255, 0, 0, 0, 255, 0, 255 },
    { &obj_rs2_v3, "rs727", MODEL_VARUINT, false, 1, true, 400, 0, 255, -128, 127, 0, 0 },
};
#define SPEC_COUNT ((int)(sizeof(k_specs) / sizeof(k_specs[0])))

/* The payload shapes of the opcodes kept as raw bytes. */
enum RawShape
{
    RAW_NONE,
    RAW_U8,
    RAW_U16,
    RAW_I32,
    RAW_2I32,
    RAW_3U8,
    RAW_U8_U16,
    RAW_STRING,
    RAW_U8_BYTES,
    RAW_SMART_BYTE_PAIRS,
    RAW_U8_U16S,
    RAW_SMART_U16S,
};

struct RawCode
{
    const struct RSCache_OpForm* form;
    int code;
    enum RawShape shape;
};

static const struct RawCode k_raw[] = {
    { &obj_osrs_v1, 9, RAW_STRING },      { &obj_osrs_v2, 9, RAW_STRING },
    { &obj_osrs_v3, 9, RAW_STRING },      { &obj_osrs_v4, 9, RAW_STRING },
    { &obj_osrs_v5, 9, RAW_STRING },

    { &obj_rs2_v1, 10, RAW_NONE },        { &obj_rs2_v1, 42, RAW_U8_BYTES },
    { &obj_rs2_v1, 125, RAW_3U8 },        { &obj_rs2_v1, 126, RAW_3U8 },
    { &obj_rs2_v1, 127, RAW_U8_U16 },     { &obj_rs2_v1, 128, RAW_U8_U16 },
    { &obj_rs2_v1, 129, RAW_U8_U16 },     { &obj_rs2_v1, 130, RAW_U8_U16 },

    { &obj_rs2_v2, 10, RAW_NONE },        { &obj_rs2_v2, 18, RAW_U16 },
    { &obj_rs2_v2, 42, RAW_U8_BYTES },    { &obj_rs2_v2, 125, RAW_3U8 },
    { &obj_rs2_v2, 126, RAW_3U8 },        { &obj_rs2_v2, 127, RAW_U8_U16 },
    { &obj_rs2_v2, 128, RAW_U8_U16 },     { &obj_rs2_v2, 129, RAW_U8_U16 },
    { &obj_rs2_v2, 130, RAW_U8_U16 },     { &obj_rs2_v2, 132, RAW_U8_U16S },

    { &obj_rs2_v3, 10, RAW_U16 },         { &obj_rs2_v3, 15, RAW_NONE },
    { &obj_rs2_v3, 18, RAW_U16 },         { &obj_rs2_v3, 42, RAW_SMART_BYTE_PAIRS },
    { &obj_rs2_v3, 43, RAW_I32 },         { &obj_rs2_v3, 44, RAW_U16 },
    { &obj_rs2_v3, 45, RAW_U16 },         { &obj_rs2_v3, 69, RAW_I32 },
    { &obj_rs2_v3, 96, RAW_U8 },          { &obj_rs2_v3, 121, RAW_U16 },
    { &obj_rs2_v3, 122, RAW_U16 },        { &obj_rs2_v3, 125, RAW_3U8 },
    { &obj_rs2_v3, 126, RAW_3U8 },        { &obj_rs2_v3, 127, RAW_U8_U16 },
    { &obj_rs2_v3, 128, RAW_U8_U16 },     { &obj_rs2_v3, 129, RAW_U8_U16 },
    { &obj_rs2_v3, 130, RAW_U8_U16 },     { &obj_rs2_v3, 132, RAW_SMART_U16S },
    { &obj_rs2_v3, 142, RAW_U16 },        { &obj_rs2_v3, 143, RAW_U16 },
    { &obj_rs2_v3, 144, RAW_U16 },        { &obj_rs2_v3, 145, RAW_U16 },
    { &obj_rs2_v3, 146, RAW_U16 },        { &obj_rs2_v3, 150, RAW_U16 },
    { &obj_rs2_v3, 151, RAW_U16 },        { &obj_rs2_v3, 152, RAW_U16 },
    { &obj_rs2_v3, 153, RAW_U16 },        { &obj_rs2_v3, 154, RAW_U16 },
    { &obj_rs2_v3, 156, RAW_NONE },       { &obj_rs2_v3, 157, RAW_NONE },
    { &obj_rs2_v3, 161, RAW_U16 },        { &obj_rs2_v3, 162, RAW_U16 },
    { &obj_rs2_v3, 163, RAW_U16 },        { &obj_rs2_v3, 164, RAW_STRING },
    { &obj_rs2_v3, 167, RAW_NONE },       { &obj_rs2_v3, 168, RAW_NONE },
    { &obj_rs2_v3, 178, RAW_NONE },       { &obj_rs2_v3, 181, RAW_2I32 },
};
#define RAW_COUNT ((int)(sizeof(k_raw) / sizeof(k_raw[0])))

static void
raw_payload(
    struct RSCache_Buffer* w,
    enum RawShape shape)
{
    int n;
    switch( shape )
    {
    case RAW_NONE:
        break;
    case RAW_U8:
        p1(w, rnd_range(0, 255));
        break;
    case RAW_U16:
        p2_12(w, rnd_range(0, 0xFFFF));
        break;
    case RAW_I32:
        p4_1234(w, (int)rnd());
        break;
    case RAW_2I32:
        p4_1234(w, (int)rnd());
        p4_1234(w, (int)rnd());
        break;
    case RAW_3U8:
        p1(w, rnd_range(0, 255));
        p1(w, rnd_range(0, 255));
        p1(w, rnd_range(0, 255));
        break;
    case RAW_U8_U16:
        p1(w, rnd_range(0, 255));
        p2_12(w, rnd_range(0, 0xFFFF));
        break;
    case RAW_STRING:
    {
        char* s = rnd_string();
        pjstr(w, s);
        RSCACHE_FREE(s);
        break;
    }
    case RAW_U8_BYTES:
        n = rnd_range(0, 12);
        p1(w, n);
        for( int i = 0; i < n; i++ )
            p1(w, rnd_range(0, 255));
        break;
    case RAW_SMART_BYTE_PAIRS:
        n = rnd_bool() ? rnd_range(0, 8) : rnd_range(128, 140);
        psmart1or2(w, n);
        for( int i = 0; i < n; i++ )
        {
            p1(w, rnd_range(0, 255));
            p1(w, rnd_range(0, 255));
        }
        break;
    case RAW_U8_U16S:
        n = rnd_range(0, 8);
        p1(w, n);
        for( int i = 0; i < n; i++ )
            p2_12(w, rnd_range(0, 0xFFFF));
        break;
    case RAW_SMART_U16S:
        n = rnd_bool() ? rnd_range(0, 8) : rnd_range(128, 132);
        psmart1or2(w, n);
        for( int i = 0; i < n; i++ )
            p2_12(w, rnd_range(0, 0xFFFF));
        break;
    }
}

/* Append one raw op with a payload of the code's shape. */
static void
add_raw(
    struct RSCache_Dat2ConfigObj* r,
    int code,
    enum RawShape shape)
{
    uint8_t bytes[1024];
    struct RSCache_Buffer w;
    RSCache_BufferInit(&w, bytes, sizeof(bytes));
    raw_payload(&w, shape);
    for( int i = 0; i < r->raw_ops.count; i++ )
        assert(r->raw_ops.ops[i].code != code);
    struct RSCache_Dat2ConfigObjRawOp* grown =
        RSCACHE_REALLOC(r->raw_ops.ops, (size_t)(r->raw_ops.count + 1) * sizeof(*grown));
    assert(grown);
    r->raw_ops.ops = grown;
    struct RSCache_Dat2ConfigObjRawOp* op = &r->raw_ops.ops[r->raw_ops.count++];
    op->code = code;
    op->size = (int)w.position;
    op->bytes = NULL;
    if( op->size > 0 )
    {
        op->bytes = RSCACHE_MALLOC((size_t)op->size);
        assert(op->bytes);
        memcpy(op->bytes, bytes, (size_t)op->size);
    }
}

/* ---- record comparison ----------------------------------------------------- */

static bool
entity_ops_equal(
    const struct RSCache_EntityOps* a,
    const struct RSCache_EntityOps* b)
{
    for( int i = 0; i < RSCACHE_ENTITY_OPS_SLOTS; i++ )
    {
        if( !str_equal(a->ops[i], b->ops[i]) )
            return false;
    }
    if( a->sub_ops_count != b->sub_ops_count || a->cond_ops_count != b->cond_ops_count ||
        a->cond_sub_ops_count != b->cond_sub_ops_count )
        return false;
    for( int i = 0; i < a->sub_ops_count; i++ )
    {
        const struct RSCache_EntitySubOp* x = &a->sub_ops[i];
        const struct RSCache_EntitySubOp* y = &b->sub_ops[i];
        if( x->index != y->index || x->sub_id != y->sub_id || !str_equal(x->text, y->text) )
            return false;
    }
    for( int i = 0; i < a->cond_ops_count; i++ )
    {
        const struct RSCache_EntityCondOp* x = &a->cond_ops[i];
        const struct RSCache_EntityCondOp* y = &b->cond_ops[i];
        if( x->index != y->index || x->varp_id != y->varp_id || x->varbit_id != y->varbit_id ||
            x->min_value != y->min_value || x->max_value != y->max_value ||
            !str_equal(x->text, y->text) )
            return false;
    }
    for( int i = 0; i < a->cond_sub_ops_count; i++ )
    {
        const struct RSCache_EntityCondSubOp* x = &a->cond_sub_ops[i];
        const struct RSCache_EntityCondSubOp* y = &b->cond_sub_ops[i];
        if( x->index != y->index || x->sub_id != y->sub_id || x->varp_id != y->varp_id ||
            x->varbit_id != y->varbit_id || x->min_value != y->min_value ||
            x->max_value != y->max_value || !str_equal(x->text, y->text) )
            return false;
    }
    return true;
}

static bool
params_equal(
    const struct RSCache_Params* a,
    const struct RSCache_Params* b)
{
    if( a->count != b->count )
        return false;
    for( int i = 0; i < a->count; i++ )
    {
        if( a->keys[i] != b->keys[i] || a->kinds[i] != b->kinds[i] )
            return false;
        if( (a->values[i] == NULL) != (b->values[i] == NULL) )
            return false;
        if( !a->values[i] )
            continue;
        if( a->kinds[i] == RSCACHE_PARAM_STRING )
        {
            if( strcmp((const char*)a->values[i], (const char*)b->values[i]) != 0 )
                return false;
        }
        else if( a->kinds[i] == RSCACHE_PARAM_LONG )
        {
            if( *(const int64_t*)a->values[i] != *(const int64_t*)b->values[i] )
                return false;
        }
        else if( *(const int*)a->values[i] != *(const int*)b->values[i] )
            return false;
    }
    return true;
}

static bool
raw_equal(
    const struct RSCache_Dat2ConfigObjRawOps* a,
    const struct RSCache_Dat2ConfigObjRawOps* b)
{
    if( a->count != b->count )
        return false;
    for( int i = 0; i < a->count; i++ )
    {
        const struct RSCache_Dat2ConfigObjRawOp* x = &a->ops[i];
        const struct RSCache_Dat2ConfigObjRawOp* y = NULL;
        for( int j = 0; j < b->count; j++ )
        {
            if( b->ops[j].code == x->code )
                y = &b->ops[j];
        }
        if( !y || x->size != y->size || (x->size > 0 && memcmp(x->bytes, y->bytes, (size_t)x->size)) )
            return false;
    }
    return true;
}

/* Every field decode can set, presence and kept raw ops included. */
static const char*
obj_diff(
    const struct RSCache_Dat2ConfigObj* a,
    const struct RSCache_Dat2ConfigObj* b)
{
#define D(f)                                                                                       \
    if( a->f != b->f )                                                                             \
        return #f;
    if( memcmp(&a->present, &b->present, sizeof(a->present)) != 0 )
        return "present";
    D(_consumed) D(resize_x) D(resize_y) D(resize_z) D(xan2d) D(yan2d) D(zan2d) D(cost)
    D(tradeable) D(ge_tradeable) D(stacking_behaviour) D(inventory_model_id) D(wearpos_1)
    D(wearpos_2) D(wearpos_3) D(is_members) D(recolor_count) D(retexture_count) D(op161_count)
    D(zoom2d) D(offset_x2d) D(offset_y2d) D(ambient) D(contrast) D(male_model_0)
    D(male_model_1) D(male_model_2) D(male_offset) D(male_head_model) D(male_head_model_2)
    D(female_model_0) D(female_model_1) D(female_model_2) D(female_offset)
    D(female_head_model) D(female_head_model_2) D(category) D(noted_id) D(noted_template)
    D(team) D(weight) D(shift_click_drop_index) D(bought_id) D(bought_template_id)
    D(item_type) D(lend_id) D(lend_template_id) D(placeholder_id) D(placeholder_template_id)
#undef D
    if( !str_equal(a->name, b->name) )
        return "name";
    if( !str_equal(a->examine, b->examine) )
        return "examine";
    if( !ints_equal(a->recolors_from, b->recolors_from, a->recolor_count) ||
        !ints_equal(a->recolors_to, b->recolors_to, a->recolor_count) )
        return "recolors";
    if( !ints_equal(a->retextures_from, b->retextures_from, a->retexture_count) ||
        !ints_equal(a->retextures_to, b->retextures_to, a->retexture_count) )
        return "retextures";
    if( !ints_equal(a->op161, b->op161, a->op161_count) )
        return "op161";
    if( memcmp(a->count_co, b->count_co, sizeof(a->count_co)) != 0 ||
        memcmp(a->count_obj, b->count_obj, sizeof(a->count_obj)) != 0 )
        return "count_obj/co";
    for( int i = 0; i < 5; i++ )
    {
        if( !str_equal(a->actions[i], b->actions[i]) )
            return "actions";
        if( !str_equal(a->hidden_actions[i], b->hidden_actions[i]) )
            return "hidden_actions";
        if( !str_equal(a->if_actions[i], b->if_actions[i]) )
            return "if_actions";
        if( (a->sub_actions[i] == NULL) != (b->sub_actions[i] == NULL) )
            return "sub_actions";
        for( int j = 0; a->sub_actions[i] && j < 20; j++ )
        {
            if( !str_equal(a->sub_actions[i][j], b->sub_actions[i][j]) )
                return "sub_actions";
        }
    }
    if( !entity_ops_equal(&a->entity_ops, &b->entity_ops) )
        return "entity_ops";
    if( !params_equal(&a->params, &b->params) )
        return "params";
    if( !raw_equal(&a->raw_ops, &b->raw_ops) )
        return "raw_ops";
    return NULL;
}

/* ---- encode / decode helpers ------------------------------------------------ */

static bool g_short_read = false;

/* Decode; g_short_read says whether any read ran past the bytes (the driver
 * still reports the terminator it then finds: see test_lossless_streams). */
static enum RSCache_OpEnd
decode(
    const struct RSCache_OpForm* form,
    struct RSCache_Dat2ConfigObj* out,
    const uint8_t* bytes,
    int size)
{
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)bytes, (uint32_t)size);
    enum RSCache_OpEnd end = RSCache_OpStreamDecode(form, out, &buffer);
    g_short_read = RSCache_BufferShortRead(&buffer);
    return end;
}

/* Encode into a buffer of exactly EncodeBound bytes (an overrun asserts in
 * the buffer writer). Returns bytes written; *out is malloc'd. */
static uint32_t
encode(
    const struct RSCache_OpForm* form,
    const struct RSCache_Dat2ConfigObj* r,
    uint8_t** out)
{
    uint32_t bound = RSCache_Dat2ConfigObjEncodeBound(r);
    struct RSCache_Buffer buffer;
    *out = malloc(bound);
    assert(*out);
    RSCache_BufferInit(&buffer, *out, bound);
    uint32_t written = RSCache_OpStreamEncode(form, r, &buffer);
    assert(written <= bound);
    return written;
}

/* ---- random records a layout can carry ------------------------------------- */

static int
rnd_model(const struct FormSpec* spec)
{
    switch( spec->model )
    {
    case MODEL_U16:
        return rnd_range(0, 0xFFFF);
    case MODEL_I32:
        return rnd_bool() ? rnd_range(-1, 0xFFFF) : (int)rnd();
    case MODEL_VARUINT:
        return rnd_bool() ? rnd_range(0, 0x7FFF) : rnd_range(0x8000, 0x7FFFFFFF);
    }
    return 0;
}

static void
rnd_pairs(
    int max,
    int** from,
    int** to,
    int* count)
{
    *count = rnd_range(0, 3) == 0 ? 0 : rnd_range(1, max);
    *from = RSCACHE_MALLOC((size_t)(*count + 1) * sizeof(int));
    *to = RSCACHE_MALLOC((size_t)(*count + 1) * sizeof(int));
    assert(*from);
    assert(*to);
    for( int i = 0; i < *count; i++ )
    {
        (*from)[i] = rnd_range(0, 0xFFFF);
        (*to)[i] = rnd_range(0, 0xFFFF);
    }
}

static void
rnd_params(struct RSCache_Params* params)
{
    uint8_t bytes[1024];
    struct RSCache_Buffer w;
    RSCache_BufferInit(&w, bytes, sizeof(bytes));
    int n = rnd_range(0, 5);
    p1(&w, n);
    for( int i = 0; i < n; i++ )
    {
        int kind = rnd_range(0, 2);
        p1(&w, kind);
        p3_123(&w, rnd_range(0, 0xFFFFFF));
        if( kind == RSCACHE_PARAM_STRING )
        {
            char* text = rnd_string();
            pjstr(&w, text);
            RSCACHE_FREE(text);
        }
        else if( kind == RSCACHE_PARAM_LONG )
        {
            p4_1234(&w, (int)rnd());
            p4_1234(&w, (int)rnd());
        }
        else
            p4_1234(&w, (int)rnd());
    }
    p1(&w, 0); /* slack: the long reader wants a byte past its payload */
    struct RSCache_Buffer rd;
    RSCache_BufferInit(&rd, bytes, w.position);
    RSCache_BufferGparams(&rd, params, RSCACHE_PARAM_KEY_U24);
}

static void
rnd_entity_ops(struct RSCache_Dat2ConfigObj* r)
{
    uint8_t bytes[256];
    int n = rnd_range(1, 4);
    for( int e = 0; e < n; e++ )
    {
        struct RSCache_Buffer w;
        RSCache_BufferInit(&w, bytes, sizeof(bytes));
        int kind = rnd_range(0, 2);
        p1(&w, rnd_range(0, 255));
        if( kind == 0 )
            p1(&w, rnd_range(0, 255));
        else
        {
            if( kind == 2 )
                p2_12(&w, rnd_range(0, 0xFFFF));
            p2_12(&w, rnd_range(0, 0xFFFF));
            p2_12(&w, rnd_range(0, 0xFFFF));
            p4_1234(&w, (int)rnd());
            p4_1234(&w, (int)rnd());
        }
        char* text = rnd_string();
        pjstr(&w, text);
        RSCACHE_FREE(text);
        struct RSCache_Buffer rd;
        RSCache_BufferInit(&rd, bytes, w.position);
        if( kind == 0 )
        {
            RSCache_EntityOpsDecodeSubOp(&r->entity_ops, &rd);
            RSCache_PresenceSet(&r->present, RSCACHE_OBJ_FIELD_ENTITY_SUB_OPS);
        }
        else if( kind == 1 )
        {
            RSCache_EntityOpsDecodeCondOp(&r->entity_ops, &rd, RSCACHE_VAR_ID_U16);
            RSCache_PresenceSet(&r->present, RSCACHE_OBJ_FIELD_ENTITY_COND_OPS);
        }
        else
        {
            RSCache_EntityOpsDecodeCondSubOp(&r->entity_ops, &rd, RSCACHE_VAR_ID_U16);
            RSCache_PresenceSet(&r->present, RSCACHE_OBJ_FIELD_ENTITY_COND_SUB_OPS);
        }
    }
}

/* A record every value of which `spec`'s layout can carry. Fields the layout
 * has no opcode for are stated too (they are left out, and the round trip is
 * judged on what was written). */
static void
rnd_record(
    const struct FormSpec* spec,
    struct RSCache_Dat2ConfigObj* r)
{
    RSCache_Dat2ConfigObjInit(r);
#define SET(field) RSCache_PresenceSet(&r->present, RSCACHE_OBJ_FIELD_##field)
#define SCALAR(field, member, value)                                                               \
    if( rnd_bool() )                                                                               \
    {                                                                                              \
        SET(field);                                                                                \
        r->member = (value);                                                                       \
    }
    SCALAR(MODEL, inventory_model_id, rnd_model(spec))
    if( rnd_bool() )
    {
        SET(NAME);
        RSCACHE_FREE(r->name);
        r->name = rnd_string();
    }
    if( rnd_bool() )
    {
        SET(DESC);
        r->examine = rnd_string();
    }
    SCALAR(ZOOM2D, zoom2d, rnd_range(0, 0xFFFF))
    SCALAR(XAN2D, xan2d, rnd_range(0, 0xFFFF))
    SCALAR(YAN2D, yan2d, rnd_range(0, 0xFFFF))
    SCALAR(XOF2D, offset_x2d, rnd_range(-32768, 32767))
    SCALAR(YOF2D, offset_y2d, rnd_range(-32768, 32767))
    if( rnd_bool() )
    {
        int v = rnd_range(1, spec->stack_max);
        if( spec->stack0_opcode && rnd_bool() )
            v = 0;
        SET(STACKABLE);
        r->stacking_behaviour = v;
    }
    SCALAR(COST, cost, (int)rnd())
    SCALAR(WEARPOS, wearpos_1, rnd_range(spec->wear_lo, spec->wear_hi))
    SCALAR(WEARPOS2, wearpos_2, rnd_range(spec->wear_lo, spec->wear_hi))
    SCALAR(UNTRADEABLE, tradeable, false)
    SCALAR(MEMBERS, is_members, true)
    if( rnd_bool() )
    {
        SET(MANWEAR);
        r->male_model_0 = rnd_model(spec);
        r->male_offset = spec->osrs ? rnd_range(0, 255) : 0;
    }
    SCALAR(MANWEAR2, male_model_1, rnd_model(spec))
    if( rnd_bool() )
    {
        SET(WOMANWEAR);
        r->female_model_0 = rnd_model(spec);
        r->female_offset = spec->osrs ? rnd_range(0, 255) : 0;
    }
    SCALAR(WOMANWEAR2, female_model_1, rnd_model(spec))
    SCALAR(WEARPOS3, wearpos_3, rnd_range(0, 255))
    for( int i = 0; i < 5; i++ )
    {
        if( rnd_bool() )
        {
            static const char* hidden[] = { "hidden", "Hidden", "HIDDEN", "hIdDeN" };
            RSCache_PresenceSet(&r->present, RSCACHE_OBJ_FIELD_OP1 + i);
            /* Only OldSchool hides an op; RS2 keeps every spelling as is. */
            if( spec->osrs && rnd_range(0, 3) == 0 )
                r->hidden_actions[i] = dup_string(hidden[rnd() % 4]);
            else
                r->actions[i] = spec->osrs || rnd_bool() ? rnd_string() : dup_string("Hidden");
        }
        if( rnd_bool() )
        {
            RSCache_PresenceSet(&r->present, RSCACHE_OBJ_FIELD_IOP1 + i);
            r->if_actions[i] = rnd_string();
        }
    }
    if( rnd_bool() )
    {
        SET(RECOL);
        rnd_pairs(spec->pair_max, &r->recolors_from, &r->recolors_to, &r->recolor_count);
    }
    if( rnd_bool() )
    {
        SET(RETEX);
        rnd_pairs(spec->pair_max, &r->retextures_from, &r->retextures_to, &r->retexture_count);
    }
    SCALAR(SHIFT_CLICK_DROP, shift_click_drop_index, rnd_range(spec->shift_lo, spec->shift_hi))
    for( int a = 0; a < 5; a++ )
    {
        if( rnd_range(0, 3) == 0 )
        {
            RSCache_PresenceSet(&r->present, RSCACHE_OBJ_FIELD_SUBOP1 + a);
            if( rnd_range(0, 3) == 0 )
                continue; /* stated, no list */
            r->sub_actions[a] = RSCACHE_CALLOC(20, sizeof(char*));
            assert(r->sub_actions[a]);
            for( int s = 0; s < 20; s++ )
            {
                if( rnd_range(0, 3) == 0 )
                    r->sub_actions[a][s] = rnd_string();
            }
        }
    }
    SCALAR(GE_TRADEABLE, ge_tradeable, true)
    SCALAR(WEIGHT, weight, rnd_range(-32768, 32767))
    SCALAR(MANWEAR3, male_model_2, rnd_model(spec))
    SCALAR(WOMANWEAR3, female_model_2, rnd_model(spec))
    SCALAR(MANHEAD, male_head_model, rnd_model(spec))
    SCALAR(WOMANHEAD, female_head_model, rnd_model(spec))
    SCALAR(MANHEAD2, male_head_model_2, rnd_model(spec))
    SCALAR(WOMANHEAD2, female_head_model_2, rnd_model(spec))
    SCALAR(CATEGORY, category, rnd_range(0, 0xFFFF))
    SCALAR(ZAN2D, zan2d, rnd_range(0, 0xFFFF))
    SCALAR(CERTLINK, noted_id, rnd_range(0, 0xFFFF))
    SCALAR(CERTTEMPLATE, noted_template, rnd_range(0, 0xFFFF))
    for( int i = 0; i < 10; i++ )
    {
        if( rnd_range(0, 3) == 0 )
        {
            RSCache_PresenceSet(&r->present, RSCACHE_OBJ_FIELD_COUNTOBJ1 + i);
            r->count_obj[i] = rnd_range(0, 0xFFFF);
            r->count_co[i] = rnd_range(0, 0xFFFF);
        }
    }
    SCALAR(RESIZEX, resize_x, rnd_range(0, 0xFFFF))
    SCALAR(RESIZEY, resize_y, rnd_range(0, 0xFFFF))
    SCALAR(RESIZEZ, resize_z, rnd_range(0, 0xFFFF))
    SCALAR(AMBIENT, ambient, rnd_range(-128, 127))
    SCALAR(CONTRAST, contrast, rnd_range(-128, 127) * 5)
    SCALAR(TEAM, team, rnd_range(0, 255))
    SCALAR(BOUGHTLINK, bought_id, rnd_range(0, 0xFFFF))
    SCALAR(BOUGHTTEMPLATE, bought_template_id, rnd_range(0, 0xFFFF))
    SCALAR(PLACEHOLDERLINK, placeholder_id, rnd_range(0, 0xFFFF))
    SCALAR(PLACEHOLDERTEMPLATE, placeholder_template_id, rnd_range(0, 0xFFFF))
    if( rnd_bool() )
        rnd_entity_ops(r);
    if( rnd_bool() )
    {
        SET(PARAMS);
        rnd_params(&r->params);
    }
    if( rnd_bool() )
        SET(OP251);
    if( rnd_bool() )
    {
        SET(OP161);
        r->op161_count = rnd_range(0, 20);
        r->op161 = RSCACHE_MALLOC((size_t)(r->op161_count + 1) * sizeof(int));
        assert(r->op161);
        for( int i = 0; i < r->op161_count; i++ )
            r->op161[i] = rnd_range(0, 0xFFFF);
    }
    SCALAR(RS2_ITEM_TYPE, item_type, rnd_range(spec->type_lo, spec->type_hi))
    SCALAR(RS2_LEND, lend_id, rnd_range(0, 0xFFFF))
    SCALAR(RS2_LEND_TEMPLATE, lend_template_id, rnd_range(0, 0xFFFF))
#undef SCALAR
#undef SET
    for( int k = 0; k < RAW_COUNT; k++ )
    {
        if( k_raw[k].form == spec->form && rnd_range(0, 2) == 0 )
            add_raw(r, k_raw[k].code, k_raw[k].shape);
    }
}

/* ---- O3: lossless round trips ---------------------------------------------- */

/* Every row with no field writes either a kept raw op, the sub-op lists (43)
 * or the entity ops (200): the k_raw table must name each raw one. */
static void
test_raw_table_complete(void)
{
    RSCACHE_TEST_GROUP("O3: every field-less row of every form is a known raw op");
    for( int s = 0; s < SPEC_COUNT; s++ )
    {
        const struct RSCache_OpForm* form = k_specs[s].form;
        for( int i = 0; i < form->row_count; i++ )
        {
            const struct RSCache_OpRow* row = &form->rows[i];
            if( row->field != RSCACHE_OP_NO_FIELD || row->code == 43 || row->code == 200 ||
                (row->code >= 200 && row->code <= 202) )
                continue;
            bool found = false;
            for( int k = 0; k < RAW_COUNT; k++ )
                found = found || (k_raw[k].form == form && k_raw[k].code == row->code);
            if( !found )
                printf("   %s code %d has no raw shape in this test\n", form->name, row->code);
            RSCACHE_CHECK(found);
            RSCACHE_CHECK(row->put != NULL);
        }
    }
}

static void
test_lossless(void)
{
    RSCACHE_TEST_GROUP("O3: decode -> encode -> decode is lossless for every form");
    for( int s = 0; s < SPEC_COUNT; s++ )
    {
        const struct FormSpec* spec = &k_specs[s];
        int written = 0, mismatches = 0;
        for( int n = 0; n < 600; n++ )
        {
            struct RSCache_Dat2ConfigObj r;
            struct RSCache_Dat2ConfigObj d1;
            struct RSCache_Dat2ConfigObj d2;
            uint8_t* b1;
            uint8_t* b2;
            rnd_record(spec, &r);
            uint32_t n1 = encode(spec->form, &r, &b1);
            RSCACHE_CHECK(n1 > 0); /* every value was chosen to fit */
            enum RSCache_OpEnd e1 = decode(spec->form, &d1, b1, (int)n1);
            uint32_t n2 = encode(spec->form, &d1, &b2);
            enum RSCache_OpEnd e2 = decode(spec->form, &d2, b2, (int)n2);
            const char* diff = obj_diff(&d1, &d2);
            bool ok = e1 == RSCACHE_OP_END_TERMINATOR && e2 == RSCACHE_OP_END_TERMINATOR &&
                      d1._consumed == (int)n1 && n1 == n2 && memcmp(b1, b2, n1) == 0 && !diff;
            if( !ok && mismatches++ < 3 )
                printf(
                    "   %s record %d: end %d/%d consumed %d of %u, %u vs %u bytes, diff %s\n",
                    spec->form->name,
                    n,
                    (int)e1,
                    (int)e2,
                    d1._consumed,
                    n1,
                    n1,
                    n2,
                    diff ? diff : "-");
            written += ok;
            free(b1);
            free(b2);
            RSCache_Dat2ConfigObjFreeInplace(&r);
            RSCache_Dat2ConfigObjFreeInplace(&d1);
            RSCache_Dat2ConfigObjFreeInplace(&d2);
        }
        printf("   %-12s 600 records, %d lossless\n", spec->form->name, written);
        RSCACHE_CHECK_EQ(mismatches, 0);
    }
}

/* Random streams that happen to decode whole: their re-encode must decode to
 * the same record (the stream's own order and repeats are not kept). */
static void
test_lossless_streams(void)
{
    RSCACHE_TEST_GROUP("O3: random streams that decode whole re-encode losslessly");
    for( int s = 0; s < SPEC_COUNT; s++ )
    {
        const struct FormSpec* spec = &k_specs[s];
        int whole = 0, mismatches = 0;
        for( int n = 0; n < 40000; n++ )
        {
            uint8_t bytes[48];
            int len = rnd_range(1, (int)sizeof(bytes));
            for( int i = 0; i < len; i++ )
            {
                /* Mostly codes the form lists, then small payload bytes. */
                uint32_t pick = rnd() % 8;
                if( pick < 3 && spec->form->row_count > 0 )
                    bytes[i] = (uint8_t)spec->form->rows[rnd() % (uint32_t)spec->form->row_count].code;
                else if( pick < 6 )
                    bytes[i] = (uint8_t)rnd_range(0, 3);
                else
                    bytes[i] = (uint8_t)rnd();
            }
            bytes[len - 1] = 0;
            struct RSCache_Dat2ConfigObj d1;
            struct RSCache_Dat2ConfigObj d2;
            enum RSCache_OpEnd e1 = decode(spec->form, &d1, bytes, len);
            /* A read that ran out mid-payload leaves the cursor where it was,
             * so a later byte can still read as the terminator: such a stream
             * "ends" with meaningless values (rsbuffer.h, Short reads) and is
             * not a record to round-trip. */
            if( e1 != RSCACHE_OP_END_TERMINATOR || d1._consumed != len || g_short_read )
            {
                RSCache_Dat2ConfigObjFreeInplace(&d1);
                continue;
            }
            whole++;
            uint8_t* b2;
            uint32_t n2 = encode(spec->form, &d1, &b2);
            enum RSCache_OpEnd e2 = decode(spec->form, &d2, b2, (int)n2);
            const char* diff = obj_diff(&d1, &d2);
            /* `_consumed` is the stream's length: the re-encode is canonical. */
            if( diff && strcmp(diff, "_consumed") == 0 )
            {
                d2._consumed = d1._consumed;
                diff = obj_diff(&d1, &d2);
            }
            if( (n2 == 0 || e2 != RSCACHE_OP_END_TERMINATOR || diff) && mismatches++ < 3 )
            {
                printf("   %s: a whole stream of %d bytes re-encodes to %u, diff %s:", spec->form->name,
                       len, n2, diff ? diff : "-");
                for( int i = 0; i < len; i++ )
                    printf(" %02x", bytes[i]);
                printf("\n");
            }
            free(b2);
            RSCache_Dat2ConfigObjFreeInplace(&d1);
            RSCache_Dat2ConfigObjFreeInplace(&d2);
        }
        printf("   %-12s %d whole streams\n", spec->form->name, whole);
        RSCACHE_CHECK(whole > 0);
        RSCACHE_CHECK_EQ(mismatches, 0);
    }
}

/* The profiles: an RS2 revision writes its own layout and reads it back. */
static void
test_rs2_profiles(void)
{
    RSCACHE_TEST_GROUP("O3: an RS2 profile encodes its own layout (B23)");
    /* rs530: 23 is a bare u16; 125 and 42 are kept as bytes. */
    static const uint8_t rs530[] = { 23, 0x12, 0x34, 42, 2, 0xAA, 0xBB, 96, 0xFE, 125, 1, 2, 3, 0 };
    /* rs727: varuint model past a short, 164 string, 0xA5 never stackable. */
    static const uint8_t rs727[] = { 1, 0x80, 0x01, 0x00, 0x00, 164, 'x', 0, 165, 181,
                                     1, 2, 3, 4, 5, 6, 7, 8, 0 };
    static const struct
    {
        const char* profile;
        const uint8_t* bytes;
        int size;
    } cases[] = {
        { "rs530", rs530, (int)sizeof(rs530) },
        { "rs634", rs530, (int)sizeof(rs530) },
        { "rs727", rs727, (int)sizeof(rs727) },
    };
    for( size_t c = 0; c < sizeof(cases) / sizeof(cases[0]); c++ )
    {
        struct RSCache profile;
        RSCACHE_CHECK(RSCache_ProfileByName(cases[c].profile, &profile));
        struct RSCache_Dat2ConfigObj* a =
            RSCache_Dat2ConfigObjNewDecodeProfile(&profile, (char*)cases[c].bytes, cases[c].size);
        RSCACHE_CHECK_EQ(a->_consumed, cases[c].size);
        uint32_t bound = RSCache_Dat2ConfigObjEncodeBound(a);
        uint8_t* out = malloc(bound);
        assert(out);
        uint32_t n = RSCache_Dat2ConfigObjEncodeProfile(&profile, a, out, bound);
        /* These streams are in the layout's own order: byte for byte. */
        RSCACHE_CHECK_EQ(n, (uint32_t)cases[c].size);
        RSCACHE_CHECK(n == (uint32_t)cases[c].size && memcmp(out, cases[c].bytes, n) == 0);
        free(out);
        RSCache_Dat2ConfigObjFree(a);
    }
}

/* ---- O1 / O2: refusals --------------------------------------------------- */

static uint32_t
encode_one_field(
    const struct RSCache_OpForm* form,
    int field,
    void (*set)(struct RSCache_Dat2ConfigObj*))
{
    struct RSCache_Dat2ConfigObj r;
    uint8_t* out;
    RSCache_Dat2ConfigObjInit(&r);
    RSCache_PresenceSet(&r.present, field);
    set(&r);
    uint32_t n = encode(form, &r, &out);
    free(out);
    RSCache_Dat2ConfigObjFreeInplace(&r);
    return n;
}

static void set_model_wide(struct RSCache_Dat2ConfigObj* r) { r->inventory_model_id = 70000; }
static void set_manhead_wide(struct RSCache_Dat2ConfigObj* r) { r->male_head_model = 0x10000; }
static void set_manwear_wide(struct RSCache_Dat2ConfigObj* r) { r->male_model_0 = 0x20000; }
static void set_model_negative(struct RSCache_Dat2ConfigObj* r) { r->inventory_model_id = -5; }
static void set_stack2(struct RSCache_Dat2ConfigObj* r) { r->stacking_behaviour = 2; }
static void set_stack0(struct RSCache_Dat2ConfigObj* r) { r->stacking_behaviour = 0; }
static void set_offset_neg(struct RSCache_Dat2ConfigObj* r) { r->male_model_0 = 5; r->male_offset = -1; }
static void set_offset_big(struct RSCache_Dat2ConfigObj* r) { r->female_model_0 = 5; r->female_offset = 256; }
static void set_offset_7(struct RSCache_Dat2ConfigObj* r) { r->male_model_0 = 5; r->male_offset = 7; }
static void set_wearpos_big(struct RSCache_Dat2ConfigObj* r) { r->wearpos_1 = 200; }
static void set_recol_big(struct RSCache_Dat2ConfigObj* r)
{
    r->recolor_count = 300;
    r->recolors_from = RSCACHE_CALLOC(300, sizeof(int));
    r->recolors_to = RSCACHE_CALLOC(300, sizeof(int));
    assert(r->recolors_from);
    assert(r->recolors_to);
}

static void
test_refusals(void)
{
    RSCACHE_TEST_GROUP("O1/O2: a value the layout cannot carry is refused");
    /* O1: model ids past a u16 before rev 237 (any model field). */
    RSCACHE_CHECK_EQ(encode_one_field(&obj_osrs_v1, RSCACHE_OBJ_FIELD_MODEL, set_model_wide), 0u);
    RSCACHE_CHECK_EQ(encode_one_field(&obj_osrs_v1, RSCACHE_OBJ_FIELD_MANHEAD, set_manhead_wide), 0u);
    RSCACHE_CHECK_EQ(encode_one_field(&obj_osrs_v1, RSCACHE_OBJ_FIELD_MANWEAR, set_manwear_wide), 0u);
    RSCACHE_CHECK_EQ(encode_one_field(&obj_rs2_v1, RSCACHE_OBJ_FIELD_MODEL, set_model_wide), 0u);
    RSCACHE_CHECK_EQ(encode_one_field(&obj_rs2_v2, RSCACHE_OBJ_FIELD_MANHEAD, set_manhead_wide), 0u);
    /* ... which rev 237 carries as an int, and 727 as a varuint. */
    RSCACHE_CHECK(encode_one_field(&obj_osrs_v2, RSCACHE_OBJ_FIELD_MODEL, set_model_wide) > 0u);
    RSCACHE_CHECK(encode_one_field(&obj_rs2_v3, RSCACHE_OBJ_FIELD_MODEL, set_model_wide) > 0u);
    /* A varuint is unsigned. */
    RSCACHE_CHECK_EQ(encode_one_field(&obj_rs2_v3, RSCACHE_OBJ_FIELD_MODEL, set_model_negative), 0u);
    /* O1: stacking 2 before 239; 0 is every layout's default and fine. */
    RSCACHE_CHECK_EQ(encode_one_field(&obj_osrs_v1, RSCACHE_OBJ_FIELD_STACKABLE, set_stack2), 0u);
    RSCACHE_CHECK_EQ(encode_one_field(&obj_osrs_v2, RSCACHE_OBJ_FIELD_STACKABLE, set_stack2), 0u);
    RSCACHE_CHECK_EQ(encode_one_field(&obj_osrs_v3, RSCACHE_OBJ_FIELD_STACKABLE, set_stack2), 0u);
    RSCACHE_CHECK_EQ(encode_one_field(&obj_rs2_v3, RSCACHE_OBJ_FIELD_STACKABLE, set_stack2), 0u);
    RSCACHE_CHECK_EQ(encode_one_field(&obj_osrs_v4, RSCACHE_OBJ_FIELD_STACKABLE, set_stack2), 2u);
    RSCACHE_CHECK_EQ(encode_one_field(&obj_osrs_v1, RSCACHE_OBJ_FIELD_STACKABLE, set_stack0), 1u);
    RSCACHE_CHECK_EQ(encode_one_field(&obj_rs2_v3, RSCACHE_OBJ_FIELD_STACKABLE, set_stack0), 2u);
    /* O2: the offset byte. */
    for( int f = 0; f < 5; f++ )
    {
        RSCACHE_CHECK_EQ(encode_one_field(k_specs[f].form, RSCACHE_OBJ_FIELD_MANWEAR, set_offset_neg), 0u);
        RSCACHE_CHECK_EQ(encode_one_field(k_specs[f].form, RSCACHE_OBJ_FIELD_WOMANWEAR, set_offset_big), 0u);
    }
    /* RS2 has no offset byte at all. */
    for( int f = 5; f < 8; f++ )
        RSCACHE_CHECK_EQ(encode_one_field(k_specs[f].form, RSCACHE_OBJ_FIELD_MANWEAR, set_offset_7), 0u);
    /* A valid offset round-trips with its byte (23, u16, offset, 0). */
    RSCACHE_CHECK_EQ(encode_one_field(&obj_osrs_v1, RSCACHE_OBJ_FIELD_MANWEAR, set_offset_7), 5u);
    /* Byte-wide values the writer cannot take. */
    RSCACHE_CHECK_EQ(encode_one_field(&obj_osrs_v1, RSCACHE_OBJ_FIELD_WEARPOS, set_wearpos_big), 0u);
    RSCACHE_CHECK(encode_one_field(&obj_rs2_v3, RSCACHE_OBJ_FIELD_WEARPOS, set_wearpos_big) > 0u);
    RSCACHE_CHECK_EQ(encode_one_field(&obj_osrs_v1, RSCACHE_OBJ_FIELD_RECOL, set_recol_big), 0u);
    RSCACHE_CHECK(encode_one_field(&obj_rs2_v3, RSCACHE_OBJ_FIELD_RECOL, set_recol_big) > 0u);

    /* A kept raw op the layout does not keep (rs2_v3's 181 in OldSchool). */
    struct RSCache_Dat2ConfigObj r;
    uint8_t* out;
    RSCache_Dat2ConfigObjInit(&r);
    add_raw(&r, 181, RAW_2I32);
    RSCACHE_CHECK_EQ(encode(&obj_osrs_v1, &r, &out), 0u);
    free(out);
    RSCACHE_CHECK_EQ(encode(&obj_rs2_v3, &r, &out), 10u);
    free(out);
    RSCache_Dat2ConfigObjFreeInplace(&r);

    /* Through the public entry points: the profile-free Encode (base layout). */
    RSCache_Dat2ConfigObjInit(&r);
    r.inventory_model_id = 70000;
    RSCache_PresenceSet(&r.present, RSCACHE_OBJ_FIELD_MODEL);
    uint8_t buf[64];
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigObjEncode(&r, buf, sizeof(buf)), 0u);
    struct RSCache p237;
    RSCACHE_CHECK(RSCache_ProfileByName("osrs237", &p237));
    RSCACHE_CHECK(RSCache_Dat2ConfigObjEncodeProfile(&p237, &r, buf, sizeof(buf)) > 0u);
    RSCache_Dat2ConfigObjFreeInplace(&r);
}

/* ---- O5 (dat2): the bound covers the raw ops ------------------------------ */

static void
test_dat2_bound(void)
{
    RSCACHE_TEST_GROUP("O5: dat2 EncodeBound bounds every form's write, raw ops included");
    /* encode() writes into exactly EncodeBound bytes and asserts on overrun;
     * here a record whose raw ops alone are far past the flat allowance. */
    struct RSCache_Dat2ConfigObj r;
    uint8_t* out;
    RSCache_Dat2ConfigObjInit(&r);
    for( int code = 142; code <= 146; code++ )
        add_raw(&r, code, RAW_U16);
    struct RSCache_Dat2ConfigObjRawOp* big = NULL;
    add_raw(&r, 164, RAW_STRING);
    big = &r.raw_ops.ops[r.raw_ops.count - 1];
    RSCACHE_FREE(big->bytes);
    big->size = 5000;
    big->bytes = RSCACHE_MALLOC(5000);
    assert(big->bytes);
    memset(big->bytes, 'a', 4999);
    big->bytes[4999] = 0;
    uint32_t n = encode(&obj_rs2_v3, &r, &out);
    RSCACHE_CHECK(n > 5000u);
    RSCACHE_CHECK(n <= RSCache_Dat2ConfigObjEncodeBound(&r));
    free(out);
    RSCache_Dat2ConfigObjFreeInplace(&r);
}

/* ---- O6: no leaks on repeated opcodes ------------------------------------- */

static void
test_dat2_repeats(void)
{
    RSCACHE_TEST_GROUP("O6: dat2 repeated 249 and raw opcodes free what they replace");
    /* 249 with one int param, twice; 9 twice; 2 twice. */
    static const uint8_t bytes[] = { 249, 1, 0, 0, 0, 1, 0, 0, 0, 7,
                                     249, 1, 0, 0, 0, 2, 0, 0, 0, 9,
                                     9, 'a', 0, 9, 'b', 'c', 0, 0 };
    for( int f = 0; f < 5; f++ )
    {
        long before = g_live;
        struct RSCache_Dat2ConfigObj r;
        RSCACHE_CHECK_EQ(decode(k_specs[f].form, &r, bytes, (int)sizeof(bytes)),
                         RSCACHE_OP_END_TERMINATOR);
        RSCACHE_CHECK_EQ(r.params.count, 1);
        RSCACHE_CHECK_EQ(r.params.keys[0], 2);
        RSCACHE_CHECK_EQ(r.raw_ops.count, 1);
        RSCACHE_CHECK_EQ(r.raw_ops.ops[0].size, 3); /* "bc\0": the last one wins */
        RSCache_Dat2ConfigObjFreeInplace(&r);
        RSCACHE_CHECK_EQ(g_live, before);
    }
    /* rs2: repeated recolour (u8 count) and 125. */
    static const uint8_t rs2[] = { 40, 1, 0, 1, 0, 2, 40, 2, 0, 3, 0, 4, 0, 5, 0, 6,
                                   125, 1, 2, 3, 125, 4, 5, 6, 0 };
    long before = g_live;
    struct RSCache_Dat2ConfigObj r;
    RSCACHE_CHECK_EQ(decode(&obj_rs2_v1, &r, rs2, (int)sizeof(rs2)), RSCACHE_OP_END_TERMINATOR);
    RSCACHE_CHECK_EQ(r.recolor_count, 2);
    RSCACHE_CHECK_EQ(r.raw_ops.count, 1);
    RSCACHE_CHECK_EQ(r.raw_ops.ops[0].bytes[0], 4);
    RSCache_Dat2ConfigObjFreeInplace(&r);
    RSCACHE_CHECK_EQ(g_live, before);
}

/* ---- dat1: O4, O5, O6, O7, U ---------------------------------------------- */

static void
test_dat1_hidden(void)
{
    RSCACHE_TEST_GROUP("O4: dat1 \"hidden\" reads NULL and re-encodes as spelled");
    static const char* spellings[] = { "hidden", "Hidden", "HIDDEN", "hIdDeN" };
    for( int s = 0; s < 4; s++ )
    {
        uint8_t bytes[32];
        int n = 0;
        bytes[n++] = 31;
        for( const char* c = spellings[s]; *c; c++ )
            bytes[n++] = (uint8_t)*c;
        bytes[n++] = '\n';
        bytes[n++] = 0;
        struct RSCache_Dat1ConfigObj* obj = RSCache_Dat1ConfigObjDecodeOne(bytes, n);
        RSCACHE_CHECK(obj != NULL);
        RSCACHE_CHECK(obj->op[1] == NULL); /* what callers see: no op */
        RSCACHE_CHECK_STR_EQ(obj->op_hidden[1], spellings[s]);
        uint8_t out[64];
        uint32_t w = RSCache_Dat1ConfigObjEncode(obj, out, sizeof(out));
        RSCACHE_CHECK_EQ(w, (uint32_t)n);
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(out, bytes, (size_t)n) == 0);
        RSCache_Dat1ConfigObjFree(obj);
    }
    /* A later spelled op replaces the hidden one, and vice versa. */
    static const uint8_t twice[] = { 30, 'h', 'i', 'd', 'd', 'e', 'n', '\n',
                                     30, 'T', 'a', 'k', 'e', '\n', 0 };
    long before = g_live;
    struct RSCache_Dat1ConfigObj* obj = RSCache_Dat1ConfigObjDecodeOne((void*)twice, sizeof(twice));
    RSCACHE_CHECK(obj != NULL);
    RSCACHE_CHECK_STR_EQ(obj->op[0], "Take");
    RSCACHE_CHECK(obj->op_hidden[0] == NULL);
    RSCache_Dat1ConfigObjFree(obj);
    RSCACHE_CHECK_EQ(g_live, before);
}

static void
test_dat1_bound(void)
{
    RSCACHE_TEST_GROUP("O5: dat1 EncodeBound covers repeated string opcodes");
    struct RSCache_Dat1ConfigObj obj;
    RSCache_Dat1ConfigObjInit(&obj);
    obj.name = RSCACHE_MALLOC(201);
    assert(obj.name);
    memset(obj.name, 'n', 200);
    obj.name[200] = 0;
    obj.iop[2] = RSCACHE_MALLOC(101);
    assert(obj.iop[2]);
    memset(obj.iop[2], 'i', 100);
    obj.iop[2][100] = 0;
    /* The name 60 times, the interface op 60 times: 18,000+ bytes. */
    for( int i = 0; i < 120; i++ )
        obj.opcodes[obj.opcode_count++] = i % 2 ? 2 : 37;
    uint32_t bound = RSCache_Dat1ConfigObjEncodeBound(&obj);
    RSCACHE_CHECK(bound >= 60u * 202u + 60u * 102u + 1u);
    uint8_t* out = malloc(bound);
    assert(out);
    uint32_t w = RSCache_Dat1ConfigObjEncode(&obj, out, bound); /* overrun would assert */
    RSCACHE_CHECK_EQ(w, 60u * 202u + 60u * 102u + 1u);
    RSCACHE_CHECK(w <= bound);
    free(out);
    RSCache_Dat1ConfigObjFreeInplace(&obj);
}

static void
test_dat1_repeats(void)
{
    RSCACHE_TEST_GROUP("O6: dat1 repeated 40 and ops free what they replace");
    static const uint8_t bytes[] = { 40, 1, 0, 1, 0, 2, 40, 2, 0, 3, 0, 4, 0, 5, 0, 6,
                                     30, 'a', '\n', 30, 'b', '\n', 30, 'H', 'I', 'D', 'D', 'E', 'N', '\n',
                                     30, 'h', 'i', 'd', 'd', 'e', 'n', '\n', 2, 'x', '\n', 2, 'y', '\n', 0 };
    long before = g_live;
    struct RSCache_Dat1ConfigObj* obj = RSCache_Dat1ConfigObjDecodeOne((void*)bytes, sizeof(bytes));
    RSCACHE_CHECK(obj != NULL);
    RSCACHE_CHECK_EQ(obj->recol_count, 2);
    RSCACHE_CHECK_STR_EQ(obj->op_hidden[0], "hidden");
    RSCACHE_CHECK_STR_EQ(obj->name, "y");
    RSCache_Dat1ConfigObjFree(obj);
    RSCACHE_CHECK_EQ(g_live, before);
}

static void
test_dat1_limit(void)
{
    RSCACHE_TEST_GROUP("O7: dat1 past RSCACHE_DAT1_OBJ_OPCODES_MAX opcodes is a failed decode");
    uint8_t bytes[RSCACHE_DAT1_OBJ_OPCODES_MAX + 2];
    /* 128 members flags (16), then the terminator: decodes and re-encodes. */
    for( int i = 0; i < RSCACHE_DAT1_OBJ_OPCODES_MAX; i++ )
        bytes[i] = 16;
    bytes[RSCACHE_DAT1_OBJ_OPCODES_MAX] = 0;
    long before = g_live;
    struct RSCache_Dat1ConfigObj* obj =
        RSCache_Dat1ConfigObjDecodeOne(bytes, RSCACHE_DAT1_OBJ_OPCODES_MAX + 1);
    RSCACHE_CHECK(obj != NULL);
    if( obj )
    {
        uint8_t out[RSCACHE_DAT1_OBJ_OPCODES_MAX + 8];
        uint32_t w = RSCache_Dat1ConfigObjEncode(obj, out, sizeof(out));
        RSCACHE_CHECK_EQ(w, (uint32_t)RSCACHE_DAT1_OBJ_OPCODES_MAX + 1u);
        RSCACHE_CHECK(memcmp(out, bytes, w) == 0);
    }
    RSCache_Dat1ConfigObjFree(obj);
    /* 129: the pre-forms decoder kept the first 128 and the re-encode lost one. */
    for( int i = 0; i <= RSCACHE_DAT1_OBJ_OPCODES_MAX; i++ )
        bytes[i] = 16;
    bytes[RSCACHE_DAT1_OBJ_OPCODES_MAX + 1] = 0;
    obj = RSCache_Dat1ConfigObjDecodeOne(bytes, RSCACHE_DAT1_OBJ_OPCODES_MAX + 2);
    RSCACHE_CHECK(obj == NULL);
    RSCACHE_CHECK_EQ(g_live, before);
}

static void
test_dat1_malformed(void)
{
    RSCACHE_TEST_GROUP("U: dat1 DecodeOne returns NULL on malformed data, never asserts");
    static const uint8_t unknown[] = { 1, 0, 5, 13, 0 };  /* 13: no such code */
    static const uint8_t truncated[] = { 1, 0, 5, 2, 'a' }; /* no terminator */
    static const uint8_t empty_ok[] = { 0 };
    long before = g_live;
    RSCACHE_CHECK(RSCache_Dat1ConfigObjDecodeOne((void*)unknown, sizeof(unknown)) == NULL);
    RSCACHE_CHECK(RSCache_Dat1ConfigObjDecodeOne((void*)truncated, sizeof(truncated)) == NULL);
    struct RSCache_Dat1ConfigObj* ok = RSCache_Dat1ConfigObjDecodeOne((void*)empty_ok, 1);
    RSCACHE_CHECK(ok != NULL);
    RSCache_Dat1ConfigObjFree(ok);
    RSCACHE_CHECK_EQ(g_live, before);

    /* The archive entry point: one bad entry -> NULL, and nothing leaks. */
    uint8_t idx[] = { 0, 2, 0, 3, 0, 5 };       /* two entries: 3 and 5 bytes */
    uint8_t dat[] = { 0, 2, 16, 16, 0, 1, 0, 5, 13, 0 };
    before = g_live;
    struct RSCache_Dat1ConfigObjList* list =
        RSCache_Dat1ConfigObjListNewDecode((char*)idx, sizeof(idx), (char*)dat, sizeof(dat));
    RSCACHE_CHECK(list == NULL);
    RSCACHE_CHECK_EQ(g_live, before);
}

/* ---- U (dat2): an unknown code stops the record short ------------------- */

static void
test_dat2_unknown(void)
{
    RSCACHE_TEST_GROUP("U: a dat2 unknown code stops the record short of its input");
    /* cost 5, then 200 (unknown before rev 237), then members. */
    static const uint8_t bytes[] = { 12, 0, 0, 0, 5, 200, 16, 0 };
    struct RSCache_Dat2ConfigObj r;
    RSCACHE_CHECK_EQ(decode(&obj_osrs_v1, &r, bytes, (int)sizeof(bytes)), RSCACHE_OP_END_UNKNOWN);
    RSCACHE_CHECK_EQ(r.cost, 5);
    RSCACHE_CHECK(!r.is_members);
    RSCACHE_CHECK_EQ(r._consumed, 6); /* just past the 200 */
    RSCache_Dat2ConfigObjFreeInplace(&r);
    struct RSCache_Dat2ConfigObj* p = RSCache_Dat2ConfigObjNewDecode((char*)bytes, (int)sizeof(bytes));
    RSCACHE_CHECK(p->_consumed < (int)sizeof(bytes));
    RSCache_Dat2ConfigObjFree(p);
}

int
main(void)
{
    struct RSCache_Allocator counting = {
        count_malloc, count_calloc, count_realloc, count_free, NULL,
    };
    RSCache_SetAllocator(&counting);

    test_raw_table_complete();
    test_lossless();
    test_lossless_streams();
    test_rs2_profiles();
    test_refusals();
    test_dat2_bound();
    test_dat2_repeats();
    test_dat2_unknown();
    test_dat1_hidden();
    test_dat1_bound();
    test_dat1_repeats();
    test_dat1_limit();
    test_dat1_malformed();

    RSCACHE_TEST_GROUP("nothing the tests decoded is still allocated");
    RSCACHE_CHECK_EQ(g_live, 0);

    if( rscache_test_failures )
    {
        printf("obj-fixes: %d/%d checks FAILED\n", rscache_test_failures, rscache_test_checks);
        return 1;
    }
    printf("obj-fixes: %d checks passed\n", rscache_test_checks);
    return 0;
}
