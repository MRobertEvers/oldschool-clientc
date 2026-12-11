/*
 * Direct tests for the npc fixes made after the canonical-forms migration.
 *
 * test_npc_forms.c holds the forms to a verbatim copy of the pre-forms code
 * and carves one narrow exemption per fix ("EXEMPTION (<id>)"). This file
 * tests each fix on its own, against what the code must do rather than what
 * the old code did. The ids are the ones those exemptions use:
 *
 *   N1  the overflowing, caller-less RSCache_Dat1ConfigNpcList API is gone
 *       (nothing to run: a use no longer compiles).
 *   N2  a model/chathead id past a u16 (or negative) in a layout without
 *       opcodes 61/62 is refused (encode returns 0), and a varuint layout
 *       (build 669) refuses a negative one.
 *   N3  every form encodes its own layout, npc_rs2_v2 (build 669 / 727)
 *       included, and decode -> encode -> decode is lossless for every form:
 *       fixed-seed records composed of single-opcode fragments that each
 *       decode whole, kept raw ops and the b669 morph words included. No RS2
 *       cache exists here, so the RS2 encoders are proven by round trip only.
 *   N4  a repeated opcode frees what it replaces, in every form (counting
 *       allocator), and the last one wins; dat1 1/40/60 likewise.
 *   N5  head icons a layout cannot carry are refused: more than 8 slots in the
 *       bitfield, anything but one archive-less sprite in the u16 shape. The
 *       bitfield keeps a sprite-only slot and the list's length.
 *   N6  dat1 DecodeOne returns NULL on malformed data (unknown code, a
 *       payload or record that runs out) instead of asserting.
 *   N7  before rev 235 (and in RS2 build 530..643) opcodes 145/146 are kept
 *       as bytes and written back; a record that states the typed overlap
 *       fields is refused there.
 *   N8  a dat1 revision names no dat2 npc layout (its npcs are npc.dat).
 *   U   an unknown dat2 opcode stops the record short of its input.
 *   B   EncodeBound covers every write (each encode here gets exactly the
 *       bound; an overrun asserts in the buffer writer).
 *
 * Sanitizers (own BUILD dir; a command-line CFLAGS replaces the makefile's):
 *
 *   make -C 3rd/rscache BUILD=build_npcfix_asan \
 *     CFLAGS="-std=c11 -g -O1 -fno-omit-frame-pointer -fsanitize=address,undefined \
 *             -Iinclude -Isrc -I. -I../bzip -I../miniz -I../xteas -I../ini -Wall -Wextra \
 *             -Wno-unused-parameter -Wno-pointer-sign" build_npcfix_asan/test_npc_fixes
 *   ./build_npcfix_asan/test_npc_fixes   # no "runtime error", no leak
 */
#define _POSIX_C_SOURCE 200809L

#include "rscache_test.h"

#include "datatypes/dat1_config_npc.h"
#include "datatypes/dat2_config_npc.h"
#include "datatypes/dat2_entity_ops.h"
#include "forms/npc/npc_forms.h"
#include "forms/parts/opstream.h"
#include "rsbuffer.h"
#include "rscache.h"
#include "rscache_alloc.h"
#include "rscache_presence.h"
#include "rscache_profile.h"
#include "rscache_rev.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- a counting allocator (N4) -------------------------------------------- */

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

static uint64_t g_rng = 0x9C5F1C5u;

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

static const struct RSCache_OpForm* const k_forms[] = {
    &npc_osrs_v1, &npc_osrs_v2, &npc_osrs_v3, &npc_osrs_v4, &npc_osrs_v5, &npc_osrs_v6,
    &npc_osrs_v7, &npc_osrs_v8, &npc_osrs_v9, &npc_rs2_v1,  &npc_rs2_v2,
};
#define FORM_COUNT ((int)(sizeof(k_forms) / sizeof(k_forms[0])))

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
    const struct RSCache_Dat2ConfigNpcRawOps* a,
    const struct RSCache_Dat2ConfigNpcRawOps* b)
{
    if( a->count != b->count )
        return false;
    for( int i = 0; i < a->count; i++ )
    {
        const struct RSCache_Dat2ConfigNpcRawOp* x = &a->ops[i];
        const struct RSCache_Dat2ConfigNpcRawOp* y = NULL;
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

/* Every field decode can set, presence, morph words and kept raw ops
 * included. NULL when equal, else the first field that differs. */
static const char*
npc_diff(
    const struct RSCache_Dat2ConfigNpc* a,
    const struct RSCache_Dat2ConfigNpc* b)
{
#define D(f)                                                                                       \
    if( a->f != b->f )                                                                             \
        return #f;
    if( memcmp(&a->present, &b->present, sizeof(a->present)) != 0 )
        return "present";
    D(_consumed) D(models_count) D(size) D(standing_animation) D(walking_animation)
    D(idle_rotate_left_animation) D(idle_rotate_right_animation) D(rotate180_animation)
    D(rotate_left_animation) D(rotate_right_animation) D(recolor_count) D(retexture_count)
    D(recolor_all) D(chathead_models_count) D(is_minimap_visible) D(combat_level)
    D(width_scale) D(height_scale) D(has_render_priority) D(render_priority) D(ambient)
    D(contrast) D(head_icon_count) D(rotation_speed) D(varbit_id) D(varp_index)
    D(configs_count) D(is_interactable) D(rotation_flag) D(is_pet) D(run_animation)
    D(run_rotate180_animation) D(run_rotate_left_animation) D(run_rotate_right_animation)
    D(crawl_animation) D(crawl_rotate180_animation) D(crawl_rotate_left_animation)
    D(crawl_rotate_right_animation) D(low_priority_follower_ops) D(height) D(category)
    D(bas_type_id) D(footprint_size) D(unknown1) D(can_hide_for_overlap) D(overlap_tint_hsl)
    D(idle_anim_restart) D(zbuf) D(sound_idle) D(sound_crawl) D(sound_walk) D(sound_run)
    D(sound_radius) D(ambient_sound_volume) D(morph_b669_lead) D(morph_b669_extra)
    D(morph_b669_has_extra) D(morph_b669_trail)
#undef D
    if( !ints_equal(a->stats, b->stats, 6) )
        return "stats";
    if( !ints_equal(a->models, b->models, a->models_count) )
        return "models";
    if( !ints_equal(a->chathead_models, b->chathead_models, a->chathead_models_count) )
        return "chathead_models";
    if( !str_equal(a->name, b->name) )
        return "name";
    if( !str_equal(a->desc, b->desc) )
        return "desc";
    if( !ints_equal(a->recolor_to_find, b->recolor_to_find, a->recolor_count) ||
        !ints_equal(a->recolor_to_replace, b->recolor_to_replace, a->recolor_count) )
        return "recolors";
    if( !ints_equal(a->retexture_to_find, b->retexture_to_find, a->retexture_count) ||
        !ints_equal(a->retexture_to_replace, b->retexture_to_replace, a->retexture_count) )
        return "retextures";
    if( !ints_equal(a->head_icon_archive_ids, b->head_icon_archive_ids, a->head_icon_count) )
        return "head_icon_archive_ids";
    for( int i = 0; i < a->head_icon_count; i++ )
    {
        if( a->head_icon_sprite_index[i] != b->head_icon_sprite_index[i] )
            return "head_icon_sprite_index";
    }
    if( !ints_equal(a->configs, b->configs, a->configs_count) )
        return "configs";
    for( int i = 0; i < 5; i++ )
    {
        if( !str_equal(a->actions[i], b->actions[i]) )
            return "actions";
        if( !str_equal(a->hidden_actions[i], b->hidden_actions[i]) )
            return "hidden_actions";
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
 * still reports the terminator it then finds: rsbuffer.h, Short reads). */
static enum RSCache_OpEnd
decode(
    const struct RSCache_OpForm* form,
    struct RSCache_Dat2ConfigNpc* out,
    const uint8_t* bytes,
    int size)
{
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)bytes, (uint32_t)size);
    enum RSCache_OpEnd end = RSCache_OpStreamDecode(form, out, &buffer);
    g_short_read = RSCache_BufferShortRead(&buffer);
    return end;
}

/* Does the stream decode whole: to its terminator, every byte, no short read? */
static bool
decodes_whole(
    const struct RSCache_OpForm* form,
    struct RSCache_Dat2ConfigNpc* out,
    const uint8_t* bytes,
    int size)
{
    enum RSCache_OpEnd end = decode(form, out, bytes, size);
    return end == RSCACHE_OP_END_TERMINATOR && out->_consumed == size && !g_short_read;
}

/* Encode into a buffer of exactly EncodeBound bytes (B: an overrun asserts in
 * the buffer writer). Returns bytes written; *out is malloc'd. */
static uint32_t
encode(
    const struct RSCache_OpForm* form,
    const struct RSCache_Dat2ConfigNpc* r,
    uint8_t** out)
{
    uint32_t bound = RSCache_Dat2ConfigNpcEncodeBound(r);
    struct RSCache_Buffer buffer;
    *out = malloc(bound);
    assert(*out);
    RSCache_BufferInit(&buffer, *out, bound);
    uint32_t written = RSCache_OpStreamEncode(form, r, &buffer);
    assert(written <= bound);
    return written;
}

/* ---- fragments: one opcode and a payload that decodes whole ---------------- */

#define FRAG_MAX_BYTES 40
#define FRAGS_PER_CODE 12

struct Frag
{
    uint8_t bytes[FRAG_MAX_BYTES];
    int size; /* code + payload; no terminator */
};

struct CodeFrags
{
    int code;
    struct Frag frags[FRAGS_PER_CODE];
    int count;
};

struct FormFrags
{
    struct CodeFrags codes[256];
    int code_count;
};

static struct FormFrags g_frags[FORM_COUNT];

static uint8_t
rnd_payload_byte(void)
{
    uint32_t pick = rnd() % 10;
    if( pick < 4 )
        return (uint8_t)rnd_range(0, 3);
    if( pick < 6 )
        return 0;
    if( pick < 7 )
        return 0xFF;
    return (uint8_t)rnd();
}

/* For every row of every form with a reader, collect payloads that decode
 * whole as `code payload 0`. */
static void
collect_frags(void)
{
    for( int f = 0; f < FORM_COUNT; f++ )
    {
        const struct RSCache_OpForm* form = k_forms[f];
        struct FormFrags* ff = &g_frags[f];
        memset(ff, 0, sizeof(*ff));
        for( int i = 0; i < form->row_count; i++ )
        {
            const struct RSCache_OpRow* row = &form->rows[i];
            if( !row->get )
                continue;
            bool seen = false;
            for( int c = 0; c < ff->code_count; c++ )
                seen = seen || ff->codes[c].code == row->code;
            if( seen )
                continue;
            struct CodeFrags* cf = &ff->codes[ff->code_count++];
            cf->code = row->code;
            for( int attempt = 0; attempt < 60000 && cf->count < FRAGS_PER_CODE; attempt++ )
            {
                uint8_t bytes[FRAG_MAX_BYTES + 1];
                int payload = attempt % 3 == 0 ? rnd_range(0, 6) : rnd_range(0, FRAG_MAX_BYTES - 1);
                bytes[0] = (uint8_t)row->code;
                for( int b = 1; b <= payload; b++ )
                    bytes[b] = rnd_payload_byte();
                bytes[payload + 1] = 0;
                /* Exactly one opcode: its reader takes the whole payload. */
                struct RSCache_Dat2ConfigNpc d;
                struct RSCache_OpState state;
                struct RSCache_Buffer buffer;
                memset(&d, 0, sizeof(d));
                RSCache_Dat2ConfigNpcInit(&d);
                RSCache_OpStateInit(&state, form);
                /* The terminator stays readable, as in a record: the params
                 * reader wants a byte past an int or long it reads. */
                RSCache_BufferInit(&buffer, bytes + 1, (uint32_t)payload + 1u);
                bool one = RSCache_OpStreamDecodeOp(form, &d, row->code, &buffer, &state) &&
                           (int)buffer.position == payload && !RSCache_BufferShortRead(&buffer);
                RSCache_Dat2ConfigNpcFreeInplace(&d);
                if( !one )
                    continue;
                /* ... and the record it starts decodes whole. */
                bool whole = decodes_whole(form, &d, bytes, payload + 2);
                RSCache_Dat2ConfigNpcFreeInplace(&d);
                if( !whole )
                    continue;
                struct Frag* fr = &cf->frags[cf->count++];
                memcpy(fr->bytes, bytes, (size_t)payload + 1);
                fr->size = payload + 1;
            }
        }
    }
}

static void
test_frag_coverage(void)
{
    RSCACHE_TEST_GROUP("N3: every opcode of every form has payloads that decode whole");
    for( int f = 0; f < FORM_COUNT; f++ )
    {
        const struct FormFrags* ff = &g_frags[f];
        int covered = 0;
        for( int c = 0; c < ff->code_count; c++ )
        {
            if( ff->codes[c].count > 0 )
                covered++;
            else
                printf("   %s code %d: no payload decoded whole\n", k_forms[f]->name, ff->codes[c].code);
        }
        printf("   %-12s %d of %d codes\n", k_forms[f]->name, covered, ff->code_count);
        RSCACHE_CHECK_EQ(covered, ff->code_count);
    }
}

/* ---- N3: lossless round trips over composed records ----------------------- */

static int
compose(
    int form_index,
    uint8_t* out,
    int capacity,
    int ops)
{
    const struct FormFrags* ff = &g_frags[form_index];
    int n = 0;
    for( int i = 0; i < ops; i++ )
    {
        const struct CodeFrags* cf = &ff->codes[rnd() % (uint32_t)ff->code_count];
        if( cf->count == 0 )
            continue;
        const struct Frag* fr = &cf->frags[rnd() % (uint32_t)cf->count];
        if( n + fr->size + 1 > capacity )
            break;
        memcpy(out + n, fr->bytes, (size_t)fr->size);
        n += fr->size;
    }
    out[n++] = 0;
    return n;
}

static void
test_lossless(void)
{
    RSCACHE_TEST_GROUP("N3: decode -> encode -> decode is lossless for every form");
    for( int f = 0; f < FORM_COUNT; f++ )
    {
        const struct RSCache_OpForm* form = k_forms[f];
        int whole = 0, mismatches = 0, raw_records = 0;
        for( int n = 0; n < 3000; n++ )
        {
            uint8_t bytes[2048];
            int len = compose(f, bytes, (int)sizeof(bytes), rnd_range(1, 40));
            struct RSCache_Dat2ConfigNpc d1;
            struct RSCache_Dat2ConfigNpc d2;
            struct RSCache_Dat2ConfigNpc d3;
            /* Fragments decode whole alone; together a few interact (a
             * string that swallows the next code cannot: its NUL is its own). */
            if( !decodes_whole(form, &d1, bytes, len) )
            {
                RSCache_Dat2ConfigNpcFreeInplace(&d1);
                continue;
            }
            whole++;
            raw_records += d1.raw_ops.count > 0;
            uint8_t* b1;
            uint8_t* b2;
            uint32_t n1 = encode(form, &d1, &b1);
            bool e2 = n1 > 0 && decodes_whole(form, &d2, b1, (int)n1);
            if( n1 == 0 )
                memset(&d2, 0, sizeof(d2));
            /* `_consumed` is the stream's length: the re-encode is canonical. */
            int consumed = d1._consumed;
            d1._consumed = d2._consumed;
            const char* diff = n1 > 0 ? npc_diff(&d1, &d2) : "refused";
            d1._consumed = consumed;
            uint32_t n2 = e2 ? encode(form, &d2, &b2) : 0;
            bool same_bytes = e2 && n2 == n1 && memcmp(b1, b2, n1) == 0;
            if( (!e2 || diff || !same_bytes) && mismatches++ < 3 )
            {
                printf("   %s: %d-byte record re-encodes to %u (%u again), diff %s:", form->name, len,
                       n1, n2, diff ? diff : "-");
                for( int i = 0; i < len && i < 64; i++ )
                    printf(" %02x", bytes[i]);
                printf("\n");
            }
            if( e2 )
            {
                (void)decode(form, &d3, b2, (int)n2);
                RSCache_Dat2ConfigNpcFreeInplace(&d3);
                free(b2);
            }
            free(b1);
            RSCache_Dat2ConfigNpcFreeInplace(&d1);
            RSCache_Dat2ConfigNpcFreeInplace(&d2);
        }
        printf("   %-12s %d whole records (%d with kept raw ops)\n", form->name, whole, raw_records);
        RSCACHE_CHECK(whole > 1000);
        RSCACHE_CHECK_EQ(mismatches, 0);
    }
}

/* Random short streams (not composed): those that decode whole re-encode to a
 * record that decodes the same. */
static void
test_lossless_streams(void)
{
    RSCACHE_TEST_GROUP("N3: random streams that decode whole re-encode losslessly");
    for( int f = 0; f < FORM_COUNT; f++ )
    {
        const struct RSCache_OpForm* form = k_forms[f];
        int whole = 0, mismatches = 0;
        for( int n = 0; n < 30000; n++ )
        {
            uint8_t bytes[40];
            int len = rnd_range(1, (int)sizeof(bytes));
            for( int i = 0; i < len; i++ )
            {
                uint32_t pick = rnd() % 8;
                if( pick < 3 )
                    bytes[i] = (uint8_t)form->rows[rnd() % (uint32_t)form->row_count].code;
                else
                    bytes[i] = rnd_payload_byte();
            }
            bytes[len - 1] = 0;
            struct RSCache_Dat2ConfigNpc d1;
            struct RSCache_Dat2ConfigNpc d2;
            if( !decodes_whole(form, &d1, bytes, len) )
            {
                RSCache_Dat2ConfigNpcFreeInplace(&d1);
                continue;
            }
            whole++;
            uint8_t* b2;
            uint32_t n2 = encode(form, &d1, &b2);
            bool ok = n2 > 0 && decodes_whole(form, &d2, b2, (int)n2);
            if( n2 == 0 )
                memset(&d2, 0, sizeof(d2));
            d1._consumed = d2._consumed;
            const char* diff = ok ? npc_diff(&d1, &d2) : "refused or not whole";
            if( diff && mismatches++ < 3 )
            {
                printf("   %s: a whole stream of %d bytes re-encodes to %u, diff %s:", form->name, len,
                       n2, diff);
                for( int i = 0; i < len; i++ )
                    printf(" %02x", bytes[i]);
                printf("\n");
            }
            free(b2);
            RSCache_Dat2ConfigNpcFreeInplace(&d1);
            RSCache_Dat2ConfigNpcFreeInplace(&d2);
        }
        printf("   %-12s %d whole streams\n", form->name, whole);
        RSCACHE_CHECK(whole > 0);
        RSCACHE_CHECK_EQ(mismatches, 0);
    }
}

/* Through the profile entry points: a 727 record in the build-669 layout
 * comes back byte for byte (it used to be written in the pre-210 OldSchool
 * layout, which nothing reads at 727). */
static void
test_rs727_profile(void)
{
    RSCACHE_TEST_GROUP("N3: an rs727 profile encodes the build-669 layout");
    static const uint8_t rs727[] = {
        0x01, 0x02, 0x00, 0x05, 0x80, 0x01, 0x11, 0x70, /* models: 5, 70000 (varuint) */
        0x02, 'G', 'o', 'b', 0x00,                      /* name */
        0x28, 0x01, 0x12, 0x34, 0x56, 0x78,             /* recolour, short-smart count */
        0x6A, 0x00, 0x00, 0x00, 0x07, 0x02, 0x00, 0x09, 0xFF, 0xFF, 0x01, 0x02, 0x03, 0x04,
        0xB3, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06,       /* kept whole: six smarts */
        0x00,
    };
    struct RSCache profile;
    RSCACHE_CHECK(RSCache_ProfileByName("rs727", &profile));
    struct RSCache_Dat2ConfigNpc* npc =
        RSCache_Dat2ConfigNpcNewDecodeProfile(&profile, (char*)rs727, (int)sizeof(rs727));
    RSCACHE_CHECK_EQ(npc->_consumed, (int)sizeof(rs727));
    RSCACHE_CHECK_EQ(npc->models_count, 2);
    RSCACHE_CHECK_EQ(npc->models[1], 70000);
    RSCACHE_CHECK_EQ(npc->configs_count, 2);
    RSCACHE_CHECK_EQ(npc->configs[1], -1);
    RSCACHE_CHECK_EQ(npc->morph_b669_lead, 7);
    RSCACHE_CHECK_EQ(npc->morph_b669_trail, 0x01020304);
    RSCACHE_CHECK(!npc->morph_b669_has_extra);
    RSCACHE_CHECK_EQ(npc->raw_ops.count, 1);
    uint32_t bound = RSCache_Dat2ConfigNpcEncodeBound(npc);
    uint8_t* out = malloc(bound);
    assert(out);
    uint32_t n = RSCache_Dat2ConfigNpcEncodeProfile(&profile, npc, out, bound);
    RSCACHE_CHECK_EQ(n, (uint32_t)sizeof(rs727));
    RSCACHE_CHECK(n == sizeof(rs727) && memcmp(out, rs727, n) == 0);
    free(out);
    RSCache_Dat2ConfigNpcFree(npc);
}

/* ---- N4: repeated opcodes ------------------------------------------------- */

static void
test_repeats(void)
{
    RSCACHE_TEST_GROUP("N4: a repeated opcode frees what it replaces, and the last one wins");
    for( int f = 0; f < FORM_COUNT; f++ )
    {
        const struct RSCache_OpForm* form = k_forms[f];
        const struct FormFrags* ff = &g_frags[f];
        int pairs = 0, leaks = 0, not_last = 0;
        for( int c = 0; c < ff->code_count; c++ )
        {
            const struct CodeFrags* cf = &ff->codes[c];
            for( int k = 0; k + 1 < cf->count; k++ )
            {
                const struct Frag* a = &cf->frags[k];
                const struct Frag* b = &cf->frags[k + 1];
                uint8_t both[2 * FRAG_MAX_BYTES + 1];
                uint8_t last[FRAG_MAX_BYTES + 1];
                memcpy(both, a->bytes, (size_t)a->size);
                memcpy(both + a->size, b->bytes, (size_t)b->size);
                both[a->size + b->size] = 0;
                memcpy(last, b->bytes, (size_t)b->size);
                last[b->size] = 0;

                long before = g_live;
                struct RSCache_Dat2ConfigNpc d_both;
                struct RSCache_Dat2ConfigNpc d_last;
                bool w1 = decodes_whole(form, &d_both, both, a->size + b->size + 1);
                bool w2 = decodes_whole(form, &d_last, last, b->size + 1);
                pairs++;
                /* The entity-op lists (251..253) are one entry per opcode by
                 * design: those append rather than replace. */
                bool appends = cf->code >= 251 && cf->code <= 253;
                d_both._consumed = d_last._consumed;
                if( w1 && w2 && !appends )
                {
                    const char* diff = npc_diff(&d_both, &d_last);
                    if( diff && not_last++ < 3 )
                    {
                        printf("   %s code %d twice: the first survives in %s:", form->name,
                               cf->code, diff);
                        for( int i = 0; i < a->size + b->size + 1; i++ )
                            printf(" %02x", both[i]);
                        printf("\n");
                    }
                }
                RSCache_Dat2ConfigNpcFreeInplace(&d_both);
                RSCache_Dat2ConfigNpcFreeInplace(&d_last);
                if( g_live != before && leaks++ < 3 )
                    printf("   %s code %d twice: %ld allocations left\n", form->name, cf->code,
                           g_live - before);
            }
        }
        RSCACHE_CHECK(pairs > 0);
        RSCACHE_CHECK_EQ(leaks, 0);
        RSCACHE_CHECK_EQ(not_last, 0);
    }
    /* The listed codes, spelled out (osrs_v9: 1, 40, 41, 60, 102, 106, 118, 249). */
    static const uint8_t listed[] = {
        1, 1, 0, 1,          1, 2, 0, 2, 0, 3,                      /* models */
        40, 1, 0, 1, 0, 2,   40, 1, 0, 3, 0, 4,                     /* recolour */
        41, 1, 0, 1, 0, 2,   41, 1, 0, 3, 0, 4,                     /* retexture */
        60, 1, 0, 9,         60, 1, 0, 8,                           /* chatheads */
        102, 1, 0, 1, 1,     102, 1, 0, 2, 2,                       /* head icons */
        106, 0, 1, 0, 2, 0, 0, 5,                                   /* multi */
        118, 0, 1, 0, 2, 0, 3, 0, 0, 6,                             /* multi + default */
        249, 1, 0, 0, 0, 1, 0, 0, 0, 7, 249, 1, 0, 0, 0, 2, 0, 0, 0, 9,
        0,
    };
    long before = g_live;
    struct RSCache_Dat2ConfigNpc d;
    RSCACHE_CHECK(decodes_whole(&npc_osrs_v9, &d, listed, (int)sizeof(listed)));
    RSCACHE_CHECK_EQ(d.models_count, 2);
    RSCACHE_CHECK_EQ(d.recolor_to_find[0], 3);
    RSCACHE_CHECK_EQ(d.retexture_to_find[0], 3);
    RSCACHE_CHECK_EQ(d.chathead_models[0], 8);
    RSCACHE_CHECK_EQ(d.configs_count, 2);
    RSCACHE_CHECK_EQ(d.configs[0], 6);
    RSCACHE_CHECK_EQ(d.params.count, 1);
    RSCACHE_CHECK_EQ(d.params.keys[0], 2);
    RSCache_Dat2ConfigNpcFreeInplace(&d);
    RSCACHE_CHECK_EQ(g_live, before);
}

/* ---- N2 / N5 / N7: refusals ------------------------------------------------ */

static uint32_t
encode_with(
    const struct RSCache_OpForm* form,
    void (*set)(struct RSCache_Dat2ConfigNpc*))
{
    struct RSCache_Dat2ConfigNpc r;
    uint8_t* out;
    memset(&r, 0, sizeof(r));
    RSCache_Dat2ConfigNpcInit(&r);
    set(&r);
    uint32_t n = encode(form, &r, &out);
    free(out);
    RSCache_Dat2ConfigNpcFreeInplace(&r);
    return n;
}

static int*
int_list(
    int count,
    int value)
{
    int* ids = RSCACHE_MALLOC((size_t)count * sizeof(int));
    assert(ids);
    for( int i = 0; i < count; i++ )
        ids[i] = value;
    return ids;
}

static void
set_models_wide(struct RSCache_Dat2ConfigNpc* r)
{
    RSCache_PresenceSet(&r->present, RSCACHE_NPC_FIELD_MODELS);
    r->models = int_list(1, 70000);
    r->models_count = 1;
}

static void
set_models_negative(struct RSCache_Dat2ConfigNpc* r)
{
    RSCache_PresenceSet(&r->present, RSCACHE_NPC_FIELD_MODELS);
    r->models = int_list(1, -2);
    r->models_count = 1;
}

static void
set_models_narrow(struct RSCache_Dat2ConfigNpc* r)
{
    RSCache_PresenceSet(&r->present, RSCACHE_NPC_FIELD_MODELS);
    r->models = int_list(1, 65535);
    r->models_count = 1;
}

static void
set_chatheads_wide(struct RSCache_Dat2ConfigNpc* r)
{
    RSCache_PresenceSet(&r->present, RSCACHE_NPC_FIELD_CHATHEADS);
    r->chathead_models = int_list(2, 0x10000);
    r->chathead_models_count = 2;
}

static void
set_head_icons(
    struct RSCache_Dat2ConfigNpc* r,
    int count,
    int archive,
    int sprite)
{
    RSCache_PresenceSet(&r->present, RSCACHE_NPC_FIELD_HEAD_ICONS);
    r->head_icon_archive_ids = int_list(count, archive);
    r->head_icon_sprite_index = RSCACHE_MALLOC((size_t)count * sizeof(short));
    assert(r->head_icon_sprite_index);
    for( int i = 0; i < count; i++ )
        r->head_icon_sprite_index[i] = (short)sprite;
    r->head_icon_count = count;
}

static void set_icons_9(struct RSCache_Dat2ConfigNpc* r) { set_head_icons(r, 9, 1, 1); }
static void set_icons_8(struct RSCache_Dat2ConfigNpc* r) { set_head_icons(r, 8, 1, 1); }
static void set_icons_2_bare(struct RSCache_Dat2ConfigNpc* r) { set_head_icons(r, 2, -1, 3); }
static void set_icons_1_archive(struct RSCache_Dat2ConfigNpc* r) { set_head_icons(r, 1, 40, 3); }
static void set_icons_1_bare(struct RSCache_Dat2ConfigNpc* r) { set_head_icons(r, 1, -1, 3); }

static void
set_hide_for_overlap(struct RSCache_Dat2ConfigNpc* r)
{
    RSCache_PresenceSet(&r->present, RSCACHE_NPC_FIELD_HIDE_FOR_OVERLAP);
    r->can_hide_for_overlap = true;
}

static void
set_overlap_tint(struct RSCache_Dat2ConfigNpc* r)
{
    RSCache_PresenceSet(&r->present, RSCACHE_NPC_FIELD_OVERLAP_TINT);
    r->overlap_tint_hsl = 1234;
}

static void
add_raw(
    struct RSCache_Dat2ConfigNpc* r,
    int code,
    int size)
{
    struct RSCache_Dat2ConfigNpcRawOp* grown =
        RSCACHE_REALLOC(r->raw_ops.ops, (size_t)(r->raw_ops.count + 1) * sizeof(*grown));
    assert(grown);
    r->raw_ops.ops = grown;
    struct RSCache_Dat2ConfigNpcRawOp* op = &r->raw_ops.ops[r->raw_ops.count++];
    op->code = code;
    op->size = size;
    op->bytes = NULL;
    if( size > 0 )
    {
        op->bytes = RSCACHE_MALLOC((size_t)size);
        assert(op->bytes);
        for( int i = 0; i < size; i++ )
            op->bytes[i] = (uint8_t)(i + 1);
    }
}

static void set_raw_179(struct RSCache_Dat2ConfigNpc* r) { add_raw(r, 0xB3, 6); }
static void set_raw_145(struct RSCache_Dat2ConfigNpc* r) { add_raw(r, 145, 0); }

static void
set_size_big(struct RSCache_Dat2ConfigNpc* r)
{
    RSCache_PresenceSet(&r->present, RSCACHE_NPC_FIELD_SIZE);
    r->size = 300;
}

static void
test_refusals(void)
{
    RSCACHE_TEST_GROUP("N2/N5/N7: a value the layout cannot carry is refused");
    /* N2: u16 lists before 237 and in RS2 530..643 -- every such form. */
    const struct RSCache_OpForm* narrow[] = { &npc_osrs_v1, &npc_osrs_v2, &npc_osrs_v3, &npc_osrs_v4,
                                              &npc_osrs_v5, &npc_osrs_v6, &npc_osrs_v7, &npc_rs2_v1 };
    for( size_t i = 0; i < sizeof(narrow) / sizeof(narrow[0]); i++ )
    {
        RSCACHE_CHECK_EQ(encode_with(narrow[i], set_models_wide), 0u);
        RSCACHE_CHECK_EQ(encode_with(narrow[i], set_chatheads_wide), 0u);
        RSCACHE_CHECK_EQ(encode_with(narrow[i], set_models_negative), 0u);
        RSCACHE_CHECK_EQ(encode_with(narrow[i], set_models_narrow), 5u); /* 1, 1, u16, 0 */
    }
    /* ... which 237 carries as ints (61), and 669 as varuints. */
    RSCACHE_CHECK_EQ(encode_with(&npc_osrs_v8, set_models_wide), 7u);
    RSCACHE_CHECK_EQ(encode_with(&npc_osrs_v9, set_chatheads_wide), 11u);
    RSCACHE_CHECK_EQ(encode_with(&npc_rs2_v2, set_models_wide), 7u);
    RSCACHE_CHECK_EQ(encode_with(&npc_rs2_v2, set_models_negative), 0u);

    /* N5: the bitfield holds 8 slots; the u16 shape one archive-less sprite. */
    for( int f = 1; f <= 8; f++ )
    {
        RSCACHE_CHECK_EQ(encode_with(k_forms[f], set_icons_9), 0u);
        RSCACHE_CHECK(encode_with(k_forms[f], set_icons_8) > 0u);
    }
    const struct RSCache_OpForm* simple[] = { &npc_osrs_v1, &npc_rs2_v1, &npc_rs2_v2 };
    for( size_t i = 0; i < sizeof(simple) / sizeof(simple[0]); i++ )
    {
        RSCACHE_CHECK_EQ(encode_with(simple[i], set_icons_9), 0u);
        RSCACHE_CHECK_EQ(encode_with(simple[i], set_icons_2_bare), 0u);
        RSCACHE_CHECK_EQ(encode_with(simple[i], set_icons_1_archive), 0u);
        RSCACHE_CHECK_EQ(encode_with(simple[i], set_icons_1_bare), 4u); /* 102, u16, 0 */
    }

    /* N7: 145/146 are kept as bytes before 235 and in RS2 530..643; the typed
     * fields cannot go there. From 235 they are typed. */
    const struct RSCache_OpForm* dropped[] = { &npc_osrs_v1, &npc_osrs_v2, &npc_osrs_v3,
                                               &npc_osrs_v4, &npc_osrs_v5, &npc_rs2_v1 };
    for( size_t i = 0; i < sizeof(dropped) / sizeof(dropped[0]); i++ )
    {
        RSCACHE_CHECK_EQ(encode_with(dropped[i], set_hide_for_overlap), 0u);
        RSCACHE_CHECK_EQ(encode_with(dropped[i], set_overlap_tint), 0u);
        RSCACHE_CHECK_EQ(encode_with(dropped[i], set_raw_145), 2u);
    }
    RSCACHE_CHECK_EQ(encode_with(&npc_osrs_v6, set_hide_for_overlap), 2u);
    RSCACHE_CHECK_EQ(encode_with(&npc_osrs_v6, set_overlap_tint), 4u);
    /* ... and a 145 kept as bytes cannot be written where 145 is typed. */
    RSCACHE_CHECK_EQ(encode_with(&npc_osrs_v6, set_raw_145), 0u);

    /* A kept raw op another layout has no such code for. */
    RSCACHE_CHECK_EQ(encode_with(&npc_osrs_v9, set_raw_179), 0u);
    RSCACHE_CHECK_EQ(encode_with(&npc_rs2_v2, set_raw_179), 8u);

    /* Byte-wide values. */
    RSCACHE_CHECK_EQ(encode_with(&npc_osrs_v9, set_size_big), 0u);

    /* Through the profile entry points (N2). */
    struct RSCache p236, p237, p530, p727;
    RSCACHE_CHECK(RSCache_ProfileByName("osrs236", &p236));
    RSCACHE_CHECK(RSCache_ProfileByName("osrs237", &p237));
    RSCACHE_CHECK(RSCache_ProfileByName("rs530", &p530));
    RSCACHE_CHECK(RSCache_ProfileByName("rs727", &p727));
    struct RSCache_Dat2ConfigNpc r;
    memset(&r, 0, sizeof(r));
    RSCache_Dat2ConfigNpcInit(&r);
    set_models_wide(&r);
    uint8_t buf[64];
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigNpcEncodeProfile(&p236, &r, buf, sizeof(buf)), 0u);
    RSCACHE_CHECK_EQ(RSCache_Dat2ConfigNpcEncodeProfile(&p530, &r, buf, sizeof(buf)), 0u);
    RSCACHE_CHECK(RSCache_Dat2ConfigNpcEncodeProfile(&p237, &r, buf, sizeof(buf)) > 0u);
    RSCACHE_CHECK(RSCache_Dat2ConfigNpcEncodeProfile(&p727, &r, buf, sizeof(buf)) > 0u);
    RSCache_Dat2ConfigNpcFreeInplace(&r);
}

/* N5: the bitfield writes a slot that holds a sprite and no archive, and the
 * last slot, so the list comes back as it went. */
static void
test_bitfield_slots(void)
{
    RSCACHE_TEST_GROUP("N5: the head-icon bitfield keeps sprite-only slots and the length");
    static const int archives[] = { -1, 7, -1, -1 };
    static const short sprites[] = { 4, 2, -1, -1 };
    for( int f = 1; f <= 8; f++ )
    {
        struct RSCache_Dat2ConfigNpc r;
        struct RSCache_Dat2ConfigNpc d;
        uint8_t* out;
        memset(&r, 0, sizeof(r));
        RSCache_Dat2ConfigNpcInit(&r);
        set_head_icons(&r, 4, 0, 0);
        for( int i = 0; i < 4; i++ )
        {
            r.head_icon_archive_ids[i] = archives[i];
            r.head_icon_sprite_index[i] = sprites[i];
        }
        uint32_t n = encode(k_forms[f], &r, &out);
        RSCACHE_CHECK(n > 0u);
        RSCACHE_CHECK(decodes_whole(k_forms[f], &d, out, (int)n));
        RSCACHE_CHECK_EQ(d.head_icon_count, 4);
        for( int i = 0; i < 4 && i < d.head_icon_count; i++ )
        {
            RSCACHE_CHECK_EQ(d.head_icon_archive_ids[i], archives[i]);
            RSCACHE_CHECK_EQ(d.head_icon_sprite_index[i], sprites[i]);
        }
        free(out);
        RSCache_Dat2ConfigNpcFreeInplace(&r);
        RSCache_Dat2ConfigNpcFreeInplace(&d);
    }
}

/* ---- B: the bound covers the kept raw ops --------------------------------- */

static void
test_bound(void)
{
    RSCACHE_TEST_GROUP("B: EncodeBound covers kept raw ops far past the flat allowance");
    struct RSCache_Dat2ConfigNpc r;
    uint8_t* out;
    memset(&r, 0, sizeof(r));
    RSCache_Dat2ConfigNpcInit(&r);
    add_raw(&r, 0x96, 4000); /* a string in build 669: the payload is opaque here */
    r.raw_ops.ops[0].bytes[3999] = 0;
    add_raw(&r, 0x97, 3000);
    r.raw_ops.ops[1].bytes[2999] = 0;
    uint32_t n = encode(&npc_rs2_v2, &r, &out); /* overrun would assert */
    RSCACHE_CHECK_EQ(n, 1u + 4000u + 1u + 3000u + 1u);
    RSCACHE_CHECK(n <= RSCache_Dat2ConfigNpcEncodeBound(&r));
    free(out);
    RSCache_Dat2ConfigNpcFreeInplace(&r);
}

/* ---- U: unknown opcodes ---------------------------------------------------- */

static void
test_unknown(void)
{
    RSCACHE_TEST_GROUP("U: a dat2 unknown code stops the record short of its input");
    /* size 2, then 61 (unknown before rev 237), then minimap off. */
    static const uint8_t bytes[] = { 12, 2, 61, 1, 0, 0, 0, 1, 93, 0 };
    struct RSCache_Dat2ConfigNpc r;
    RSCACHE_CHECK_EQ(decode(&npc_osrs_v1, &r, bytes, (int)sizeof(bytes)), RSCACHE_OP_END_UNKNOWN);
    RSCACHE_CHECK_EQ(r.size, 2);
    RSCACHE_CHECK(r.is_minimap_visible);
    RSCACHE_CHECK_EQ(r._consumed, 3); /* just past the 61 */
    RSCache_Dat2ConfigNpcFreeInplace(&r);
    /* Each form: a code it has no row for. */
    for( int f = 0; f < FORM_COUNT; f++ )
    {
        int code = 1;
        while( code < 256 && RSCache_OpFormRow(k_forms[f], code) )
            code++;
        RSCACHE_CHECK(code < 256);
        uint8_t one[] = { (uint8_t)code, 0, 0 };
        RSCACHE_CHECK_EQ(decode(k_forms[f], &r, one, 3), RSCACHE_OP_END_UNKNOWN);
        RSCACHE_CHECK(r._consumed < 3);
        RSCache_Dat2ConfigNpcFreeInplace(&r);
    }
}

/* ---- N8: no dat2 npc layout on a dat1 revision ---------------------------- */

static void
test_dat1_slot(void)
{
    RSCACHE_TEST_GROUP("N8: a dat1 revision names no dat2 npc layout");
    struct RSCache lc254, osrs230, rs727;
    RSCACHE_CHECK(RSCache_ProfileByName("lc254", &lc254));
    RSCACHE_CHECK(RSCache_ProfileByName("osrs230", &osrs230));
    RSCACHE_CHECK(RSCache_ProfileByName("rs727", &rs727));
    RSCACHE_CHECK(RSCache_ProfileRev(&lc254)->npc.npc == NULL);
    RSCACHE_CHECK(RSCache_ProfileRev(&lc254)->npc.npc_jag == &npc_jag_v1);
    RSCACHE_CHECK(RSCache_ProfileRev(&osrs230)->npc.npc == &npc_osrs_v2);
    RSCACHE_CHECK(RSCache_ProfileRev(&rs727)->npc.npc == &npc_rs2_v2);
}

/* ---- dat1: N4, N6, hidden ops, refusals ------------------------------------ */

static struct RSCache_Dat1ConfigNpc*
dat1_decode(
    const uint8_t* bytes,
    int size)
{
    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)bytes, (uint32_t)size);
    return RSCache_Dat1ConfigNpcDecodeOne(&buffer);
}

static void
test_dat1_malformed(void)
{
    RSCACHE_TEST_GROUP("N6: dat1 DecodeOne returns NULL on malformed data, never asserts");
    static const uint8_t unknown[] = { 12, 1, 200, 0 };              /* 200: no such code */
    static const uint8_t no_end[] = { 12, 1, 2, 'a', '\n' };          /* no terminator */
    static const uint8_t short_payload[] = { 1, 3, 0, 5, 0 };       /* 3 ids, 1.5 there */
    static const uint8_t ok_bytes[] = { 12, 1, 0 };
    long before = g_live;
    RSCACHE_CHECK(dat1_decode(unknown, (int)sizeof(unknown)) == NULL);
    RSCACHE_CHECK(dat1_decode(no_end, (int)sizeof(no_end)) == NULL);
    RSCACHE_CHECK(dat1_decode(short_payload, (int)sizeof(short_payload)) == NULL);
    struct RSCache_Dat1ConfigNpc* ok = dat1_decode(ok_bytes, (int)sizeof(ok_bytes));
    RSCACHE_CHECK(ok != NULL);
    RSCache_Dat1ConfigNpcFree(ok);
    RSCACHE_CHECK_EQ(g_live, before);
}

static void
test_dat1_repeats(void)
{
    RSCACHE_TEST_GROUP("N4: dat1 repeated 1, 40, 60 and ops free what they replace");
    static const uint8_t bytes[] = {
        1, 1, 0, 1,        1, 2, 0, 2, 0, 3,
        40, 1, 0, 1, 0, 2, 40, 2, 0, 3, 0, 4, 0, 5, 0, 6,
        60, 1, 0, 9,       60, 1, 0, 8,
        30, 'a', '\n',     30, 'H', 'i', 'D', 'd', 'E', 'n', '\n',
        0,
    };
    long before = g_live;
    struct RSCache_Dat1ConfigNpc* npc = dat1_decode(bytes, (int)sizeof(bytes));
    RSCACHE_CHECK(npc != NULL);
    RSCACHE_CHECK_EQ(npc->models_count, 2);
    RSCACHE_CHECK_EQ(npc->recol_count, 2);
    RSCACHE_CHECK_EQ(npc->heads[0], 8);
    RSCACHE_CHECK(npc->op[0] == NULL);
    RSCACHE_CHECK_STR_EQ(npc->op_hidden[0], "HiDdEn");
    RSCache_Dat1ConfigNpcFree(npc);
    RSCACHE_CHECK_EQ(g_live, before);
}

static void
test_dat1_hidden(void)
{
    RSCACHE_TEST_GROUP("dat1 \"hidden\" reads NULL and re-encodes as spelled");
    static const char* spellings[] = { "hidden", "Hidden", "HIDDEN" };
    for( int s = 0; s < 3; s++ )
    {
        uint8_t bytes[32];
        int n = 0;
        bytes[n++] = 32;
        for( const char* c = spellings[s]; *c; c++ )
            bytes[n++] = (uint8_t)*c;
        bytes[n++] = '\n';
        bytes[n++] = 0;
        struct RSCache_Dat1ConfigNpc* npc = dat1_decode(bytes, n);
        RSCACHE_CHECK(npc != NULL);
        RSCACHE_CHECK(npc->op[2] == NULL); /* what callers see: no op */
        uint8_t out[256];
        RSCACHE_CHECK(RSCache_Dat1ConfigNpcEncodeBound(npc) <= sizeof(out));
        uint32_t w = RSCache_Dat1ConfigNpcEncode(npc, out, sizeof(out));
        RSCACHE_CHECK_EQ(w, (uint32_t)n);
        RSCACHE_CHECK(w == (uint32_t)n && memcmp(out, bytes, (size_t)n) == 0);
        RSCache_Dat1ConfigNpcFree(npc);
    }
}

static void
test_dat1_refusals(void)
{
    RSCACHE_TEST_GROUP("dat1 encode refuses what npc.dat cannot carry");
    uint8_t out[4096];
    struct RSCache_Dat1ConfigNpc npc;

    RSCache_Dat1ConfigNpcInit(&npc);
    npc.models = int_list(1, 70000);
    npc.models_count = 1;
    RSCACHE_CHECK_EQ(RSCache_Dat1ConfigNpcEncode(&npc, out, sizeof(out)), 0u);
    npc.models[0] = 70;
    RSCACHE_CHECK_EQ(RSCache_Dat1ConfigNpcEncode(&npc, out, sizeof(out)), 5u);
    RSCache_Dat1ConfigNpcFreeInplace(&npc);

    RSCache_Dat1ConfigNpcInit(&npc);
    npc.heads = int_list(300, 1);
    npc.heads_count = 300;
    RSCACHE_CHECK_EQ(RSCache_Dat1ConfigNpcEncode(&npc, out, sizeof(out)), 0u);
    RSCache_Dat1ConfigNpcFreeInplace(&npc);

    RSCache_Dat1ConfigNpcInit(&npc);
    npc.ambient = 200;
    RSCACHE_CHECK_EQ(RSCache_Dat1ConfigNpcEncode(&npc, out, sizeof(out)), 0u);
    RSCache_Dat1ConfigNpcFreeInplace(&npc);
}

int
main(void)
{
    struct RSCache_Allocator counting = {
        count_malloc, count_calloc, count_realloc, count_free, NULL,
    };
    RSCache_SetAllocator(&counting);

    collect_frags();
    test_frag_coverage();
    test_lossless();
    test_lossless_streams();
    test_rs727_profile();
    test_repeats();
    test_refusals();
    test_bitfield_slots();
    test_bound();
    test_unknown();
    test_dat1_slot();
    test_dat1_malformed();
    test_dat1_repeats();
    test_dat1_hidden();
    test_dat1_refusals();

    RSCACHE_TEST_GROUP("nothing the tests decoded is still allocated");
    RSCACHE_CHECK_EQ(g_live, 0);

    if( rscache_test_failures )
    {
        printf("npc-fixes: %d/%d checks FAILED\n", rscache_test_failures, rscache_test_checks);
        return 1;
    }
    printf("npc-fixes: %d checks passed\n", rscache_test_checks);
    return 0;
}
