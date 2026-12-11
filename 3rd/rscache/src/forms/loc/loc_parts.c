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
 * Every body is lifted from the pre-forms decoder/encoder
 * (src/datatypes/dat2_config_loc.c at 7e3e560b) unchanged in effect:
 * byte-identical output, identical records, identical log lines, including
 * the quirks noted inline. test/test_loc_forms.c holds them to that against a
 * verbatim copy of the old code.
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

/* A payload-free opcode this record type does not keep (25, 88, 103, ...;
 * and an era's reading of an opcode as a bare flag: RS2 82/90/91, pre-242
 * 97/98, pre-220 96). */
static bool
loc_noop_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    (void)state;
    return true;
}

/* An opcode this layout does not have, but which the old decoder refused
 * without a log line (6 and 7 before rev 237). */
static bool
loc_reject_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    (void)state;
    return false;
}

/* Consumed, not stored. */
static bool
loc_skip_u8_get(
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
loc_skip_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g2_12(buffer); // Skip unsigned short
    return true;
}

static bool
loc_skip_u8_u16_get(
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

static bool
loc_skip_2u16_get(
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

static bool
loc_skip_4s8_get(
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

static bool
loc_skip_ushortsmart_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    gsmart1or2(buffer);
    return true;
}

/* RS2 per-model recolour palette indices (42). OSRS has no equivalent loc
 * opcode; consume it so the record remains aligned. A count past the end of
 * the record rejects it. */
static bool
loc_rs2_palette_skip_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int count = g1(buffer);
    if( buffer->position + (uint32_t)count > buffer->size )
        return false;
    buffer->position += (uint32_t)count;
    return true;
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

/* ---- model tables -------------------------------------------------------- */

/*
 * Drop any shape/model table a previous opcode in THIS record already
 * installed.
 *
 * The RS2 nested form writes loc->model_table outright, and so do opcodes 1,
 * 5, 6 and 7 when they install the first table. (A second 1/5/6/7 table does
 * not replace it: it goes to low_detail_model_table; see
 * loc_model_table_held.) Releasing first keeps a replaced table from leaking,
 * and costs nothing when all three are NULL.
 */
static void
loc_release_model_table(struct RSCache_Dat2ConfigLoc* loc)
{
    if( loc->model_table.models )
    {
        for( int i = 0; i < loc->model_table.count; i++ )
            RSCACHE_FREE(loc->model_table.models[i]);
        RSCACHE_FREE(loc->model_table.models);
        loc->model_table.models = NULL;
    }
    RSCACHE_FREE(loc->model_table.shapes);
    loc->model_table.shapes = NULL;
    RSCACHE_FREE(loc->model_table.lengths);
    loc->model_table.lengths = NULL;
    loc->model_table.count = 0;
    loc->model_table.opcode = 0;
}

/*
 * A record may state a model table (opcode 1, 5, 6 or 7) twice. The client
 * has one table slot (var4/var5). It keeps the FIRST table stated unless it
 * runs in low memory, where a later one replaces it:
 *   OSRS 239 deob class393 opcodes 6 and 7 (class393.java:438,454):
 *       if( var4 != null && !field4926 ) skip; else read
 *       field4926 is client.field831 (Statics.java:31921)
 *   OSRS 242 deob class406 opcodes 6 and 7 (class406.java:536,562):
 *       if( var4 == null || field4985 ) read; else skip
 *       field4985 is client.field1101 (Statics.method5294)
 * So a record has a regular table and a low-detail one. The decoder discards
 * neither and picks neither: the first goes to model_table, the second to
 * low_detail_model_table, and the caller applies the low-memory rule
 * (ToriRS_LocationModelTable). No cache states a third (cache.osrs243: 202
 * records state two); one would have nowhere to go, so it aborts the decode
 * rather than drop a table. Seers' Village shows the difference: its roofkit
 * (25913) lists the slate roofs 15211..15228 first and the flat placeholders
 * 27349..27374 second.
 */
static bool
loc_model_table_held(const struct RSCache_Dat2ConfigLoc* loc)
{
    return loc->model_table.models != NULL;
}

/* Read the opcode-1/5/6/7 table that follows the held one into
 * low_detail_model_table. `count` (> 0) has been read. Ids are g4 for 6/7 and
 * g2 for 1/5 (no layout that reads 1/5 flat widens them). */
static void
loc_read_low_detail_table(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    int opcode,
    int count,
    bool shaped,
    bool int_ids)
{
    struct RSCache_Dat2ConfigLocModelTable* table;

    assert(count > 0);
    /* A third model table: see loc_model_table_held. */
    assert(loc->low_detail_model_table.count == 0);
    table = &loc->low_detail_model_table;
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

/* Release the low-detail table (RSCache_Dat2ConfigLocFreeInplace). */
static void
loc_free_low_detail_table(struct RSCache_Dat2ConfigLoc* loc)
{
    struct RSCache_Dat2ConfigLocModelTable* table = &loc->low_detail_model_table;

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
 * A model-list opcode (1, 5, 6, 7, or RS2's nested 1 / 5) was read.
 *
 * `installed` is whether it replaced the table. The record's table belongs to
 * whichever form installed it last, so that form's field is the one stated and
 * the other is cleared: the struct cannot hold both, and writing the surviving
 * table back under both opcodes would invent one. A zero-count list states an
 * empty table only when there is none to keep; a zero-count list AFTER a real
 * one leaves that one standing in the client too, and is the decoder's loss.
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

/* Opcode 1 (u16 ids) and 6 (int ids): one (model, shape) pair per entry. The
 * map loc's shape selects the model. */
static void
loc_models_read_shaped(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    int opcode,
    bool int_ids)
{
    int count = g1(buffer);
    if( count == 0 )
    {
        loc_models_stated(loc, RSCACHE_LOC_FIELD_MODELS, false);
        return;
    }

    if( loc_model_table_held(loc) )
    {
        loc_read_low_detail_table(loc, buffer, opcode, count, true, int_ids);
        return;
    }

    loc_release_model_table(loc);
    loc->model_table.opcode = opcode;
    loc->model_table.shapes = (int*)RSCACHE_MALLOC(count * sizeof(int));
    loc->model_table.models = (int**)RSCACHE_MALLOC(count * sizeof(int*));
    loc->model_table.lengths = (int*)RSCACHE_MALLOC(count * sizeof(int));
    assert(loc->model_table.shapes);
    assert(loc->model_table.models);
    assert(loc->model_table.lengths);
    memset(loc->model_table.lengths, 0, count * sizeof(int));
    loc->model_table.count = count;
    for( int i = 0; i < count; i++ )
    {
        loc->model_table.models[i] = (int*)RSCACHE_MALLOC(1 * sizeof(int));
        assert(loc->model_table.models[i]);
        loc->model_table.models[i][0] = int_ids ? g4_1234(buffer) : g2_12(buffer);
        loc->model_table.shapes[i] = g1(buffer);
        loc->model_table.lengths[i] = 1;
    }
    loc_models_stated(loc, RSCACHE_LOC_FIELD_MODELS, true);
}

/* Opcode 5 (u16 ids) and 7 (int ids): a single model list, drawn whatever
 * shape the map asks for. */
static void
loc_models_read_flat(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    int opcode,
    bool int_ids)
{
    int count = g1(buffer);
    if( count == 0 )
    {
        loc_models_stated(loc, RSCACHE_LOC_FIELD_MODELS_FLAT, false);
        return;
    }

    if( loc_model_table_held(loc) )
    {
        loc_read_low_detail_table(loc, buffer, opcode, count, false, int_ids);
        return;
    }

    loc_release_model_table(loc);
    loc->model_table.opcode = opcode;
    loc->model_table.count = 1;

    loc->model_table.shapes = NULL;
    loc->model_table.models = (int**)RSCACHE_MALLOC(1 * sizeof(int*));
    assert(loc->model_table.models);
    loc->model_table.models[0] = (int*)RSCACHE_MALLOC(count * sizeof(int));
    assert(loc->model_table.models[0]);
    loc->model_table.lengths = (int*)RSCACHE_MALLOC(1 * sizeof(int));
    assert(loc->model_table.lengths);
    loc->model_table.lengths[0] = count;
    for( int i = 0; i < count; i++ )
        loc->model_table.models[0][i] = int_ids ? g4_1234(buffer) : g2_12(buffer);
    loc_models_stated(loc, RSCACHE_LOC_FIELD_MODELS_FLAT, true);
}

static bool
loc_models_shaped_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_models_read_shaped(LOC_DEF(record), buffer, 1, false);
    return true;
}

static bool
loc_models_flat_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_models_read_flat(LOC_DEF(record), buffer, 5, false);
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
    loc_models_read_shaped(LOC_DEF(record), buffer, 6, true);
    return true;
}

static bool
loc_models_flat_int_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_models_read_flat(LOC_DEF(record), buffer, 7, true);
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
 * RS2 (634/643/727) nested model list: `u8 count`, then per entry `u8 shape`,
 * `u8 model_count`, `model_count x model id`. One shape owns a list of models,
 * where OSRS has each model name its own shape.
 *
 * Returns false when the record would run past its end, so the caller can stop
 * and leave `_consumed` short rather than churn garbage into later fields.
 */
static bool
loc_read_models_nested(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    bool big,
    bool* out_installed)
{
    *out_installed = false;
    if( buffer->position >= buffer->size )
        return false;

    int count = g1(buffer);
    if( count == 0 )
        return true;

    loc_release_model_table(loc);
    *out_installed = true;
    loc->model_table.count = count;
    loc->model_table.shapes = (int*)RSCACHE_MALLOC((size_t)count * sizeof(int));
    loc->model_table.models = (int**)RSCACHE_MALLOC((size_t)count * sizeof(int*));
    loc->model_table.lengths = (int*)RSCACHE_MALLOC((size_t)count * sizeof(int));
    assert(loc->model_table.shapes);
    assert(loc->model_table.models);
    assert(loc->model_table.lengths);
    memset(loc->model_table.models, 0, (size_t)count * sizeof(int*));

    for( int i = 0; i < count; i++ )
    {
        if( buffer->position + 2 > buffer->size )
            return false;
        loc->model_table.shapes[i] = g1(buffer);

        int model_count = g1(buffer);
        loc->model_table.lengths[i] = model_count;
        loc->model_table.models[i] =
            model_count > 0 ? (int*)RSCACHE_MALLOC((size_t)model_count * sizeof(int)) : NULL;
        if( model_count > 0 )
            assert(loc->model_table.models[i]);

        for( int j = 0; j < model_count; j++ )
        {
            if( !loc_nested_id_fits(buffer, big) )
                return false;
            loc->model_table.models[i][j] = big ? gsmart2or4null(buffer) : g2_12(buffer);
        }
    }
    return true;
}

/** Consume a nested model list without storing it -- opcode 5's second block. */
static bool
loc_skip_models_nested(
    struct RSCache_Buffer* buffer,
    bool big)
{
    if( buffer->position >= buffer->size )
        return false;

    int count = g1(buffer);
    for( int i = 0; i < count; i++ )
    {
        if( buffer->position + 2 > buffer->size )
            return false;
        (void)g1(buffer); /* shape */
        int model_count = g1(buffer);
        for( int j = 0; j < model_count; j++ )
        {
            if( !loc_nested_id_fits(buffer, big) )
                return false;
            (void)(big ? gsmart2or4null(buffer) : g2_12(buffer));
        }
    }
    return true;
}

static bool
loc_models_nested_read_one(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    bool big)
{
    bool installed = false;
    if( !loc_read_models_nested(loc, buffer, big, &installed) )
        return false;
    loc_models_stated(loc, RSCACHE_LOC_FIELD_MODELS, installed);
    return true;
}

/* Two nested blocks. The first is kept; the second is consumed and dropped,
 * which is what the reference does with both -- it only needs the stream to
 * stay aligned. Storing the first keeps the models a world render actually
 * draws. The kept block is a shaped table, so it states the shaped field. */
static bool
loc_models_nested_read_two(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    bool big)
{
    if( !loc_models_nested_read_one(loc, buffer, big) )
        return false;
    return loc_skip_models_nested(buffer, big);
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

/* A short-form model id: u16, or a big-smart where the layout widens them
 * (727). */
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

/*
 * Both model tables, the regular one first.
 *
 * Opcode 1 carries one model per shape; opcode 5 carries several models under a
 * single group and no shapes. Which one the record states is its presence; rev
 * 237+ (`int_form`) spells both with int ids (6 / 7), which is the only form
 * that era's cache writes. A short-form id that does not fit a u16 also takes
 * the int form, as it always has, since the short form cannot hold it at all,
 * unless the layout's short form is a big-smart (`big`, rev 727).
 */
static void
loc_models_write(
    const struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    bool int_form,
    bool big)
{
    bool models_shaped = LOCP_HAS(loc, MODELS);
    bool models_flat = LOCP_HAS(loc, MODELS_FLAT);
    if( (models_shaped || models_flat) &&
        (loc->model_table.count == 0 || !loc->model_table.models) )
    {
        /* Stated with no entries. */
        p1(buffer, models_shaped ? (int_form ? 6 : 1) : (int_form ? 7 : 5));
        p1(buffer, 0);
    }
    else if( models_shaped || models_flat )
    {
        /* A big-smart era (rev 727) holds any id in the short form. */
        bool wide_short = big;
        bool use_int_ids = int_form;
        int total_models = 0;
        for( int i = 0; i < loc->model_table.count; i++ )
        {
            int group = loc->model_table.lengths ? loc->model_table.lengths[i] : 1;
            total_models += group;
            for( int j = 0; j < group; j++ )
                if( !wide_short &&
                    (loc->model_table.models[i][j] < 0 || loc->model_table.models[i][j] > 0xFFFF) )
                    use_int_ids = true;
        }

        /*
         * An RS2/rev-727 shape group can hold SEVERAL models; the modern form is
         * one (model, shape) pair per entry and cannot nest. Writing only
         * `models[i][0]` drops every model after the first with no diagnostic:
         * 86 of them across the rs2012 QBD lane, including the glow overlay that
         * is the only thing distinguishing the finished arena floor from the one
         * already on the map.
         *
         * A single shape-10 group is exactly opcode 5's meaning, and both this
         * decoder and the reference merge a centrepiece's whole list, so that
         * case converts. Only a group that already holds one model keeps
         * opcode 1 -- the form is not interchangeable there, since 5 answers
         * every shape the map asks for and 1 answers only its own.
         */
        bool flat = models_flat;
        if( flat )
            assert(!loc->model_table.shapes);
        else
            assert(loc->model_table.shapes);
        if( !flat && total_models > loc->model_table.count && loc->model_table.count == 1 &&
            loc->model_table.shapes[0] == 10 )
            flat = true;
        /* The entry count is one byte in every form. */
        assert(total_models <= 0xFF);

        if( !flat )
        {
            p1(buffer, use_int_ids ? 6 : 1);
            p1(buffer, total_models);
            for( int i = 0; i < loc->model_table.count; i++ )
            {
                int group = loc->model_table.lengths ? loc->model_table.lengths[i] : 1;
                /* A group of N repeats its shape N times. Every builder that
                 * merges by shape reads that back whole; one that stops at the
                 * first match still draws what the truncating encoder gave it. */
                for( int j = 0; j < group; j++ )
                {
                    if( use_int_ids )
                        p4_1234(buffer, loc->model_table.models[i][j]);
                    else
                        loc_write_short_id(buffer, big, loc->model_table.models[i][j]);
                    p1(buffer, loc->model_table.shapes[i]);
                }
            }
        }
        else
        {
            int group = loc->model_table.lengths ? loc->model_table.lengths[0] : 1;
            p1(buffer, use_int_ids ? 7 : 5);
            p1(buffer, group);
            for( int i = 0; i < group; i++ )
            {
                if( use_int_ids )
                    p4_1234(buffer, loc->model_table.models[0][i]);
                else
                    loc_write_short_id(buffer, big, loc->model_table.models[0][i]);
            }
        }
    }

    /* The low-detail table, after the regular one, so a decode of what this
     * writes puts each back where it was. It goes back under the opcode it came in
     * on, whose id width it was read at. */
    if( loc->low_detail_model_table.count > 0 )
    {
        const struct RSCache_Dat2ConfigLocModelTable* table = &loc->low_detail_model_table;
        bool table_int_ids = table->opcode == 6 || table->opcode == 7;
        bool table_shaped = table->opcode == 1 || table->opcode == 6;

        p1(buffer, table->opcode);
        if( table_shaped )
        {
            assert(table->shapes);
            assert(table->count <= 0xFF);
            p1(buffer, table->count);
            for( int i = 0; i < table->count; i++ )
            {
                assert(table->lengths[i] == 1);
                if( table_int_ids )
                    p4_1234(buffer, table->models[i][0]);
                else
                    loc_write_short_id(buffer, big, table->models[i][0]);
                p1(buffer, table->shapes[i]);
            }
        }
        else
        {
            assert(!table->shapes);
            assert(table->count == 1);
            assert(table->lengths[0] <= 0xFF);
            p1(buffer, table->lengths[0]);
            for( int i = 0; i < table->lengths[0]; i++ )
            {
                if( table_int_ids )
                    p4_1234(buffer, table->models[0][i]);
                else
                    loc_write_short_id(buffer, big, table->models[0][i]);
            }
        }
    }
}

/* The model tables of a layout with u16 short ids and no int form (dat1,
 * OldSchool < 237, RS2 530..643). RS2's nested lists go back in the flat
 * OldSchool form, as they always did. */
static void
loc_models_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_models_write(LOC_CDEF(record), buffer, false, false);
}

/* OldSchool 237+: every table under 6/7. */
static void
loc_models_int_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_models_write(LOC_CDEF(record), buffer, true, false);
}

/* RS2 727: big-smart short ids. */
static void
loc_models_big_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_models_write(LOC_CDEF(record), buffer, false, true);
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

/* 30..38: action 0..8, counted for the interactive fix-up. */
static bool
loc_action_nl_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->_actions_seen++;
    loc_store_action(loc, state->code - 30, gstrnl(buffer));
    return true;
}

static bool
loc_action_nul_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->_actions_seen++;
    loc_store_action(loc, state->code - 30, gjstr(buffer));
    return true;
}

/* 150..154: actions 0..4 again (RS2), into the same slots, not counted. */
static bool
loc_action150_nl_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    loc_store_action(LOC_DEF(record), state->code - 150, gstrnl(buffer));
    return true;
}

static bool
loc_action150_nul_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    loc_store_action(LOC_DEF(record), state->code - 150, gjstr(buffer));
    return true;
}

/* A stated slot holding NULL was "hidden", written in the spelling the stream
 * used (or "Hidden" for a record built by hand). Always through 30+i. */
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

static void
loc_action_nl_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const char* text = loc_action_text(LOC_CDEF(record), row->code - 30);
    p1(buffer, row->code);
    pstrnl(buffer, text);
}

static void
loc_action_nul_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const char* text = loc_action_text(LOC_CDEF(record), row->code - 30);
    p1(buffer, row->code);
    pjstr(buffer, text);
}

/* ---- scalars ------------------------------------------------------------- */

/* One stored value behind one opcode: a get and a put per field, generated.
 * READ/WRITE are the buffer accessors for the payload width. */
#define LOC_SCALAR_PART(name, member, READ, WRITE)                                                 \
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
    }

// clang-format off
LOC_SCALAR_PART(size_x,          size_x,                   g1,  p1)  /* 14 */
LOC_SCALAR_PART(size_z,          size_z,                   g1,  p1)  /* 15 */
LOC_SCALAR_PART(interactive,     is_interactive,           g1,  p1)  /* 19 */
LOC_SCALAR_PART(wall_width,      wall_width,               g1,  p1)  /* 28 */
LOC_SCALAR_PART(ambient,         ambient,                  g1s, p1s) /* 29 */
LOC_SCALAR_PART(map_function,    map_function_id,          g2_12,  p2_12)  /* dat1 60, OSRS 82, RS2 107 */
LOC_SCALAR_PART(category,        category,                 g2_12,  p2_12)  /* 61 */
LOC_SCALAR_PART(resize_x,        resize_x,                 g2_12,  p2_12)  /* 65 */
LOC_SCALAR_PART(resize_height,   resize_height,            g2_12,  p2_12)  /* 66 */
LOC_SCALAR_PART(resize_z,        resize_z,                 g2_12,  p2_12)  /* 67 */
LOC_SCALAR_PART(map_scene,       map_scene_id,             g2_12,  p2_12)  /* 68; RS2 and pre-237 102 */
LOC_SCALAR_PART(force_approach,  force_approach,           g1,  p1)  /* 69 */
LOC_SCALAR_PART(offset_x,        offset_x,                 g2s_12, p2s_12) /* 70 */
LOC_SCALAR_PART(offset_y,        offset_y,                 g2s_12, p2s_12) /* 71 */
LOC_SCALAR_PART(offset_z,        offset_z,                 g2s_12, p2s_12) /* 72 */
LOC_SCALAR_PART(raise_object,    support_items,            g1,  p1)  /* 75 */
LOC_SCALAR_PART(fade_curve,      sound_distance_fade_curve, g1, p1)  /* OSRS 220+ 91 */
LOC_SCALAR_PART(sound_visibility, sound_visibility,        g1,  p1)  /* OSRS 220+ 95 */
LOC_SCALAR_PART(raise,           raise,                    g1,  p1)  /* OSRS 220+ 96 */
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
 * earlier one back after it would change the mode. What an earlier one left in
 * the other contour fields (21's height after a later 93, say) is not kept; no
 * cache mixes contour modes in one record. (The driver sets the row's field
 * again afterwards; the same bit.)
 */
static void
loc_contour_stated(
    struct RSCache_Dat2ConfigLoc* loc,
    int field)
{
    RSCache_PresenceClear(&loc->present, RSCACHE_LOC_FIELD_CONTOUR_GROUND);
    RSCache_PresenceClear(&loc->present, RSCACHE_LOC_FIELD_CONTOUR_GROUND_HEIGHT);
    RSCache_PresenceClear(&loc->present, RSCACHE_LOC_FIELD_CONTOUR_TYPE_3);
    RSCache_PresenceClear(&loc->present, RSCACHE_LOC_FIELD_CONTOUR_TYPE_4);
    RSCache_PresenceClear(&loc->present, RSCACHE_LOC_FIELD_CONTOUR_TYPE_5);
    RSCache_PresenceSet(&loc->present, field);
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
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->contoured_ground = 0;
    loc->contour_ground_type = 1;
    loc_contour_stated(loc, RSCACHE_LOC_FIELD_CONTOUR_GROUND);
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
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->contoured_ground = g1(buffer) * 256;
    loc->contour_ground_type = 2;
    loc->contour_ground_param = loc->contoured_ground;
    loc_contour_stated(loc, RSCACHE_LOC_FIELD_CONTOUR_GROUND_HEIGHT);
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

/* 93 before OldSchool 220 (and in RS2): contour type 3 with a signed param. */
static bool
loc_contour_type3_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->contour_ground_type = 3;
    loc->contour_ground_param = g2s_12(buffer);
    loc_contour_stated(loc, RSCACHE_LOC_FIELD_CONTOUR_TYPE_3);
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
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->contour_ground_type = 4;
    loc_contour_stated(loc, RSCACHE_LOC_FIELD_CONTOUR_TYPE_4);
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
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->contour_ground_type = 5;
    loc->contour_ground_param = g2s_12(buffer);
    loc_contour_stated(loc, RSCACHE_LOC_FIELD_CONTOUR_TYPE_5);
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
    struct RSCache_Dat2ConfigLoc* loc = LOC_DEF(record);
    loc->contour_ground_type = 5;
    loc_contour_stated(loc, RSCACHE_LOC_FIELD_CONTOUR_TYPE_5);
    return true;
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
    int id_kind /* 0 u16, 1 big-smart, 2 u24 */)
{
    int none = id_kind == 2 ? 0xffffff : 65535;

    loc->transform_varbit = g2_12(buffer);
    if( loc->transform_varbit == 65535 )
        loc->transform_varbit = -1;

    loc->transform_varp = g2_12(buffer);
    if( loc->transform_varp == 65535 )
        loc->transform_varp = -1;

    int var3 = -1;
    if( with_default )
    {
        var3 = id_kind == 2 ? g3_123(buffer) : id_kind == 1 ? gsmart2or4null(buffer) : g2_12(buffer);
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
        int transform = id_kind == 2 ? g3_123(buffer) : id_kind == 1 ? gsmart2or4null(buffer) : g2_12(buffer);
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
    loc_read_multi(LOC_DEF(record), buffer, state->code == 92, 0);
    return true;
}

/* 727: big-smart ids. */
static bool
loc_multi_big_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    loc_read_multi(LOC_DEF(record), buffer, state->code == 92, 1);
    return true;
}

/* 242+: 97 (no default) / 98 (default), u24 ids. */
static bool
loc_multi24_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    loc_read_multi(LOC_DEF(record), buffer, state->code == 98, 2);
    return true;
}

static void
loc_write_multi(
    const struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    int id_kind /* 0 u16, 1 big-smart, 2 u24 */)
{
    bool multi_default = LOCP_HAS(loc, MULTI_DEFAULT);
    if( !LOCP_HAS(loc, MULTI) && !multi_default )
        return;

    assert(loc->transforms);
    assert(loc->transform_count >= 2);
    int trailing = loc->transforms[loc->transform_count - 1];
    int listed = loc->transform_count - 1;
    bool multi24 = id_kind == 2;

    if( multi24 )
        p1(buffer, multi_default ? 98 : 97);
    else
        p1(buffer, multi_default ? 92 : 77);
    p2_12(buffer, loc->transform_varbit == -1 ? 65535 : loc->transform_varbit);
    p2_12(buffer, loc->transform_varp == -1 ? 65535 : loc->transform_varp);
    if( multi_default )
    {
        if( multi24 )
            p3_123(buffer, trailing == -1 ? 0xffffff : trailing);
        else
            loc_write_short_id(buffer, id_kind == 1, trailing == -1 ? 65535 : trailing);
    }
    p1(buffer, listed - 1);
    for( int i = 0; i < listed; i++ )
    {
        if( multi24 )
            p3_123(buffer, loc->transforms[i] == -1 ? 0xffffff : loc->transforms[i]);
        else
            loc_write_short_id(
                buffer, id_kind == 1, loc->transforms[i] == -1 ? 65535 : loc->transforms[i]);
    }
}

static void
loc_multi_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_write_multi(LOC_CDEF(record), buffer, 0);
}

static void
loc_multi_big_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_write_multi(LOC_CDEF(record), buffer, 1);
}

static void
loc_multi24_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    loc_write_multi(LOC_CDEF(record), buffer, 2);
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
    RSCache_EntityOpsDecodeCondOp(&LOC_DEF(record)->entity_ops, buffer);
    return true;
}

static bool
loc_cond_sub_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondSubOp(&LOC_DEF(record)->entity_ops, buffer);
    return true;
}

/* All three lists (and any plain op the entity ops hold) in one group: a list
 * is stated exactly when it has entries, so writing the lists is writing their
 * presence. */
static void
loc_entity_ops_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    const struct RSCache_Dat2ConfigLoc* loc = LOC_CDEF(record);
    assert(LOCP_HAS(loc, SUB_OPS) == (loc->entity_ops.sub_ops_count > 0));
    assert(LOCP_HAS(loc, COND_OPS) == (loc->entity_ops.cond_ops_count > 0));
    assert(LOCP_HAS(loc, COND_SUB_OPS) == (loc->entity_ops.cond_sub_ops_count > 0));
    RSCache_EntityOpsEncode(&loc->entity_ops, buffer, 30, 100, 101, 102);
}

/* ---- lists --------------------------------------------------------------- */

/* 106: random animations, `u8 count`, count x (id, u8 delay); ids u16 or (727)
 * big-smart. */
static void
loc_read_random_anims(
    struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    bool big)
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
            loc->random_seq_ids[i] = big ? gsmart2or4null(buffer) : g2_12(buffer);
            loc->random_seq_delays[i] = g1(buffer);
        }
    }
}

static void
loc_write_random_anims(
    const struct RSCache_Dat2ConfigLoc* loc,
    struct RSCache_Buffer* buffer,
    int code,
    bool big)
{
    p1(buffer, code);
    p1(buffer, loc->random_seq_id_count);
    for( int i = 0; i < loc->random_seq_id_count; i++ )
    {
        loc_write_short_id(buffer, big, loc->random_seq_ids[i]);
        p1(buffer, loc->random_seq_delays[i]);
    }
}

static bool
loc_random_anims_u16_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_read_random_anims(LOC_DEF(record), buffer, false);
    return true;
}

static bool
loc_random_anims_big_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    loc_read_random_anims(LOC_DEF(record), buffer, true);
    return true;
}

static void
loc_random_anims_u16_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    loc_write_random_anims(LOC_CDEF(record), buffer, row->code, false);
}

static void
loc_random_anims_big_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    loc_write_random_anims(LOC_CDEF(record), buffer, row->code, true);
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

/* 249: params. */
static bool
loc_params_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_BufferGparams(buffer, &LOC_DEF(record)->params);
    return true;
}

static void
loc_params_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    pparams(buffer, &LOC_CDEF(record)->params);
}

#undef LOCP_HAS
#undef LOCP_STATE
#undef LOCP_UNSTATE
