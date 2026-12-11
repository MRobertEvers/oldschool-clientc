/*
 * Parts of the loc forms (loc_jag_v1, loc_osrs_v1..v4, loc_osrs_kronos_v1,
 * loc_rs2_v1..v3): one `get`/`put` per opcode MEANING over
 * `struct RSCache_Dat2ConfigLoc`, listed by every form whose layout has that
 * meaning. Where an era reads one opcode differently (93 is a contour mode
 * before OldSchool 220 and the sound fades from it; 1 and 5 are nested lists
 * in RS2 634+) those are two handlers, and each form lists the one it has.
 * Where an era only widens an id (727's big-smart ids) or changes a string
 * terminator (dat1's newline) those are two handlers as well: nothing here
 * reads a flag.
 *
 * The bodies were lifted from the pre-forms decoder/encoder
 * (src/datatypes/dat2_config_loc.c at 7e3e560b); test/test_loc_forms.c holds
 * them to a verbatim copy of that code. They have since departed from it where
 * it was wrong, each marked with the id its exemption in that test and its
 * direct test in test/test_loc_fixes.c use:
 *
 *   L1  a third model table replaces the low-detail one (last wins, as a
 *       low-memory client reads it); it asserted on data;
 *   L2  the RS2 634+ layouts write their nested model tables nested, with
 *       opcode 5's second block (now kept, as the low-detail table); every
 *       opcode a layout reads but the record does not model is kept verbatim
 *       (`raw_ops`) and written back; RS2 members-only actions 150..154 go
 *       back through 150; a table goes back under the opcode it came in on
 *       where the layout reads it with that id width;
 *   L3  a repeated 249 frees the params it replaces; a truncated params block
 *       rejects the record instead of stating empty params;
 *   L4  a record the layout cannot carry (a value wider than its field, a
 *       stated field it has no opcode for) is refused by the form's
 *       encode_check (loc_encode_check) instead of asserting in the buffer or
 *       being written truncated or dropped;
 *   L6  an opcode a layout does not have is logged and stops the decode in
 *       every form: 6/7 in the layouts without int model ids were refused
 *       silently;
 *   L7  each contour opcode sets all three contour values, so the record holds
 *       the mode the last one selected and nothing an earlier one left behind
 *       (which no encoder could write back);
 *   L8  an RS2 nested table cut short by the end of the record keeps only its
 *       completed entries (the rest were uninitialised).
 *
 * Presence: a row with a field has it set by the driver after its `get`. The
 * rows whose statement is conditional (the model tables, the multiloc pair)
 * carry no field and state it here, exactly as the old decoder did.
 */

#include "loc_forms.h"

#include "../../datatypes/dat2_config_loc.h"
#include "../../datatypes/dat2_entity_ops.h"
#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define LOC_DEF(record) ((struct RSCache_Dat2ConfigLoc*)(record))
#define LOC_CDEF(record) ((const struct RSCache_Dat2ConfigLoc*)(record))
#define LOCP_HAS(loc, field) RSCache_PresenceHas(&(loc)->present, RSCACHE_LOC_FIELD_##field)
#define LOCP_STATE(loc, field) RSCache_PresenceSet(&(loc)->present, RSCACHE_LOC_FIELD_##field)
#define LOCP_UNSTATE(loc, field) RSCache_PresenceClear(&(loc)->present, RSCACHE_LOC_FIELD_##field)

/* ---- record hooks ------------------------------------------------------- */

/* The client defaults (RSCache_Dat2ConfigLocInit). Nothing is stated until an
 * opcode says so. A memset: a loc decode always started from a zeroed record
 * (whatever the caller passed in is dropped, not freed). */
static void
loc_set_defaults(struct RSCache_Dat2ConfigLoc* loc)
{
    assert(loc);
    memset(loc, 0, sizeof(struct RSCache_Dat2ConfigLoc));
    RSCache_PresenceReset(&loc->present);

    loc->name = NULL;
    loc->size_x = 1;
    loc->size_z = 1;
    loc->blocks_walk = 2;
    loc->blocks_projectiles = 1;
    loc->is_interactive = -1;
    loc->contoured_ground = -1;
    loc->sharelight = 0;
    loc->occlude = 0;
    loc->seq_id = -1;
    loc->ambient = 0;
    loc->contrast = 0;
    loc->map_function_id = -1;
    loc->map_scene_id = -1;
    loc->shadowed = true;
    loc->wall_width = 16;
    loc->resize_x = 128;
    loc->resize_z = 128;
    loc->resize_height = 128;
    loc->offset_x = 0;
    loc->offset_z = 0;
    loc->offset_y = 0;
    loc->force_approach = 0;
    loc->obstructs_ground = 0;
    loc->break_routefinding = 0;
    loc->declared_blocks_walk = loc->blocks_walk;
    loc->declared_blocks_projectiles = loc->blocks_projectiles;
    loc->support_items = -1;
    loc->transform_varbit = -1;
    loc->transform_varp = -1;
    loc->ambient_sound_id = -1;
    loc->ambient_sound_distance = 0;
    loc->ambient_sound_ticks_min = 0;
    loc->ambient_sound_ticks_max = 0;
    loc->ambient_sound_retain = 0;
    loc->seq_random_start = true;
    loc->contour_ground_type = 0;
    loc->contour_ground_param = -1;
    loc->recolor_count = 0;
    loc->recolors_from = NULL;
    loc->recolors_to = NULL;
    loc->retexture_count = 0;
    loc->retextures_from = NULL;
    loc->retextures_to = NULL;
    loc->transform_count = 0;
    loc->transforms = NULL;
    loc->ambient_sound_id_count = 0;
    loc->ambient_sound_ids = NULL;
    loc->random_seq_id_count = 0;
    loc->random_seq_ids = NULL;
    loc->random_seq_delays = NULL;
    loc->campaign_id_count = 0;
    loc->campaign_ids = NULL;
    loc->mirrored = 0;

    loc->sound_distance_fade_curve = 0;
    loc->sound_fade_in_curve = 0;
    loc->sound_fade_in_duration = 300;
    loc->sound_fade_out_curve = 0;
    loc->sound_fade_out_duration = 300;
    loc->unknown1 = false;
    loc->defer_anim_change = false;
    loc->sound_visibility = 2;
    loc->raise = 0;
    RSCache_EntityOpsInit(&loc->entity_ops);
}

static void
loc_init(void* record)
{
    loc_set_defaults(LOC_DEF(record));
}

/*
 * The fix-ups once the stream is exhausted (RSCache_Dat2ConfigLocFinish):
 * `blocks_walk`/`blocks_projectiles` collapse when `break_routefinding` is set,
 * and `is_interactive` is derived from the models, shapes and action count.
 * None of it is knowable opcode by opcode; the same in every layout.
 */
static void
loc_finish_fixups(struct RSCache_Dat2ConfigLoc* loc)
{
    assert(loc);

    loc->declared_blocks_walk = loc->blocks_walk;
    loc->declared_blocks_projectiles = loc->blocks_projectiles;
    if( loc->break_routefinding )
    {
        loc->blocks_walk = 0;
        loc->blocks_projectiles = 0;
    }

    if( loc->is_interactive == -1 )
    {
        loc->is_interactive =
            (loc->model_table.models != NULL) &&
            ((loc->model_table.shapes == NULL) || (loc->model_table.shapes[0] == 10));
        /*
         * `_actions_seen`, not a count of non-NULL `actions[]`. An action spelled
         * "hidden" is counted and *then* stored as NULL, so a loc whose only action
         * is hidden has zero non-NULL slots but is still interactive. Counting the
         * array would silently make those locs unclickable.
         */
        if( loc->_actions_seen > 0 )
            loc->is_interactive = true;
    }

    /* LocType.raiseobject (opcode 75): Client-TS defaults -1 → blockwalk ? 1 : 0.
     * When set, ground stacks on the loc's tile render at the model height. */
    if( loc->support_items == -1 )
        loc->support_items = loc->blocks_walk ? 1 : 0;
}

/* Every loc decode reports the cursor where it stopped (on the zero code, at
 * the end of the bytes, just past an unknown code, or wherever a rejecting
 * opcode left it), then applies the fix-ups. */
static void
loc_finish_derived(
    void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->_consumed = (int)buffer->position;
    loc_finish_fixups(loc);
}

/* Every era: name the code and its offset on stderr, then stop -- the payload
 * width of an unknown opcode is unknowable and the stream is misaligned from
 * here on. */
static bool
loc_unknown_stop_logged(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    fprintf(
        stderr,
        "RSCache_Dat2ConfigLocDecode: unimplemented opcode %d at offset %d\n",
        state->code,
        buffer->position - 1);
    return false;
}

/* ---- generic payloads ---------------------------------------------------- */

/*
 * The opcodes a layout reads but the record does not model (25, 42, 44, 45,
 * 88, 99, 103..105, 163..191; RS2's 82, 90, 91, 96; pre-242 97/98; pre-237
 * 100/101; pre-220 91 and 96): kept verbatim in `raw_ops` (L2), one handler per
 * payload shape, so the layout that read them writes them back. The kind is
 * stored with the bytes: another layout writes an entry only if it reads that
 * code with the same handler (loc_raw_put, loc_encode_check).
 */

/* Keep the bytes from `start` to the cursor as one raw op, after any entry
 * with a code <= this one (the list stays ordered by code, so the order a
 * layout writes its rows in decodes back to the same list). */
static void
loc_raw_keep(
    struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_Buffer* buffer,
    int code,
    int kind,
    uint32_t start)
{
    int size = (int)(buffer->position - start);
    struct RSCache_Dat2ConfigLocRawOp* grown = RSCACHE_REALLOC(
        loc->raw_ops, (size_t)(loc->raw_op_count + 1) * sizeof(*grown));
    assert(grown);
    loc->raw_ops = grown;

    int at = loc->raw_op_count;
    while( at > 0 && loc->raw_ops[at - 1].code > code )
        at--;
    memmove(&loc->raw_ops[at + 1],
            &loc->raw_ops[at],
            (size_t)(loc->raw_op_count - at) * sizeof(*grown));
    loc->raw_op_count++;

    struct RSCache_Dat2ConfigLocRawOp* op = &loc->raw_ops[at];
    op->code = code;
    op->kind = kind;
    op->size = size;
    op->bytes = NULL;
    if( size > 0 )
    {
        op->bytes = RSCACHE_MALLOC((size_t)size);
        assert(op->bytes);
        memcpy(op->bytes, buffer->data + start, (size_t)size);
    }
}

static void
loc_raw_ops_free(struct RSCache_Dat2ConfigLoc* loc)
{
    for( int i = 0; i < loc->raw_op_count; i++ )
        RSCACHE_FREE(loc->raw_ops[i].bytes);
    RSCACHE_FREE(loc->raw_ops);
    loc->raw_ops = NULL;
    loc->raw_op_count = 0;
}

/* One get per payload shape: read past it as the old decoder did, keep it. */
#define LOC_RAW_PART(name, KIND, SKIP)                                                             \
    static bool loc_raw_##name##_get(                                                              \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        uint32_t start = buffer->position;                                                         \
        SKIP;                                                                                      \
        loc_raw_keep(LOC_DEF(record), buffer, state->code, KIND, start);                           \
        return true;                                                                               \
    }

// clang-format off
LOC_RAW_PART(none,        RSCACHE_LOC_RAW_NONE,        (void)0)
LOC_RAW_PART(u8,          RSCACHE_LOC_RAW_U8,          g1(buffer))
LOC_RAW_PART(u16,         RSCACHE_LOC_RAW_U16,         g2_12(buffer))
LOC_RAW_PART(u8_u16,      RSCACHE_LOC_RAW_U8_U16,      (g1(buffer), g2_12(buffer)))
LOC_RAW_PART(2u16,        RSCACHE_LOC_RAW_2U16,        (g2_12(buffer), g2_12(buffer)))
LOC_RAW_PART(4s8,         RSCACHE_LOC_RAW_4S8,         (g1s(buffer), g1s(buffer), g1s(buffer), g1s(buffer)))
LOC_RAW_PART(ushortsmart, RSCACHE_LOC_RAW_USHORTSMART, gsmart1or2(buffer))
// clang-format on

#undef LOC_RAW_PART

/* RS2 per-model recolour palette indices (42): `u8 count`, count bytes. OSRS
 * has no equivalent loc opcode. A count past the end of the record rejects
 * it. */
static bool
loc_raw_palette_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    uint32_t start = buffer->position;
    int count = g1(buffer);
    /* D1: a count past the end is a truncated record -- a short read, so the
     * driver rewinds it (`_consumed` 0) instead of reporting it read whole. */
    if( buffer->short_read || (uint32_t)count > buffer->size - buffer->position )
    {
        buffer->short_read = true;
        return false;
    }
    buffer->position += (uint32_t)count;
    loc_raw_keep(LOC_DEF(record), buffer, state->code, RSCACHE_LOC_RAW_PALETTE, start);
    return true;
}

/* The raw kind a row's get keeps, or -1 when the row is not a raw row. */
static int
loc_raw_kind_of(const struct RSCache_OpRow* row)
{
    if( row->get == loc_raw_none_get )
        return RSCACHE_LOC_RAW_NONE;
    if( row->get == loc_raw_u8_get )
        return RSCACHE_LOC_RAW_U8;
    if( row->get == loc_raw_u16_get )
        return RSCACHE_LOC_RAW_U16;
    if( row->get == loc_raw_u8_u16_get )
        return RSCACHE_LOC_RAW_U8_U16;
    if( row->get == loc_raw_2u16_get )
        return RSCACHE_LOC_RAW_2U16;
    if( row->get == loc_raw_4s8_get )
        return RSCACHE_LOC_RAW_4S8;
    if( row->get == loc_raw_ushortsmart_get )
        return RSCACHE_LOC_RAW_USHORTSMART;
    if( row->get == loc_raw_palette_get )
        return RSCACHE_LOC_RAW_PALETTE;
    return -1;
}

/* Whether `op`'s bytes are one payload of its kind, as the get reads it. */
static bool
loc_raw_size_fits(const struct RSCache_Dat2ConfigLocRawOp* op)
{
    if( op->size > 0 )
        assert(op->bytes);
    switch( op->kind )
    {
    case RSCACHE_LOC_RAW_NONE:
        return op->size == 0;
    case RSCACHE_LOC_RAW_U8:
        return op->size == 1;
    case RSCACHE_LOC_RAW_U16:
        return op->size == 2;
    case RSCACHE_LOC_RAW_U8_U16:
        return op->size == 3;
    case RSCACHE_LOC_RAW_2U16:
    case RSCACHE_LOC_RAW_4S8:
        return op->size == 4;
    case RSCACHE_LOC_RAW_USHORTSMART:
        return op->size >= 1 && op->size == ((op->bytes[0] & 0x80) ? 2 : 1);
    case RSCACHE_LOC_RAW_PALETTE:
        return op->size >= 1 && op->size == 1 + op->bytes[0];
    default:
        return false;
    }
}

/* Every kept op with this row's code and payload shape, in order. */
static void
loc_raw_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    int kind = loc_raw_kind_of(row);
    assert(kind >= 0);
    for( int i = 0; i < loc->raw_op_count; i++ )
    {
        const struct RSCache_Dat2ConfigLocRawOp* op = &loc->raw_ops[i];
        if( op->code != row->code || op->kind != kind )
            continue;
        p1(buffer, row->code);
        for( int j = 0; j < op->size; j++ )
            p1(buffer, op->bytes[j]);
    }
}

/* A payload-free opcode whose presence is the whole statement. */
static void
loc_flag_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)record;
    p1(buffer, row->code);
}

/* A put that writes whatever the record holds, or that tests its own values. */
static bool
loc_always_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)loc;
    (void)row;
    return true;
}

/* ---- model tables -------------------------------------------------------- */

typedef struct RSCache_Dat2ConfigLocModelTable LocTable;

/* Release a table's arrays and zero it (its opcode too). */
static void
loc_table_release(LocTable* table)
{
    if( table->models )
    {
        for( int i = 0; i < table->count; i++ )
            RSCACHE_FREE(table->models[i]);
        RSCACHE_FREE(table->models);
    }
    RSCACHE_FREE(table->shapes);
    RSCACHE_FREE(table->lengths);
    memset(table, 0, sizeof(*table));
}

/*
 * Drop any shape/model table a previous opcode in THIS record already
 * installed. Releasing first keeps a replaced table from leaking, and costs
 * nothing when all three are NULL.
 */
static void
loc_release_model_table(struct RSCache_Dat2ConfigLoc* loc)
{
    loc_table_release(&loc->model_table);
}

/* Release the low-detail table (RSCache_Dat2ConfigLocFreeInplace). */
static void
loc_free_low_detail_table(struct RSCache_Dat2ConfigLoc* loc)
{
    loc_table_release(&loc->low_detail_model_table);
}

/*
 * A record may state a model table (opcode 1, 5, 6 or 7) more than once. The
 * client has one table slot (var4/var5). It keeps the FIRST table stated unless
 * it runs in low memory, where each later one replaces it:
 *   OSRS 239 deob class393 opcodes 6 and 7 (class393.java:438,454):
 *       if( var4 != null && !field4926 ) skip; else read
 *       field4926 is client.field831 (Statics.java:31921)
 *   OSRS 242 deob class406 opcodes 6 and 7 (class406.java:536,562):
 *       if( var4 == null || field4985 ) read; else skip
 *       field4985 is client.field1101 (Statics.method5294)
 * So a record has a regular table and a low-detail one: the first goes to
 * model_table, every later one to low_detail_model_table, replacing what is
 * there (L1: last wins, exactly the table a low-memory client ends with), and
 * the caller applies the low-memory rule (ToriRS_LocationModelTable). Seers'
 * Village shows the difference: its roofkit (25913) lists the slate roofs
 * 15211..15228 first and the flat placeholders 27349..27374 second.
 * (cache.osrs243: 202 records state two, none three.)
 */
static bool
loc_model_table_held(const struct RSCache_Dat2ConfigLoc* loc)
{
    return loc->model_table.models != NULL;
}

/* Read an opcode-1/5/6/7 table of `count` (> 0) entries into `table` (empty).
 * Ids are g4 for 6/7 and g2 for 1/5 (no layout that reads 1/5 flat widens
 * them). */
static void
loc_read_flat_table(
    LocTable* table,
    struct RSCache_Buffer* buffer,
    int opcode,
    int count,
    bool shaped,
    bool int_ids)
{
    assert(count > 0);
    table->opcode = opcode;
    if( shaped )
    {
        /* One (model, shape) pair per entry, as opcodes 1 and 6 install it. */
        table->count = count;
        table->shapes = (int*)RSCACHE_MALLOC((size_t)count * sizeof(int));
        table->models = (int**)RSCACHE_MALLOC((size_t)count * sizeof(int*));
        table->lengths = (int*)RSCACHE_MALLOC((size_t)count * sizeof(int));
        assert(table->shapes);
        assert(table->models);
        assert(table->lengths);
        for( int i = 0; i < count; i++ )
        {
            table->models[i] = (int*)RSCACHE_MALLOC(sizeof(int));
            assert(table->models[i]);
            table->models[i][0] = int_ids ? g4_1234(buffer) : g2_12(buffer);
            table->shapes[i] = g1(buffer);
            table->lengths[i] = 1;
        }
    }
    else
    {
        /* One flat list, as opcodes 5 and 7 install it: no shapes. */
        table->count = 1;
        table->shapes = NULL;
        table->models = (int**)RSCACHE_MALLOC(sizeof(int*));
        table->lengths = (int*)RSCACHE_MALLOC(sizeof(int));
        assert(table->models);
        assert(table->lengths);
        table->models[0] = (int*)RSCACHE_MALLOC((size_t)count * sizeof(int));
        assert(table->models[0]);
        table->lengths[0] = count;
        for( int i = 0; i < count; i++ )
            table->models[0][i] = int_ids ? g4_1234(buffer) : g2_12(buffer);
    }
}

/*
 * A model-list opcode (1, 5, 6, 7, or RS2's nested 1 / 5) was read.
 *
 * `installed` is whether it replaced the table. The record's table belongs to
 * whichever form installed it last, so that form's field is the one stated and
 * the other is cleared: the struct cannot hold both, and writing the surviving
 * table back under both opcodes would invent one. A zero-count list states an
 * empty table only when there is none to keep; a zero-count list AFTER a real
 * one leaves that one standing in the client too.
 */
static void
loc_models_stated(
    struct RSCache_Dat2ConfigLoc* loc,
    int field,
    bool installed)
{
    int other = field == RSCACHE_LOC_FIELD_MODELS ? RSCACHE_LOC_FIELD_MODELS_FLAT
                                                  : RSCACHE_LOC_FIELD_MODELS;

    if( !installed && loc->model_table.count > 0 )
        return;
    RSCache_PresenceSet(&loc->present, field);
    RSCache_PresenceClear(&loc->present, other);
}

/* Opcodes 1/6 (shaped: one (model, shape) pair per entry; the map loc's shape
 * selects the model) and 5/7 (flat: a single model list, drawn whatever shape
 * the map asks for); u16 ids for 1/5, int for 6/7 (rev 237+). */
static void
loc_models_read_osrs(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    int opcode,
    bool shaped,
    bool int_ids)
{
    int field = shaped ? RSCACHE_LOC_FIELD_MODELS : RSCACHE_LOC_FIELD_MODELS_FLAT;
    int count = g1(buffer);
    if( count == 0 )
    {
        loc_models_stated(loc, field, false);
        return;
    }

    if( loc_model_table_held(loc) )
    {
        /* A second (or later) table: the low-detail one, last wins (L1). */
        loc_table_release(&loc->low_detail_model_table);
        loc_read_flat_table(&loc->low_detail_model_table, buffer, opcode, count, shaped, int_ids);
        return;
    }

    loc_release_model_table(loc);
    loc_read_flat_table(&loc->model_table, buffer, opcode, count, shaped, int_ids);
    loc_models_stated(loc, field, true);
}

static bool
loc_models_shaped_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_models_read_osrs(LOC_DEF(record), buffer, 1, true, false);
    return true;
}

static bool
loc_models_flat_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_models_read_osrs(LOC_DEF(record), buffer, 5, false, false);
    return true;
}

/* Rev 237+: opcodes 6/7 carry int model ids. */
static bool
loc_models_shaped_int_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_models_read_osrs(LOC_DEF(record), buffer, 6, true, true);
    return true;
}

static bool
loc_models_flat_int_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_models_read_osrs(LOC_DEF(record), buffer, 7, false, true);
    return true;
}

/* A model id in a nested list: u16, or (727) a big-smart, whose width the
 * first byte announces; the list stops short rather than read past the end. */
static bool
loc_nested_id_fits(
    const struct RSCache_Buffer* buffer,
    bool big)
{
    if( buffer->position >= buffer->size )
        return false;
    uint32_t width = (big && (buffer->data[buffer->position] & 0x80)) ? 4u : 2u;
    return buffer->position + width <= buffer->size;
}

/*
 * RS2 (634/643/727) nested model list into `table` (empty): `u8 count`, then
 * per entry `u8 shape`, `u8 model_count`, `model_count x model id`. One shape
 * owns a list of models, where OSRS has each model name its own shape.
 *
 * Returns false when the record would run past its end, so the caller can stop
 * and leave `_consumed` short rather than churn garbage into later fields. The
 * table then holds the entries completed before the end (L8).
 */
static bool
loc_read_nested_table(
    LocTable* table,
    struct RSCache_Buffer* buffer,
    bool big)
{
    /* D1: every "would run past the end" below is a truncated record: a
     * short read, which the driver rewinds. */
    if( buffer->position >= buffer->size )
    {
        buffer->short_read = true;
        return false;
    }

    int count = g1(buffer);
    if( count == 0 )
        return true;

    table->shapes = (int*)RSCACHE_CALLOC((size_t)count, sizeof(int));
    table->models = (int**)RSCACHE_CALLOC((size_t)count, sizeof(int*));
    table->lengths = (int*)RSCACHE_CALLOC((size_t)count, sizeof(int));
    assert(table->shapes);
    assert(table->models);
    assert(table->lengths);

    for( int i = 0; i < count; i++ )
    {
        if( buffer->size - buffer->position < 2 )
        {
            buffer->short_read = true;
            return false;
        }
        int shape = g1(buffer);
        int model_count = g1(buffer);
        int* models = NULL;
        if( model_count > 0 )
        {
            models = (int*)RSCACHE_MALLOC((size_t)model_count * sizeof(int));
            assert(models);
        }
        for( int j = 0; j < model_count; j++ )
        {
            if( !loc_nested_id_fits(buffer, big) )
            {
                RSCACHE_FREE(models);
                buffer->short_read = true;
                return false;
            }
            models[j] = big ? gsmart2or4null(buffer) : g2_12(buffer);
        }
        table->shapes[i] = shape;
        table->lengths[i] = model_count;
        table->models[i] = models;
        table->count = i + 1;
    }
    return true;
}

/* Opcode 1 (and 5's first block): the regular table, replacing the held one
 * when it has entries. */
static bool
loc_models_nested_read_one(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    bool big)
{
    LocTable table;
    memset(&table, 0, sizeof(table));
    bool ok = loc_read_nested_table(&table, buffer, big);
    bool installed = table.count > 0 || table.models != NULL;
    if( installed )
    {
        loc_release_model_table(loc);
        loc->model_table = table;
    }
    if( !ok )
        return false;
    loc_models_stated(loc, RSCACHE_LOC_FIELD_MODELS, installed);
    return true;
}

/*
 * Opcode 5: two nested blocks. The RS2 client reads the first and skips the
 * second, or in low memory skips the first and reads the second; void's
 * decoder skips both. The first is the regular table (stated as opcode 1
 * states it); the second is the low-memory one, kept as the low-detail table
 * (L2) and marked opcode 5 even when empty, so the encoder writes 5 back.
 */
static bool
loc_models_nested_read_two(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    bool big)
{
    if( !loc_models_nested_read_one(loc, buffer, big) )
        return false;

    LocTable table;
    memset(&table, 0, sizeof(table));
    bool ok = loc_read_nested_table(&table, buffer, big);
    loc_table_release(&loc->low_detail_model_table);
    loc->low_detail_model_table = table;
    loc->low_detail_model_table.opcode = 5;
    return ok;
}

static bool
loc_models_nested_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return loc_models_nested_read_one(LOC_DEF(record), buffer, false);
}

static bool
loc_models_nested_big_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return loc_models_nested_read_one(LOC_DEF(record), buffer, true);
}

static bool
loc_models_nested_two_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return loc_models_nested_read_two(LOC_DEF(record), buffer, false);
}

static bool
loc_models_nested_two_big_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return loc_models_nested_read_two(LOC_DEF(record), buffer, true);
}

/* A short-form id: u16, or a big-smart where the layout widens them (727). */
static void
loc_write_short_id(
    struct RSCache_Buffer* buffer,
    bool big,
    int value)
{
    if( big )
        psmart2or4null(buffer, value);
    else
        p2_12(buffer, value);
}

/* ---- writing the tables ---- */

static int
loc_table_group(
    const LocTable* table,
    int i)
{
    return table->lengths ? table->lengths[i] : 1;
}

static bool
loc_table_has_entries(const LocTable* table)
{
    return table->count > 0 && table->models;
}

/* Every id in the table satisfies lo <= id <= hi. */
static bool
loc_table_ids_within(
    const LocTable* table,
    long lo,
    long hi)
{
    for( int i = 0; i < table->count; i++ )
    {
        int group = loc_table_group(table, i);
        if( group > 0 )
            assert(table->models[i]);
        for( int j = 0; j < group; j++ )
        {
            if( table->models[i][j] < lo || table->models[i][j] > hi )
                return false;
        }
    }
    return true;
}

/*
 * An OldSchool layout writes a shaped table as one (model, shape) pair per
 * MODEL: an RS2/727 shape group of several models repeats its shape (every
 * builder that merges by shape reads that back whole). A single shape-10
 * group of several models is exactly opcode 5's meaning -- both this decoder
 * and the reference merge a centrepiece's whole list -- so that case goes flat.
 * Only a group that already holds one model keeps opcode 1: the forms are not
 * interchangeable there, since 5 answers every shape the map asks for and 1
 * answers only its own. (Writing only `models[i][0]` once dropped 86 models
 * across the rs2012 QBD lane, including the glow overlay that is the only
 * thing distinguishing the finished arena floor.)
 */
static bool
loc_table_osrs_flat(const LocTable* table)
{
    if( !table->shapes )
        return true;
    return table->count == 1 && loc_table_group(table, 0) > 1 && table->shapes[0] == 10;
}

/* How many (model, shape) pairs, or flat ids, an OldSchool layout writes. */
static int
loc_table_osrs_entries(const LocTable* table)
{
    if( !table->shapes )
        return loc_table_group(table, 0);
    int total = 0;
    for( int i = 0; i < table->count; i++ )
        total += loc_table_group(table, i);
    return total;
}

/*
 * The opcode an OldSchool layout writes `table` under: shaped 1/6 or flat 5/7;
 * the u16 spelling (1/5) where the layout has no other, or where the table was
 * stated under it and its ids fit; otherwise the int one (rev 237+, 6/7).
 */
static int
loc_table_osrs_code(
    const LocTable* table,
    bool has_int)
{
    bool flat = loc_table_osrs_flat(table);
    bool u16 = !has_int || ((table->opcode == 1 || table->opcode == 5) &&
                            loc_table_ids_within(table, 0, 0xFFFF));
    return flat ? (u16 ? 5 : 7) : (u16 ? 1 : 6);
}

/* Whether an OldSchool layout writes any model of `table`: an RS2 group of no
 * models has no OldSchool spelling, so a table of only those is written as
 * an empty statement. */
static bool
loc_table_osrs_nonempty(const LocTable* table)
{
    return loc_table_has_entries(table) && loc_table_osrs_entries(table) > 0;
}

/* The interactivity loc_finish_fixups derives from the regular table: as the
 * record holds it, or (`as_osrs`) as a decode of the OldSchool spelling
 * would hold it, where empty RS2 groups are gone. */
static bool
loc_table_derives_interactive(
    const LocTable* table,
    bool as_osrs)
{
    if( !as_osrs )
        return table->models && (!table->shapes || table->shapes[0] == 10);
    if( !loc_table_osrs_nonempty(table) )
        return false;
    if( loc_table_osrs_flat(table) )
        return true;
    for( int i = 0; i < table->count; i++ )
    {
        if( loc_table_group(table, i) > 0 )
            return table->shapes[i] == 10;
    }
    return false;
}

/* What loc_table_write_osrs needs; false refuses the record (L4). */
static bool
loc_table_osrs_fits(
    const LocTable* table,
    bool has_int)
{
    if( !table->shapes && table->count != 1 )
        return false;
    for( int i = 0; i < table->count; i++ )
    {
        if( loc_table_group(table, i) < 0 )
            return false;
    }
    if( loc_table_osrs_entries(table) > 0xFF )
        return false;
    if( table->shapes )
    {
        for( int i = 0; i < table->count; i++ )
        {
            if( table->shapes[i] < 0 || table->shapes[i] > 0xFF )
                return false;
        }
    }
    return has_int || loc_table_ids_within(table, 0, 0xFFFF);
}

static void
loc_table_write_osrs(
    struct RSCache_Buffer* buffer,
    const LocTable* table,
    int code)
{
    bool int_ids = code == 6 || code == 7;
    p1(buffer, code);
    if( code == 5 || code == 7 )
    {
        int group = loc_table_group(table, 0);
        p1(buffer, group);
        for( int j = 0; j < group; j++ )
        {
            if( int_ids )
                p4_1234(buffer, table->models[0][j]);
            else
                p2_12(buffer, table->models[0][j]);
        }
        return;
    }
    p1(buffer, loc_table_osrs_entries(table));
    for( int i = 0; i < table->count; i++ )
    {
        for( int j = 0; j < loc_table_group(table, i); j++ )
        {
            if( int_ids )
                p4_1234(buffer, table->models[i][j]);
            else
                p2_12(buffer, table->models[i][j]);
            p1(buffer, table->shapes[i]);
        }
    }
}

/* Both model tables, the regular one first, in an OldSchool layout (dat1
 * included): u16 only, or (`has_int`, rev 237+) with 6/7. */
static void
loc_models_osrs_write(
    const struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    bool has_int)
{
    bool shaped = LOCP_HAS(loc, MODELS);
    bool flat = LOCP_HAS(loc, MODELS_FLAT);
    const LocTable* table = &loc->model_table;
    if( shaped || flat )
    {
        if( !loc_table_osrs_nonempty(table) )
        {
            /* Stated with no entries. */
            p1(buffer, shaped ? (has_int ? 6 : 1) : (has_int ? 7 : 5));
            p1(buffer, 0);
        }
        else
            loc_table_write_osrs(buffer, table, loc_table_osrs_code(table, has_int));
    }

    /* The low-detail table after the regular one, so a decode of what this
     * writes puts each back where it was. */
    const LocTable* low = &loc->low_detail_model_table;
    if( loc_table_osrs_nonempty(low) )
        loc_table_write_osrs(buffer, low, loc_table_osrs_code(low, has_int));
}

static bool
loc_models_osrs_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    bool has_int)
{
    bool shaped = LOCP_HAS(loc, MODELS);
    bool flat = LOCP_HAS(loc, MODELS_FLAT);
    const LocTable* table = &loc->model_table;
    const LocTable* low = &loc->low_detail_model_table;
    if( shaped && flat )
        return false;
    if( (shaped || flat) && loc_table_has_entries(table) )
    {
        /* The stated form must be the table's form. */
        if( flat && table->shapes )
            return false;
        if( shaped && !table->shapes )
            return false;
        if( !loc_table_osrs_fits(table, has_int) )
            return false;
    }
    /* Empty RS2 groups are not written: where the interactivity the decode
     * derives from the table would change with them, the record cannot go
     * out this way. */
    if( !LOCP_HAS(loc, INTERACTIVE) && loc->_actions_seen <= 0 &&
        loc_table_derives_interactive(table, false) != loc_table_derives_interactive(table, true) )
        return false;
    if( loc_table_osrs_nonempty(low) )
    {
        /* Written first, it would decode as the regular table. */
        if( !(shaped || flat) || !loc_table_osrs_nonempty(table) )
            return false;
        if( !loc_table_osrs_fits(low, has_int) )
            return false;
    }
    return true;
}

/* An RS2 nested table: `u8 count`, per entry `u8 shape, u8 n, n x id`. */
static void
loc_table_write_nested(
    struct RSCache_Buffer* buffer,
    const LocTable* table,
    bool big)
{
    if( !loc_table_has_entries(table) )
    {
        p1(buffer, 0);
        return;
    }
    p1(buffer, table->count);
    for( int i = 0; i < table->count; i++ )
    {
        int group = loc_table_group(table, i);
        p1(buffer, table->shapes[i]);
        p1(buffer, group);
        for( int j = 0; j < group; j++ )
            loc_write_short_id(buffer, big, table->models[i][j]);
    }
}

static bool
loc_table_nested_fits(
    const LocTable* table,
    bool big)
{
    if( !loc_table_has_entries(table) )
        return true;
    if( !table->shapes || table->count > 0xFF )
        return false;
    for( int i = 0; i < table->count; i++ )
    {
        int group = loc_table_group(table, i);
        if( group < 0 || group > 0xFF || table->shapes[i] < 0 || table->shapes[i] > 0xFF )
            return false;
    }
    /* A big-smart holds -1 (as 32767) and any non-negative int. */
    return big ? loc_table_ids_within(table, -1, 0x7FFFFFFF) : loc_table_ids_within(table, 0, 0xFFFF);
}

/* Whether the record goes out as opcode 5 (with the low-memory block). */
static bool
loc_models_nested_five(const struct RSCache_Dat2ConfigLoc* loc)
{
    return loc->low_detail_model_table.opcode == 5 ||
           loc_table_has_entries(&loc->low_detail_model_table);
}

/* RS2 634+ (L2): opcode 1 with the regular table, or opcode 5 with the regular
 * table and then the low-memory one. */
static void
loc_models_nested_write(
    const struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    bool big)
{
    bool five = loc_models_nested_five(loc);
    if( !LOCP_HAS(loc, MODELS) && !five )
        return;
    p1(buffer, five ? 5 : 1);
    loc_table_write_nested(buffer, &loc->model_table, big);
    if( five )
        loc_table_write_nested(buffer, &loc->low_detail_model_table, big);
}

static bool
loc_models_nested_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    bool big)
{
    /* No flat list in a nested layout: it would come back shaped. */
    if( LOCP_HAS(loc, MODELS_FLAT) )
        return false;
    if( !loc_table_nested_fits(&loc->model_table, big) ||
        !loc_table_nested_fits(&loc->low_detail_model_table, big) )
        return false;
    /* Opcode 5 states the regular table (empty or not) as it reads it. */
    if( loc_models_nested_five(loc) && !LOCP_HAS(loc, MODELS) )
        return false;
    return true;
}

/* The model tables of a layout with u16 ids and no int form (dat1, OldSchool
 * < 237, RS2 530/558). */
static void
loc_models_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_models_osrs_write(LOC_CDEF(record), buffer, false);
}

/* OldSchool 237+: 6/7 as well. */
static void
loc_models_int_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_models_osrs_write(LOC_CDEF(record), buffer, true);
}

/* RS2 634/643: nested, u16 ids. */
static void
loc_models_nested_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_models_nested_write(LOC_CDEF(record), buffer, false);
}

/* RS2 727: nested, big-smart ids. */
static void
loc_models_nested_big_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_models_nested_write(LOC_CDEF(record), buffer, true);
}

/* ---- strings ------------------------------------------------------------- */

/* dat1 strings end in a newline, dat2 strings in a NUL: separate handlers, so a
 * form names its terminator and no handler is told it. */

static bool
loc_name_nl_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    RSCACHE_FREE(loc->name);
    loc->name = gstrnl(buffer);
    return true;
}

static bool
loc_name_nul_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    RSCACHE_FREE(loc->name);
    loc->name = gjstr(buffer);
    return true;
}

static void
loc_name_nl_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    assert(loc->name);
    p1(buffer, row->code);
    pstrnl(buffer, loc->name);
}

static void
loc_name_nul_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    assert(loc->name);
    p1(buffer, row->code);
    pjstr(buffer, loc->name);
}

static bool
loc_desc_nl_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    RSCACHE_FREE(loc->desc);
    loc->desc = gstrnl(buffer);
    return true;
}

static bool
loc_desc_nul_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    RSCACHE_FREE(loc->desc);
    loc->desc = gjstr(buffer);
    return true;
}

static void
loc_desc_nl_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    assert(loc->desc);
    p1(buffer, row->code);
    pstrnl(buffer, loc->desc);
}

static void
loc_desc_nul_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    assert(loc->desc);
    p1(buffer, row->code);
    pjstr(buffer, loc->desc);
}

/* Store an action string into its slot; "hidden" (any case) is stored as NULL,
 * the slot is still stated, and the spelling is kept for the encoder. */
static void
loc_store_action(
    struct RSCache_Dat2ConfigLoc* loc,
    int action_index,
    char* action)
{
    RSCACHE_FREE(loc->actions[action_index]);
    RSCACHE_FREE(loc->hidden_actions[action_index]);
    loc->hidden_actions[action_index] = NULL;
    if( action && strcasecmp(action, "hidden") == 0 )
    {
        loc->actions[action_index] = NULL;
        loc->hidden_actions[action_index] = action;
    }
    else
    {
        loc->actions[action_index] = action;
    }
    RSCache_PresenceSet(&loc->present, RSCACHE_LOC_FIELD_OP1 + action_index);
}

/* 30..38: action 0..8, counted for the interactive fix-up. The slot is no
 * longer a members-only one. */
static bool
loc_action_nl_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    int index = state->code - 30;
    loc->_actions_seen++;
    loc->members_actions &= ~(1 << index);
    loc_store_action(loc, index, gstrnl(buffer));
    return true;
}

static bool
loc_action_nul_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    int index = state->code - 30;
    loc->_actions_seen++;
    loc->members_actions &= ~(1 << index);
    loc_store_action(loc, index, gjstr(buffer));
    return true;
}

/* 150..154: actions 0..4 again (RS2's members-only ops), into the same slots,
 * not counted; the slot remembers it was members-only (L2). */
static bool
loc_action150_nl_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    int index = state->code - 150;
    loc->members_actions |= 1 << index;
    loc_store_action(loc, index, gstrnl(buffer));
    return true;
}

static bool
loc_action150_nul_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    int index = state->code - 150;
    loc->members_actions |= 1 << index;
    loc_store_action(loc, index, gjstr(buffer));
    return true;
}

/* A stated slot holding NULL was "hidden", written in the spelling the stream
 * used (or "Hidden" for a record built by hand). */
static const char*
loc_action_text(
    const struct RSCache_Dat2ConfigLoc* loc,
    int index)
{
    const char* text = loc->actions[index];
    if( !text )
        text = loc->hidden_actions[index] ? loc->hidden_actions[index] : "Hidden";
    return text;
}

static bool
loc_action_members(
    const struct RSCache_Dat2ConfigLoc* loc,
    int index)
{
    return index < 5 && (loc->members_actions & (1 << index));
}

/*
 * Whether slot `index` (stated) goes out through 30 + index. A members-only
 * slot goes out through 150 + index instead -- except that `_actions_seen`
 * counts only 30..38, and makes the loc interactive: when the stream's only
 * 30..38 was overridden by a 150, the lowest members-only slot is written
 * through 30 as well (then 150 restates it), so the decode of what this writes
 * still saw one.
 */
static bool
loc_action_at_30(
    const struct RSCache_Dat2ConfigLoc* loc,
    int index)
{
    if( !loc_action_members(loc, index) )
        return true;
    if( loc->_actions_seen <= 0 )
        return false;
    for( int j = 0; j < 9; j++ )
    {
        bool stated = RSCache_PresenceHas(&loc->present, RSCACHE_LOC_FIELD_OP1 + j);
        if( stated && !loc_action_members(loc, j) )
            return false;
        if( stated && j < index )
            return false;
    }
    return true;
}

static void
loc_action_nl_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    int index = row->code - 30;
    if( !loc_action_at_30(loc, index) )
        return;
    p1(buffer, row->code);
    pstrnl(buffer, loc_action_text(loc, index));
}

static void
loc_action_nul_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    int index = row->code - 30;
    if( !loc_action_at_30(loc, index) )
        return;
    p1(buffer, row->code);
    pjstr(buffer, loc_action_text(loc, index));
}

static void
loc_action150_nl_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    int index = row->code - 150;
    if( !loc_action_members(loc, index) )
        return;
    p1(buffer, row->code);
    pstrnl(buffer, loc_action_text(loc, index));
}

static void
loc_action150_nul_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    int index = row->code - 150;
    if( !loc_action_members(loc, index) )
        return;
    p1(buffer, row->code);
    pjstr(buffer, loc_action_text(loc, index));
}

/* A dat1 string cannot hold its own terminator. */
static bool
loc_text_nl_fits(const char* text)
{
    assert(text);
    return strchr(text, '\n') == NULL;
}

static bool
loc_text_nul_fits(const char* text)
{
    assert(text);
    return true;
}

static bool
loc_name_nl_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_text_nl_fits(loc->name);
}

static bool
loc_name_nul_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_text_nul_fits(loc->name);
}

static bool
loc_desc_nl_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_text_nl_fits(loc->desc);
}

static bool
loc_desc_nul_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_text_nul_fits(loc->desc);
}

static bool
loc_action_nl_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    int index = row->code >= 150 ? row->code - 150 : row->code - 30;
    return loc_text_nl_fits(loc_action_text(loc, index));
}

static bool
loc_action_nul_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)loc;
    (void)row;
    return true;
}

/* ---- scalars ------------------------------------------------------------- */

/* One stored value behind one opcode: a get, a put and a fits per field,
 * generated. READ/WRITE are the buffer accessors for the payload width; LO..HI
 * is what that width carries (L4). */
#define LOC_SCALAR_PART(name, member, READ, WRITE, LO, HI)                                         \
    static bool loc_##name##_get(                                                                  \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        LOC_DEF(record)->member = READ(buffer);                                                    \
        return true;                                                                               \
    }                                                                                              \
    static void loc_##name##_put(                                                                  \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        p1(buffer, row->code);                                                                     \
        WRITE(buffer, LOC_CDEF(record)->member);                                                   \
    }                                                                                              \
    static bool loc_##name##_fits(                                                                 \
        const struct RSCache_Dat2ConfigLoc* loc, const struct RSCache_OpRow* row)                  \
    {                                                                                              \
        (void)row;                                                                                 \
        return loc->member >= (LO) && loc->member <= (HI);                                         \
    }

// clang-format off
LOC_SCALAR_PART(size_x,          size_x,                   g1,     p1,     0,      255)   /* 14 */
LOC_SCALAR_PART(size_z,          size_z,                   g1,     p1,     0,      255)   /* 15 */
LOC_SCALAR_PART(interactive,     is_interactive,           g1,     p1,     0,      255)   /* 19 */
LOC_SCALAR_PART(wall_width,      wall_width,               g1,     p1,     0,      255)   /* 28 */
LOC_SCALAR_PART(ambient,         ambient,                  g1s,    p1s,    -128,   127)   /* 29 */
LOC_SCALAR_PART(map_function,    map_function_id,          g2_12,  p2_12,  0,      65535) /* dat1 60, OSRS 82, RS2 107 */
LOC_SCALAR_PART(category,        category,                 g2_12,  p2_12,  0,      65535) /* 61 */
LOC_SCALAR_PART(resize_x,        resize_x,                 g2_12,  p2_12,  0,      65535) /* 65 */
LOC_SCALAR_PART(resize_height,   resize_height,            g2_12,  p2_12,  0,      65535) /* 66 */
LOC_SCALAR_PART(resize_z,        resize_z,                 g2_12,  p2_12,  0,      65535) /* 67 */
LOC_SCALAR_PART(map_scene,       map_scene_id,             g2_12,  p2_12,  0,      65535) /* 68; RS2 and pre-237 102 */
LOC_SCALAR_PART(force_approach,  force_approach,           g1,     p1,     0,      255)   /* 69 */
LOC_SCALAR_PART(offset_x,        offset_x,                 g2s_12, p2s_12, -32768, 32767) /* 70 */
LOC_SCALAR_PART(offset_y,        offset_y,                 g2s_12, p2s_12, -32768, 32767) /* 71 */
LOC_SCALAR_PART(offset_z,        offset_z,                 g2s_12, p2s_12, -32768, 32767) /* 72 */
LOC_SCALAR_PART(raise_object,    support_items,            g1,     p1,     0,      255)   /* 75 */
LOC_SCALAR_PART(fade_curve,      sound_distance_fade_curve, g1,    p1,     0,      255)   /* OSRS 220+ 91 */
LOC_SCALAR_PART(sound_visibility, sound_visibility,        g1,     p1,     0,      255)   /* OSRS 220+ 95 */
LOC_SCALAR_PART(raise,           raise,                    g1,     p1,     0,      255)   /* OSRS 220+ 96 */
// clang-format on

#undef LOC_SCALAR_PART

/* A payload-free opcode that sets one value; written back as the bare code
 * (loc_flag_put). */
#define LOC_FLAG_PART(name, member, value)                                                         \
    static bool loc_##name##_get(                                                                  \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)buffer;                                                                              \
        (void)state;                                                                               \
        LOC_DEF(record)->member = (value);                                                         \
        return true;                                                                               \
    }

// clang-format off
LOC_FLAG_PART(projectiles_pass,  blocks_projectiles, 0)     /* 18 */
LOC_FLAG_PART(sharelight,        sharelight,         1)     /* 22 */
LOC_FLAG_PART(occlude,           occlude,            1)     /* 23 */
LOC_FLAG_PART(interact_type_1,   blocks_walk,        1)     /* 27 */
LOC_FLAG_PART(mirror,            mirrored,           1)     /* 62 */
LOC_FLAG_PART(no_shadow,         shadowed,           0)     /* 64 */
LOC_FLAG_PART(force_decor,       obstructs_ground,   1)     /* 73 */
LOC_FLAG_PART(break_routefinding, break_routefinding, 1)    /* 74 */
LOC_FLAG_PART(no_random_start,   seq_random_start,   false) /* 89 */
LOC_FLAG_PART(defer_anim_change, defer_anim_change,  true)  /* OSRS 90 */
LOC_FLAG_PART(unknown1,          unknown1,           true)  /* OSRS 94 */
// clang-format on

#undef LOC_FLAG_PART

/* 17: walk and projectiles pass. An earlier 27 is wholly overridden, and
 * writing it back after this one (the encoder's order) would undo this. */
static bool
loc_unsolid_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->blocks_walk = 0;
    loc->blocks_projectiles = 0;
    LOCP_UNSTATE(loc, INTERACT_TYPE_1);
    return true;
}

/* 24: the animation, u16 (65535 none) or (727) a big-smart. */
static bool
loc_anim_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    int seq_id = g2_12(buffer);
    if( seq_id == 65535 )
        seq_id = -1;
    LOC_DEF(record)->seq_id = seq_id;
    return true;
}

static bool
loc_anim_big_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    int seq_id = gsmart2or4null(buffer);
    if( seq_id == 65535 )
        seq_id = -1;
    LOC_DEF(record)->seq_id = seq_id;
    return true;
}

/* 24 in a wide set with `seq`: i32, -1 none. */
static bool
loc_anim_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    LOC_DEF(record)->seq_id = g4_1234(buffer);
    return true;
}

static void
loc_anim_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p4_1234(buffer, LOC_CDEF(record)->seq_id);
}

/* Any id, -1 none. */
static bool
loc_anim_i32_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc->seq_id >= -1;
}

static void
loc_anim_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    p1(buffer, row->code);
    p2_12(buffer, loc->seq_id == -1 ? 65535 : loc->seq_id);
}

/* u16, 65535 meaning none: -1 and 0..65534. */
static bool
loc_anim_u16_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc->seq_id >= -1 && loc->seq_id <= 65534;
}

/* A big-smart, 65535 meaning none: -1 and any other non-negative int. */
static bool
loc_anim_big_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc->seq_id >= -1 && loc->seq_id != 65535;
}

static void
loc_anim_big_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    p1(buffer, row->code);
    psmart2or4null(buffer, loc->seq_id == -1 ? 65535 : loc->seq_id);
}

/*
 * 39: contrast, stored pre-scaled the way both references store it, so no
 * consumer has to know which era a record came from: dat1 uses `g1s * 5`
 * (Client-TS LocType), dat2/OSRS `readByte() * 25`. The put undoes the scale.
 */
static bool
loc_contrast_jag_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    LOC_DEF(record)->contrast = g1s(buffer) * 5;
    return true;
}

static bool
loc_contrast_dat2_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    LOC_DEF(record)->contrast = g1s(buffer) * 25;
    return true;
}

static void
loc_contrast_jag_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p1s(buffer, LOC_CDEF(record)->contrast / 5);
}

/* The stored contrast must be a multiple of the layout's scale whose quotient
 * is a signed byte. */
static bool
loc_contrast_jag_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc->contrast % 5 == 0 && loc->contrast / 5 >= -128 && loc->contrast / 5 <= 127;
}

static bool
loc_contrast_dat2_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc->contrast % 25 == 0 && loc->contrast / 25 >= -128 && loc->contrast / 25 <= 127;
}

static void
loc_contrast_dat2_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p1s(buffer, LOC_CDEF(record)->contrast / 25);
}

/* 40: recolours, 41: retextures. `u8 count`, then count x (u16 from, u16 to). */
static void
loc_read_pairs(
    struct RSCache_Buffer* buffer,
    int** from,
    int** to,
    int* out_count)
{
    int count = g1(buffer);
    RSCACHE_FREE(*from);
    RSCACHE_FREE(*to);
    *from = NULL;
    *to = NULL;
    *out_count = count;
    if( count > 0 )
    {
        *from = RSCACHE_MALLOC(count * sizeof(int));
        *to = RSCACHE_MALLOC(count * sizeof(int));
        assert(*from);
        assert(*to);
        for( int i = 0; i < count; i++ )
        {
            (*from)[i] = g2_12(buffer);
            (*to)[i] = g2_12(buffer);
        }
    }
}

static void
loc_write_pairs(
    struct RSCache_Buffer* buffer,
    int code,
    const int* from,
    const int* to,
    int count)
{
    p1(buffer, code);
    p1(buffer, count);
    for( int i = 0; i < count; i++ )
    {
        p2_12(buffer, from[i]);
        p2_12(buffer, to[i]);
    }
}

static bool
loc_pairs_fit(
    const int* from,
    const int* to,
    int count)
{
    if( count < 0 || count > 0xFF )
        return false;
    if( count > 0 )
    {
        assert(from);
        assert(to);
    }
    for( int i = 0; i < count; i++ )
    {
        if( from[i] < 0 || from[i] > 0xFFFF || to[i] < 0 || to[i] > 0xFFFF )
            return false;
    }
    return true;
}

static bool
loc_recolours_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_pairs_fit(loc->recolors_from, loc->recolors_to, loc->recolor_count);
}

static bool
loc_retextures_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_pairs_fit(loc->retextures_from, loc->retextures_to, loc->retexture_count);
}

static bool
loc_recolours_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc_read_pairs(buffer, &loc->recolors_from, &loc->recolors_to, &loc->recolor_count);
    return true;
}

static void
loc_recolours_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    loc_write_pairs(buffer, row->code, loc->recolors_from, loc->recolors_to, loc->recolor_count);
}

static bool
loc_retextures_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc_read_pairs(buffer, &loc->retextures_from, &loc->retextures_to, &loc->retexture_count);
    return true;
}

static void
loc_retextures_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    loc_write_pairs(
        buffer, row->code, loc->retextures_from, loc->retextures_to, loc->retexture_count);
}

/* ---- contour modes ------------------------------------------------------- */

/*
 * A contour opcode (21, 81, 93, 94, 95) was read. Each one selects the contour
 * mode, so the last one stated is the mode the record has, and it is the only
 * one stated: the text holds one mode (`contourgroundtype`), and writing an
 * earlier one back after it would change the mode. (The driver sets the row's
 * field again afterwards; the same bit.)
 *
 * It also sets all three contour values -- the OldSchool `contoured_ground`,
 * the RS2 mode and its param -- to what that opcode alone gives, the others
 * at their defaults (L7). The old decoder left whatever an earlier contour
 * opcode had put there (21's height after a later 93, say), which no encoder
 * could write back: the record now holds the mode the last opcode selected and
 * nothing else. No cache mixes contour modes in one record.
 */
static void
loc_contour_stated(
    struct RSCache_Dat2ConfigLoc* loc,
    int field,
    int contoured_ground,
    int type,
    int param)
{
    RSCache_PresenceClear(&loc->present, RSCACHE_LOC_FIELD_CONTOUR_GROUND);
    RSCache_PresenceClear(&loc->present, RSCACHE_LOC_FIELD_CONTOUR_GROUND_HEIGHT);
    RSCache_PresenceClear(&loc->present, RSCACHE_LOC_FIELD_CONTOUR_TYPE_3);
    RSCache_PresenceClear(&loc->present, RSCACHE_LOC_FIELD_CONTOUR_TYPE_4);
    RSCache_PresenceClear(&loc->present, RSCACHE_LOC_FIELD_CONTOUR_TYPE_5);
    RSCache_PresenceSet(&loc->present, field);
    loc->contoured_ground = contoured_ground;
    loc->contour_ground_type = type;
    loc->contour_ground_param = param;
}

/* 21: contour type 1. */
static bool
loc_contour_ground_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    loc_contour_stated(LOC_DEF(record), RSCACHE_LOC_FIELD_CONTOUR_GROUND, 0, 1, -1);
    return true;
}

/* 81: contour type 2, a height in 256ths. */
static bool
loc_contour_height_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    int height = g1(buffer) * 256;
    loc_contour_stated(
        LOC_DEF(record), RSCACHE_LOC_FIELD_CONTOUR_GROUND_HEIGHT, height, 2, height);
    return true;
}

static void
loc_contour_height_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p1(buffer, LOC_CDEF(record)->contour_ground_param / 256);
}

static bool
loc_contour_height_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    int param = loc->contour_ground_param;
    return param >= 0 && param <= 255 * 256 && param % 256 == 0;
}

/* 93 before OldSchool 220 (and in RS2): contour type 3 with a signed param. */
static bool
loc_contour_type3_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    int param = g2s_12(buffer);
    loc_contour_stated(LOC_DEF(record), RSCACHE_LOC_FIELD_CONTOUR_TYPE_3, -1, 3, param);
    return true;
}

/* 94 in RS2: contour type 4, no payload. */
static bool
loc_contour_type4_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    loc_contour_stated(LOC_DEF(record), RSCACHE_LOC_FIELD_CONTOUR_TYPE_4, -1, 4, -1);
    return true;
}

/* 95 before OldSchool 220: contour type 5 with a signed param... */
static bool
loc_contour_type5_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    int param = g2s_12(buffer);
    loc_contour_stated(LOC_DEF(record), RSCACHE_LOC_FIELD_CONTOUR_TYPE_5, -1, 5, param);
    return true;
}

/* ...and in rev 530 alone, with no payload. */
static bool
loc_contour_type5_bare_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    loc_contour_stated(LOC_DEF(record), RSCACHE_LOC_FIELD_CONTOUR_TYPE_5, -1, 5, -1);
    return true;
}

/* 530's bare 95: the code alone. A record whose type 5 carries a param (any
 * other layout's 95) cannot go out this way (L4). */
static void
loc_contour_bare_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)record;
    p1(buffer, row->code);
}

static bool
loc_contour_bare_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc->contour_ground_param == -1;
}

/* 93 / 95 with the signed param (types 3 and 5). */
static void
loc_contour_param_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p2s_12(buffer, LOC_CDEF(record)->contour_ground_param);
}

static bool
loc_contour_param_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc->contour_ground_param >= -32768 && loc->contour_ground_param <= 32767;
}

/* ---- multiloc (transforms) ----------------------------------------------- */

/*
 * Opcodes 77 and 92 both carry the transform varbit/varp and the transform
 * list; 92 adds a default loc the decoder parks in the last slot, where 77
 * leaves -1. Same shape as npc's 106/118 pair. 242 writes them as 97/98, with
 * three-byte loc ids (0xffffff none). One table, so one of the two opcodes is
 * stated: the later one's.
 */
static void
loc_read_multi(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    bool with_default,
    int id_kind /* 0 u16, 1 big-smart, 2 u24, 3 i32 (wide) */,
    enum RSCache_VarIdWidth var_width)
{
    int none = id_kind == 3 ? -1 : id_kind == 2 ? 0xffffff : 65535;

    loc->transform_varbit = RSCache_VarIdGet(buffer, var_width);
    loc->transform_varp = RSCache_VarIdGet(buffer, var_width);

    int var3 = -1;
    if( with_default )
    {
        var3 = id_kind == 3   ? (int)g4_1234(buffer)
               : id_kind == 2 ? g3_123(buffer)
               : id_kind == 1 ? gsmart2or4null(buffer)
                              : g2_12(buffer);
        if( var3 == none )
            var3 = -1;
    }

    int count = g1(buffer);
    RSCACHE_FREE(loc->transforms);
    loc->transform_count = count + 2;
    loc->transforms = RSCACHE_MALLOC((count + 2) * sizeof(int));
    assert(loc->transforms);

    for( int i = 0; i <= count; i++ )
    {
        int transform = id_kind == 3   ? (int)g4_1234(buffer)
                        : id_kind == 2 ? g3_123(buffer)
                        : id_kind == 1 ? gsmart2or4null(buffer)
                                       : g2_12(buffer);
        if( transform == none )
            transform = -1;
        loc->transforms[i] = transform;
    }

    loc->transforms[count + 1] = var3;
    if( with_default )
    {
        LOCP_STATE(loc, MULTI_DEFAULT);
        LOCP_UNSTATE(loc, MULTI);
    }
    else
    {
        LOCP_STATE(loc, MULTI);
        LOCP_UNSTATE(loc, MULTI_DEFAULT);
    }
}

/* 77 (no default) / 92 (default): u16 ids. */
static bool
loc_multi_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    loc_read_multi(LOC_DEF(record), buffer, state->code == 92, 0, RSCACHE_VAR_ID_U16);
    return true;
}

/* 727: big-smart ids. */
static bool
loc_multi_big_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    loc_read_multi(LOC_DEF(record), buffer, state->code == 92, 1, RSCACHE_VAR_ID_U16);
    return true;
}

/* Wide ids (docs/PACK_REVCONFIG.md, "Wide ids on the client"): 97 / 98 with
 * four-byte varbit, varp and loc ids, -1 none. */
static bool
loc_multi32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    loc_read_multi(LOC_DEF(record), buffer, state->code == 98, 3, RSCACHE_VAR_ID_I32);
    return true;
}

/* 242+: 97 (no default) / 98 (default), u24 ids. */
static bool
loc_multi24_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    loc_read_multi(LOC_DEF(record), buffer, state->code == 98, 2, RSCACHE_VAR_ID_U16);
    return true;
}

static void
loc_write_multi(
    const struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    int id_kind /* 0 u16, 1 big-smart, 2 u24, 3 i32 */,
    enum RSCache_VarIdWidth var_width)
{
    bool multi_default = LOCP_HAS(loc, MULTI_DEFAULT);
    if( !LOCP_HAS(loc, MULTI) && !multi_default )
        return;

    assert(loc->transforms);
    assert(loc->transform_count >= 2);
    int trailing = loc->transforms[loc->transform_count - 1];
    int listed = loc->transform_count - 1;
    bool multi24 = id_kind == 2;
    bool multi32 = id_kind == 3;

    if( multi24 || multi32 )
        p1(buffer, multi_default ? 98 : 97);
    else
        p1(buffer, multi_default ? 92 : 77);
    RSCache_VarIdPut(buffer, var_width, loc->transform_varbit);
    RSCache_VarIdPut(buffer, var_width, loc->transform_varp);
    if( multi_default )
    {
        if( multi32 )
            p4_1234(buffer, trailing);
        else if( multi24 )
            p3_123(buffer, trailing == -1 ? 0xffffff : trailing);
        else
            loc_write_short_id(buffer, id_kind == 1, trailing == -1 ? 65535 : trailing);
    }
    p1(buffer, listed - 1);
    for( int i = 0; i < listed; i++ )
    {
        if( multi32 )
            p4_1234(buffer, loc->transforms[i]);
        else if( multi24 )
            p3_123(buffer, loc->transforms[i] == -1 ? 0xffffff : loc->transforms[i]);
        else
            loc_write_short_id(
                buffer, id_kind == 1, loc->transforms[i] == -1 ? 65535 : loc->transforms[i]);
    }
}

/*
 * What loc_write_multi can write so that it decodes back (L4): one of the two
 * statements; the varbit and varp at the layout's var width (narrow: u16, 65535
 * none); the list
 * count a byte; the ids as the layout spells them (`none` is what decodes to
 * -1, so it is not a value an id may hold); and without a default, the
 * trailing slot -1, where the decoder parks "no default".
 */
static bool
loc_multi_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    int id_kind /* 0 u16, 1 big-smart, 2 u24, 3 i32 */,
    enum RSCache_VarIdWidth var_width)
{
    bool multi = LOCP_HAS(loc, MULTI);
    bool multi_default = LOCP_HAS(loc, MULTI_DEFAULT);
    if( !multi && !multi_default )
        return true;
    if( multi && multi_default )
        return false;

    assert(loc->transforms);
    assert(loc->transform_count >= 2);
    if( loc->transform_count - 2 > 0xFF )
        return false;
    if( !RSCache_VarIdFits(var_width, loc->transform_varbit) )
        return false;
    if( !RSCache_VarIdFits(var_width, loc->transform_varp) )
        return false;
    if( !multi_default && loc->transforms[loc->transform_count - 1] != -1 )
        return false;
    for( int i = 0; i < loc->transform_count; i++ )
    {
        int id = loc->transforms[i];
        if( id < -1 )
            return false;
        if( id_kind == 0 && id > 65534 )
            return false;
        if( id_kind == 1 && id == 65535 )
            return false;
        if( id_kind == 2 && id > 0xFFFFFE )
            return false;
    }
    return true;
}

static bool
loc_multi_u16_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_multi_fits(loc, 0, RSCACHE_VAR_ID_U16);
}

static bool
loc_multi_big_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_multi_fits(loc, 1, RSCACHE_VAR_ID_U16);
}

static bool
loc_multi24_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_multi_fits(loc, 2, RSCACHE_VAR_ID_U16);
}

static bool
loc_multi32_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_multi_fits(loc, 3, RSCACHE_VAR_ID_I32);
}

static void
loc_multi_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_write_multi(LOC_CDEF(record), buffer, 0, RSCACHE_VAR_ID_U16);
}

static void
loc_multi_big_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_write_multi(LOC_CDEF(record), buffer, 1, RSCACHE_VAR_ID_U16);
}

static void
loc_multi24_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_write_multi(LOC_CDEF(record), buffer, 2, RSCACHE_VAR_ID_U16);
}

static void
loc_multi32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_write_multi(LOC_CDEF(record), buffer, 3, RSCACHE_VAR_ID_I32);
}

/* ---- ambient sound ------------------------------------------------------- */

/*
 * Opcodes 78 and 79 are **not** mutually exclusive: 78 carries a single sound
 * id, 79 the retrigger interval plus a list of ids, and real records carry both
 * (loc 16433 in cache.osrs230 does). Both also carry distance and the
 * OldSchool `retain` byte; the later opcode wins on decode, and both are written
 * from the same struct values.
 *
 * The retain byte is not universal: RS2 never writes it (LocType.decodeOpcode
 * gates it on `game === "oldschool"`), and neither does the Kronos build of
 * OldSchool 184. Those layouts list the `_bare` handlers.
 */
static bool
loc_sound_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->ambient_sound_id = g2_12(buffer);
    loc->ambient_sound_distance = g1(buffer);
    loc->ambient_sound_retain = g1(buffer);
    return true;
}

static bool
loc_sound_bare_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->ambient_sound_id = g2_12(buffer);
    loc->ambient_sound_distance = g1(buffer);
    return true;
}

static void
loc_sound_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    p1(buffer, row->code);
    p2_12(buffer, loc->ambient_sound_id);
    p1(buffer, loc->ambient_sound_distance);
    p1(buffer, loc->ambient_sound_retain);
}

static void
loc_sound_bare_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    p1(buffer, row->code);
    p2_12(buffer, loc->ambient_sound_id);
    p1(buffer, loc->ambient_sound_distance);
}

/* 78: the id u16, distance a byte; the retain byte, or (`bare`) none, so a
 * record holding one cannot go out bare (L4). */
static bool
loc_sound_common_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    bool bare)
{
    if( loc->ambient_sound_distance < 0 || loc->ambient_sound_distance > 0xFF )
        return false;
    if( bare )
        return loc->ambient_sound_retain == 0;
    return loc->ambient_sound_retain >= 0 && loc->ambient_sound_retain <= 0xFF;
}

static bool
loc_sound_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc->ambient_sound_id >= 0 && loc->ambient_sound_id <= 0xFFFF &&
           loc_sound_common_fits(loc, false);
}

static bool
loc_sound_bare_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc->ambient_sound_id >= 0 && loc->ambient_sound_id <= 0xFFFF &&
           loc_sound_common_fits(loc, true);
}

static bool
loc_sound_random_common_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    bool bare)
{
    if( loc->ambient_sound_ticks_min < 0 || loc->ambient_sound_ticks_min > 0xFFFF ||
        loc->ambient_sound_ticks_max < 0 || loc->ambient_sound_ticks_max > 0xFFFF )
        return false;
    if( !loc_sound_common_fits(loc, bare) )
        return false;
    if( loc->ambient_sound_id_count < 0 || loc->ambient_sound_id_count > 0xFF )
        return false;
    if( loc->ambient_sound_id_count > 0 )
        assert(loc->ambient_sound_ids);
    for( int i = 0; i < loc->ambient_sound_id_count; i++ )
    {
        if( loc->ambient_sound_ids[i] < 0 || loc->ambient_sound_ids[i] > 0xFFFF )
            return false;
    }
    return true;
}

static bool
loc_sound_random_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_sound_random_common_fits(loc, false);
}

static bool
loc_sound_random_bare_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_sound_random_common_fits(loc, true);
}

static void
loc_read_sound_ids(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer)
{
    int count = g1(buffer);
    RSCACHE_FREE(loc->ambient_sound_ids);
    loc->ambient_sound_ids = NULL;
    loc->ambient_sound_id_count = count;
    if( count > 0 )
    {
        loc->ambient_sound_ids = RSCACHE_MALLOC(count * sizeof(int));
        assert(loc->ambient_sound_ids);
        for( int i = 0; i < count; i++ )
            loc->ambient_sound_ids[i] = g2_12(buffer);
    }
}

static void
loc_write_sound_ids(
    const struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer)
{
    p1(buffer, loc->ambient_sound_id_count);
    for( int i = 0; i < loc->ambient_sound_id_count; i++ )
        p2_12(buffer, loc->ambient_sound_ids[i]);
}

static bool
loc_sound_random_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->ambient_sound_ticks_min = g2_12(buffer);
    loc->ambient_sound_ticks_max = g2_12(buffer);
    loc->ambient_sound_distance = g1(buffer);
    loc->ambient_sound_retain = g1(buffer);
    loc_read_sound_ids(loc, buffer);
    return true;
}

static bool
loc_sound_random_bare_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->ambient_sound_ticks_min = g2_12(buffer);
    loc->ambient_sound_ticks_max = g2_12(buffer);
    loc->ambient_sound_distance = g1(buffer);
    loc_read_sound_ids(loc, buffer);
    return true;
}

static void
loc_sound_random_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    p1(buffer, row->code);
    p2_12(buffer, loc->ambient_sound_ticks_min);
    p2_12(buffer, loc->ambient_sound_ticks_max);
    p1(buffer, loc->ambient_sound_distance);
    p1(buffer, loc->ambient_sound_retain);
    loc_write_sound_ids(loc, buffer);
}

static void
loc_sound_random_bare_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    p1(buffer, row->code);
    p2_12(buffer, loc->ambient_sound_ticks_min);
    p2_12(buffer, loc->ambient_sound_ticks_max);
    p1(buffer, loc->ambient_sound_distance);
    loc_write_sound_ids(loc, buffer);
}

/* OldSchool 220+ 93: the sound fades. */
static bool
loc_sound_fade_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->sound_fade_in_curve = g1(buffer);
    loc->sound_fade_in_duration = g2_12(buffer);
    loc->sound_fade_out_curve = g1(buffer);
    loc->sound_fade_out_duration = g2_12(buffer);
    return true;
}

static void
loc_sound_fade_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    p1(buffer, row->code);
    p1(buffer, loc->sound_fade_in_curve);
    p2_12(buffer, loc->sound_fade_in_duration);
    p1(buffer, loc->sound_fade_out_curve);
    p2_12(buffer, loc->sound_fade_out_duration);
}

static bool
loc_sound_fade_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc->sound_fade_in_curve >= 0 && loc->sound_fade_in_curve <= 0xFF &&
           loc->sound_fade_out_curve >= 0 && loc->sound_fade_out_curve <= 0xFF &&
           loc->sound_fade_in_duration >= 0 && loc->sound_fade_in_duration <= 0xFFFF &&
           loc->sound_fade_out_duration >= 0 && loc->sound_fade_out_duration <= 0xFFFF;
}

/* ---- entity ops (rev 237+ 100/101/102) ----------------------------------- */

/* Each list is one opcode per entry. */
static bool
loc_sub_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeSubOp(&LOC_DEF(record)->entity_ops, buffer);
    return true;
}

static bool
loc_cond_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondOp(&LOC_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_U16);
    return true;
}

static bool
loc_cond_sub_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondSubOp(&LOC_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_U16);
    return true;
}

/* Wide varp and varbit ids (docs/PACK_REVCONFIG.md): 101 / 102 with four-byte
 * var ids, -1 none. */
static bool
loc_cond_op_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondOp(&LOC_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_I32);
    return true;
}

static bool
loc_cond_sub_op_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondSubOp(&LOC_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_I32);
    return true;
}

/* All three lists (and any plain op the entity ops hold) in one group: a list
 * is stated exactly when it has entries, so writing the lists is writing their
 * presence. */
static void
loc_entity_ops_write(
    const struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    enum RSCache_VarIdWidth var_width)
{
    assert(LOCP_HAS(loc, SUB_OPS) == (loc->entity_ops.sub_ops_count > 0));
    assert(LOCP_HAS(loc, COND_OPS) == (loc->entity_ops.cond_ops_count > 0));
    assert(LOCP_HAS(loc, COND_SUB_OPS) == (loc->entity_ops.cond_sub_ops_count > 0));
    RSCache_EntityOpsEncode(&loc->entity_ops, buffer, 30, 100, 101, 102, var_width);
}

static void
loc_entity_ops_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_entity_ops_write(LOC_CDEF(record), buffer, RSCACHE_VAR_ID_U16);
}

static void
loc_entity_ops_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_entity_ops_write(LOC_CDEF(record), buffer, RSCACHE_VAR_ID_I32);
}

static bool
loc_byte(int v)
{
    return v >= 0 && v <= 0xFF;
}

static bool
loc_u16(int v)
{
    return v >= 0 && v <= 0xFFFF;
}

/* Each entry's widths as 100/101/102 write them (L4). Plain ops are not the
 * entity ops' in a loc (they are `actions`), and a decode never puts one
 * there: one would be written at 30 + i and come back as an action. */
static bool
loc_entity_ops_fit(
    const struct RSCache_Dat2ConfigLoc* loc,
    enum RSCache_VarIdWidth var_width)
{
    const struct RSCache_EntityOps* ops = &loc->entity_ops;
    for( int i = 0; i < RSCACHE_ENTITY_OPS_SLOTS; i++ )
    {
        if( ops->ops[i] )
            return false;
    }
    for( int i = 0; i < ops->sub_ops_count; i++ )
    {
        if( !loc_byte(ops->sub_ops[i].index) || !loc_byte(ops->sub_ops[i].sub_id) )
            return false;
    }
    for( int i = 0; i < ops->cond_ops_count; i++ )
    {
        const struct RSCache_EntityCondOp* op = &ops->cond_ops[i];
        if( !loc_byte(op->index) || !RSCache_VarIdFits(var_width, op->varp_id) ||
            !RSCache_VarIdFits(var_width, op->varbit_id) )
            return false;
    }
    for( int i = 0; i < ops->cond_sub_ops_count; i++ )
    {
        const struct RSCache_EntityCondSubOp* op = &ops->cond_sub_ops[i];
        if( !loc_byte(op->index) || !loc_u16(op->sub_id) ||
            !RSCache_VarIdFits(var_width, op->varp_id) ||
            !RSCache_VarIdFits(var_width, op->varbit_id) )
            return false;
    }
    return true;
}

static bool
loc_entity_ops_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_entity_ops_fit(loc, RSCACHE_VAR_ID_U16);
}

static bool
loc_entity_ops_i32_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_entity_ops_fit(loc, RSCACHE_VAR_ID_I32);
}

/* ---- lists --------------------------------------------------------------- */

/* How a form writes a seq id: u16 (65535 none), (727) big-smart, or (a wide
 * set with `seq`, docs/PACK_REVCONFIG.md) i32, -1 none. */
enum LocSeqWidth
{
    LOC_SEQ_U16 = 0,
    LOC_SEQ_BIGSMART = 1,
    LOC_SEQ_I32 = 2,
};

/* 106: random animations, `u8 count`, count x (id, u8 delay); ids in the
 * form's seq width. */
static void
loc_read_random_anims(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    enum LocSeqWidth width)
{
    int count = g1(buffer);
    RSCACHE_FREE(loc->random_seq_ids);
    RSCACHE_FREE(loc->random_seq_delays);
    loc->random_seq_ids = NULL;
    loc->random_seq_delays = NULL;
    loc->random_seq_id_count = count;
    if( count > 0 )
    {
        loc->random_seq_ids = RSCACHE_MALLOC(count * sizeof(int));
        loc->random_seq_delays = RSCACHE_MALLOC(count * sizeof(int));
        assert(loc->random_seq_ids);
        assert(loc->random_seq_delays);
        for( int i = 0; i < count; i++ )
        {
            loc->random_seq_ids[i] = width == LOC_SEQ_I32        ? g4_1234(buffer)
                                     : width == LOC_SEQ_BIGSMART ? gsmart2or4null(buffer)
                                                                 : g2_12(buffer);
            loc->random_seq_delays[i] = g1(buffer);
        }
    }
}

static void
loc_write_random_anims(
    const struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    int code,
    enum LocSeqWidth width)
{
    p1(buffer, code);
    p1(buffer, loc->random_seq_id_count);
    for( int i = 0; i < loc->random_seq_id_count; i++ )
    {
        if( width == LOC_SEQ_I32 )
            p4_1234(buffer, loc->random_seq_ids[i]);
        else
            loc_write_short_id(buffer, width == LOC_SEQ_BIGSMART, loc->random_seq_ids[i]);
        p1(buffer, loc->random_seq_delays[i]);
    }
}

static bool
loc_random_anims_fit(
    const struct RSCache_Dat2ConfigLoc* loc,
    enum LocSeqWidth width)
{
    if( !loc_byte(loc->random_seq_id_count) )
        return false;
    if( loc->random_seq_id_count > 0 )
    {
        assert(loc->random_seq_ids);
        assert(loc->random_seq_delays);
    }
    for( int i = 0; i < loc->random_seq_id_count; i++ )
    {
        int id = loc->random_seq_ids[i];
        if( width == LOC_SEQ_U16 ? !loc_u16(id) : id < -1 )
            return false;
        if( !loc_byte(loc->random_seq_delays[i]) )
            return false;
    }
    return true;
}

static bool
loc_random_anims_u16_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_random_anims_fit(loc, LOC_SEQ_U16);
}

static bool
loc_random_anims_big_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_random_anims_fit(loc, LOC_SEQ_BIGSMART);
}

static bool
loc_random_anims_i32_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_random_anims_fit(loc, LOC_SEQ_I32);
}

static bool
loc_random_anims_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_read_random_anims(LOC_DEF(record), buffer, LOC_SEQ_U16);
    return true;
}

static bool
loc_random_anims_big_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_read_random_anims(LOC_DEF(record), buffer, LOC_SEQ_BIGSMART);
    return true;
}

static bool
loc_random_anims_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_read_random_anims(LOC_DEF(record), buffer, LOC_SEQ_I32);
    return true;
}

static void
loc_random_anims_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    loc_write_random_anims(LOC_CDEF(record), buffer, row->code, LOC_SEQ_U16);
}

static void
loc_random_anims_big_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    loc_write_random_anims(LOC_CDEF(record), buffer, row->code, LOC_SEQ_BIGSMART);
}

static void
loc_random_anims_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    loc_write_random_anims(LOC_CDEF(record), buffer, row->code, LOC_SEQ_I32);
}

/* 160: campaigns, `u8 count`, count x u16. */
static bool
loc_campaigns_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    int count = g1(buffer);
    RSCACHE_FREE(loc->campaign_ids);
    loc->campaign_ids = NULL;
    loc->campaign_id_count = count;
    if( count > 0 )
    {
        loc->campaign_ids = RSCACHE_MALLOC(count * sizeof(int));
        assert(loc->campaign_ids);
        for( int i = 0; i < count; i++ )
            loc->campaign_ids[i] = g2_12(buffer);
    }
    return true;
}

static void
loc_campaigns_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    p1(buffer, row->code);
    p1(buffer, loc->campaign_id_count);
    for( int i = 0; i < loc->campaign_id_count; i++ )
        p2_12(buffer, loc->campaign_ids[i]);
}

static bool
loc_campaigns_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    if( !loc_byte(loc->campaign_id_count) )
        return false;
    if( loc->campaign_id_count > 0 )
        assert(loc->campaign_ids);
    for( int i = 0; i < loc->campaign_id_count; i++ )
    {
        if( !loc_u16(loc->campaign_ids[i]) )
            return false;
    }
    return true;
}

/* Release the params (RSCache_Dat2ConfigLocFreeInplace, and a repeated 249). */
static void
loc_params_free(struct RSCache_Params* params)
{
    if( params->values )
    {
        for( int i = 0; i < params->count; i++ )
            RSCACHE_FREE(params->values[i]);
        RSCACHE_FREE(params->values);
    }
    RSCACHE_FREE(params->keys);
    RSCACHE_FREE(params->kinds);
    memset(params, 0, sizeof(*params));
}

/* 249: params. A repeated 249 replaces the earlier params and frees them
 * (L3: they leaked). A block that runs past the record leaves no arrays
 * (RSCache_BufferGparams logs it): the record is rejected rather than stated
 * with empty params, which an encoder would write back as a real empty block;
 * an earlier 249's params are gone with it, and so is their statement. */
static bool
loc_params_read(
    void* record,
    struct RSCache_Buffer* buffer,
    enum RSCache_ParamKey key_width)
{
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc_params_free(&loc->params);
    RSCache_BufferGparams(buffer, &loc->params, key_width);
    if( loc->params.keys )
        return true;
    LOCP_UNSTATE(loc, PARAMS);
    return false;
}

/* 3-byte keys: every Jagex layout. */
static bool
loc_params_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return loc_params_read(record, buffer, RSCACHE_PARAM_KEY_U24);
}

static void
loc_params_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    pparams(buffer, &LOC_CDEF(record)->params, RSCACHE_PARAM_KEY_U24);
}

/* 4-byte keys: the forms of a wide set with `param`, and the server's bodies
 * (loc_osrs_param_v1, loc_osrs_wide_param_v3). */
static bool
loc_params_u32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return loc_params_read(record, buffer, RSCACHE_PARAM_KEY_U32);
}

static void
loc_params_u32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    pparams(buffer, &LOC_CDEF(record)->params, RSCACHE_PARAM_KEY_U32);
}

/* A count byte, keys the form's width holds, and kinds the reader tells
 * apart; a decoded value is never NULL (pparams would write one as "" or 0). */
static bool
loc_params_fits_width(
    const struct RSCache_Dat2ConfigLoc* loc,
    int key_max)
{
    const struct RSCache_Params* params = &loc->params;
    if( !loc_byte(params->count) )
        return false;
    if( params->count > 0 )
    {
        assert(params->keys);
        assert(params->values);
    }
    for( int i = 0; i < params->count; i++ )
    {
        int kind = params->kinds ? params->kinds[i] : RSCACHE_PARAM_INT;
        if( params->keys[i] < 0 || params->keys[i] > key_max )
            return false;
        if( kind != RSCACHE_PARAM_INT && kind != RSCACHE_PARAM_STRING && kind != RSCACHE_PARAM_LONG )
            return false;
        if( !params->values[i] )
            return false;
    }
    return true;
}

static bool
loc_params_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_params_fits_width(loc, 0xFFFFFF);
}

static bool
loc_params_u32_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_params_fits_width(loc, 0x7FFFFFFF);
}

/* ---- encode checks (L4) -------------------------------------------------- */

/* The models fits, per writer. */
static bool
loc_models_u16_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_models_osrs_fits(loc, false);
}

static bool
loc_models_int_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_models_osrs_fits(loc, true);
}

static bool
loc_models_nested_u16_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_models_nested_fits(loc, false);
}

static bool
loc_models_nested_big_fits(
    const struct RSCache_Dat2ConfigLoc* loc,
    const struct RSCache_OpRow* row)
{
    (void)row;
    return loc_models_nested_fits(loc, true);
}

typedef void (*LocPut)(const void*, struct RSCache_Buffer*, const struct RSCache_OpRow*);
typedef bool (*LocFits)(const struct RSCache_Dat2ConfigLoc*, const struct RSCache_OpRow*);

/*
 * Every put any loc form lists, with what it can write: `fits` answers whether
 * the record's values go out through it so that they decode back, and a put
 * on a row with no field (it decides from the record) names the fields it
 * writes. A put missing here is a programming error (asserted), so a new put
 * cannot skip its check.
 */
static const struct
{
    LocPut put;
    LocFits fits;
    int fields[3]; /* for a row with no field; -1 ends */
} k_loc_puts[] = {
    { loc_models_u16_put, loc_models_u16_fits,
      { RSCACHE_LOC_FIELD_MODELS, RSCACHE_LOC_FIELD_MODELS_FLAT, -1 } },
    { loc_models_int_put, loc_models_int_fits,
      { RSCACHE_LOC_FIELD_MODELS, RSCACHE_LOC_FIELD_MODELS_FLAT, -1 } },
    { loc_models_nested_u16_put, loc_models_nested_u16_fits, { RSCACHE_LOC_FIELD_MODELS, -1, -1 } },
    { loc_models_nested_big_put, loc_models_nested_big_fits, { RSCACHE_LOC_FIELD_MODELS, -1, -1 } },
    { loc_multi_u16_put, loc_multi_u16_fits,
      { RSCACHE_LOC_FIELD_MULTI, RSCACHE_LOC_FIELD_MULTI_DEFAULT, -1 } },
    { loc_multi_big_put, loc_multi_big_fits,
      { RSCACHE_LOC_FIELD_MULTI, RSCACHE_LOC_FIELD_MULTI_DEFAULT, -1 } },
    { loc_multi24_put, loc_multi24_fits,
      { RSCACHE_LOC_FIELD_MULTI, RSCACHE_LOC_FIELD_MULTI_DEFAULT, -1 } },
    { loc_multi32_put, loc_multi32_fits,
      { RSCACHE_LOC_FIELD_MULTI, RSCACHE_LOC_FIELD_MULTI_DEFAULT, -1 } },
    { loc_entity_ops_put, loc_entity_ops_fits,
      { RSCACHE_LOC_FIELD_SUB_OPS, RSCACHE_LOC_FIELD_COND_OPS, RSCACHE_LOC_FIELD_COND_SUB_OPS } },
    { loc_entity_ops_i32_put, loc_entity_ops_i32_fits,
      { RSCACHE_LOC_FIELD_SUB_OPS, RSCACHE_LOC_FIELD_COND_OPS, RSCACHE_LOC_FIELD_COND_SUB_OPS } },
    { loc_raw_put, loc_always_fits, { -1, -1, -1 } },
    { loc_flag_put, loc_always_fits, { -1, -1, -1 } },
    { loc_name_nl_put, loc_name_nl_fits, { -1, -1, -1 } },
    { loc_name_nul_put, loc_name_nul_fits, { -1, -1, -1 } },
    { loc_desc_nl_put, loc_desc_nl_fits, { -1, -1, -1 } },
    { loc_desc_nul_put, loc_desc_nul_fits, { -1, -1, -1 } },
    { loc_action_nl_put, loc_action_nl_fits, { -1, -1, -1 } },
    { loc_action_nul_put, loc_action_nul_fits, { -1, -1, -1 } },
    { loc_action150_nl_put, loc_action_nl_fits, { -1, -1, -1 } },
    { loc_action150_nul_put, loc_action_nul_fits, { -1, -1, -1 } },
    { loc_size_x_put, loc_size_x_fits, { -1, -1, -1 } },
    { loc_size_z_put, loc_size_z_fits, { -1, -1, -1 } },
    { loc_interactive_put, loc_interactive_fits, { -1, -1, -1 } },
    { loc_wall_width_put, loc_wall_width_fits, { -1, -1, -1 } },
    { loc_ambient_put, loc_ambient_fits, { -1, -1, -1 } },
    { loc_map_function_put, loc_map_function_fits, { -1, -1, -1 } },
    { loc_category_put, loc_category_fits, { -1, -1, -1 } },
    { loc_resize_x_put, loc_resize_x_fits, { -1, -1, -1 } },
    { loc_resize_height_put, loc_resize_height_fits, { -1, -1, -1 } },
    { loc_resize_z_put, loc_resize_z_fits, { -1, -1, -1 } },
    { loc_map_scene_put, loc_map_scene_fits, { -1, -1, -1 } },
    { loc_force_approach_put, loc_force_approach_fits, { -1, -1, -1 } },
    { loc_offset_x_put, loc_offset_x_fits, { -1, -1, -1 } },
    { loc_offset_y_put, loc_offset_y_fits, { -1, -1, -1 } },
    { loc_offset_z_put, loc_offset_z_fits, { -1, -1, -1 } },
    { loc_raise_object_put, loc_raise_object_fits, { -1, -1, -1 } },
    { loc_fade_curve_put, loc_fade_curve_fits, { -1, -1, -1 } },
    { loc_sound_visibility_put, loc_sound_visibility_fits, { -1, -1, -1 } },
    { loc_raise_put, loc_raise_fits, { -1, -1, -1 } },
    { loc_anim_u16_put, loc_anim_u16_fits, { -1, -1, -1 } },
    { loc_anim_big_put, loc_anim_big_fits, { -1, -1, -1 } },
    { loc_contrast_jag_put, loc_contrast_jag_fits, { -1, -1, -1 } },
    { loc_contrast_dat2_put, loc_contrast_dat2_fits, { -1, -1, -1 } },
    { loc_recolours_put, loc_recolours_fits, { -1, -1, -1 } },
    { loc_retextures_put, loc_retextures_fits, { -1, -1, -1 } },
    { loc_contour_height_put, loc_contour_height_fits, { -1, -1, -1 } },
    { loc_contour_param_put, loc_contour_param_fits, { -1, -1, -1 } },
    { loc_contour_bare_put, loc_contour_bare_fits, { -1, -1, -1 } },
    { loc_sound_put, loc_sound_fits, { -1, -1, -1 } },
    { loc_sound_bare_put, loc_sound_bare_fits, { -1, -1, -1 } },
    { loc_sound_random_put, loc_sound_random_fits, { -1, -1, -1 } },
    { loc_sound_random_bare_put, loc_sound_random_bare_fits, { -1, -1, -1 } },
    { loc_sound_fade_put, loc_sound_fade_fits, { -1, -1, -1 } },
    { loc_random_anims_u16_put, loc_random_anims_u16_fits, { -1, -1, -1 } },
    { loc_random_anims_big_put, loc_random_anims_big_fits, { -1, -1, -1 } },
    { loc_random_anims_i32_put, loc_random_anims_i32_fits, { -1, -1, -1 } },
    { loc_anim_i32_put, loc_anim_i32_fits, { -1, -1, -1 } },
    { loc_campaigns_put, loc_campaigns_fits, { -1, -1, -1 } },
    { loc_params_put, loc_params_fits, { -1, -1, -1 } },
    { loc_params_u32_put, loc_params_u32_fits, { -1, -1, -1 } },
};

#define LOC_PUT_COUNT ((int)(sizeof(k_loc_puts) / sizeof(k_loc_puts[0])))

/*
 * Whether `form` can write `loc` so that decoding the bytes gives it back
 * (L4): every stated field has an opcode in this layout that writes it, every
 * value fits that opcode's width, and every kept raw op is one this layout
 * reads with that payload shape. False refuses the record (Encode returns 0)
 * rather than assert in the buffer, write a truncated value, or drop a field.
 * Each loc form's encode_check is this, for itself.
 */
static bool
loc_encode_check(
    const struct RSCache_OpForm* form,
    const void* record)
{
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    bool covered[RSCACHE_LOC_FIELD_COUNT];
    memset(covered, 0, sizeof(covered));

    for( int r = 0; r < form->row_count; r++ )
    {
        const struct RSCache_OpRow* row = &form->rows[r];
        if( !row->put )
            continue;
        int k = 0;
        while( k < LOC_PUT_COUNT && k_loc_puts[k].put != row->put )
            k++;
        assert(k < LOC_PUT_COUNT);

        if( row->field != RSCACHE_OP_NO_FIELD )
        {
            covered[row->field] = true;
            if( !RSCache_PresenceHas(&loc->present, row->field) )
                continue;
        }
        else
        {
            for( int f = 0; f < 3; f++ )
            {
                if( k_loc_puts[k].fields[f] >= 0 )
                    covered[k_loc_puts[k].fields[f]] = true;
            }
        }
        if( !k_loc_puts[k].fits(loc, row) )
            return false;
    }

    for( int f = 0; f < RSCACHE_LOC_FIELD_COUNT; f++ )
    {
        if( RSCache_PresenceHas(&loc->present, f) && !covered[f] )
            return false;
    }

    /* A model table with nothing stated to write it under: the low-detail one
     * of a layout whose put is gated on presence is caught by that put's fits;
     * one in a layout with no model put at all is caught here. */
    if( loc_table_has_entries(&loc->low_detail_model_table) && !covered[RSCACHE_LOC_FIELD_MODELS] )
        return false;

    for( int i = 0; i < loc->raw_op_count; i++ )
    {
        const struct RSCache_Dat2ConfigLocRawOp* op = &loc->raw_ops[i];
        if( op->code <= 0 || op->code > 0xFF )
            return false;
        const struct RSCache_OpRow* row = RSCache_OpFormRow(form, op->code);
        if( !row || row->put != loc_raw_put || loc_raw_kind_of(row) != op->kind )
            return false;
        if( !loc_raw_size_fits(op) )
            return false;
    }
    return true;
}

#undef LOCP_HAS
#undef LOCP_STATE
#undef LOCP_UNSTATE
