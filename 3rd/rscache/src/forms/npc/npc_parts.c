/*
 * Parts of the dat2 npc forms (npc_osrs_v1..v9, npc_rs2_v1..v2): one
 * `get`/`put` per opcode MEANING over `struct RSCache_Dat2ConfigNpc`, listed by
 * every form whose layout has that meaning.
 *
 * Every body here is lifted from the pre-forms decoder/encoder
 * (dat2_config_npc.c at 7e3e560b) unchanged in effect: byte-identical output,
 * identical records and log lines, including the quirks noted inline.
 * test/test_npc_forms.c holds them to that against a verbatim copy of the old
 * code. The only intended differences are asserts on allocation results
 * (top-level CLAUDE.md), which the old code mostly did not check.
 *
 * Every `put` tests the record's presence bit for its own field(s) and writes
 * nothing when the field was not stated, so a put can sit on a row whose
 * decode states a different field (npc_rs2_v2) or none (the consume-only rows
 * 145/146 that still write the overlap fields, exactly as the old encoder did
 * on every era).
 */

#include "npc_forms.h"

#include "../../datatypes/dat2_config_npc.h"
#include "../../datatypes/dat2_entity_ops.h"
#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define NPCF_DEF(record) ((struct RSCache_Dat2ConfigNpc*)(record))
#define NPCF_CDEF(record) ((const struct RSCache_Dat2ConfigNpc*)(record))
#define NPCF_SET(npc, field) RSCache_PresenceSet(&(npc)->present, RSCACHE_NPC_FIELD_##field)
#define NPCF_HAS(npc, field) RSCache_PresenceHas(&(npc)->present, RSCACHE_NPC_FIELD_##field)

/* ---- record hooks ------------------------------------------------------- */

/* RuneLite NpcDefinition defaults. Nothing is stated yet: a decoder records
 * each field it reads in `present`, and a field left at its default here was
 * not in the stream. Not a memset: the dat2 npc decode never zeroed the record
 * (its callers allocate zeroed). RSCache_Dat2ConfigNpcInit calls this. */
static void
npc_set_defaults(struct RSCache_Dat2ConfigNpc* npc)
{
    assert(npc);
    RSCache_PresenceReset(&npc->present);
    npc->bas_type_id = -1;
    npc->footprint_size = -1;
    npc->recolor_all = -1;
    /*
     * No movement sounds unless opcode 134 says otherwise. Zero would not do:
     * 0 is a real sound-effect id, so leaving these zeroed would give every npc
     * in the game the same sound.
     */
    npc->sound_idle = -1;
    npc->sound_crawl = -1;
    npc->sound_walk = -1;
    npc->sound_run = -1;
    npc->sound_radius = 0;
    /* Opcode 140 scales these; full volume when it is absent. */
    npc->ambient_sound_volume = 255;
    npc->zbuf = true;
    npc->size = 1;
    npc->standing_animation = -1;
    npc->idle_rotate_left_animation = -1;
    npc->idle_rotate_right_animation = -1;
    npc->walking_animation = -1;
    npc->rotate180_animation = -1;
    npc->rotate_left_animation = -1;
    npc->rotate_right_animation = -1;
    npc->run_animation = -1;
    npc->run_rotate180_animation = -1;
    npc->run_rotate_left_animation = -1;
    npc->run_rotate_right_animation = -1;
    npc->crawl_animation = -1;
    npc->crawl_rotate180_animation = -1;
    npc->crawl_rotate_left_animation = -1;
    npc->crawl_rotate_right_animation = -1;
    npc->is_minimap_visible = true;
    npc->combat_level = -1;
    npc->width_scale = 128;
    npc->height_scale = 128;
    npc->rotation_speed = 32;
    npc->is_interactable = true;
    npc->rotation_flag = true;
    npc->varbit_id = -1;
    npc->varp_index = -1;
    npc->height = -1;
    npc->overlap_tint_hsl = 39188;
    for( int i = 0; i < 6; i++ )
        npc->stats[i] = 1;
    RSCache_EntityOpsInit(&npc->entity_ops);
}

static void
npc_dat2_init(void* record)
{
    npc_set_defaults(NPCF_DEF(record));
}

/* Rev 231+: `footprint_size` falls back to a value derived from `size`, which
 * is only knowable once the stream is exhausted (opcode 126 may or may not
 * have supplied one, and opcode 12 may come before or after it). */
static void
npc_footprint_default(struct RSCache_Dat2ConfigNpc* npc)
{
    assert(npc);
    if( npc->footprint_size == -1 )
        npc->footprint_size = (int)(0.4f * (float)(npc->size * 128));
}

/* The old loop: `_consumed` on the zero code; a line when the bytes ran out
 * before one; nothing more when an opcode bailed (the bail set `_consumed`
 * itself where it ever did). */
static void
npc_finish_consumed(
    void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    if( state->end == RSCACHE_OP_END_TERMINATOR )
        npc->_consumed = (int)buffer->position;
    else if( state->end == RSCACHE_OP_END_EXHAUSTED )
        printf(
            "decode_npc_type: Buffer position %d exceeded data size %d\n",
            buffer->position,
            buffer->size);
}

/* Rev 231+ forms: the above, then the footprint default (the old
 * RSCache_Dat2ConfigNpcFinish, which ran after every decode however it ended). */
static void
npc_finish_consumed_footprint(
    void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state)
{
    npc_finish_consumed(record, buffer, state);
    npc_footprint_default(NPCF_DEF(record));
}

/*
 * Stop, do not continue. An unknown opcode has an unknown payload length, so
 * every read after it comes from the middle of that payload. `_consumed` is
 * left just past the code: the short count is the signal callers check. Named
 * on stderr only on request (`cache.osrs239` alone hits this 13,784 times per
 * corpus scan). Also what an era-gated opcode does in a layout that predates
 * it: the form simply does not list it.
 */
static bool
npc_unknown_stop_debug(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    if( getenv("RSCACHE_NPC_DEBUG") )
        fprintf(
            stderr,
            "npc: unimplemented opcode %d at offset %d\n",
            state->code,
            (int)buffer->position - 1);
    NPCF_DEF(record)->_consumed = (int)buffer->position;
    return false;
}

/* The wire cannot carry these out of range. Only a field that is written is
 * held to it: an absent one keeps whatever default it has. */
static bool
npc_encode_check_ranges(const void* record)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( NPCF_HAS(npc, MOVEMENT_SOUNDS) &&
        (npc->sound_idle < -1 || npc->sound_idle > 0xFFFE || npc->sound_crawl < -1 ||
         npc->sound_crawl > 0xFFFE || npc->sound_walk < -1 || npc->sound_walk > 0xFFFE ||
         npc->sound_run < -1 || npc->sound_run > 0xFFFE || npc->sound_radius < 0 ||
         npc->sound_radius > 0xFF) )
        return false;
    if( NPCF_HAS(npc, SOUND_VOLUME) &&
        (npc->ambient_sound_volume < 0 || npc->ambient_sound_volume > 0xFF) )
        return false;
    return true;
}

/* ---- allocation ----------------------------------------------------------- */

/* At least one element, so a zero count is not a NULL to tell apart from an
 * allocation failure; the count beside the array says how many. */
static void*
npc_alloc_array(
    int count,
    size_t size)
{
    void* values = RSCACHE_MALLOC((size_t)(count > 0 ? count : 1) * size);
    assert(values);
    return values;
}

/* ---- strings ------------------------------------------------------------- */

/* A NUL-terminated string into `*slot`, replacing what was there, the way the
 * old decoder scanned it: false (slot untouched) when no terminator remains. */
static bool
npc_read_nul_string(
    struct RSCache_Buffer* buffer,
    char** slot)
{
    int str_len = 0;
    while( buffer->position + str_len < buffer->size &&
           buffer->data[buffer->position + str_len] != '\0' )
    {
        str_len++;
    }
    if( buffer->position + str_len >= buffer->size )
        return false;
    /* A record may state the string twice; the later one wins. */
    RSCACHE_FREE(*slot);
    *slot = RSCACHE_MALLOC(str_len + 1);
    assert(*slot);
    memset(*slot, 0, str_len + 1);
    gdata(buffer, *slot, str_len + 1, str_len + 1);
    return true;
}

static bool
npc_name_nul_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    if( !npc_read_nul_string(buffer, &NPCF_DEF(record)->name) )
    {
        printf("decode_npc_type: Buffer overflow while reading name string\n");
        return false;
    }
    return true;
}

/* An empty name is not an absent one (npc 325 in cache.osrs230 states ""). */
static void
npc_name_nul_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, NAME) )
        return;
    assert(npc->name);
    p1(buffer, row->code);
    pjstr(buffer, npc->name);
}

/* Opcode 3, the examine string: retired from Jagex's records in 2006, kept
 * because this tree's content pack authors it (dat2_config_npc.h, `desc`). */
static bool
npc_desc_nul_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    if( !npc_read_nul_string(buffer, &NPCF_DEF(record)->desc) )
    {
        printf("decode_npc_type: Buffer overflow while reading desc string\n");
        return false;
    }
    return true;
}

static void
npc_desc_nul_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, DESC) )
        return;
    assert(npc->desc);
    p1(buffer, row->code);
    pjstr(buffer, npc->desc);
}

/* An op just read into `actions[index]`: one spelled "hidden" (any case) is
 * dropped, as the reference's op reader does with equalsIgnoreCase (rev 241
 * Statics.method9673), and its spelling kept for the encoder. Also the
 * npc_rs2_v2 op reader's. */
static void
npc_hide_action(
    struct RSCache_Dat2ConfigNpc* npc,
    int index)
{
    RSCACHE_FREE(npc->hidden_actions[index]);
    npc->hidden_actions[index] = NULL;
    if( npc->actions[index] && strcasecmp(npc->actions[index], "hidden") == 0 )
    {
        npc->hidden_actions[index] = npc->actions[index];
        npc->actions[index] = NULL;
    }
}

/* Opcodes 30..34. Stated even when it said "Hidden" (the row's field): the
 * encoder writes a NULL slot that is present back as "Hidden". A missing
 * terminator rejects silently, as it always did. */
static bool
npc_op_nul_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    int idx = state->code - 30;
    assert(idx >= 0);
    assert(idx < 5);
    if( !npc_read_nul_string(buffer, &npc->actions[idx]) )
        return false;
    npc_hide_action(npc, idx);
    return true;
}

/* The decoder stores a stated "hidden" as an empty slot, so a present slot with
 * no text was "hidden" on the wire, in the spelling kept in `hidden_actions`.
 * An empty string is not an absent one. Every form numbers the ops 30..34. */
static void
npc_op_nul_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    int i = row->code - 30;
    assert(i >= 0);
    assert(i < 5);
    if( !RSCache_PresenceHas(&npc->present, RSCACHE_NPC_FIELD_OP1 + i) )
        return;
    p1(buffer, row->code);
    pjstr(buffer,
          npc->actions[i]          ? npc->actions[i]
          : npc->hidden_actions[i] ? npc->hidden_actions[i]
                                   : "Hidden");
}

/* ---- model id lists (1 / 61 models, 60 / 62 chatheads) ------------------- */

/* Opcode 1: u8 count, u16 ids, with the old decoder's own bounds checks and
 * log lines. It does not free a list an earlier opcode 1 or 61 allocated
 * (a repeated opcode leaks, as it always did). */
static bool
npc_models_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    if( buffer->position >= buffer->size )
    {
        printf("decode_npc_type: Buffer overflow in case 1\n");
        return false;
    }
    int length = g1(buffer);
    npc->models = npc_alloc_array(length, sizeof(int));
    npc->models_count = length;

    for( int idx = 0; idx < length; ++idx )
    {
        if( buffer->position + 1 >= buffer->size )
        {
            printf("decode_npc_type: Buffer overflow while reading models at index %d\n", idx);
            RSCACHE_FREE(npc->models);
            npc->models = NULL;
            npc->models_count = 0;
            return false;
        }
        npc->models[idx] = g2_12(buffer);
    }
    return true;
}

/* Opcode 61 (rev 237+): u8 count, i32 ids; replaces the list. */
static bool
npc_models_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    int length = g1(buffer);
    RSCACHE_FREE(npc->models);
    npc->models = npc_alloc_array(length, sizeof(int));
    npc->models_count = length;
    for( int idx = 0; idx < length; ++idx )
        npc->models[idx] = g4_1234(buffer);
    return true;
}

/* Opcode 60: u8 count, u16 ids. Like opcode 1, never freed a previous list. */
static bool
npc_chatheads_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    int length = g1(buffer);
    npc->chathead_models = npc_alloc_array(length, sizeof(int));
    npc->chathead_models_count = length;
    for( int idx = 0; idx < length; ++idx )
        npc->chathead_models[idx] = g2_12(buffer);
    return true;
}

/* Opcode 62 (rev 237+): u8 count, i32 ids; replaces the list. */
static bool
npc_chatheads_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    int length = g1(buffer);
    RSCACHE_FREE(npc->chathead_models);
    npc->chathead_models = npc_alloc_array(length, sizeof(int));
    npc->chathead_models_count = length;
    for( int idx = 0; idx < length; ++idx )
        npc->chathead_models[idx] = g4_1234(buffer);
    return true;
}

/* True when every id fits the u16 list (opcode 1 / 60). */
static bool
npc_ids_fit_u16(
    const int* ids,
    int count)
{
    assert(count == 0 || ids);
    for( int i = 0; i < count; i++ )
    {
        if( ids[i] < 0 || ids[i] > 0xFFFF )
            return false;
    }
    return true;
}

static void
npc_ids_put(
    struct RSCache_Buffer* buffer,
    int code,
    const int* ids,
    int count,
    bool wide)
{
    assert(count == 0 || ids);
    p1(buffer, code);
    p1(buffer, count);
    for( int i = 0; i < count; i++ )
    {
        if( wide )
            p4_1234(buffer, ids[i]);
        else
            p2_12(buffer, ids[i]);
    }
}

/*
 * Which of a narrow/wide pair the encoder writes. In a layout WITHOUT the
 * rev-237 int ids (every form before npc_osrs_v8) the old encoder still wrote
 * the wide opcode (61 / 62, i32 ids) when an id did not fit a u16 -- an opcode
 * those layouts cannot decode, so such a record does not read back (the
 * decoder stops there). Reproduced, not fixed: the narrow put writes only a
 * list that fits, the wide put (an encode-only PUT row in those forms) only
 * one that does not. From npc_osrs_v8 the wide put is unconditional.
 */
static void
npc_models_narrow_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, MODELS) || !npc_ids_fit_u16(npc->models, npc->models_count) )
        return;
    npc_ids_put(buffer, row->code, npc->models, npc->models_count, false);
}

static void
npc_models_wide_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, MODELS) || npc_ids_fit_u16(npc->models, npc->models_count) )
        return;
    npc_ids_put(buffer, row->code, npc->models, npc->models_count, true);
}

static void
npc_models_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, MODELS) )
        return;
    npc_ids_put(buffer, row->code, npc->models, npc->models_count, true);
}

static void
npc_chatheads_narrow_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, CHATHEADS) ||
        !npc_ids_fit_u16(npc->chathead_models, npc->chathead_models_count) )
        return;
    npc_ids_put(buffer, row->code, npc->chathead_models, npc->chathead_models_count, false);
}

static void
npc_chatheads_wide_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, CHATHEADS) ||
        npc_ids_fit_u16(npc->chathead_models, npc->chathead_models_count) )
        return;
    npc_ids_put(buffer, row->code, npc->chathead_models, npc->chathead_models_count, true);
}

static void
npc_chatheads_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, CHATHEADS) )
        return;
    npc_ids_put(buffer, row->code, npc->chathead_models, npc->chathead_models_count, true);
}

/* ---- scalars and flags ------------------------------------------------------ */

/* An opcode that is one value into one member, written back from it when its
 * field is stated. */
#define NPCF_SCALAR(NAME, MEMBER, FIELD, GET, PUT)                                                 \
    static bool npc_##NAME##_get(                                                                  \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        NPCF_DEF(record)->MEMBER = GET(buffer);                                                    \
        return true;                                                                               \
    }                                                                                              \
    static void npc_##NAME##_put(                                                                  \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);                               \
        if( !NPCF_HAS(npc, FIELD) )                                                                \
            return;                                                                                \
        p1(buffer, row->code);                                                                     \
        PUT(buffer, npc->MEMBER);                                                                  \
    }

NPCF_SCALAR(size, size, SIZE, g1, p1)
NPCF_SCALAR(ready_anim, standing_animation, READY_ANIM, g2_12, p2_12)
NPCF_SCALAR(idle_left_anim, idle_rotate_left_animation, IDLE_LEFT_ANIM, g2_12, p2_12)
NPCF_SCALAR(idle_right_anim, idle_rotate_right_animation, IDLE_RIGHT_ANIM, g2_12, p2_12)
NPCF_SCALAR(category, category, CATEGORY, g2_12, p2_12)
NPCF_SCALAR(recolor_all, recolor_all, RECOLOR_ALL, g2_12, p2_12)
NPCF_SCALAR(combat_level, combat_level, COMBAT_LEVEL, g2_12, p2_12)
NPCF_SCALAR(width_scale, width_scale, WIDTH_SCALE, g2_12, p2_12)
NPCF_SCALAR(height_scale, height_scale, HEIGHT_SCALE, g2_12, p2_12)
/* Signed. Reference NpcType opcode 100 is `g1b`: a darkening ambient is a
 * negative byte, and reading it unsigned rendered the model white. */
NPCF_SCALAR(ambient, ambient, AMBIENT, g1s, p1s)
NPCF_SCALAR(rotation_speed, rotation_speed, ROTATION_SPEED, g2_12, p2_12)
NPCF_SCALAR(height, height, HEIGHT, g2_12, p2_12)
/* Absent, the rev-231 finish derives the footprint from `size`; present, it is
 * the stated value whatever that derivation says. */
NPCF_SCALAR(footprint_size, footprint_size, FOOTPRINT_SIZE, g2_12, p2_12)
NPCF_SCALAR(bas_type, bas_type_id, BAS_TYPE, g2_12, p2_12)
NPCF_SCALAR(overlap_tint, overlap_tint_hsl, OVERLAP_TINT, g2_12, p2_12)
NPCF_SCALAR(sound_volume, ambient_sound_volume, SOUND_VOLUME, g1, p1)

#undef NPCF_SCALAR

/* Signed, and pre-scaled by 5 the way the reference stores it (`g1b * 5`),
 * matching obj opcode 114. The put undoes it, exact for every decoded value. */
static bool
npc_contrast_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    NPCF_DEF(record)->contrast = g1s(buffer) * 5;
    return true;
}

static void
npc_contrast_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, CONTRAST) )
        return;
    p1(buffer, row->code);
    p1s(buffer, npc->contrast / 5);
}

/* Opcodes 74..79: the six stats, index = code - 74 in every form. */
static bool
npc_stat_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    int idx = state->code - 74;
    assert(idx >= 0);
    assert(idx < 6);
    NPCF_DEF(record)->stats[idx] = g2_12(buffer);
    return true;
}

static void
npc_stat_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    int i = row->code - 74;
    assert(i >= 0);
    assert(i < 6);
    if( !RSCache_PresenceHas(&npc->present, RSCACHE_NPC_FIELD_STAT1 + i) )
        return;
    p1(buffer, row->code);
    p2_12(buffer, npc->stats[i]);
}

/* A payload-free opcode that sets members; written back as its bare code. */
#define NPCF_FLAG(NAME, FIELD, ...)                                                                \
    static bool npc_##NAME##_get(                                                                  \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);                                      \
        (void)buffer;                                                                              \
        (void)state;                                                                               \
        __VA_ARGS__;                                                                               \
        return true;                                                                               \
    }                                                                                              \
    static void npc_##NAME##_put(                                                                  \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        if( NPCF_HAS(NPCF_CDEF(record), FIELD) )                                                   \
            p1(buffer, row->code);                                                                 \
    }

NPCF_FLAG(minimap_hidden, MINIMAP_HIDDEN, npc->is_minimap_visible = false)
NPCF_FLAG(render_priority, RENDER_PRIORITY, npc->has_render_priority = true; npc->render_priority = 1)
NPCF_FLAG(not_interactable, NOT_INTERACTABLE, npc->is_interactable = false)
NPCF_FLAG(no_rotation, NO_ROTATION_FLAG, npc->rotation_flag = false)
/* Opcode 111 before rev 233: isFollower + lowPriorityFollowerOps. */
NPCF_FLAG(follower, FOLLOWER, npc->is_pet = true; npc->low_priority_follower_ops = true)
/* Opcode 111 from rev 233: renderPriority = 2. */
NPCF_FLAG(render_priority_high, RENDER_PRIORITY_HIGH, npc->render_priority = 2;
          npc->has_render_priority = true)
/* 122 / 123: flags in OldSchool (u16 payloads in RS2: npc_consume_g2_get). */
NPCF_FLAG(pet, PET, npc->is_pet = true)
NPCF_FLAG(low_priority_ops, LOW_PRIORITY_OPS, npc->low_priority_follower_ops = true)
NPCF_FLAG(unknown129, UNKNOWN129, npc->unknown1 = true)
NPCF_FLAG(idle_anim_restart, IDLE_ANIM_RESTART, npc->idle_anim_restart = true)
NPCF_FLAG(hide_for_overlap, HIDE_FOR_OVERLAP, npc->can_hide_for_overlap = true)
NPCF_FLAG(zbuf_off, ZBUF_OFF, npc->zbuf = false)

#undef NPCF_FLAG

/* ---- movement animations: 14/17 walk, 114/115 run, 116/117 crawl ---------- */

/*
 * The "turns" opcode (17 / 115 / 117) carries the animation plus its three
 * turn variants and states both fields; the plain one (14 / 114 / 116) carries
 * the animation alone. The turns decide the opcode: a record that stated both
 * comes back as the turns opcode alone, with the same animation value. So the
 * turns row writes when the turns are stated, and the plain row only when they
 * are not (rule 3, parts README).
 */
static void
npc_turns_put(
    struct RSCache_Buffer* buffer,
    int code,
    int forward,
    int back,
    int left,
    int right)
{
    p1(buffer, code);
    p2_12(buffer, forward);
    p2_12(buffer, back);
    p2_12(buffer, left);
    p2_12(buffer, right);
}

static bool
npc_walk_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    NPCF_DEF(record)->walking_animation = g2_12(buffer);
    return true;
}

static void
npc_walk_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( NPCF_HAS(npc, WALK_TURN_ANIMS) || !NPCF_HAS(npc, WALK_ANIM) )
        return;
    p1(buffer, row->code);
    p2_12(buffer, npc->walking_animation);
}

/* Row field WALK_TURN_ANIMS; the walk value is stated too. */
static bool
npc_walk_turns_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc->walking_animation = g2_12(buffer);
    npc->rotate180_animation = g2_12(buffer);
    npc->rotate_left_animation = g2_12(buffer);
    npc->rotate_right_animation = g2_12(buffer);
    NPCF_SET(npc, WALK_ANIM);
    return true;
}

static void
npc_walk_turns_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, WALK_TURN_ANIMS) )
        return;
    npc_turns_put(
        buffer,
        row->code,
        npc->walking_animation,
        npc->rotate180_animation,
        npc->rotate_left_animation,
        npc->rotate_right_animation);
}

/* OldSchool 114 / 115. RS2 spends both numbers on shadow modifiers
 * (npc_consume_2g1_get), and no RS2 form writes them. */
static bool
npc_run_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    NPCF_DEF(record)->run_animation = g2_12(buffer);
    return true;
}

static void
npc_run_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( NPCF_HAS(npc, RUN_TURN_ANIMS) || !NPCF_HAS(npc, RUN_ANIM) )
        return;
    p1(buffer, row->code);
    p2_12(buffer, npc->run_animation);
}

static bool
npc_run_turns_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc->run_animation = g2_12(buffer);
    npc->run_rotate180_animation = g2_12(buffer);
    npc->run_rotate_left_animation = g2_12(buffer);
    npc->run_rotate_right_animation = g2_12(buffer);
    NPCF_SET(npc, RUN_ANIM);
    return true;
}

static void
npc_run_turns_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, RUN_TURN_ANIMS) )
        return;
    npc_turns_put(
        buffer,
        row->code,
        npc->run_animation,
        npc->run_rotate180_animation,
        npc->run_rotate_left_animation,
        npc->run_rotate_right_animation);
}

static bool
npc_crawl_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    NPCF_DEF(record)->crawl_animation = g2_12(buffer);
    return true;
}

static void
npc_crawl_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( NPCF_HAS(npc, CRAWL_TURN_ANIMS) || !NPCF_HAS(npc, CRAWL_ANIM) )
        return;
    p1(buffer, row->code);
    p2_12(buffer, npc->crawl_animation);
}

static bool
npc_crawl_turns_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc->crawl_animation = g2_12(buffer);
    npc->crawl_rotate180_animation = g2_12(buffer);
    npc->crawl_rotate_left_animation = g2_12(buffer);
    npc->crawl_rotate_right_animation = g2_12(buffer);
    NPCF_SET(npc, CRAWL_ANIM);
    return true;
}

static void
npc_crawl_turns_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, CRAWL_TURN_ANIMS) )
        return;
    npc_turns_put(
        buffer,
        row->code,
        npc->crawl_animation,
        npc->crawl_rotate180_animation,
        npc->crawl_rotate_left_animation,
        npc->crawl_rotate_right_animation);
}

/* ---- recolour / retexture pairs (40 / 41) ----------------------------------- */

/* Neither frees a list an earlier opcode allocated (as before). */
static bool
npc_recolor_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    int length = g1(buffer);
    npc->recolor_to_find = npc_alloc_array(length, sizeof(int));
    npc->recolor_to_replace = npc_alloc_array(length, sizeof(int));
    npc->recolor_count = length;
    for( int idx = 0; idx < length; ++idx )
    {
        npc->recolor_to_find[idx] = g2_12(buffer);
        npc->recolor_to_replace[idx] = g2_12(buffer);
    }
    return true;
}

static void
npc_recolor_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, RECOLOR) )
        return;
    assert(npc->recolor_count == 0 || npc->recolor_to_find);
    assert(npc->recolor_count == 0 || npc->recolor_to_replace);
    p1(buffer, row->code);
    p1(buffer, npc->recolor_count);
    for( int i = 0; i < npc->recolor_count; i++ )
    {
        p2_12(buffer, npc->recolor_to_find[i]);
        p2_12(buffer, npc->recolor_to_replace[i]);
    }
}

static bool
npc_retexture_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    int length = g1(buffer);
    npc->retexture_to_find = npc_alloc_array(length, sizeof(int));
    npc->retexture_to_replace = npc_alloc_array(length, sizeof(int));
    npc->retexture_count = length;
    for( int idx = 0; idx < length; ++idx )
    {
        npc->retexture_to_find[idx] = g2_12(buffer);
        npc->retexture_to_replace[idx] = g2_12(buffer);
    }
    return true;
}

static void
npc_retexture_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, RETEXTURE) )
        return;
    assert(npc->retexture_count == 0 || npc->retexture_to_find);
    assert(npc->retexture_count == 0 || npc->retexture_to_replace);
    p1(buffer, row->code);
    p1(buffer, npc->retexture_count);
    for( int i = 0; i < npc->retexture_count; i++ )
    {
        p2_12(buffer, npc->retexture_to_find[i]);
        p2_12(buffer, npc->retexture_to_replace[i]);
    }
}

/* ---- head icons (102) -------------------------------------------------------- */

/* Before game rev 210, and in every RS2 layout: a single u16 sprite index. The
 * reference gates the bitfield on `(oldschool && revision >= 210)`. Neither
 * shape frees a previous opcode 102's arrays (as before). */
static bool
npc_head_icon_simple_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc->head_icon_archive_ids = npc_alloc_array(1, sizeof(int));
    npc->head_icon_sprite_index = npc_alloc_array(1, sizeof(short));
    npc->head_icon_count = 1;
    npc->head_icon_archive_ids[0] = -1;
    npc->head_icon_sprite_index[0] = (short)(g2_12(buffer));
    return true;
}

static void
npc_head_icon_simple_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, HEAD_ICONS) )
        return;
    assert(npc->head_icon_count == 0 || npc->head_icon_archive_ids);
    assert(npc->head_icon_count == 0 || npc->head_icon_sprite_index);
    p1(buffer, row->code);
    p2_12(buffer, npc->head_icon_count > 0 ? (int)(uint16_t)npc->head_icon_sprite_index[0] : 0);
}

/* From game rev 210 (OldSchool): a bitfield, then a bigsmart archive id and a
 * ushortsmart sprite index (+1) per set bit. */
static bool
npc_head_icon_bitfield_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    int bitfield = g1(buffer);
    int len = 0;
    for( int var5 = bitfield; var5 != 0; var5 >>= 1 )
        ++len;

    npc->head_icon_archive_ids = npc_alloc_array(len, sizeof(int));
    npc->head_icon_sprite_index = npc_alloc_array(len, sizeof(short));
    npc->head_icon_count = len;

    for( int i = 0; i < len; i++ )
    {
        if( (bitfield & (1 << i)) == 0 )
        {
            npc->head_icon_archive_ids[i] = -1;
            npc->head_icon_sprite_index[i] = -1;
        }
        else
        {
            npc->head_icon_archive_ids[i] = gsmart2or4null(buffer);
            npc->head_icon_sprite_index[i] = gsmart1or2(buffer) - 1;
        }
    }
    return true;
}

static void
npc_head_icon_bitfield_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, HEAD_ICONS) )
        return;
    assert(npc->head_icon_count == 0 || npc->head_icon_archive_ids);
    assert(npc->head_icon_count == 0 || npc->head_icon_sprite_index);

    int bitfield = 0;
    for( int i = 0; i < npc->head_icon_count && i < 32; i++ )
    {
        if( npc->head_icon_archive_ids[i] != -1 )
            bitfield |= (1 << i);
    }

    p1(buffer, row->code);
    p1(buffer, bitfield);
    for( int i = 0; i < npc->head_icon_count; i++ )
    {
        if( (bitfield & (1 << i)) == 0 )
            continue;
        psmart2or4null(buffer, npc->head_icon_archive_ids[i]);
        psmart1or2(buffer, (int)npc->head_icon_sprite_index[i] + 1);
    }
}

/* ---- multi-npc (106 / 118) ------------------------------------------------- */

/* The varbit/varp pair and `length + 1` ids; `configs` holds them plus one
 * trailing slot: -1 for 106, the extra value for 118. Neither frees a previous
 * list (as before). */
static void
npc_multi_read(
    struct RSCache_Dat2ConfigNpc* npc,
    struct RSCache_Buffer* buffer,
    bool trailing)
{
    npc->varbit_id = g2_12(buffer);
    if( npc->varbit_id == 0xFFFF )
        npc->varbit_id = -1;

    npc->varp_index = g2_12(buffer);
    if( npc->varp_index == 0xFFFF )
        npc->varp_index = -1;

    int var = -1;
    if( trailing )
    {
        var = g2_12(buffer);
        if( var == 0xFFFF )
            var = -1;
    }

    int length = g1(buffer);
    npc->configs = npc_alloc_array(length + 2, sizeof(int));
    npc->configs_count = length + 2;

    for( int idx = 0; idx <= length; ++idx )
    {
        npc->configs[idx] = g2_12(buffer);
        if( npc->configs[idx] == 0xFFFF )
            npc->configs[idx] = -1;
    }

    npc->configs[length + 1] = var;
}

static bool
npc_multi106_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    npc_multi_read(NPCF_DEF(record), buffer, false);
    return true;
}

static bool
npc_multi118_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    npc_multi_read(NPCF_DEF(record), buffer, true);
    return true;
}

/*
 * Both 106 and 118 state MULTI; one put writes whichever the record needs
 * (rule 3): 106 when the trailing slot is -1, 118 otherwise -- so a 118 whose
 * trailing value is 0xFFFF comes back as 106 (the two read identically). It
 * sits on the 106 row and writes 118 by number; the 118 row is decode-only.
 */
static void
npc_multi_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    (void)row;
    if( !NPCF_HAS(npc, MULTI) )
        return;
    assert(npc->configs);
    assert(npc->configs_count >= 2);
    int trailing = npc->configs[npc->configs_count - 1];
    int listed = npc->configs_count - 1; /* entries the loop wrote, i.e. length+1 */

    p1(buffer, trailing == -1 ? 106 : 118);
    p2_12(buffer, npc->varbit_id == -1 ? 0xFFFF : npc->varbit_id);
    p2_12(buffer, npc->varp_index == -1 ? 0xFFFF : npc->varp_index);
    if( trailing != -1 )
        p2_12(buffer, trailing);
    p1(buffer, listed - 1); /* the wire length is one less than entries written */
    for( int i = 0; i < listed; i++ )
        p2_12(buffer, npc->configs[i] == -1 ? 0xFFFF : npc->configs[i]);
}

/* ---- movement sounds (134) ------------------------------------------------- */

/* Idle, crawl, walk, run, then an audible radius; 65535 is "no sound" and is
 * stored as -1. Also npc_rs2_v2's 0x86. */
static bool
npc_movement_sounds_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc->sound_idle = g2_12(buffer);
    npc->sound_crawl = g2_12(buffer);
    npc->sound_walk = g2_12(buffer);
    npc->sound_run = g2_12(buffer);
    npc->sound_radius = g1(buffer);
    if( npc->sound_idle == 65535 )
        npc->sound_idle = -1;
    if( npc->sound_crawl == 65535 )
        npc->sound_crawl = -1;
    if( npc->sound_walk == 65535 )
        npc->sound_walk = -1;
    if( npc->sound_run == 65535 )
        npc->sound_run = -1;
    return true;
}

static void
npc_movement_sounds_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, MOVEMENT_SOUNDS) )
        return;
    p1(buffer, row->code);
    p2_12(buffer, npc->sound_idle < 0 ? 0xFFFF : npc->sound_idle);
    p2_12(buffer, npc->sound_crawl < 0 ? 0xFFFF : npc->sound_crawl);
    p2_12(buffer, npc->sound_walk < 0 ? 0xFFFF : npc->sound_walk);
    p2_12(buffer, npc->sound_run < 0 ? 0xFFFF : npc->sound_run);
    p1(buffer, npc->sound_radius);
}

/* ---- params (249) and entity ops (251..253) ------------------------------ */

static bool
npc_params_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    gparams(buffer, &NPCF_DEF(record)->params);
    return true;
}

static void
npc_params_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, PARAMS) )
        return;
    p1(buffer, row->code);
    pparams(buffer, &npc->params);
}

static bool
npc_sub_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeSubOp(&NPCF_DEF(record)->entity_ops, buffer);
    return true;
}

static bool
npc_cond_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondOp(&NPCF_DEF(record)->entity_ops, buffer);
    return true;
}

static bool
npc_cond_sub_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondSubOp(&NPCF_DEF(record)->entity_ops, buffer);
    return true;
}

/* One opcode per entry, so a present list is never empty on the wire. The
 * group (plain ops 30.. from `entity_ops.ops`, then every 251, 252, 253) is
 * written by one encode-only PUT row (rule 4) when any of the three lists is
 * stated; the 251..253 rows are decode-only. */
static void
npc_entity_ops_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    (void)row;
    if( !NPCF_HAS(npc, SUB_OPS) && !NPCF_HAS(npc, COND_OPS) && !NPCF_HAS(npc, COND_SUB_OPS) )
        return;
    RSCache_EntityOpsEncode(&npc->entity_ops, buffer, 30, 251, 252, 253);
}

/* ---- consumed, not stored ----------------------------------------------------
 *
 * Opcodes the decoder reads at the right width and drops (shadow colours,
 * cursors, sound ids, login-screen props, ...): every 643 npc record uses at
 * least one of them. Widths are NpcType.decodeOpcode's. No put: the type is
 * lossy for them. */

static bool
npc_consume_none_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    (void)state;
    return true;
}

static bool
npc_consume_g1_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g1(buffer);
    return true;
}

static bool
npc_consume_g2_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g2_12(buffer);
    return true;
}

static bool
npc_consume_2g1_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g1(buffer);
    g1(buffer);
    return true;
}

static bool
npc_consume_2g2_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g2_12(buffer);
    g2_12(buffer);
    return true;
}

/* 135 / 136: cursor op + cursor. */
static bool
npc_consume_g1_g2_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g1(buffer);
    g2_12(buffer);
    return true;
}

/* 155: four signed bytes. */
static bool
npc_consume_4g1b_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g1s(buffer);
    g1s(buffer);
    g1s(buffer);
    g1s(buffer);
    return true;
}

/* 121: per-model translation: a count, then for each the model index and a
 * signed xyz offset. */
static bool
npc_consume_translations_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int count = g1(buffer);
    for( int idx = 0; idx < count; idx++ )
    {
        g1(buffer);
        g1s(buffer);
        g1s(buffer);
        g1s(buffer);
    }
    return true;
}

/* 160: a u8-counted u16 list. */
static bool
npc_consume_u16_list_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int count = g1(buffer);
    for( int idx = 0; idx < count; idx++ )
        g2_12(buffer);
    return true;
}

/* 150..154: members-only ops. The reference reads the string and discards it
 * unless the account is a member, which this decoder has no notion of: only
 * the bytes are consumed. A missing terminator rejects, leaving `_consumed` at
 * the end of the buffer. */
static bool
npc_consume_members_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    while( buffer->position < buffer->size && buffer->data[buffer->position] != '\0' )
        buffer->position++;
    if( buffer->position >= buffer->size )
    {
        NPCF_DEF(record)->_consumed = (int)buffer->position;
        return false;
    }
    buffer->position++; /* the terminator */
    return true;
}
