/*
 * Direct tests for the loc fixes made after the canonical-forms migration.
 *
 * test_loc_forms.c holds the forms to a verbatim copy of the pre-forms code
 * and carves one narrow exemption per fix. This file tests each fix on its
 * own, against what the code must do rather than what the old code did. The
 * ids are the ones those exemptions use:
 *
 *   L1  a third model table: the first is the regular table, the LAST later
 *       one the low-detail table (the client's low-memory rule); the decode
 *       no longer asserts on data.
 *   L2  RS2 634/643/727 model tables are written nested (1, or 5 with the
 *       low-memory block, which is now decoded); every opcode a layout reads
 *       but the record does not model is kept (`raw_ops`) and written back;
 *       members-only ops (150..154) are written back through 150 + i.
 *       decode -> encode -> decode is lossless for every form, for anything a
 *       decode produces.
 *   L3  a repeated allocating opcode frees what it replaces (last wins): the
 *       live-allocation count returns to zero; a 249 cut short rejects the
 *       record instead of stating params with no arrays.
 *   L4  a record a layout cannot carry is refused (Encode returns 0), never
 *       asserted on in the buffer writer, never truncated.
 *   L5  the public decode takes a profile; a flag word naming no layout (a
 *       caller's bug) aborts.
 *   L6  6/7 in a layout without int model ids, like any code a layout does
 *       not list, stop the record with a log line, `_consumed` short.
 *   L7  a contour opcode sets all three contour values.
 *   L8  a nested table cut short keeps the entries it completed.
 *   bound  EncodeBound bounds what every form writes for every record.
 *
 * No OldSchool or RS2 cache exists here: the RS2 nested encoders are proven
 * by round trip (hand-built streams in the client's layout, byte for byte,
 * and the generator sweep) only.
 *
 * Sanitizers (own BUILD dir; a command-line CFLAGS replaces the makefile's):
 *
 *   make -C 3rd/rscache BUILD=build_loc_asan \
 *     CFLAGS="-std=c11 -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
 *             -Iinclude -Isrc -I. -I../bzip -I../miniz -I../xteas -I../ini -Wall -Wextra \
 *             -Wno-unused-parameter -Wno-pointer-sign" build_loc_asan/test_loc_fixes
 *   ./build_loc_asan/test_loc_fixes      # must print no "runtime error" and no leak
 */
#define _POSIX_C_SOURCE 200809L /* fork, waitpid, dup */

#include "rscache_test.h"

#include "datatypes/dat2_config_loc.h"
#include "datatypes/dat2_entity_ops.h"
#include "forms/loc/loc_forms.h"
#include "forms/parts/opstream.h"
#include "rsbuffer.h"
#include "rscache.h"
#include "rscache_alloc.h"
#include "rscache_presence.h"
#include "rscache_profile.h"
#include "revisions/revisions.h"

#include <assert.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* ---- a counting allocator (L3) ------------------------------------------- */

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

static uint64_t g_rng = 0x10CF1C5ULL;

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
    return lo + (int)(rnd() % (uint32_t)(hi - lo + 1));
}

struct Form
{
    const struct RSCache_OpForm* form;
    /* A profile whose revision has this layout; NULL for loc_osrs_v1, which
     * no table names (stock 184 is loc_osrs_kronos_v1's, slots_loc.h). */
    const char* profile;
    bool jag;
    bool nested;
};

static const struct Form k_forms[] = {
    { &loc_jag_v1, "lc254", true, false },
    { &loc_osrs_v1, NULL, false, false },
    { &loc_osrs_kronos_v1, "osrs184", false, false },
    { &loc_osrs_v2, "osrs230", false, false },
    { &loc_osrs_v3, "osrs237", false, false },
    { &loc_osrs_v4, "osrs242", false, false },
    { &loc_rs2_v1, "rs530", false, false },
    { &loc_rs2_v2, "rs643", false, true },
    { &loc_rs2_v3, "rs727", false, true },
};
#define FORM_COUNT ((int)(sizeof(k_forms) / sizeof(k_forms[0])))

static struct RSCache
profile_of(const char* name)
{
    struct RSCache profile;
    bool named = RSCache_ProfileByName(name, &profile);
    assert(named);
    (void)named;
    return profile;
}

/* Silence the decoders' log lines (stderr) while fuzzing. */
static int g_saved_stderr = -1;

static void
quiet(bool on)
{
    fflush(stderr);
    if( on )
    {
        g_saved_stderr = dup(2);
        FILE* null = fopen("/dev/null", "w");
        assert(null);
        dup2(fileno(null), 2);
        fclose(null);
    }
    else
    {
        dup2(g_saved_stderr, 2);
        close(g_saved_stderr);
    }
}

static enum RSCache_OpEnd
decode(
    const struct RSCache_OpForm* form,
    struct RSCache_Dat2ConfigLoc* out,
    const uint8_t* bytes,
    int size)
{
    struct RSCache_Buffer buffer;
    memset(out, 0, sizeof(*out));
    RSCache_BufferInit(&buffer, (uint8_t*)bytes, (uint32_t)size);
    return RSCache_OpStreamDecode(form, out, &buffer);
}

/* Encode with room to spare and check the bound (bound): returns bytes
 * written; *out is malloc'd (free it). */
static int g_over_bound = 0;

static uint32_t
encode(
    const struct RSCache_OpForm* form,
    const struct RSCache_Dat2ConfigLoc* loc,
    uint8_t** out)
{
    uint32_t bound = RSCache_Dat2ConfigLocEncodeBound(loc);
    uint32_t capacity = bound + 4096u;
    struct RSCache_Buffer buffer;
    *out = malloc(capacity);
    assert(*out);
    RSCache_BufferInit(&buffer, *out, capacity);
    uint32_t written = RSCache_OpStreamEncode(form, loc, &buffer);
    if( written > bound )
        g_over_bound++;
    return written;
}

static char*
lib_strdup(const char* text)
{
    size_t n = strlen(text) + 1;
    char* copy = RSCACHE_MALLOC(n);
    assert(copy);
    memcpy(copy, text, n);
    return copy;
}

/* ---- comparing records ---------------------------------------------------- */

static bool
str_same(
    const char* a,
    const char* b)
{
    if( !a || !b )
        return a == b;
    return strcmp(a, b) == 0;
}

static bool
ints_same(
    const int* a,
    const int* b,
    int count)
{
    if( count <= 0 )
        return true;
    if( !a || !b )
        return a == b;
    return memcmp(a, b, sizeof(int) * (size_t)count) == 0;
}

static bool
table_same(
    const struct RSCache_Dat2ConfigLocModelTable* a,
    const struct RSCache_Dat2ConfigLocModelTable* b)
{
    bool ea = !a->models || a->count <= 0;
    bool eb = !b->models || b->count <= 0;
    if( ea || eb )
        return ea == eb && a->opcode == b->opcode;
    if( a->opcode != b->opcode || a->count != b->count )
        return false;
    if( !a->shapes != !b->shapes || !a->lengths != !b->lengths )
        return false;
    for( int i = 0; i < a->count; i++ )
    {
        if( a->shapes && a->shapes[i] != b->shapes[i] )
            return false;
        int n = a->lengths ? a->lengths[i] : 1;
        if( a->lengths && a->lengths[i] != b->lengths[i] )
            return false;
        if( n > 0 && !ints_same(a->models[i], b->models[i], n) )
            return false;
    }
    return true;
}

static bool
ops_same(
    const struct RSCache_EntityOps* a,
    const struct RSCache_EntityOps* b)
{
    for( int i = 0; i < RSCACHE_ENTITY_OPS_SLOTS; i++ )
    {
        if( !str_same(a->ops[i], b->ops[i]) )
            return false;
    }
    if( a->sub_ops_count != b->sub_ops_count || a->cond_ops_count != b->cond_ops_count ||
        a->cond_sub_ops_count != b->cond_sub_ops_count )
        return false;
    for( int i = 0; i < a->sub_ops_count; i++ )
    {
        const struct RSCache_EntitySubOp* x = &a->sub_ops[i];
        const struct RSCache_EntitySubOp* y = &b->sub_ops[i];
        if( x->index != y->index || x->sub_id != y->sub_id || !str_same(x->text, y->text) )
            return false;
    }
    for( int i = 0; i < a->cond_ops_count; i++ )
    {
        const struct RSCache_EntityCondOp* x = &a->cond_ops[i];
        const struct RSCache_EntityCondOp* y = &b->cond_ops[i];
        if( x->index != y->index || x->varp_id != y->varp_id || x->varbit_id != y->varbit_id ||
            x->min_value != y->min_value || x->max_value != y->max_value ||
            !str_same(x->text, y->text) )
            return false;
    }
    for( int i = 0; i < a->cond_sub_ops_count; i++ )
    {
        const struct RSCache_EntityCondSubOp* x = &a->cond_sub_ops[i];
        const struct RSCache_EntityCondSubOp* y = &b->cond_sub_ops[i];
        if( x->index != y->index || x->sub_id != y->sub_id || x->varp_id != y->varp_id ||
            x->varbit_id != y->varbit_id || x->min_value != y->min_value ||
            x->max_value != y->max_value || !str_same(x->text, y->text) )
            return false;
    }
    return true;
}

static bool
params_same(
    const struct RSCache_Params* a,
    const struct RSCache_Params* b)
{
    if( a->count != b->count || !a->keys != !b->keys )
        return false;
    for( int i = 0; i < a->count; i++ )
    {
        int kind = a->kinds ? a->kinds[i] : RSCACHE_PARAM_INT;
        int kind_b = b->kinds ? b->kinds[i] : RSCACHE_PARAM_INT;
        if( a->keys[i] != b->keys[i] || kind != kind_b )
            return false;
        if( !a->values[i] || !b->values[i] )
            return false;
        if( kind == RSCACHE_PARAM_STRING )
        {
            if( strcmp(a->values[i], b->values[i]) != 0 )
                return false;
        }
        else if( kind == RSCACHE_PARAM_LONG )
        {
            if( memcmp(a->values[i], b->values[i], sizeof(int64_t)) != 0 )
                return false;
        }
        else if( memcmp(a->values[i], b->values[i], sizeof(int)) != 0 )
            return false;
    }
    return true;
}

static bool
raw_same(
    const struct RSCache_Dat2ConfigLoc* a,
    const struct RSCache_Dat2ConfigLoc* b)
{
    if( a->raw_op_count != b->raw_op_count )
        return false;
    for( int i = 0; i < a->raw_op_count; i++ )
    {
        const struct RSCache_Dat2ConfigLocRawOp* x = &a->raw_ops[i];
        const struct RSCache_Dat2ConfigLocRawOp* y = &b->raw_ops[i];
        if( x->code != y->code || x->kind != y->kind || x->size != y->size )
            return false;
        if( x->size > 0 && memcmp(x->bytes, y->bytes, (size_t)x->size) != 0 )
            return false;
    }
    return true;
}

/* Every pointer and aggregate member cleared, the bookkeeping a decode derives
 * evened out: what is left compares with memcmp. */
static void
scalars_only(
    struct RSCache_Dat2ConfigLoc* loc,
    int actions_seen)
{
    memset(&loc->model_table, 0, sizeof(loc->model_table));
    memset(&loc->low_detail_model_table, 0, sizeof(loc->low_detail_model_table));
    loc->name = NULL;
    loc->desc = NULL;
    memset(loc->actions, 0, sizeof(loc->actions));
    memset(loc->hidden_actions, 0, sizeof(loc->hidden_actions));
    loc->recolors_from = NULL;
    loc->recolors_to = NULL;
    loc->retextures_from = NULL;
    loc->retextures_to = NULL;
    loc->transforms = NULL;
    loc->ambient_sound_ids = NULL;
    loc->random_seq_ids = NULL;
    loc->random_seq_delays = NULL;
    loc->campaign_ids = NULL;
    memset(&loc->entity_ops, 0, sizeof(loc->entity_ops));
    memset(&loc->params, 0, sizeof(loc->params));
    loc->raw_ops = NULL;
    loc->_consumed = 0;
    loc->_id = 0;
    loc->_actions_seen = actions_seen;
}

/* The first part of `got` that is not `want`, or NULL. `_consumed` and the
 * `_actions_seen` count beyond "any" are a decode's bookkeeping, not data. */
static const char*
loc_diff(
    const struct RSCache_Dat2ConfigLoc* want,
    const struct RSCache_Dat2ConfigLoc* got)
{
    if( !table_same(&want->model_table, &got->model_table) )
        return "model_table";
    if( !table_same(&want->low_detail_model_table, &got->low_detail_model_table) )
        return "low_detail_model_table";
    if( !str_same(want->name, got->name) )
        return "name";
    if( !str_same(want->desc, got->desc) )
        return "desc";
    for( int i = 0; i < 10; i++ )
    {
        if( !str_same(want->actions[i], got->actions[i]) )
            return "actions";
        if( !str_same(want->hidden_actions[i], got->hidden_actions[i]) )
            return "hidden_actions";
    }
    if( want->recolor_count != got->recolor_count ||
        !ints_same(want->recolors_from, got->recolors_from, want->recolor_count) ||
        !ints_same(want->recolors_to, got->recolors_to, want->recolor_count) )
        return "recolours";
    if( want->retexture_count != got->retexture_count ||
        !ints_same(want->retextures_from, got->retextures_from, want->retexture_count) ||
        !ints_same(want->retextures_to, got->retextures_to, want->retexture_count) )
        return "retextures";
    if( want->transform_count != got->transform_count ||
        !ints_same(want->transforms, got->transforms, want->transform_count) )
        return "transforms";
    if( want->ambient_sound_id_count != got->ambient_sound_id_count ||
        !ints_same(want->ambient_sound_ids, got->ambient_sound_ids, want->ambient_sound_id_count) )
        return "ambient_sound_ids";
    if( want->random_seq_id_count != got->random_seq_id_count ||
        !ints_same(want->random_seq_ids, got->random_seq_ids, want->random_seq_id_count) ||
        !ints_same(want->random_seq_delays, got->random_seq_delays, want->random_seq_id_count) )
        return "random_seqs";
    if( want->campaign_id_count != got->campaign_id_count ||
        !ints_same(want->campaign_ids, got->campaign_ids, want->campaign_id_count) )
        return "campaigns";
    if( !ops_same(&want->entity_ops, &got->entity_ops) )
        return "entity_ops";
    if( !params_same(&want->params, &got->params) )
        return "params";
    if( !raw_same(want, got) )
        return "raw_ops";
    struct RSCache_Dat2ConfigLoc w = *want;
    struct RSCache_Dat2ConfigLoc g = *got;
    scalars_only(&w, want->_actions_seen > 0);
    scalars_only(&g, got->_actions_seen > 0);
    if( memcmp(&w.present, &g.present, sizeof(w.present)) != 0 )
        return "present";
    if( memcmp(&w, &g, sizeof(w)) != 0 )
        return "a scalar";
    return NULL;
}

/* ---- a generator over any form's rows ------------------------------------- */

#define STREAM_CAP 4096

struct Stream
{
    uint8_t data[STREAM_CAP];
    int size;
};

static uint8_t
pick_byte(bool jag)
{
    static const uint8_t edges[] = { 0, 1, 2, 3, 0x7f, 0x80, 0xff, 0xfe, 10 };
    if( rnd() % 100 < 45 )
    {
        uint8_t b = edges[rnd() % sizeof(edges)];
        return jag && b == 0 ? 10 : b;
    }
    return (uint8_t)rnd();
}

/* One payload of `code` in `form`, found by trial: random bytes, kept at the
 * shortest prefix the opcode consumes exactly. False when none of 16 tries
 * fits within 24 bytes (a long list, a string with no terminator). */
static bool
gen_payload(
    const struct Form* f,
    int code,
    uint8_t* out,
    int* out_size)
{
    for( int attempt = 0; attempt < 16; attempt++ )
    {
        uint8_t pool[24];
        for( int i = 0; i < 24; i++ )
            pool[i] = pick_byte(f->jag);
        for( int k = 0; k <= 24; k++ )
        {
            struct RSCache_Dat2ConfigLoc scratch;
            memset(&scratch, 0, sizeof(scratch));
            f->form->record_init(&scratch);
            struct RSCache_OpState state;
            RSCache_OpStateInit(&state, f->form);
            struct RSCache_Buffer buffer;
            RSCache_BufferInit(&buffer, pool, (uint32_t)k);
            bool ok = RSCache_OpStreamDecodeOp(f->form, &scratch, code, &buffer, &state);
            bool exact = ok && !buffer.short_read && buffer.position == (uint32_t)k;
            RSCache_Dat2ConfigLocFreeInplace(&scratch);
            if( exact )
            {
                memcpy(out, pool, (size_t)k);
                *out_size = k;
                return true;
            }
        }
    }
    return false;
}

/* A stream of up to `ops` opcodes `f` lists (repeats included), terminated. */
static void
gen_stream(
    const struct Form* f,
    struct Stream* s,
    int ops)
{
    s->size = 0;
    for( int n = 0; n < ops; n++ )
    {
        int code = f->form->rows[rnd() % (uint32_t)f->form->row_count].code;
        uint8_t payload[24];
        int size = 0;
        if( !gen_payload(f, code, payload, &size) )
            continue;
        if( s->size + 1 + size + 1 > STREAM_CAP )
            break;
        s->data[s->size++] = (uint8_t)code;
        memcpy(s->data + s->size, payload, (size_t)size);
        s->size += size;
    }
    s->data[s->size++] = 0;
}

/* ---- L1 -------------------------------------------------------------------- */

static void
test_l1_third_table(void)
{
    RSCACHE_TEST_GROUP("L1: a third model table: first regular, last low-detail, no assert");
    /* OldSchool 237: 6, 7, 6. */
    static const uint8_t osrs[] = {
        0x06, 0x01, 0x00, 0x00, 0x00, 0x0A, 0x0A, /* 6: model 10, shape 10 */
        0x07, 0x01, 0x00, 0x00, 0x00, 0x0B,       /* 7: model 11 */
        0x06, 0x01, 0x00, 0x00, 0x00, 0x0C, 0x0B, /* 6: model 12, shape 11 */
        0x00,
    };
    /* dat1: 1, 5, 5. */
    static const uint8_t jag[] = {
        0x01, 0x01, 0x00, 0x0A, 0x0A, 0x05, 0x01, 0x00, 0x0B, 0x05, 0x02, 0x00, 0x0C, 0x00, 0x0D, 0x00,
    };
    struct
    {
        const struct RSCache_OpForm* form;
        const uint8_t* bytes;
        int size;
        int low_first;
    } cases[] = {
        { &loc_osrs_v3, osrs, (int)sizeof(osrs), 12 },
        { &loc_osrs_v4, osrs, (int)sizeof(osrs), 12 },
        { &loc_jag_v1, jag, (int)sizeof(jag), 12 },
    };
    for( size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++ )
    {
        struct RSCache_Dat2ConfigLoc loc;
        enum RSCache_OpEnd end = decode(cases[i].form, &loc, cases[i].bytes, cases[i].size);
        RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_TERMINATOR);
        RSCACHE_CHECK_EQ(loc._consumed, cases[i].size);
        RSCACHE_CHECK(loc.model_table.count == 1 && loc.model_table.models[0][0] == 10);
        RSCACHE_CHECK(
            loc.low_detail_model_table.models &&
            loc.low_detail_model_table.models[0][0] == cases[i].low_first);
        /* And it goes back out as two tables, decoding to the same record. */
        uint8_t* out;
        uint32_t n = encode(cases[i].form, &loc, &out);
        RSCACHE_CHECK(n > 0);
        struct RSCache_Dat2ConfigLoc back;
        decode(cases[i].form, &back, out, (int)n);
        RSCACHE_CHECK(loc_diff(&loc, &back) == NULL);
        free(out);
        RSCache_Dat2ConfigLocFreeInplace(&back);
        RSCache_Dat2ConfigLocFreeInplace(&loc);
    }
}

/* ---- L2 -------------------------------------------------------------------- */

/* `bytes` decode by `form` and encode back to exactly `bytes`. */
static void
check_byte_exact(
    const struct RSCache_OpForm* form,
    const uint8_t* bytes,
    int size,
    struct RSCache_Dat2ConfigLoc* keep)
{
    struct RSCache_Dat2ConfigLoc loc;
    decode(form, &loc, bytes, size);
    RSCACHE_CHECK_EQ(loc._consumed, size);
    uint8_t* out;
    uint32_t n = encode(form, &loc, &out);
    RSCACHE_CHECK_EQ(n, (uint32_t)size);
    RSCACHE_CHECK(n == (uint32_t)size && memcmp(out, bytes, n) == 0);
    if( n != (uint32_t)size || memcmp(out, bytes, n) != 0 )
    {
        printf("   %s: wrote", form->name);
        for( uint32_t i = 0; i < n; i++ )
            printf(" %02x", out[i]);
        printf("\n");
    }
    free(out);
    if( keep )
        *keep = loc;
    else
        RSCache_Dat2ConfigLocFreeInplace(&loc);
}

static void
test_l2_nested(void)
{
    RSCACHE_TEST_GROUP("L2: RS2 nested model tables written nested, opcode 5's second block kept");
    /* 643, opcode 1: (10: 100, 200), (4: 300). */
    static const uint8_t one[] = {
        0x01, 0x02, 0x0A, 0x02, 0x00, 0x64, 0x00, 0xC8, 0x04, 0x01, 0x01, 0x2C, 0x00,
    };
    /* 643, opcode 5: regular (10: 100, 200), low-memory (10: 400). */
    static const uint8_t five[] = {
        0x05, 0x01, 0x0A, 0x02, 0x00, 0x64, 0x00, 0xC8, 0x01, 0x0A, 0x01, 0x01, 0x90, 0x00,
    };
    /* 643, opcode 5 with an empty low-memory block. */
    static const uint8_t five_empty[] = {
        0x05, 0x01, 0x0A, 0x01, 0x00, 0x64, 0x00, 0x00,
    };
    /* 727, opcode 5: big-smart ids 70000 (4 bytes), -1 (32767), 5. */
    static const uint8_t big[] = {
        0x05, 0x01, 0x16, 0x03, 0x80, 0x01, 0x11, 0x70, 0x7F, 0xFF, 0x00, 0x05,
        0x01, 0x0A, 0x01, 0x00, 0x07, 0x00,
    };

    for( int v = 0; v < 2; v++ )
    {
        const struct RSCache_OpForm* form = v == 0 ? &loc_rs2_v2 : &loc_rs2_v3;
        struct RSCache_Dat2ConfigLoc loc;
        check_byte_exact(form, one, (int)sizeof(one), &loc);
        RSCACHE_CHECK(loc.model_table.count == 2 && loc.model_table.lengths[0] == 2);
        RSCACHE_CHECK(loc.model_table.models[0][1] == 200 && loc.model_table.models[1][0] == 300);
        RSCache_Dat2ConfigLocFreeInplace(&loc);
        if( v == 1 )
            continue; /* 727 ids differ in width: own stream below */

        check_byte_exact(form, five, (int)sizeof(five), &loc);
        RSCACHE_CHECK_EQ(loc.low_detail_model_table.opcode, 5);
        RSCACHE_CHECK(loc.low_detail_model_table.count == 1);
        RSCACHE_CHECK(loc.low_detail_model_table.models[0][0] == 400);
        RSCache_Dat2ConfigLocFreeInplace(&loc);

        check_byte_exact(form, five_empty, (int)sizeof(five_empty), &loc);
        RSCACHE_CHECK_EQ(loc.low_detail_model_table.opcode, 5);
        RSCACHE_CHECK_EQ(loc.low_detail_model_table.count, 0);
        RSCache_Dat2ConfigLocFreeInplace(&loc);
    }
    struct RSCache_Dat2ConfigLoc loc;
    check_byte_exact(&loc_rs2_v3, big, (int)sizeof(big), &loc);
    RSCACHE_CHECK(loc.model_table.lengths[0] == 3 && loc.model_table.models[0][0] == 70000);
    RSCACHE_CHECK(loc.model_table.models[0][1] == -1 && loc.model_table.models[0][2] == 5);
    RSCACHE_CHECK(loc.low_detail_model_table.models[0][0] == 7);

    /* An id a u16 nested layout cannot write is refused there. */
    uint8_t* out;
    RSCACHE_CHECK_EQ(encode(&loc_rs2_v2, &loc, &out), 0u);
    free(out);
    RSCache_Dat2ConfigLocFreeInplace(&loc);

    /* The public entry points route RS2 profiles to the nested writers. */
    struct RSCache rs643 = profile_of("rs643");
    struct RSCache_Dat2ConfigLoc* p = RSCache_Dat2ConfigLocNewDecodeProfile(
        &rs643, (char*)five, (int)sizeof(five));
    uint8_t bytes[64];
    uint32_t n = RSCache_Dat2ConfigLocEncode(&rs643, p, bytes, sizeof(bytes));
    RSCACHE_CHECK(n == sizeof(five) && memcmp(bytes, five, n) == 0);
    RSCache_Dat2ConfigLocFree(p);
}

/* The codes whose NO_FIELD row is a real meaning (models, multi, entity ops),
 * not a kept raw op. */
static bool
modelled_no_field(
    const struct Form* f,
    int code)
{
    if( code == 1 || code == 5 || code == 6 || code == 7 || code == 77 || code == 92 )
        return true;
    if( (f->form == &loc_osrs_v4) && (code == 97 || code == 98) )
        return true;
    if( (f->form == &loc_osrs_v3 || f->form == &loc_osrs_v4) &&
        (code == 100 || code == 101 || code == 102) )
        return true;
    return false;
}

static void
test_l2_raw_ops(void)
{
    RSCACHE_TEST_GROUP("L2: every opcode a layout reads but does not model is kept and written back");
    int kept = 0;
    for( int u = 0; u < FORM_COUNT; u++ )
    {
        const struct Form* f = &k_forms[u];
        for( int r = 0; r < f->form->row_count; r++ )
        {
            const struct RSCache_OpRow* row = &f->form->rows[r];
            if( row->field != RSCACHE_OP_NO_FIELD || modelled_no_field(f, row->code) )
                continue;
            uint8_t payload[24];
            int size = 0;
            bool found = gen_payload(f, row->code, payload, &size);
            RSCACHE_CHECK(found);
            if( !found )
                continue;
            uint8_t stream[32];
            stream[0] = (uint8_t)row->code;
            memcpy(stream + 1, payload, (size_t)size);
            stream[1 + size] = 0;
            struct RSCache_Dat2ConfigLoc loc;
            check_byte_exact(f->form, stream, size + 2, &loc);
            RSCACHE_CHECK_EQ(loc.raw_op_count, 1);
            if( loc.raw_op_count == 1 )
            {
                RSCACHE_CHECK_EQ(loc.raw_ops[0].code, row->code);
                RSCACHE_CHECK_EQ(loc.raw_ops[0].size, size);
            }
            RSCache_Dat2ConfigLocFreeInplace(&loc);
            kept++;
        }
    }
    printf("   %d (form, opcode) pairs kept and written back byte for byte\n", kept);
    RSCACHE_CHECK(kept > 100);

    /* A raw op another layout reads with another meaning is refused there:
     * RS2 82 (no payload) is OldSchool's map function. */
    struct RSCache_Dat2ConfigLoc loc;
    static const uint8_t rs2_82[] = { 82, 0 };
    decode(&loc_rs2_v2, &loc, rs2_82, (int)sizeof(rs2_82));
    RSCACHE_CHECK_EQ(loc.raw_op_count, 1);
    uint8_t* out;
    RSCACHE_CHECK_EQ(encode(&loc_osrs_v1, &loc, &out), 0u);
    free(out);
    RSCACHE_CHECK(encode(&loc_rs2_v3, &loc, &out) > 0);
    free(out);
    RSCache_Dat2ConfigLocFreeInplace(&loc);
}

static void
test_l2_members_ops(void)
{
    RSCACHE_TEST_GROUP("L2: members-only ops (150..154) are written back through 150 + i");
    /* 150 "Pick"; 31 "Open" then 151 "Shut" (the 151 wins slot 1); 30 then
     * 150 on the same slot (only 150 survives, and 30 is still seen). */
    static const uint8_t a[] = { 150, 'P', 'i', 'c', 'k', 0, 0 };
    static const uint8_t b[] = { 32, 'X', 0, 151, 'S', 'h', 'u', 't', 0, 0 };
    for( int u = 1; u < FORM_COUNT; u++ )
    {
        if( !RSCache_OpFormRow(k_forms[u].form, 150) )
            continue;
        check_byte_exact(k_forms[u].form, a, (int)sizeof(a), NULL);
        check_byte_exact(k_forms[u].form, b, (int)sizeof(b), NULL);

        static const uint8_t c[] = { 30, 'A', 0, 150, 'B', 0, 0 };
        struct RSCache_Dat2ConfigLoc loc;
        decode(k_forms[u].form, &loc, c, (int)sizeof(c));
        RSCACHE_CHECK(loc._actions_seen > 0);
        RSCACHE_CHECK(str_same(loc.actions[0], "B"));
        uint8_t* out;
        uint32_t n = encode(k_forms[u].form, &loc, &out);
        struct RSCache_Dat2ConfigLoc back;
        decode(k_forms[u].form, &back, out, (int)n);
        RSCACHE_CHECK(loc_diff(&loc, &back) == NULL);
        RSCACHE_CHECK(back.is_interactive == loc.is_interactive);
        free(out);
        RSCache_Dat2ConfigLocFreeInplace(&back);
        RSCache_Dat2ConfigLocFreeInplace(&loc);
    }
    /* dat1 spells it with '\n'. */
    static const uint8_t jag[] = { 150, 'P', 'i', 'c', 'k', '\n', 0 };
    check_byte_exact(&loc_jag_v1, jag, (int)sizeof(jag), NULL);
}

/* decode -> encode -> decode over generated streams, every form; and every
 * decoded record encoded by every OTHER form: refused, or decoding back to
 * it (never truncated, never asserted on). */
static void
test_l2_lossless_sweep(int per_form)
{
    RSCACHE_TEST_GROUP("L2/L4/bound: lossless round trip for every form; cross-form writes are "
                       "exact or refused; never past the bound");
    struct Stream* s = malloc(sizeof(*s));
    assert(s);
    int over_before = g_over_bound;
    quiet(true);
    long records = 0;
    long own_lossy = 0;
    long cross_written = 0;
    long cross_refused = 0;
    long cross_lossy = 0;
    const char* first_lossy = NULL;
    for( int u = 0; u < FORM_COUNT; u++ )
    {
        for( int n = 0; n < per_form; n++ )
        {
            gen_stream(&k_forms[u], s, rnd_range(0, 24));
            struct RSCache_Dat2ConfigLoc loc;
            enum RSCache_OpEnd end = decode(k_forms[u].form, &loc, s->data, s->size);
            if( end != RSCACHE_OP_END_TERMINATOR || loc._consumed != s->size )
            {
                RSCache_Dat2ConfigLocFreeInplace(&loc);
                continue;
            }
            records++;
            for( int t = 0; t < FORM_COUNT; t++ )
            {
                uint8_t* out;
                uint32_t written = encode(k_forms[t].form, &loc, &out);
                const char* diff = written ? NULL : "refused";
                if( written )
                {
                    struct RSCache_Dat2ConfigLoc back;
                    enum RSCache_OpEnd back_end = decode(k_forms[t].form, &back, out, (int)written);
                    if( back_end != RSCACHE_OP_END_TERMINATOR || back._consumed != (int)written )
                        diff = "consumed";
                    else if( t == u || k_forms[t].nested == k_forms[u].nested )
                        diff = loc_diff(&loc, &back);
                    RSCache_Dat2ConfigLocFreeInplace(&back);
                }
                if( t == u && diff )
                {
                    own_lossy++;
                    if( !first_lossy )
                        first_lossy = diff;
                }
                if( t != u )
                {
                    if( !written )
                        cross_refused++;
                    else if( diff )
                        cross_lossy++;
                    else
                        cross_written++;
                }
                free(out);
            }
            RSCache_Dat2ConfigLocFreeInplace(&loc);
        }
    }
    quiet(false);
    free(s);
    printf("   %ld records; own form lossy: %ld%s%s; other forms: %ld exact, %ld refused, %ld "
           "decoding back differently\n",
           records,
           own_lossy,
           first_lossy ? " (first: " : "",
           first_lossy ? first_lossy : "",
           cross_written,
           cross_refused,
           cross_lossy);
    if( first_lossy )
        printf("   )\n");
    RSCACHE_CHECK(records > (long)per_form * FORM_COUNT / 2);
    RSCACHE_CHECK_EQ(own_lossy, 0);
    /* Within a family (OldSchool and dat1; RS2 nested), whatever another
     * layout writes reads back field for field. */
    RSCACHE_CHECK_EQ(cross_lossy, 0);
    RSCACHE_CHECK_EQ(g_over_bound - over_before, 0);
}

/* ---- L3 -------------------------------------------------------------------- */

static void
test_l3_no_leak(void)
{
    RSCACHE_TEST_GROUP("L3: a repeated allocating opcode frees what it replaces");
    /* Every opcode of every layout three times in one record (params,
     * strings, actions, lists, model tables, multi, sounds, entity ops, raw
     * ops...): the record holds the last, and freeing it frees everything. */
    int records = 0;
    int leaks = 0;
    quiet(true);
    for( int u = 0; u < FORM_COUNT; u++ )
    {
        for( int r = 0; r < k_forms[u].form->row_count; r++ )
        {
            int code = k_forms[u].form->rows[r].code;
            uint8_t stream[96];
            int size = 0;
            for( int k = 0; k < 3; k++ )
            {
                uint8_t payload[24];
                int n = 0;
                if( !gen_payload(&k_forms[u], code, payload, &n) )
                    break;
                stream[size++] = (uint8_t)code;
                memcpy(stream + size, payload, (size_t)n);
                size += n;
            }
            stream[size++] = 0;
            long live = g_live;
            struct RSCache_Dat2ConfigLoc loc;
            decode(k_forms[u].form, &loc, stream, size);
            RSCache_Dat2ConfigLocFreeInplace(&loc);
            records++;
            if( g_live != live )
            {
                leaks++;
                if( leaks < 5 )
                    printf("   %s opcode %d x3: %ld allocations live after free\n",
                           k_forms[u].form->name,
                           code,
                           g_live - live);
            }
        }
    }
    quiet(false);
    printf("   %d records, each repeating one opcode\n", records);
    RSCACHE_CHECK_EQ(leaks, 0);

    /* A 249 cut short rejects the record: no params stated, nothing held. */
    static const uint8_t cut[] = { 249, 2, 0, 0, 0, 1, 0, 0, 0, 2, 1 };
    for( int u = 0; u < FORM_COUNT; u++ )
    {
        long live = g_live;
        struct RSCache_Dat2ConfigLoc loc;
        quiet(true);
        enum RSCache_OpEnd end = decode(k_forms[u].form, &loc, cut, (int)sizeof(cut));
        quiet(false);
        /* D2/D1: the map running out now latches a short read, which the
         * driver reports as the truncation it is (it was REJECTED). */
        RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_SHORT_READ);
        RSCACHE_CHECK(!RSCache_PresenceHas(&loc.present, RSCACHE_LOC_FIELD_PARAMS));
        RSCACHE_CHECK(loc.params.keys == NULL);
        RSCache_Dat2ConfigLocFreeInplace(&loc);
        RSCACHE_CHECK_EQ(g_live, live);
    }
}

/* ---- L4 -------------------------------------------------------------------- */

static void
add_models(
    struct RSCache_Dat2ConfigLoc* loc,
    int id)
{
    struct RSCache_Dat2ConfigLocModelTable* t = &loc->model_table;
    t->opcode = 1;
    t->count = 1;
    t->shapes = RSCACHE_MALLOC(sizeof(int));
    t->lengths = RSCACHE_MALLOC(sizeof(int));
    t->models = RSCACHE_MALLOC(sizeof(int*));
    assert(t->shapes);
    assert(t->lengths);
    assert(t->models);
    t->models[0] = RSCACHE_MALLOC(sizeof(int));
    assert(t->models[0]);
    t->shapes[0] = 10;
    t->lengths[0] = 1;
    t->models[0][0] = id;
    RSCache_PresenceSet(&loc->present, RSCACHE_LOC_FIELD_MODELS);
}

static void
add_multi(
    struct RSCache_Dat2ConfigLoc* loc,
    int id)
{
    loc->transform_varbit = 5;
    loc->transform_varp = -1;
    loc->transform_count = 3;
    loc->transforms = RSCACHE_MALLOC(3 * sizeof(int));
    assert(loc->transforms);
    loc->transforms[0] = id;
    loc->transforms[1] = 7;
    loc->transforms[2] = -1;
    RSCache_PresenceSet(&loc->present, RSCACHE_LOC_FIELD_MULTI);
}

enum Refusal
{
    R_OFFSET_WIDE,
    R_SIZE_WIDE,
    R_MODEL_WIDE,
    R_MULTI_WIDE,
    R_ANIM_WIDE,
    R_NAME_NEWLINE,
    R_SOUND_FADE,
    R_CONTRAST_STEP,
    R_COUNT,
};

static void
build_refusal(
    struct RSCache_Dat2ConfigLoc* loc,
    int which)
{
    memset(loc, 0, sizeof(*loc));
    RSCache_Dat2ConfigLocInit(loc);
    switch( which )
    {
    case R_OFFSET_WIDE:
        loc->offset_x = 40000;
        RSCache_PresenceSet(&loc->present, RSCACHE_LOC_FIELD_OFFSET_X);
        break;
    case R_SIZE_WIDE:
        loc->size_x = 300;
        RSCache_PresenceSet(&loc->present, RSCACHE_LOC_FIELD_SIZE_X);
        break;
    case R_MODEL_WIDE:
        add_models(loc, 70000);
        break;
    case R_MULTI_WIDE:
        add_multi(loc, 0x10000);
        break;
    case R_ANIM_WIDE:
        loc->seq_id = 70000;
        RSCache_PresenceSet(&loc->present, RSCACHE_LOC_FIELD_ANIM);
        break;
    case R_NAME_NEWLINE:
        loc->name = lib_strdup("two\nlines");
        RSCache_PresenceSet(&loc->present, RSCACHE_LOC_FIELD_NAME);
        break;
    case R_SOUND_FADE:
        loc->sound_fade_in_curve = 1;
        loc->sound_fade_in_duration = 10;
        loc->sound_fade_out_curve = 2;
        loc->sound_fade_out_duration = 20;
        RSCache_PresenceSet(&loc->present, RSCACHE_LOC_FIELD_SOUND_FADE);
        break;
    case R_CONTRAST_STEP:
        loc->contrast = 10;
        RSCache_PresenceSet(&loc->present, RSCACHE_LOC_FIELD_CONTRAST);
        break;
    }
}

static void
test_l4_refusals(void)
{
    RSCACHE_TEST_GROUP("L4: what a layout cannot carry is refused (0), never asserted or cut");
    /* Per refusal, per form: 1 = writes it back, 0 = refuses. */
    static const int expect[R_COUNT][9] = {
        /*                 jag osrs1 kron osrs2 osrs3 osrs4 rs1 rs2 rs3 */
        [R_OFFSET_WIDE] = { 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        [R_SIZE_WIDE] = { 0, 0, 0, 0, 0, 0, 0, 0, 0 },
        [R_MODEL_WIDE] = { 0, 0, 0, 0, 1, 1, 0, 0, 1 },
        [R_MULTI_WIDE] = { 0, 0, 0, 0, 0, 1, 0, 0, 1 },
        [R_ANIM_WIDE] = { 0, 0, 0, 0, 0, 0, 0, 0, 1 },
        [R_NAME_NEWLINE] = { 0, 1, 1, 1, 1, 1, 1, 1, 1 },
        [R_SOUND_FADE] = { 0, 0, 0, 1, 1, 1, 0, 0, 0 },
        [R_CONTRAST_STEP] = { 1, 0, 0, 0, 0, 0, 0, 0, 0 },
    };
    for( int which = 0; which < R_COUNT; which++ )
    {
        for( int u = 0; u < FORM_COUNT; u++ )
        {
            if( !k_forms[u].profile )
                continue;
            struct RSCache_Dat2ConfigLoc loc;
            build_refusal(&loc, which);
            /* Through the public entry point, with exactly the bound. */
            struct RSCache profile = profile_of(k_forms[u].profile);
            uint32_t bound = RSCache_Dat2ConfigLocEncodeBound(&loc);
            uint8_t* out = malloc(bound);
            assert(out);
            uint32_t n = RSCache_Dat2ConfigLocEncode(&profile, &loc, out, bound);
            if( (n > 0) != (expect[which][u] != 0) )
                printf("   refusal %d by %s: wrote %u\n", which, k_forms[u].form->name, (unsigned)n);
            RSCACHE_CHECK_EQ(n > 0, expect[which][u] != 0);
            if( n > 0 )
            {
                struct RSCache_Dat2ConfigLoc back;
                decode(k_forms[u].form, &back, out, (int)n);
                /* A hand-built record has no `is_interactive` yet: the decode
                 * derives it. */
                back.is_interactive = loc.is_interactive;
                back.support_items = loc.support_items;
                back.declared_blocks_walk = loc.declared_blocks_walk;
                back.declared_blocks_projectiles = loc.declared_blocks_projectiles;
                /* ...and the opcode a table is spelled with is the layout's
                 * (a wide id goes out as 6 in OldSchool 237+). */
                back.model_table.opcode = loc.model_table.opcode;
                const char* diff = loc_diff(&loc, &back);
                if( diff )
                    printf("   refusal %d by %s: reads back different %s\n",
                           which,
                           k_forms[u].form->name,
                           diff);
                RSCACHE_CHECK(diff == NULL);
                RSCache_Dat2ConfigLocFreeInplace(&back);
            }
            free(out);
            RSCache_Dat2ConfigLocFreeInplace(&loc);
        }
    }
}

/* ---- L5 -------------------------------------------------------------------- */

static void
test_l5_profiles(void)
{
    RSCACHE_TEST_GROUP("L5: the public decode takes a profile; a word naming no layout aborts");
    static const uint8_t bytes[] = { 2, 'D', 'o', 'o', 'r', 0, 14, 2, 0 };
    for( int u = 1; u < FORM_COUNT; u++ )
    {
        if( !k_forms[u].profile )
            continue;
        struct RSCache profile = profile_of(k_forms[u].profile);
        RSCACHE_CHECK(profile.rev->loc.loc == k_forms[u].form);
        struct RSCache_Dat2ConfigLoc a;
        struct RSCache_Dat2ConfigLoc b;
        memset(&a, 0, sizeof(a));
        RSCache_Dat2ConfigLocDecodeInplace(&profile, &a, (char*)bytes, (int)sizeof(bytes));
        decode(k_forms[u].form, &b, bytes, (int)sizeof(bytes));
        RSCACHE_CHECK(loc_diff(&a, &b) == NULL);
        RSCACHE_CHECK(str_same(a.name, "Door") && a.size_x == 2);
        RSCache_Dat2ConfigLocFreeInplace(&a);
        RSCache_Dat2ConfigLocFreeInplace(&b);
    }

    /* The per-opcode entry point opcode_codec keeps takes a profile with a
     * revision table; one without is the caller's bug. */
    fflush(stdout);
    pid_t pid = fork();
    assert(pid >= 0);
    if( pid == 0 )
    {
        FILE* null = fopen("/dev/null", "w");
        if( null )
            dup2(fileno(null), 2);
        struct RSCache_Dat2ConfigLoc loc;
        RSCache_Dat2ConfigLocInit(&loc);
        uint8_t payload[] = { 1 };
        struct RSCache_Buffer buffer;
        RSCache_BufferInit(&buffer, payload, sizeof(payload));
        struct RSCache bare = RSCache_ProfileZero();
        (void)RSCache_Dat2ConfigLocDecodeOp(&loc, 14, &buffer, &bare);
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    RSCACHE_CHECK(WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

/* ---- L6 -------------------------------------------------------------------- */

static void
test_l6_unknown(void)
{
    RSCACHE_TEST_GROUP("L6: an unknown code (6/7 without int ids included) stops the record");
    for( int u = 0; u < FORM_COUNT; u++ )
    {
        static const int codes[] = { 4, 6, 7, 120, 255 };
        for( size_t c = 0; c < sizeof(codes) / sizeof(codes[0]); c++ )
        {
            if( RSCache_OpFormRow(k_forms[u].form, codes[c]) )
                continue;
            uint8_t bytes[] = { 14, 3, (uint8_t)codes[c], 1, 1, 1, 1, 1, 0 };
            struct RSCache_Dat2ConfigLoc loc;
            quiet(true);
            enum RSCache_OpEnd end = decode(k_forms[u].form, &loc, bytes, (int)sizeof(bytes));
            quiet(false);
            RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_UNKNOWN);
            RSCACHE_CHECK_EQ(loc._consumed, 3);
            RSCACHE_CHECK_EQ(loc.size_x, 3);
            RSCache_Dat2ConfigLocFreeInplace(&loc);
        }
    }
    /* 6/7 are unknown exactly where a layout has no int model ids. */
    RSCACHE_CHECK(RSCache_OpFormRow(&loc_osrs_v1, 6) == NULL);
    RSCACHE_CHECK(RSCache_OpFormRow(&loc_rs2_v2, 7) == NULL);
    RSCACHE_CHECK(RSCache_OpFormRow(&loc_osrs_v3, 6) != NULL);
}

/* ---- L7 -------------------------------------------------------------------- */

static void
test_l7_contour(void)
{
    RSCACHE_TEST_GROUP("L7: a contour opcode sets all three contour values");
    /* RS2: 81 (height 2) then 93 (type 3, param 300), then 21 then 94. */
    static const uint8_t a[] = { 81, 2, 93, 0x01, 0x2C, 0 };
    static const uint8_t b[] = { 81, 2, 21, 94, 0 };
    struct RSCache_Dat2ConfigLoc loc;
    decode(&loc_rs2_v2, &loc, a, (int)sizeof(a));
    RSCACHE_CHECK_EQ(loc.contoured_ground, -1);
    RSCACHE_CHECK_EQ(loc.contour_ground_type, 3);
    RSCACHE_CHECK_EQ(loc.contour_ground_param, 300);
    RSCACHE_CHECK(!RSCache_PresenceHas(&loc.present, RSCACHE_LOC_FIELD_CONTOUR_GROUND_HEIGHT));
    uint8_t* out;
    uint32_t n = encode(&loc_rs2_v2, &loc, &out);
    struct RSCache_Dat2ConfigLoc back;
    decode(&loc_rs2_v2, &back, out, (int)n);
    RSCACHE_CHECK(loc_diff(&loc, &back) == NULL);
    free(out);
    RSCache_Dat2ConfigLocFreeInplace(&back);
    RSCache_Dat2ConfigLocFreeInplace(&loc);

    decode(&loc_rs2_v2, &loc, b, (int)sizeof(b));
    RSCACHE_CHECK_EQ(loc.contoured_ground, -1);
    RSCACHE_CHECK_EQ(loc.contour_ground_type, 4);
    RSCACHE_CHECK_EQ(loc.contour_ground_param, -1);
    RSCache_Dat2ConfigLocFreeInplace(&loc);
}

/* ---- L8 -------------------------------------------------------------------- */

static void
test_l8_nested_cut(void)
{
    RSCACHE_TEST_GROUP("L8: a nested table cut short keeps the entries it completed");
    /* count 2: (10: 100), (4: 2 models, only one byte left). */
    static const uint8_t cut[] = { 1, 2, 10, 1, 0, 100, 4, 2, 1 };
    struct RSCache_Dat2ConfigLoc loc;
    enum RSCache_OpEnd end = decode(&loc_rs2_v2, &loc, cut, (int)sizeof(cut));
    /* D1: running off the end is a truncation, ended SHORT_READ (and rewound,
     * so `_consumed` is 0); it was REJECTED with the cursor at the end, which
     * read as a whole record. */
    RSCACHE_CHECK_EQ(end, RSCACHE_OP_END_SHORT_READ);
    RSCACHE_CHECK_EQ(loc.model_table.count, 1);
    RSCACHE_CHECK(loc.model_table.models && loc.model_table.models[0][0] == 100);
    RSCache_Dat2ConfigLocFreeInplace(&loc);
}

/* ---- stock 184 ------------------------------------------------------------ */

/*
 * The real Jagex 184 cache (OpenRS2 #109, cache.osrs184) writes 78 without an
 * ambient-sound retain byte. Loc 68, complete: 19 "Take-from" (19 is
 * interactive, here 1), 30 "Take-from", 78 sound 0x0be5 distance 3,
 * 5 (flat models, one model 0x05e1), 2 "Beehive", 0. Read with the retain
 * byte, opcode 5 is swallowed and the record runs off its end. The osrs184
 * table must read it exactly (it named loc_osrs_v1 until the corpus census).
 */
static void
test_stock184_no_retain_byte(void)
{
    RSCACHE_TEST_GROUP("stock 184: 78/79 carry no retain byte (real cache, loc 68)");
    static const uint8_t loc68[] = {
        0x13, 0x01, 0x1e, 'T', 'a', 'k', 'e', '-', 'f', 'r', 'o', 'm', 0x00, 0x4e, 0x0b, 0xe5,
        0x03, 0x05, 0x01, 0x05, 0xe1, 0x02, 'B', 'e', 'e', 'h', 'i', 'v', 'e', 0x00, 0x00,
    };
    struct RSCache profile = profile_of("osrs184");
    RSCACHE_CHECK(profile.rev->loc.loc == &loc_osrs_kronos_v1);

    struct RSCache_Dat2ConfigLoc loc;
    memset(&loc, 0, sizeof(loc));
    RSCache_Dat2ConfigLocDecodeInplace(&profile, &loc, (char*)loc68, (int)sizeof(loc68));
    RSCACHE_CHECK_EQ(loc._consumed, (int)sizeof(loc68));
    RSCACHE_CHECK(str_same(loc.name, "Beehive"));
    RSCACHE_CHECK_EQ(loc.model_table.count, 1);
    RSCACHE_CHECK(loc.model_table.models && loc.model_table.models[0][0] == 0x05e1);
    RSCache_Dat2ConfigLocFreeInplace(&loc);

    /* With the retain byte the same bytes do not land on their terminator. */
    struct RSCache_Dat2ConfigLoc wrong;
    struct RSCache_Buffer buffer;
    memset(&wrong, 0, sizeof(wrong));
    RSCache_BufferInit(&buffer, (uint8_t*)loc68, (uint32_t)sizeof(loc68));
    enum RSCache_OpEnd end = RSCache_OpStreamDecode(&loc_osrs_v1, &wrong, &buffer);
    RSCACHE_CHECK(end != RSCACHE_OP_END_TERMINATOR || buffer.position != sizeof(loc68));
    RSCache_Dat2ConfigLocFreeInplace(&wrong);
}

int
main(int argc, char** argv)
{
    int per_form = argc > 1 ? atoi(argv[1]) : 3000;
    struct RSCache_Allocator counting = {
        count_malloc, count_calloc, count_realloc, count_free, NULL,
    };
    RSCache_SetAllocator(&counting);

    test_l1_third_table();
    test_l2_nested();
    test_l2_raw_ops();
    test_l2_members_ops();
    test_l2_lossless_sweep(per_form);
    test_l3_no_leak();
    test_l4_refusals();
    test_l5_profiles();
    test_l6_unknown();
    test_l7_contour();
    test_l8_nested_cut();
    test_stock184_no_retain_byte();

    RSCACHE_TEST_GROUP("L3: nothing the library allocated is still live");
    RSCACHE_CHECK_EQ(g_live, 0);

    if( rscache_test_failures )
    {
        printf("loc-fixes: %d/%d checks FAILED\n", rscache_test_failures, rscache_test_checks);
        return 1;
    }
    printf("loc-fixes: %d checks passed\n", rscache_test_checks);
    return 0;
}
