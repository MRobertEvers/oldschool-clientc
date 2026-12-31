/*
 * Parts of the dat2 npc forms (npc_osrs_v1..v9, npc_rs2_v1..v2): one
 * `get`/`put` per opcode MEANING over `struct RSCache_Dat2ConfigNpc`, listed by
 * every form whose layout has that meaning.
 *
 * The bodies were lifted from the pre-forms decoder/encoder (dat2_config_npc.c
 * at 7e3e560b); test/test_npc_forms.c compares them against a verbatim copy of
 * that code. Where the old code was wrong the parts no longer reproduce it, and
 * each such place names its bug id (N2..N7 and later; test/test_npc_fixes.c
 * covers each, and the oracle test carves a named exemption):
 *
 *  - a repeated opcode frees what the earlier one allocated (N4);
 *  - opcodes the record has no member for are kept whole in `raw_ops` and
 *    written back (N3, N7), instead of being read and dropped;
 *  - each form's encode_check refuses a value its layout cannot carry (N2, N5,
 *    N7) instead of writing bytes the layout's own decoder misreads.
 *
 * Every `put` tests the record's presence bit for its own field(s) and writes
 * nothing when the field was not stated.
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

/* A decode starts from an empty record: the readers free what a repeated
 * opcode replaces (N4), so a record that held stale pointers would have them
 * freed. Its callers allocate zeroed; this makes a stack record safe too. */
static void
npc_dat2_init(void* record)
{
    memset(record, 0, sizeof(struct RSCache_Dat2ConfigNpc));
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
    {
        buffer->short_read = true; /* D1: a truncated record */
        return false;
    }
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
 * log lines. Replaces a list an earlier 1 or 61 allocated (N4: it leaked). */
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
        buffer->short_read = true; /* D1: a truncated record */
        return false;
    }
    int length = g1(buffer);
    RSCACHE_FREE(npc->models);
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
            buffer->short_read = true; /* D1: a truncated record */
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

/* Opcode 60: u8 count, u16 ids; replaces the list (N4: it leaked). */
static bool
npc_chatheads_u16_get(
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
 * A layout without the rev-237 int ids (every form before npc_osrs_v8, and
 * npc_rs2_v1) writes the u16 list and nothing else. The old encoder wrote the
 * wide opcode 61 / 62 there when an id did not fit -- an opcode those layouts
 * cannot decode (N2). Their encode_check now refuses such a record, so the
 * narrow put only ever sees ids that fit. From npc_osrs_v8 the wide put is
 * unconditional.
 */
static void
npc_models_narrow_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, MODELS) )
        return;
    assert(npc_ids_fit_u16(npc->models, npc->models_count));
    npc_ids_put(buffer, row->code, npc->models, npc->models_count, false);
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
    if( !NPCF_HAS(npc, CHATHEADS) )
        return;
    assert(npc_ids_fit_u16(npc->chathead_models, npc->chathead_models_count));
    npc_ids_put(buffer, row->code, npc->chathead_models, npc->chathead_models_count, false);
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

/* ---- seq ids in a wide set with `seq` (docs/PACK_REVCONFIG.md) ----------------
 *
 * Four bytes, -1 none. The narrow layouts keep a u16 whose 65535 is none and
 * hold that value as read; written wide it is -1, so "none" stays none. */
static int
npc_seq_g4(struct RSCache_Buffer* buffer)
{
    return g4_1234(buffer);
}

static void
npc_seq_p4(
    struct RSCache_Buffer* buffer,
    int seq)
{
    p4_1234(buffer, seq == 65535 ? -1 : seq);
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
NPCF_SCALAR(ready_anim_i32, standing_animation, READY_ANIM, npc_seq_g4, npc_seq_p4)
NPCF_SCALAR(idle_left_anim_i32, idle_rotate_left_animation, IDLE_LEFT_ANIM, npc_seq_g4, npc_seq_p4)
NPCF_SCALAR(idle_right_anim_i32, idle_rotate_right_animation, IDLE_RIGHT_ANIM, npc_seq_g4,
            npc_seq_p4)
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
/* Opcode 111 from rev 233: renderPriority = 2. Its put is below: 99 and 111
 * write one member, and the later one on the wire wins. */
static bool
npc_render_priority_high_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)buffer;
    (void)state;
    npc->render_priority = 2;
    npc->has_render_priority = true;
    return true;
}
/* 122 / 123: flags in OldSchool (u16 payloads in RS2: npc_consume_g2_get). */
NPCF_FLAG(pet, PET, npc->is_pet = true)
NPCF_FLAG(low_priority_ops, LOW_PRIORITY_OPS, npc->low_priority_follower_ops = true)
NPCF_FLAG(unknown129, UNKNOWN129, npc->unknown1 = true)
NPCF_FLAG(idle_anim_restart, IDLE_ANIM_RESTART, npc->idle_anim_restart = true)
NPCF_FLAG(hide_for_overlap, HIDE_FOR_OVERLAP, npc->can_hide_for_overlap = true)
NPCF_FLAG(zbuf_off, ZBUF_OFF, npc->zbuf = false)

#undef NPCF_FLAG

/* From rev 233, where 99 (priority 1) and 111 (priority 2) both state
 * `render_priority`: a record that stated both holds the value of the one it
 * read last. Written in table order (99 first), one whose value is 1 would
 * come back as 2; so then 111 goes first and 99 after it, both from 111's
 * row, and 99's row writes nothing. */
static bool
npc_render_priority_99_last(const struct RSCache_Dat2ConfigNpc* npc)
{
    return NPCF_HAS(npc, RENDER_PRIORITY) && NPCF_HAS(npc, RENDER_PRIORITY_HIGH) &&
           npc->render_priority == 1;
}

static void
npc_render_priority_pair_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( NPCF_HAS(npc, RENDER_PRIORITY) && !npc_render_priority_99_last(npc) )
        p1(buffer, row->code);
}

static void
npc_render_priority_high_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, RENDER_PRIORITY_HIGH) )
        return;
    p1(buffer, row->code);
    if( npc_render_priority_99_last(npc) )
        p1(buffer, 99);
}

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

static void
npc_turns_i32_put(
    struct RSCache_Buffer* buffer,
    int code,
    int forward,
    int back,
    int left,
    int right)
{
    p1(buffer, code);
    npc_seq_p4(buffer, forward);
    npc_seq_p4(buffer, back);
    npc_seq_p4(buffer, left);
    npc_seq_p4(buffer, right);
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

/* The same, seq ids four bytes (npc_seq_g4 / npc_seq_p4). */
static bool
npc_walk_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    NPCF_DEF(record)->walking_animation = npc_seq_g4(buffer);
    return true;
}

static void
npc_walk_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( NPCF_HAS(npc, WALK_TURN_ANIMS) || !NPCF_HAS(npc, WALK_ANIM) )
        return;
    p1(buffer, row->code);
    npc_seq_p4(buffer, npc->walking_animation);
}

static bool
npc_walk_turns_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc->walking_animation = npc_seq_g4(buffer);
    npc->rotate180_animation = npc_seq_g4(buffer);
    npc->rotate_left_animation = npc_seq_g4(buffer);
    npc->rotate_right_animation = npc_seq_g4(buffer);
    NPCF_SET(npc, WALK_ANIM);
    return true;
}

static void
npc_walk_turns_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, WALK_TURN_ANIMS) )
        return;
    npc_turns_i32_put(
        buffer,
        row->code,
        npc->walking_animation,
        npc->rotate180_animation,
        npc->rotate_left_animation,
        npc->rotate_right_animation);
}

static bool
npc_run_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    NPCF_DEF(record)->run_animation = npc_seq_g4(buffer);
    return true;
}

static void
npc_run_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( NPCF_HAS(npc, RUN_TURN_ANIMS) || !NPCF_HAS(npc, RUN_ANIM) )
        return;
    p1(buffer, row->code);
    npc_seq_p4(buffer, npc->run_animation);
}

static bool
npc_run_turns_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc->run_animation = npc_seq_g4(buffer);
    npc->run_rotate180_animation = npc_seq_g4(buffer);
    npc->run_rotate_left_animation = npc_seq_g4(buffer);
    npc->run_rotate_right_animation = npc_seq_g4(buffer);
    NPCF_SET(npc, RUN_ANIM);
    return true;
}

static void
npc_run_turns_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, RUN_TURN_ANIMS) )
        return;
    npc_turns_i32_put(
        buffer,
        row->code,
        npc->run_animation,
        npc->run_rotate180_animation,
        npc->run_rotate_left_animation,
        npc->run_rotate_right_animation);
}

static bool
npc_crawl_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    NPCF_DEF(record)->crawl_animation = npc_seq_g4(buffer);
    return true;
}

static void
npc_crawl_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( NPCF_HAS(npc, CRAWL_TURN_ANIMS) || !NPCF_HAS(npc, CRAWL_ANIM) )
        return;
    p1(buffer, row->code);
    npc_seq_p4(buffer, npc->crawl_animation);
}

static bool
npc_crawl_turns_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    npc->crawl_animation = npc_seq_g4(buffer);
    npc->crawl_rotate180_animation = npc_seq_g4(buffer);
    npc->crawl_rotate_left_animation = npc_seq_g4(buffer);
    npc->crawl_rotate_right_animation = npc_seq_g4(buffer);
    NPCF_SET(npc, CRAWL_ANIM);
    return true;
}

static void
npc_crawl_turns_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, CRAWL_TURN_ANIMS) )
        return;
    npc_turns_i32_put(
        buffer,
        row->code,
        npc->crawl_animation,
        npc->crawl_rotate180_animation,
        npc->crawl_rotate_left_animation,
        npc->crawl_rotate_right_animation);
}

/* ---- recolour / retexture pairs (40 / 41) ----------------------------------- */

/* Each replaces the list an earlier opcode allocated (N4: they leaked). */
static bool
npc_recolor_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    int length = g1(buffer);
    RSCACHE_FREE(npc->recolor_to_find);
    RSCACHE_FREE(npc->recolor_to_replace);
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
    RSCACHE_FREE(npc->retexture_to_find);
    RSCACHE_FREE(npc->retexture_to_replace);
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
 * reference gates the bitfield on `(oldschool && revision >= 210)`. Both
 * shapes replace a previous opcode 102's arrays (N4: they leaked). */
static bool
npc_head_icon_simple_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigNpc* npc = NPCF_DEF(record);
    (void)state;
    RSCACHE_FREE(npc->head_icon_archive_ids);
    RSCACHE_FREE(npc->head_icon_sprite_index);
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
    /* The encode_check holds the record to the one shape this reads back as:
     * a single sprite and no archive (N5). */
    assert(npc->head_icon_count == 1);
    assert(npc->head_icon_archive_ids);
    assert(npc->head_icon_sprite_index);
    p1(buffer, row->code);
    p2_12(buffer, (int)(uint16_t)npc->head_icon_sprite_index[0]);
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

    RSCACHE_FREE(npc->head_icon_archive_ids);
    RSCACHE_FREE(npc->head_icon_sprite_index);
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
    /* One byte of bits (N5: the encode_check refuses more than 8 slots). */
    assert(npc->head_icon_count <= 8);

    /* A slot is written when it holds anything: an archive, or a sprite with
     * no archive (the decoder reads a set bit whose archive is the null smart
     * that way). The last slot is always written, since the decoder sizes the
     * list by the highest set bit; the old encoder set a bit only for an
     * archive, so such slots, and the list's length, did not come back. */
    int bitfield = 0;
    for( int i = 0; i < npc->head_icon_count; i++ )
    {
        if( npc->head_icon_archive_ids[i] != -1 || npc->head_icon_sprite_index[i] != -1 ||
            i == npc->head_icon_count - 1 )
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
 * trailing slot: -1 for 106, the extra value for 118. Replaces a previous
 * list (N4: it leaked). */
static void
npc_multi_read(
    struct RSCache_Dat2ConfigNpc* npc,
    struct RSCache_Buffer* buffer,
    bool trailing,
    bool wide /* var and npc ids i32, -1 none (npc_osrs_wide_v3) */)
{
    enum RSCache_VarIdWidth var_width = wide ? RSCACHE_VAR_ID_I32 : RSCACHE_VAR_ID_U16;

    npc->varbit_id = RSCache_VarIdGet(buffer, var_width);
    npc->varp_index = RSCache_VarIdGet(buffer, var_width);

    int var = -1;
    if( trailing && wide )
        var = (int)g4_1234(buffer);
    else if( trailing )
    {
        var = g2_12(buffer);
        if( var == 0xFFFF )
            var = -1;
    }

    int length = g1(buffer);
    RSCACHE_FREE(npc->configs);
    npc->configs = npc_alloc_array(length + 2, sizeof(int));
    npc->configs_count = length + 2;

    for( int idx = 0; idx <= length; ++idx )
    {
        if( wide )
        {
            npc->configs[idx] = (int)g4_1234(buffer);
            continue;
        }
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
    npc_multi_read(NPCF_DEF(record), buffer, false, false);
    return true;
}

static bool
npc_multi118_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    npc_multi_read(NPCF_DEF(record), buffer, true, false);
    return true;
}

/* Wide ids (docs/PACK_REVCONFIG.md, "Wide ids on the client"): 106 / 118
 * with four-byte varbit, varp and npc ids, -1 none. */
static bool
npc_multi106_wide_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    npc_multi_read(NPCF_DEF(record), buffer, false, true);
    return true;
}

static bool
npc_multi118_wide_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    npc_multi_read(NPCF_DEF(record), buffer, true, true);
    return true;
}

/*
 * Both 106 and 118 state MULTI; one put writes whichever the record needs
 * (rule 3): 106 when the trailing slot is -1, 118 otherwise -- so a 118 whose
 * trailing value is 0xFFFF comes back as 106 (the two read identically). It
 * sits on the 106 row and writes 118 by number; the 118 row is decode-only.
 */
static void
npc_multi_write(
    const struct RSCache_Dat2ConfigNpc* npc,
    struct RSCache_Buffer* buffer,
    bool wide)
{
    if( !NPCF_HAS(npc, MULTI) )
        return;
    assert(npc->configs);
    assert(npc->configs_count >= 2);
    int trailing = npc->configs[npc->configs_count - 1];
    int listed = npc->configs_count - 1; /* entries the loop wrote, i.e. length+1 */

    p1(buffer, trailing == -1 ? 106 : 118);
    enum RSCache_VarIdWidth var_width = wide ? RSCACHE_VAR_ID_I32 : RSCACHE_VAR_ID_U16;
    RSCache_VarIdPut(buffer, var_width, npc->varbit_id);
    RSCache_VarIdPut(buffer, var_width, npc->varp_index);
    if( trailing != -1 && wide )
        p4_1234(buffer, trailing);
    else if( trailing != -1 )
        p2_12(buffer, trailing);
    p1(buffer, listed - 1); /* the wire length is one less than entries written */
    for( int i = 0; i < listed; i++ )
    {
        if( wide )
            p4_1234(buffer, npc->configs[i]);
        else
            p2_12(buffer, npc->configs[i] == -1 ? 0xFFFF : npc->configs[i]);
    }
}

static void
npc_multi_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    npc_multi_write(NPCF_CDEF(record), buffer, false);
}

static void
npc_multi_wide_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    npc_multi_write(NPCF_CDEF(record), buffer, true);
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

static void
npc_params_release(struct RSCache_Params* params)
{
    for( int i = 0; i < params->count; i++ )
        RSCACHE_FREE(params->values[i]);
    RSCACHE_FREE(params->keys);
    RSCACHE_FREE(params->values);
    RSCACHE_FREE(params->kinds);
    memset(params, 0, sizeof(*params));
}

/* A repeated 249 replaces the map; the earlier one is freed first (N4: gparams
 * overwrites the arrays without freeing them). A 249 with no byte after it
 * reads nothing and leaves the map as it was, as gparams does (the record then
 * ends short of a terminator). A map that runs out part way is dropped by
 * gparams without latching a short read, so its count says so: a truncated
 * map rejects the record instead of reading as an empty one. */
static bool
npc_params_read(
    void* record,
    struct RSCache_Buffer* buffer,
    enum RSCache_ParamKey key_width)
{
    /* -1: no byte left; gparams only logs, and the record ends there. */
    int length = RSCache_BufferRemaining(buffer) > 0 ? buffer->data[buffer->position] : -1;
    if( length >= 0 )
        npc_params_release(&NPCF_DEF(record)->params);
    gparams(buffer, &NPCF_DEF(record)->params, key_width);
    return length < 0 || NPCF_DEF(record)->params.count == length;
}

static void
npc_params_write(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row,
    enum RSCache_ParamKey key_width)
{
    const struct RSCache_Dat2ConfigNpc* npc = NPCF_CDEF(record);
    if( !NPCF_HAS(npc, PARAMS) )
        return;
    p1(buffer, row->code);
    pparams(buffer, &npc->params, key_width);
}

/* 3-byte keys: every Jagex layout. */
static bool
npc_params_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return npc_params_read(record, buffer, RSCACHE_PARAM_KEY_U24);
}

static void
npc_params_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    npc_params_write(record, buffer, row, RSCACHE_PARAM_KEY_U24);
}

/* 4-byte keys: the forms of a wide set with `param`, and the server's bodies
 * (npc_osrs_param_v1, npc_osrs_wide_param_v3). */
static bool
npc_params_u32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return npc_params_read(record, buffer, RSCACHE_PARAM_KEY_U32);
}

static void
npc_params_u32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    npc_params_write(record, buffer, row, RSCACHE_PARAM_KEY_U32);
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
    RSCache_EntityOpsDecodeCondOp(&NPCF_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_U16);
    return true;
}

static bool
npc_cond_sub_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondSubOp(&NPCF_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_U16);
    return true;
}

/* Wide varp and varbit ids (docs/PACK_REVCONFIG.md): 252 / 253 with four-byte
 * var ids, -1 none. */
static bool
npc_cond_op_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondOp(&NPCF_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_I32);
    return true;
}

static bool
npc_cond_sub_op_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondSubOp(&NPCF_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_I32);
    return true;
}

/* One opcode per entry, so a present list is never empty on the wire. The
 * group (plain ops 30.. from `entity_ops.ops`, then every 251, 252, 253) is
 * written by one encode-only PUT row (rule 4) when any of the three lists is
 * stated; the 251..253 rows are decode-only. */
static void
npc_entity_ops_write(
    const struct RSCache_Dat2ConfigNpc* npc,
    struct RSCache_Buffer* buffer,
    enum RSCache_VarIdWidth var_width)
{
    if( !NPCF_HAS(npc, SUB_OPS) && !NPCF_HAS(npc, COND_OPS) && !NPCF_HAS(npc, COND_SUB_OPS) )
        return;
    RSCache_EntityOpsEncode(&npc->entity_ops, buffer, 30, 251, 252, 253, var_width);
}

static void
npc_entity_ops_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    npc_entity_ops_write(NPCF_CDEF(record), buffer, RSCACHE_VAR_ID_U16);
}

static void
npc_entity_ops_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    npc_entity_ops_write(NPCF_CDEF(record), buffer, RSCACHE_VAR_ID_I32);
}

/* ---- opcodes kept as raw payload bytes ------------------------------------
 *
 * Opcodes the record has no member for (shadow colours, cursors, sound ids,
 * login-screen props, the members-only ops, RS2's 114/115/122/123, 145/146
 * before rev 235, ...): every 643 npc record uses at least one. They used to be
 * read at the right width and dropped, so such a record could not be written
 * back (N3, N7). Each reader below still reads the payload at its width (widths
 * are NpcType.decodeOpcode's) -- that is what keeps the record aligned -- and
 * then keeps the bytes it read in `raw_ops` under the code; the put writes
 * them back at the row's place. A code stated twice keeps the last payload (as
 * every typed field does). A read that ran past the end of the bytes keeps
 * nothing: the record is truncated.
 */

static struct RSCache_Dat2ConfigNpcRawOp*
npc_raw_find(
    const struct RSCache_Dat2ConfigNpcRawOps* raw,
    int code)
{
    for( int i = 0; i < raw->count; i++ )
    {
        if( raw->ops[i].code == code )
            return &raw->ops[i];
    }
    return NULL;
}

static bool
npc_raw_keep(
    struct RSCache_Dat2ConfigNpc* npc,
    const struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state,
    uint32_t start)
{
    struct RSCache_Dat2ConfigNpcRawOps* raw = &npc->raw_ops;
    if( RSCache_BufferShortRead(buffer) )
        return true;
    assert(buffer->position >= start);
    int size = (int)(buffer->position - start);

    struct RSCache_Dat2ConfigNpcRawOp* op = npc_raw_find(raw, state->code);
    if( !op )
    {
        struct RSCache_Dat2ConfigNpcRawOp* grown =
            RSCACHE_REALLOC(raw->ops, (size_t)(raw->count + 1) * sizeof(*grown));
        assert(grown);
        raw->ops = grown;
        op = &raw->ops[raw->count++];
        op->code = state->code;
        op->size = 0;
        op->bytes = NULL;
    }
    RSCACHE_FREE(op->bytes);
    op->bytes = NULL;
    op->size = size;
    if( size > 0 )
    {
        op->bytes = RSCACHE_MALLOC((size_t)size);
        assert(op->bytes);
        memcpy(op->bytes, buffer->data + start, (size_t)size);
    }
    return true;
}

/* Every row whose get is one of the readers below: writes the kept payload, if
 * the record has one for this code. Offered unconditionally (no field). */
static void
npc_raw_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigNpcRawOp* op = npc_raw_find(&NPCF_CDEF(record)->raw_ops, row->code);
    if( !op )
        return;
    p1(buffer, row->code);
    if( op->size > 0 )
        pdata(buffer, op->bytes, (uint32_t)op->size);
}

/* The readers. Each names what its payload is. */
#define NPC_RAW(NAME, READ)                                                                        \
    static bool npc_raw_##NAME##_get(                                                              \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        uint32_t start = buffer->position;                                                         \
        READ;                                                                                      \
        return npc_raw_keep(NPCF_DEF(record), buffer, state, start);                               \
    }

/* A bare flag. */
NPC_RAW(none, (void)0)
NPC_RAW(u8, g1(buffer))
NPC_RAW(u16, g2_12(buffer))
NPC_RAW(2u8, (g1(buffer), g1(buffer)))
NPC_RAW(2u16, (g2_12(buffer), g2_12(buffer)))
/* 135 / 136: cursor op + cursor. */
NPC_RAW(u8_u16, (g1(buffer), g2_12(buffer)))
/* 155: four signed bytes. */
NPC_RAW(4u8, (g1(buffer), g1(buffer), g1(buffer), g1(buffer)))
/* 121: per-model translation: a count, then for each the model index and a
 * signed xyz offset. */
NPC_RAW(translations, {
    int count = g1(buffer);
    for( int idx = 0; idx < count; idx++ )
    {
        g1(buffer);
        g1(buffer);
        g1(buffer);
        g1(buffer);
    }
})
/* 160: a u8-counted u16 list. */
NPC_RAW(u8_u16s, {
    int count = g1(buffer);
    for( int idx = 0; idx < count; idx++ )
        g2_12(buffer);
})
/* Build 669 0x11: four shorts. */
NPC_RAW(4u16, (g2_12(buffer), g2_12(buffer), g2_12(buffer), g2_12(buffer)))
/* Build 669 0x78. */
NPC_RAW(3u16_u8, (g2_12(buffer), g2_12(buffer), g2_12(buffer), g1(buffer)))
/* Build 669 0xB5. */
NPC_RAW(u16_u8, (g2_12(buffer), g1(buffer)))
/* Build 669 0x8A: army icon, a varshort (one byte or two). */
NPC_RAW(smart, gsmart1or2(buffer))
/* Build 669 0xB3: six varshorts. */
NPC_RAW(6smart, {
    for( int i = 0; i < 6; i++ )
        gsmart1or2(buffer);
})
/* Build 669 0x79: per-model translations, four bytes each, short-smart count. */
NPC_RAW(smart_u32s, {
    int length = gsmart1or2(buffer);
    for( int i = 0; i < length; i++ )
        g4_1234(buffer);
})
/* Build 669 0xA0: quest ids, short-smart count. */
NPC_RAW(smart_u16s, {
    int length = gsmart1or2(buffer);
    for( int i = 0; i < length; i++ )
        g2_12(buffer);
})
/* Build 669 0x2A: recolour palette, a short-smart-counted byte list. */
NPC_RAW(smart_u8s, {
    int length = gsmart1or2(buffer);
    for( int i = 0; i < length; i++ )
        g1(buffer);
})
/* Build 669 0x96..0x9A: members-only ops, a string the reference discards
 * unless the account is a member. */
NPC_RAW(string, RSCACHE_FREE(gjstr(buffer)))

#undef NPC_RAW

/* 150..154 before build 669: members-only ops. The reference reads the string
 * and discards it unless the account is a member, which this decoder has no
 * notion of: the bytes are kept. A missing terminator rejects, leaving
 * `_consumed` at the end of the buffer. */
static bool
npc_raw_members_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    uint32_t start = buffer->position;
    while( buffer->position < buffer->size && buffer->data[buffer->position] != '\0' )
        buffer->position++;
    if( buffer->position >= buffer->size )
    {
        /* D1: no terminator before the end is a truncated record -- a short
         * read, which the driver rewinds (`_consumed` 0). It used to leave
         * `_consumed` at the end of the buffer, which read as complete. */
        buffer->short_read = true;
        return false;
    }
    buffer->position++; /* the terminator */
    return npc_raw_keep(NPCF_DEF(record), buffer, state, start);
}

/* Release the kept payloads and leave the list empty. */
static void
npc_raw_release(struct RSCache_Dat2ConfigNpcRawOps* raw)
{
    for( int i = 0; i < raw->count; i++ )
        RSCACHE_FREE(raw->ops[i].bytes);
    RSCACHE_FREE(raw->ops);
    raw->ops = NULL;
    raw->count = 0;
}

/* ---- encode checks: values a layout cannot carry ---------------------------- */

/*
 * What one layout can carry, for the values its puts write. A put writes a
 * stated field whatever its value; where the value does not fit, the bytes
 * would be misread by the layout's own decoder (or the buffer writer asserts),
 * so the layout's encode_check refuses the record first and the encode
 * returns 0. A field the layout has no opcode for at all is still left out, as
 * it always was -- except the overlap fields before rev 235 (N7), whose
 * opcodes those layouts do read, and drop.
 */
enum NpcIdShape
{
    NPC_IDS_U16,     /* 1 / 60: u8 count, u16 ids */
    NPC_IDS_I32,     /* 61 / 62: u8 count, i32 ids */
    NPC_IDS_VARUINT, /* build 669: short-smart count, varuint ids */
};

enum NpcHeadIconShape
{
    NPC_HEAD_ICON_SIMPLE,   /* one u16 sprite */
    NPC_HEAD_ICON_BITFIELD, /* rev 210: a byte of bits, an archive + sprite per bit */
};

enum NpcMultiShape
{
    NPC_MULTI_643,  /* 106 / 118: varbit, varp, [trailing], u8 length, length+1 ids */
    NPC_MULTI_B669, /* 0x6A / 0x76: u32, [u16], u8 count, ids, u32 */
    NPC_MULTI_WIDE, /* 106 / 118 with i32 var and npc ids (npc_osrs_wide_v3) */
};

struct NpcLayout
{
    const struct RSCache_OpForm* form;
    enum NpcIdShape ids;
    enum NpcHeadIconShape head_icon;
    enum NpcMultiShape multi;
    /* 40/41 count: a byte, or (build 669) a short smart. */
    int pair_count_max;
    /* Reads 145/146 but has no member for them (N7). */
    bool overlap_dropped;
};

static bool
npc_in(
    int value,
    int lo,
    int hi)
{
    return value >= lo && value <= hi;
}

/* Does the layout write this field at all? A row with a put for it. */
static bool
npc_form_writes(
    const struct RSCache_OpForm* form,
    int field)
{
    for( int i = 0; i < form->row_count; i++ )
    {
        if( form->rows[i].field == field && form->rows[i].put )
            return true;
    }
    return false;
}

static bool
npc_ids_check(
    enum NpcIdShape shape,
    const int* ids,
    int count)
{
    if( count < 0 || (count > 0 && !ids) )
        return false;
    if( shape == NPC_IDS_U16 )
        return count <= 255 && npc_ids_fit_u16(ids, count);
    if( shape == NPC_IDS_I32 )
        return count <= 255;
    if( count > 32767 )
        return false;
    for( int i = 0; i < count; i++ )
    {
        if( ids[i] < 0 )
            return false;
    }
    return true;
}

static bool
npc_pairs_check(
    int count,
    int max,
    const int* from,
    const int* to)
{
    return npc_in(count, 0, max) && (count == 0 || (from && to));
}

static bool
npc_head_icons_check(
    enum NpcHeadIconShape shape,
    const struct RSCache_Dat2ConfigNpc* npc)
{
    int count = npc->head_icon_count;
    if( count < 0 || (count > 0 && (!npc->head_icon_archive_ids || !npc->head_icon_sprite_index)) )
        return false;
    /* N5: the single-u16 shape reads back as exactly one sprite and no archive. */
    if( shape == NPC_HEAD_ICON_SIMPLE )
        return count == 1 && npc->head_icon_archive_ids[0] == -1;
    /* N5: one byte of bits. */
    if( count > 8 )
        return false;
    for( int i = 0; i < count; i++ )
    {
        if( npc->head_icon_archive_ids[i] < -1 )
            return false;
        /* psmart1or2 of sprite + 1. */
        if( !npc_in(npc->head_icon_sprite_index[i], -1, 32766) )
            return false;
    }
    return true;
}

static bool
npc_multi_check(
    enum NpcMultiShape shape,
    const struct RSCache_Dat2ConfigNpc* npc)
{
    if( shape == NPC_MULTI_B669 )
    {
        /* An empty list is a NULL `configs` (the reader allocates none). */
        if( !npc_in(npc->configs_count, 0, 255) || (npc->configs_count > 0 && !npc->configs) )
            return false;
        if( npc->morph_b669_has_extra && !npc_in(npc->morph_b669_extra, 0, 0xFFFF) )
            return false;
        for( int i = 0; i < npc->configs_count; i++ )
        {
            if( !npc_in(npc->configs[i], -1, 0xFFFE) )
                return false;
        }
        return true;
    }
    /* `length + 1` ids and the trailing slot; the wire length is a byte. */
    if( !npc->configs || !npc_in(npc->configs_count, 2, 257) )
        return false;
    enum RSCache_VarIdWidth var_width =
        shape == NPC_MULTI_WIDE ? RSCACHE_VAR_ID_I32 : RSCACHE_VAR_ID_U16;
    if( !RSCache_VarIdFits(var_width, npc->varbit_id) )
        return false;
    if( !RSCache_VarIdFits(var_width, npc->varp_index) )
        return false;
    for( int i = 0; i < npc->configs_count; i++ )
    {
        if( shape == NPC_MULTI_WIDE ? npc->configs[i] < -1 : !npc_in(npc->configs[i], -1, 0xFFFE) )
            return false;
    }
    return true;
}

/* The form's 249 row states its key width (npc_params_put: 3 bytes): a key it
 * cannot state refuses the record, as any other value the layout cannot
 * carry; Pparams' abort is never reached through Encode. */
static bool
npc_params_keys_fit(
    const struct RSCache_OpForm* form,
    const struct RSCache_Params* params)
{
    const struct RSCache_OpRow* row = RSCache_OpFormRow(form, 249);

    if( !row || row->put != npc_params_put )
        return true;
    for( int i = 0; i < params->count; i++ )
    {
        if( params->keys[i] < 0 || params->keys[i] > 0xFFFFFF )
            return false;
    }
    return true;
}

/* The var-id width of the form's entity-ops put (its 251 PUT row). */
static enum RSCache_VarIdWidth
npc_form_var_width(const struct RSCache_OpForm* form)
{
    for( int i = 0; i < form->row_count; i++ )
    {
        if( form->rows[i].put == npc_entity_ops_i32_put )
            return RSCACHE_VAR_ID_I32;
    }
    return RSCACHE_VAR_ID_U16;
}

static bool
npc_layout_check(
    const struct NpcLayout* layout,
    const struct RSCache_Dat2ConfigNpc* npc)
{
    if( !npc_encode_check_ranges(npc) )
        return false;
    if( NPCF_HAS(npc, PARAMS) && !npc_params_keys_fit(layout->form, &npc->params) )
        return false;

/* Stated, and written by this layout: only then does its value matter. */
#define NPC_WRITES(FIELD)                                                                          \
    (NPCF_HAS(npc, FIELD) && npc_form_writes(layout->form, RSCACHE_NPC_FIELD_##FIELD))

    /* N2: a wide id in a layout whose lists are u16 has no opcode to go in. */
    if( NPC_WRITES(MODELS) && !npc_ids_check(layout->ids, npc->models, npc->models_count) )
        return false;
    if( NPC_WRITES(CHATHEADS) &&
        !npc_ids_check(layout->ids, npc->chathead_models, npc->chathead_models_count) )
        return false;
    if( NPC_WRITES(RECOLOR) &&
        !npc_pairs_check(
            npc->recolor_count, layout->pair_count_max, npc->recolor_to_find, npc->recolor_to_replace) )
        return false;
    if( NPC_WRITES(RETEXTURE) &&
        !npc_pairs_check(
            npc->retexture_count,
            layout->pair_count_max,
            npc->retexture_to_find,
            npc->retexture_to_replace) )
        return false;
    if( NPC_WRITES(HEAD_ICONS) && !npc_head_icons_check(layout->head_icon, npc) )
        return false;
    if( NPC_WRITES(MULTI) && !npc_multi_check(layout->multi, npc) )
        return false;
    /* The conditional ops' varp and varbit at the width the form's put writes. */
    if( (NPCF_HAS(npc, COND_OPS) || NPCF_HAS(npc, COND_SUB_OPS)) &&
        !RSCache_EntityOpsVarIdsFit(&npc->entity_ops, npc_form_var_width(layout->form)) )
        return false;
    /* Byte-wide values (p1 / p1s assert out of range). */
    if( NPC_WRITES(SIZE) && !npc_in(npc->size, 0, 255) )
        return false;
    if( NPC_WRITES(AMBIENT) && !npc_in(npc->ambient, -128, 127) )
        return false;
    if( NPC_WRITES(CONTRAST) && !npc_in(npc->contrast / 5, -128, 127) )
        return false;
    if( NPC_WRITES(PARAMS) && !npc_in(npc->params.count, 0, 255) )
        return false;
    /* N7: these layouts read 145/146 and throw the value away; stating it is
     * asking for something the layout cannot hold. */
    if( layout->overlap_dropped && (NPCF_HAS(npc, HIDE_FOR_OVERLAP) || NPCF_HAS(npc, OVERLAP_TINT)) )
        return false;
#undef NPC_WRITES

    /* A kept payload is written only at a row that keeps payloads. */
    for( int i = 0; i < npc->raw_ops.count; i++ )
    {
        const struct RSCache_Dat2ConfigNpcRawOp* op = &npc->raw_ops.ops[i];
        if( op->code <= 0 || op->code > 255 )
            return false;
        const struct RSCache_OpRow* row = RSCache_OpFormRow(layout->form, op->code);
        if( !row || row->put != npc_raw_put )
            return false;
        if( op->size < 0 || (op->size > 0 && !op->bytes) )
            return false;
    }
    return true;
}

/* One check per layout: encode_check takes no form, so each names its own. */
#define NPC_LAYOUT_CHECK(FORM, ...)                                                                \
    extern const struct RSCache_OpForm FORM;                                                       \
    static bool FORM##_encode_check(const void* record)                                            \
    {                                                                                              \
        static const struct NpcLayout k_layout = { .form = &FORM, __VA_ARGS__ };                   \
        return npc_layout_check(&k_layout, NPCF_CDEF(record));                                     \
    }

#define NPC_643_SHAPES .multi = NPC_MULTI_643, .pair_count_max = 255

NPC_LAYOUT_CHECK(npc_osrs_v1, .ids = NPC_IDS_U16, .head_icon = NPC_HEAD_ICON_SIMPLE,
                 .overlap_dropped = true, NPC_643_SHAPES)
NPC_LAYOUT_CHECK(npc_osrs_v2, .ids = NPC_IDS_U16, .head_icon = NPC_HEAD_ICON_BITFIELD,
                 .overlap_dropped = true, NPC_643_SHAPES)
NPC_LAYOUT_CHECK(npc_osrs_v3, .ids = NPC_IDS_U16, .head_icon = NPC_HEAD_ICON_BITFIELD,
                 .overlap_dropped = true, NPC_643_SHAPES)
NPC_LAYOUT_CHECK(npc_osrs_v4, .ids = NPC_IDS_U16, .head_icon = NPC_HEAD_ICON_BITFIELD,
                 .overlap_dropped = true, NPC_643_SHAPES)
NPC_LAYOUT_CHECK(npc_osrs_v5, .ids = NPC_IDS_U16, .head_icon = NPC_HEAD_ICON_BITFIELD,
                 .overlap_dropped = true, NPC_643_SHAPES)
NPC_LAYOUT_CHECK(npc_osrs_v6, .ids = NPC_IDS_U16, .head_icon = NPC_HEAD_ICON_BITFIELD,
                 NPC_643_SHAPES)
NPC_LAYOUT_CHECK(npc_osrs_v7, .ids = NPC_IDS_U16, .head_icon = NPC_HEAD_ICON_BITFIELD,
                 NPC_643_SHAPES)
NPC_LAYOUT_CHECK(npc_osrs_v8, .ids = NPC_IDS_I32, .head_icon = NPC_HEAD_ICON_BITFIELD,
                 NPC_643_SHAPES)
NPC_LAYOUT_CHECK(npc_osrs_v9, .ids = NPC_IDS_I32, .head_icon = NPC_HEAD_ICON_BITFIELD,
                 NPC_643_SHAPES)
NPC_LAYOUT_CHECK(npc_osrs_wide_v3, .ids = NPC_IDS_I32, .head_icon = NPC_HEAD_ICON_BITFIELD,
                 .multi = NPC_MULTI_WIDE, .pair_count_max = 255)
NPC_LAYOUT_CHECK(npc_osrs_param_v1, .ids = NPC_IDS_I32, .head_icon = NPC_HEAD_ICON_BITFIELD,
                 NPC_643_SHAPES)
NPC_LAYOUT_CHECK(npc_osrs_wide_param_v3, .ids = NPC_IDS_I32, .head_icon = NPC_HEAD_ICON_BITFIELD,
                 .multi = NPC_MULTI_WIDE, .pair_count_max = 255)
NPC_LAYOUT_CHECK(npc_rs2_v1, .ids = NPC_IDS_U16, .head_icon = NPC_HEAD_ICON_SIMPLE,
                 .overlap_dropped = true, NPC_643_SHAPES)
NPC_LAYOUT_CHECK(npc_rs2_v2, .ids = NPC_IDS_VARUINT, .head_icon = NPC_HEAD_ICON_SIMPLE,
                 .multi = NPC_MULTI_B669, .pair_count_max = 32767, .overlap_dropped = false)

#undef NPC_643_SHAPES
#undef NPC_LAYOUT_CHECK
