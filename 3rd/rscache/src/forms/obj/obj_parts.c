/*
 * Parts of the dat2 obj forms (obj_osrs_v1..v5, obj_rs2_v1..v3): one
 * `get`/`put` per opcode MEANING over `struct RSCache_Dat2ConfigObj`, listed by
 * every form whose layout has that meaning, whatever number the layout gives
 * it. A put writes `row->code`, and a handler over a family of consecutive
 * fields (ops 30-34, interface ops 35-39, the stack variants 100-109) finds
 * its slot from `row->field`, not from the code.
 *
 * The bodies were lifted from the pre-forms decoder/encoder (dat2_config_obj.c
 * at 7e3e560b); test/test_obj_forms.c holds them to that against a verbatim
 * copy of the old code, except where a fix changed them on purpose -- each
 * names its bug id (O1, O2, O3, O6) and the test's exemption names it too.
 * test/test_obj_fixes.c covers the fixes directly.
 */

#include "obj_forms.h"

#include "../../datatypes/dat2_config_obj.h"
#include "../../datatypes/dat2_entity_ops.h"
#include "../../rscache_alloc.h"
#include "../../rscache_presence.h"
#include "../../rsbuffer.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>

#define OBJ_DEF(record) ((struct RSCache_Dat2ConfigObj*)(record))
#define OBJ_CDEF(record) ((const struct RSCache_Dat2ConfigObj*)(record))
#define OBJ_HAS(object, field) RSCache_PresenceHas(&(object)->present, RSCACHE_OBJ_FIELD_##field)

/* ---- record hooks ------------------------------------------------------- */

/* The client defaults, and nothing stated: a decoded opcode sets its bit.
 * Zeroes the record first -- whatever it held is the caller's to have freed --
 * and allocates the default name "null". Also RSCache_Dat2ConfigObjInit's body
 * (the datatype, later in the unity TU, calls it). */
static void
obj_set_defaults(struct RSCache_Dat2ConfigObj* object)
{
    assert(object);
    memset(object, 0, sizeof(struct RSCache_Dat2ConfigObj));
    RSCache_PresenceReset(&object->present);

    object->name = RSCACHE_MALLOC(5);
    assert(object->name);
    strcpy(object->name, "null");

    object->examine = NULL;

    object->resize_x = 128;
    object->resize_y = 128;
    object->resize_z = 128;
    object->xan2d = 0;
    object->yan2d = 0;
    object->zan2d = 0;
    object->cost = 1;

    object->tradeable = true;
    object->ge_tradeable = false;
    object->stacking_behaviour = 0;
    object->inventory_model_id = 0;
    object->wearpos_1 = -1;
    object->wearpos_2 = -1;
    object->wearpos_3 = -1;
    object->is_members = false;

    object->zoom2d = 2000;
    object->offset_x2d = 0;
    object->offset_y2d = 0;

    object->ambient = 0;
    object->contrast = 0;

    object->male_model_0 = -1;
    object->male_model_1 = -1;
    object->male_model_2 = -1;
    object->male_offset = 0;
    object->male_head_model = -1;
    object->male_head_model_2 = -1;

    object->female_model_0 = -1;
    object->female_model_1 = -1;
    object->female_model_2 = -1;
    object->female_offset = 0;
    object->female_head_model = -1;
    object->female_head_model_2 = -1;

    object->category = 0;
    object->noted_id = -1;
    object->noted_template = -1;
    object->team = 0;
    object->weight = 0;
    object->shift_click_drop_index = -2;
    object->bought_id = -1;
    object->bought_template_id = -1;
    object->item_type = 0;
    object->lend_id = -1;
    object->lend_template_id = -1;
    object->placeholder_id = -1;
    object->placeholder_template_id = -1;

    RSCache_EntityOpsInit(&object->entity_ops);
}

/* Every dat2 obj form: the decode starts from the defaults. */
static void
obj_init(void* record)
{
    obj_set_defaults(OBJ_DEF(record));
}

/* Every dat2 obj decode reports the cursor where it stopped: on the zero code,
 * at the end of the bytes, or just past a code the form does not list. An
 * unknown code always stopped the obj decoders silently (its payload width is
 * unknowable), so no form has an `unknown` hook. */
static void
obj_finish_consumed(
    void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state)
{
    (void)state;
    OBJ_DEF(record)->_consumed = (int)buffer->position;
}

/* ---- scalars ------------------------------------------------------------ */

/* A field read with GET and written back with PUT after the code. */
#define OBJ_SCALAR(NAME, FIELD, GET, PUT)                                                          \
    static bool obj_##NAME##_get(                                                                  \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        OBJ_DEF(record)->FIELD = GET(buffer);                                                      \
        return true;                                                                               \
    }                                                                                              \
    static void obj_##NAME##_put(                                                                  \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        p1(buffer, row->code);                                                                     \
        PUT(buffer, OBJ_CDEF(record)->FIELD);                                                      \
    }

OBJ_SCALAR(zoom2d, zoom2d, g2_12, p2_12)
OBJ_SCALAR(xan2d, xan2d, g2_12, p2_12)
OBJ_SCALAR(yan2d, yan2d, g2_12, p2_12)
OBJ_SCALAR(zan2d, zan2d, g2_12, p2_12)
OBJ_SCALAR(xof2d, offset_x2d, g2s_12, p2s_12)
OBJ_SCALAR(yof2d, offset_y2d, g2s_12, p2s_12)
OBJ_SCALAR(cost, cost, g4_1234, p4_1234)
OBJ_SCALAR(wearpos, wearpos_1, g1s, p1s)
OBJ_SCALAR(wearpos2, wearpos_2, g1s, p1s)
OBJ_SCALAR(wearpos3, wearpos_3, g1, p1)
OBJ_SCALAR(shift_click_drop, shift_click_drop_index, g1s, p1s)
OBJ_SCALAR(weight, weight, g2s_12, p2s_12)
OBJ_SCALAR(category, category, g2_12, p2_12)
OBJ_SCALAR(certlink, noted_id, g2_12, p2_12)
OBJ_SCALAR(certtemplate, noted_template, g2_12, p2_12)
OBJ_SCALAR(resize_x, resize_x, g2_12, p2_12)
OBJ_SCALAR(resize_y, resize_y, g2_12, p2_12)
OBJ_SCALAR(resize_z, resize_z, g2_12, p2_12)
OBJ_SCALAR(ambient, ambient, g1s, p1s)
/* One byte, not two: this read `g2_12` once and swallowed the next opcode byte
 * (79 osrs239 records stopped early); settled against the reference decoder,
 * whose opcode 115 is the `& 255` single-byte read. */
OBJ_SCALAR(team, team, g1, p1)
OBJ_SCALAR(boughtlink, bought_id, g2_12, p2_12)
OBJ_SCALAR(boughttemplate, bought_template_id, g2_12, p2_12)
OBJ_SCALAR(placeholderlink, placeholder_id, g2_12, p2_12)
OBJ_SCALAR(placeholdertemplate, placeholder_template_id, g2_12, p2_12)
/* Wide obj ids (docs/PACK_REVCONFIG.md, "Wide ids on the client";
 * obj_osrs_wide_v3): the same links, four bytes. */
OBJ_SCALAR(certlink_wide, noted_id, g4_1234, p4_1234)
OBJ_SCALAR(certtemplate_wide, noted_template, g4_1234, p4_1234)
OBJ_SCALAR(boughtlink_wide, bought_id, g4_1234, p4_1234)
OBJ_SCALAR(boughttemplate_wide, bought_template_id, g4_1234, p4_1234)
OBJ_SCALAR(placeholderlink_wide, placeholder_id, g4_1234, p4_1234)
OBJ_SCALAR(placeholdertemplate_wide, placeholder_template_id, g4_1234, p4_1234)

/* The RS2 readings that differ only in signedness. Their puts are the RS2
 * encoders (bug O3: there were none, and RS2 profiles wrote obj_osrs_v1). */
OBJ_SCALAR(wearpos_u8, wearpos_1, g1, p1)
OBJ_SCALAR(wearpos2_u8, wearpos_2, g1, p1)
/* 634 opcode 134: pick-size shift, unsigned (670's 0x86 reads it signed). */
OBJ_SCALAR(shift_click_drop_u8, shift_click_drop_index, g1, p1)
/* 530 opcode 96: 2009scape reads a signed byte; the 634 client reads it unsigned. */
OBJ_SCALAR(item_type_s8, item_type, g1s, p1s)
OBJ_SCALAR(item_type_u8, item_type, g1, p1)
OBJ_SCALAR(lend, lend_id, g2_12, p2_12)
OBJ_SCALAR(lend_template, lend_template_id, g2_12, p2_12)

#undef OBJ_SCALAR

/* The decoder multiplies the stored byte by 5, so the put divides going back. */
static bool
obj_contrast_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    OBJ_DEF(record)->contrast = g1s(buffer) * 5;
    return true;
}

static void
obj_contrast_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p1s(buffer, OBJ_CDEF(record)->contrast / 5);
}

/* ---- payload-free flags ------------------------------------------------- */

/* The opcode alone states the field; the put writes just the code. */
static void
obj_code_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)record;
    p1(buffer, row->code);
}

static bool
obj_members_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    OBJ_DEF(record)->is_members = true;
    return true;
}

static bool
obj_ge_tradeable_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    OBJ_DEF(record)->ge_tradeable = true;
    return true;
}

/* Rev 238+: opcode 15 clears the player-trade flag. */
static bool
obj_untradeable_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    OBJ_DEF(record)->tradeable = false;
    return true;
}

/* Rev 241+: opcode 251, stated and nothing else. */
static bool
obj_op251_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)buffer;
    (void)state;
    return true;
}

/*
 * Stackable is one field with three opcodes: 11 says 1, 160 (rev 239+) says 2,
 * RS2 0xA5 says 0. The encoder writes 11 at its position and 160 / 0xA5 at
 * theirs, chosen by the value; a value the layout has no opcode for is refused
 * by the layout's encode_check (bug O1: 160 was written before rev 239, where
 * the decoder stops on it).
 */
static bool
obj_stackable_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    OBJ_DEF(record)->stacking_behaviour = 1;
    return true;
}

static bool
obj_stackable2_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    OBJ_DEF(record)->stacking_behaviour = 2;
    return true;
}

static bool
obj_never_stackable_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)buffer;
    (void)state;
    OBJ_DEF(record)->stacking_behaviour = 0;
    return true;
}

static void
obj_stackable_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    if( OBJ_CDEF(record)->stacking_behaviour == 1 )
        p1(buffer, row->code);
}

static void
obj_stackable2_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    if( OBJ_CDEF(record)->stacking_behaviour == 2 )
        p1(buffer, row->code);
}

/* RS2 build 670's 0xA5. */
static void
obj_never_stackable_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    if( OBJ_CDEF(record)->stacking_behaviour == 0 )
        p1(buffer, row->code);
}

/* ---- model ids ---------------------------------------------------------- */

/*
 * A model id has three wire shapes: u16 (the OldSchool narrow opcodes and RS2
 * up to 643), i32 (the rev-237 int opcodes 44-54) and varuint (RS2 build 670).
 * The encoder writes the int opcode whenever the layout has one (rev 237+
 * packs every model that way), the narrow one before 237, and the varuint in
 * build 670. An id the layout's shape cannot hold -- past a u16 before 237,
 * negative in a varuint -- is refused by the layout's encode_check (bug O1:
 * the pre-forms encoder wrote the int opcode, which those layouts cannot
 * decode).
 */
#define OBJ_MODEL_COMMON(NAME, FIELD)                                                              \
    static bool obj_##NAME##_u16_get(                                                              \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        OBJ_DEF(record)->FIELD = g2_12(buffer);                                                       \
        return true;                                                                               \
    }                                                                                              \
    static bool obj_##NAME##_varuint_get(                                                          \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        OBJ_DEF(record)->FIELD = gsmart2or4(buffer);                                                 \
        return true;                                                                               \
    }                                                                                              \
    static void obj_##NAME##_narrow_put(                                                           \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        int value = OBJ_CDEF(record)->FIELD;                                                       \
        assert(value <= 0xFFFF); /* encode_check refused it */                                     \
        p1(buffer, row->code);                                                                     \
        p2_12(buffer, value);                                                                      \
    }                                                                                              \
    static void obj_##NAME##_varuint_put(                                                          \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        p1(buffer, row->code);                                                                     \
        psmart2or4(buffer, OBJ_CDEF(record)->FIELD);                                               \
    }                                                                                              \
    static void obj_##NAME##_wide_put(                                                             \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        p1(buffer, row->code);                                                                     \
        p4_1234(buffer, OBJ_CDEF(record)->FIELD);                                                       \
    }

#define OBJ_MODEL(NAME, FIELD)                                                                     \
    OBJ_MODEL_COMMON(NAME, FIELD)                                                                  \
    static bool obj_##NAME##_i32_get(                                                              \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        OBJ_DEF(record)->FIELD = g4_1234(buffer);                                                       \
        return true;                                                                               \
    }

/*
 * The two worn models with a trailing offset byte (23/45, 25/48). RS2 dropped
 * the byte (530 reads a bare u16, 670 a varuint): those use the plain gets.
 * The put always writes the byte; an offset outside 0..255 is refused by the
 * layout's encode_check (bug O2: a negative offset lost its byte and the rest
 * of the stream was read one byte early).
 */
#define OBJ_MODEL_OFFSET(NAME, FIELD, OFFSET)                                                      \
    OBJ_MODEL_COMMON(NAME, FIELD)                                                                  \
    static bool obj_##NAME##_u16_offset_get(                                                       \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        OBJ_DEF(record)->FIELD = g2_12(buffer);                                                       \
        OBJ_DEF(record)->OFFSET = g1(buffer);                                                      \
        return true;                                                                               \
    }                                                                                              \
    static bool obj_##NAME##_i32_offset_get(                                                       \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        OBJ_DEF(record)->FIELD = g4_1234(buffer);                                                       \
        OBJ_DEF(record)->OFFSET = g1(buffer);                                                      \
        return true;                                                                               \
    }                                                                                              \
    static void obj_##NAME##_narrow_offset_put(                                                    \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        obj_##NAME##_narrow_put(record, buffer, row);                                              \
        p1(buffer, OBJ_CDEF(record)->OFFSET);                                                      \
    }                                                                                              \
    static void obj_##NAME##_wide_offset_put(                                                      \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        obj_##NAME##_wide_put(record, buffer, row);                                                \
        p1(buffer, OBJ_CDEF(record)->OFFSET);                                                      \
    }

OBJ_MODEL(inv_model, inventory_model_id)
OBJ_MODEL_OFFSET(manwear, male_model_0, male_offset)
OBJ_MODEL(manwear2, male_model_1)
OBJ_MODEL_OFFSET(womanwear, female_model_0, female_offset)
OBJ_MODEL(womanwear2, female_model_1)
OBJ_MODEL(manwear3, male_model_2)
OBJ_MODEL(womanwear3, female_model_2)
OBJ_MODEL(manhead, male_head_model)
OBJ_MODEL(womanhead, female_head_model)
OBJ_MODEL(manhead2, male_head_model_2)
OBJ_MODEL(womanhead2, female_head_model_2)

#undef OBJ_MODEL_OFFSET
#undef OBJ_MODEL
#undef OBJ_MODEL_COMMON

/* ---- strings ------------------------------------------------------------ */

/* Replace a string slot with the stream's (NUL-terminated). */
static void
obj_string_replace(
    struct RSCache_Buffer* buffer,
    char** slot)
{
    char* s = gjstr(buffer);
    RSCACHE_FREE(*slot);
    *slot = s;
}

static bool
obj_name_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    obj_string_replace(buffer, &OBJ_DEF(record)->name);
    return true;
}

static void
obj_name_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    assert(OBJ_CDEF(record)->name);
    p1(buffer, row->code);
    pjstr(buffer, OBJ_CDEF(record)->name);
}

static bool
obj_desc_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    obj_string_replace(buffer, &OBJ_DEF(record)->examine);
    return true;
}

static void
obj_desc_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    assert(OBJ_CDEF(record)->examine);
    p1(buffer, row->code);
    pjstr(buffer, OBJ_CDEF(record)->examine);
}


/* Ground ops 30-34, slot from the row's field (OP1..OP5). OldSchool: the
 * client hides an op spelled "hidden" (any case) -- it reads NULL -- and the
 * spelling is kept in `hidden_actions` so the stated opcode can be written
 * back as it was. */
static bool
obj_op_hidden_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    int idx = state->row->field - RSCACHE_OBJ_FIELD_OP1;
    assert(idx >= 0);
    assert(idx < 5);
    RSCACHE_FREE(object->actions[idx]);
    RSCACHE_FREE(object->hidden_actions[idx]);
    object->hidden_actions[idx] = NULL;
    object->actions[idx] = gjstr(buffer);
    if( object->actions[idx] && strcasecmp(object->actions[idx], "Hidden") == 0 )
    {
        object->hidden_actions[idx] = object->actions[idx];
        object->actions[idx] = NULL;
    }
    return true;
}

/* RS2: the op as spelled, no hiding; `hidden_actions` untouched. */
static bool
obj_op_plain_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    int idx = state->row->field - RSCACHE_OBJ_FIELD_OP1;
    assert(idx >= 0);
    assert(idx < 5);
    obj_string_replace(buffer, &OBJ_DEF(record)->actions[idx]);
    return true;
}

static void
obj_op_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigObj* object = OBJ_CDEF(record);
    int idx = row->field - RSCACHE_OBJ_FIELD_OP1;
    assert(idx >= 0);
    assert(idx < 5);
    const char* text = object->actions[idx] ? object->actions[idx] : object->hidden_actions[idx];
    assert(text);
    p1(buffer, row->code);
    pjstr(buffer, text);
}

/* Interface ops 35-39, slot from the row's field (IOP1..IOP5). */
static bool
obj_iop_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    int idx = state->row->field - RSCACHE_OBJ_FIELD_IOP1;
    assert(idx >= 0);
    assert(idx < 5);
    obj_string_replace(buffer, &OBJ_DEF(record)->if_actions[idx]);
    return true;
}

static void
obj_iop_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    int idx = row->field - RSCACHE_OBJ_FIELD_IOP1;
    assert(idx >= 0);
    assert(idx < 5);
    assert(OBJ_CDEF(record)->if_actions[idx]);
    p1(buffer, row->code);
    pjstr(buffer, OBJ_CDEF(record)->if_actions[idx]);
}

/* ---- recolour / retexture pairs ----------------------------------------- */

/* OldSchool: a u8 count, then (from, to) u16 pairs. Always an array, even for
 * a zero count, so a NULL is never an allocation failure to tell apart. */
static void
obj_pairs_osrs_read(
    struct RSCache_Buffer* buffer,
    int** from,
    int** to,
    int* count_out)
{
    int count = g1(buffer);
    RSCACHE_FREE(*from);
    RSCACHE_FREE(*to);
    *from = RSCACHE_MALLOC((size_t)(count > 0 ? count : 1) * sizeof(int));
    assert(*from);
    *to = RSCACHE_MALLOC((size_t)(count > 0 ? count : 1) * sizeof(int));
    assert(*to);
    for( int i = 0; i < count; i++ )
    {
        (*from)[i] = g2_12(buffer);
        (*to)[i] = g2_12(buffer);
    }
    *count_out = count;
}

/* RS2: the count is given (u8 to 643, a short smart from 670); NULL arrays
 * for a zero count. */
static void
obj_pairs_rs2_read(
    struct RSCache_Buffer* buffer,
    int count,
    int** from,
    int** to,
    int* count_out)
{
    RSCACHE_FREE(*from);
    RSCACHE_FREE(*to);
    *from = NULL;
    *to = NULL;
    if( count > 0 )
    {
        *from = RSCACHE_MALLOC((size_t)count * sizeof(int));
        assert(*from);
        *to = RSCACHE_MALLOC((size_t)count * sizeof(int));
        assert(*to);
    }
    *count_out = count > 0 ? count : 0;
    for( int i = 0; i < count; i++ )
    {
        (*from)[i] = g2_12(buffer);
        (*to)[i] = g2_12(buffer);
    }
}

static void
obj_pairs_put(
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
obj_recol_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    (void)state;
    obj_pairs_osrs_read(buffer, &object->recolors_from, &object->recolors_to, &object->recolor_count);
    return true;
}

static bool
obj_retex_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    (void)state;
    obj_pairs_osrs_read(
        buffer, &object->retextures_from, &object->retextures_to, &object->retexture_count);
    return true;
}

static bool
obj_recol_rs2_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    (void)state;
    int count = g1(buffer);
    obj_pairs_rs2_read(
        buffer, count, &object->recolors_from, &object->recolors_to, &object->recolor_count);
    return true;
}

static bool
obj_retex_rs2_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    (void)state;
    int count = g1(buffer);
    obj_pairs_rs2_read(
        buffer, count, &object->retextures_from, &object->retextures_to, &object->retexture_count);
    return true;
}

static bool
obj_recol_smart_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    (void)state;
    int count = gsmart1or2(buffer);
    obj_pairs_rs2_read(
        buffer, count, &object->recolors_from, &object->recolors_to, &object->recolor_count);
    return true;
}

static bool
obj_retex_smart_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    (void)state;
    int count = gsmart1or2(buffer);
    obj_pairs_rs2_read(
        buffer, count, &object->retextures_from, &object->retextures_to, &object->retexture_count);
    return true;
}

/* RS2 build 670: the count is a short smart. */
static void
obj_pairs_smart_put(
    struct RSCache_Buffer* buffer,
    int code,
    const int* from,
    const int* to,
    int count)
{
    p1(buffer, code);
    psmart1or2(buffer, count);
    for( int i = 0; i < count; i++ )
    {
        p2_12(buffer, from[i]);
        p2_12(buffer, to[i]);
    }
}

static void
obj_recol_smart_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigObj* object = OBJ_CDEF(record);
    obj_pairs_smart_put(
        buffer, row->code, object->recolors_from, object->recolors_to, object->recolor_count);
}

static void
obj_retex_smart_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigObj* object = OBJ_CDEF(record);
    obj_pairs_smart_put(
        buffer, row->code, object->retextures_from, object->retextures_to, object->retexture_count);
}

static void
obj_recol_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigObj* object = OBJ_CDEF(record);
    obj_pairs_put(buffer, row->code, object->recolors_from, object->recolors_to, object->recolor_count);
}

static void
obj_retex_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigObj* object = OBJ_CDEF(record);
    obj_pairs_put(
        buffer, row->code, object->retextures_from, object->retextures_to, object->retexture_count);
}

/* ---- opcode 43: ground sub-ops ------------------------------------------ */

/*
 * One sub-op list per ground op it names: the op index, then (index + 1,
 * string) entries until a zero. A list for an op index outside 0..4 is
 * consumed and dropped. The presence field depends on the payload (SUBOP1 +
 * op index), so the row states none and this handler sets it.
 */
static bool
obj_subops_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    (void)state;
    int action_id = g1(buffer);
    bool valid = action_id >= 0 && action_id < 5;
    if( valid && !object->sub_actions[action_id] )
    {
        object->sub_actions[action_id] = (char**)RSCACHE_MALLOC(20 * sizeof(char*));
        assert(object->sub_actions[action_id]);
        memset(object->sub_actions[action_id], 0, 20 * sizeof(char*));
    }

    while( true )
    {
        int sub_action_id = g1(buffer) - 1;
        if( sub_action_id == -1 )
            break;
        char* string = gjstr(buffer);
        if( valid && sub_action_id >= 0 && sub_action_id < 20 )
        {
            RSCACHE_FREE(object->sub_actions[action_id][sub_action_id]);
            object->sub_actions[action_id][sub_action_id] = string;
        }
        else
            RSCACHE_FREE(string);
    }
    if( valid )
        RSCache_PresenceSet(&object->present, RSCACHE_OBJ_FIELD_SUBOP1 + action_id);
    return true;
}

/* Every stated list, op order, each terminated by a zero index; a stated list
 * may be empty. Offered unconditionally (the row states no field). */
static void
obj_subops_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigObj* object = OBJ_CDEF(record);
    for( int action = 0; action < 5; action++ )
    {
        if( !RSCache_PresenceHas(&object->present, RSCACHE_OBJ_FIELD_SUBOP1 + action) )
            continue;
        p1(buffer, row->code);
        p1(buffer, action);
        for( int sub = 0; object->sub_actions[action] && sub < 20; sub++ )
        {
            if( !object->sub_actions[action][sub] )
                continue;
            /* Indices are stored one-based; zero terminates the list. */
            p1(buffer, sub + 1);
            pjstr(buffer, object->sub_actions[action][sub]);
        }
        p1(buffer, 0);
    }
}

/* ---- stack variants 100-109 --------------------------------------------- */

static bool
obj_countobj_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    int idx = state->row->field - RSCACHE_OBJ_FIELD_COUNTOBJ1;
    assert(idx >= 0);
    assert(idx < 10);
    object->count_obj[idx] = g2_12(buffer);
    object->count_co[idx] = g2_12(buffer);
    return true;
}

static void
obj_countobj_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    int idx = row->field - RSCACHE_OBJ_FIELD_COUNTOBJ1;
    assert(idx >= 0);
    assert(idx < 10);
    p1(buffer, row->code);
    p2_12(buffer, OBJ_CDEF(record)->count_obj[idx]);
    p2_12(buffer, OBJ_CDEF(record)->count_co[idx]);
}

/* Wide obj ids: the variant's obj id four bytes, its count still u16. */
static bool
obj_countobj_wide_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    int idx = state->row->field - RSCACHE_OBJ_FIELD_COUNTOBJ1;
    assert(idx >= 0);
    assert(idx < 10);
    object->count_obj[idx] = (int)g4_1234(buffer);
    object->count_co[idx] = g2_12(buffer);
    return true;
}

static void
obj_countobj_wide_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    int idx = row->field - RSCACHE_OBJ_FIELD_COUNTOBJ1;
    assert(idx >= 0);
    assert(idx < 10);
    p1(buffer, row->code);
    p4_1234(buffer, OBJ_CDEF(record)->count_obj[idx]);
    p2_12(buffer, OBJ_CDEF(record)->count_co[idx]);
}

/* ---- rev 237+ entity ops (200-202) -------------------------------------- */

static bool
obj_entity_sub_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeSubOp(&OBJ_DEF(record)->entity_ops, buffer);
    return true;
}

static bool
obj_entity_cond_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondOp(&OBJ_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_U16);
    return true;
}

static bool
obj_entity_cond_sub_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondSubOp(&OBJ_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_U16);
    return true;
}

/* Wide varp and varbit ids (docs/PACK_REVCONFIG.md): 201 / 202 with four-byte
 * var ids, -1 none. */
static bool
obj_entity_cond_op_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondOp(&OBJ_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_I32);
    return true;
}

static bool
obj_entity_cond_sub_op_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondSubOp(&OBJ_DEF(record)->entity_ops, buffer, RSCACHE_VAR_ID_I32);
    return true;
}

/* Each of 200/201/202 carries one entry, so a stated list is a non-empty one;
 * the three are written together in list order when any is stated (one
 * encode-only row: the three decode rows have no put). */
static void
obj_entity_ops_write(
    const struct RSCache_Dat2ConfigObj* object,
    struct RSCache_Buffer* buffer,
    enum RSCache_VarIdWidth var_width)
{
    if( OBJ_HAS(object, ENTITY_SUB_OPS) || OBJ_HAS(object, ENTITY_COND_OPS) ||
        OBJ_HAS(object, ENTITY_COND_SUB_OPS) )
        RSCache_EntityOpsEncode(&object->entity_ops, buffer, 30, 200, 201, 202, var_width);
}

static void
obj_entity_ops_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    obj_entity_ops_write(OBJ_CDEF(record), buffer, RSCACHE_VAR_ID_U16);
}

static void
obj_entity_ops_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    (void)row;
    obj_entity_ops_write(OBJ_CDEF(record), buffer, RSCACHE_VAR_ID_I32);
}

/* ---- params, rev 241 op161 ---------------------------------------------- */

/* Release a params map and leave it empty. */
static void
obj_params_release(struct RSCache_Params* params)
{
    for( int i = 0; i < params->count; i++ )
        RSCACHE_FREE(params->values[i]);
    RSCACHE_FREE(params->keys);
    RSCACHE_FREE(params->values);
    RSCACHE_FREE(params->kinds);
    memset(params, 0, sizeof(*params));
}

/* A repeated 249 replaces the map; the earlier one is freed first (bug O6:
 * gparams overwrites the arrays without freeing them). A 249 with no byte
 * after it reads nothing and leaves the map as it was, as gparams does (the
 * record then ends short of a terminator). A map that runs out part way is
 * dropped by gparams without latching a short read, so its count says so: a
 * truncated map rejects the record instead of reading as an empty one. */
static bool
obj_params_read(
    void* record,
    struct RSCache_Buffer* buffer,
    enum RSCache_ParamKey key_width)
{
    /* -1: no byte left; gparams only logs, and the record ends there. */
    int length = RSCache_BufferRemaining(buffer) > 0 ? buffer->data[buffer->position] : -1;
    if( length >= 0 )
        obj_params_release(&OBJ_DEF(record)->params);
    RSCache_BufferGparams(buffer, &OBJ_DEF(record)->params, key_width);
    return length < 0 || OBJ_DEF(record)->params.count == length;
}

/* 3-byte keys: every Jagex layout. */
static bool
obj_params_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return obj_params_read(record, buffer, RSCACHE_PARAM_KEY_U24);
}

static void
obj_params_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    pparams(buffer, &OBJ_CDEF(record)->params, RSCACHE_PARAM_KEY_U24);
}

/* 4-byte keys: the forms of a wide set with `param`, and the server's bodies
 * (obj_osrs_param_v1, obj_osrs_wide_param_v3). */
static bool
obj_params_u32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return obj_params_read(record, buffer, RSCACHE_PARAM_KEY_U32);
}

static void
obj_params_u32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    pparams(buffer, &OBJ_CDEF(record)->params, RSCACHE_PARAM_KEY_U32);
}

/* Rev 241+: a u16 count of u16 seq ids (meaning not yet known). */
static bool
obj_op161_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    (void)state;
    int count = g2_12(buffer);
    RSCACHE_FREE(object->op161);
    object->op161 = RSCACHE_MALLOC((count > 0 ? count : 1) * sizeof(int));
    assert(object->op161);
    for( int i = 0; i < count; i++ )
        object->op161[i] = g2_12(buffer);
    object->op161_count = count;
    return true;
}

static void
obj_op161_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigObj* object = OBJ_CDEF(record);
    p1(buffer, row->code);
    p2_12(buffer, object->op161_count);
    for( int i = 0; i < object->op161_count; i++ )
        p2_12(buffer, object->op161[i]);
}

/* 161 in a wide set with `seq` (docs/PACK_REVCONFIG.md): the count u16 as
 * before, each seq id four bytes (-1 none). */
static bool
obj_op161_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigObj* object = OBJ_DEF(record);
    (void)state;
    int count = g2_12(buffer);
    RSCACHE_FREE(object->op161);
    object->op161 = RSCACHE_MALLOC((count > 0 ? count : 1) * sizeof(int));
    assert(object->op161);
    for( int i = 0; i < count; i++ )
        object->op161[i] = g4_1234(buffer);
    object->op161_count = count;
    return true;
}

static void
obj_op161_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigObj* object = OBJ_CDEF(record);
    p1(buffer, row->code);
    p2_12(buffer, object->op161_count);
    for( int i = 0; i < object->op161_count; i++ )
        p4_1234(buffer, object->op161[i] == 65535 ? -1 : object->op161[i]);
}

/* ---- opcodes kept as raw payload bytes ------------------------------------ */

/*
 * OldSchool 9 and the RS2 extras have no typed field. They used to be read at
 * the right width and dropped, so a record carrying one could not be written
 * back (bug O3). Each reader below still reads the payload at its width -- that
 * is what keeps the record aligned -- and then keeps the bytes it read in
 * `raw_ops` under the code; the put writes them back at the row's place. A
 * code stated twice keeps the last payload (as every typed field does). A read
 * that ran past the end of the bytes keeps nothing: the record is truncated.
 */

static struct RSCache_Dat2ConfigObjRawOp*
obj_raw_find(
    const struct RSCache_Dat2ConfigObjRawOps* raw,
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
obj_raw_keep(
    struct RSCache_Dat2ConfigObj* object,
    const struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state,
    uint32_t start)
{
    struct RSCache_Dat2ConfigObjRawOps* raw = &object->raw_ops;
    if( RSCache_BufferShortRead(buffer) )
        return true;
    assert(buffer->position >= start);
    int size = (int)(buffer->position - start);

    struct RSCache_Dat2ConfigObjRawOp* op = obj_raw_find(raw, state->code);
    if( !op )
    {
        struct RSCache_Dat2ConfigObjRawOp* grown =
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
obj_raw_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigObjRawOp* op = obj_raw_find(&OBJ_CDEF(record)->raw_ops, row->code);
    if( !op )
        return;
    p1(buffer, row->code);
    if( op->size > 0 )
        pdata(buffer, op->bytes, (uint32_t)op->size);
}

/* The readers. Each names what its payload is. */
#define OBJ_RAW(NAME, READ)                                                                        \
    static bool obj_raw_##NAME##_get(                                                              \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        uint32_t start = buffer->position;                                                         \
        READ;                                                                                      \
        return obj_raw_keep(OBJ_DEF(record), buffer, state, start);                                \
    }

/* A bare flag. */
OBJ_RAW(none, (void)0)
OBJ_RAW(u8, g1(buffer))
OBJ_RAW(u16, g2_12(buffer))
OBJ_RAW(i32, g4_1234(buffer))
OBJ_RAW(2i32, (g4_1234(buffer), g4_1234(buffer)))
/* Wear translate (125/126): three bytes. */
OBJ_RAW(3u8, (g1(buffer), g1(buffer), g1(buffer)))
/* 127-130: a byte and a u16. */
OBJ_RAW(u8_u16, (g1(buffer), g2_12(buffer)))
/* OldSchool 9 and RS2 0xA4 (combine shard name): a string. */
OBJ_RAW(string, RSCACHE_FREE(gjstr(buffer)))
/* 530/634 opcode 42: a u8 count of bytes. */
OBJ_RAW(u8_bytes, {
    int count = g1(buffer);
    for( int i = 0; i < count; i++ )
        g1(buffer);
})
/* 670 opcode 0x2A: recolour palette, a short-smart count of byte pairs. */
OBJ_RAW(smart_byte_pairs, {
    int length = gsmart1or2(buffer);
    for( int i = 0; i < length; i++ )
    {
        g1(buffer);
        g1(buffer);
    }
})
/* 634 opcode 132, quest ids: a u8 count of u16s. */
OBJ_RAW(u8_u16s, {
    int count = g1(buffer);
    for( int i = 0; i < count; i++ )
        g2_12(buffer);
})
/* 670 opcode 0x84, quest ids: a short-smart count of u16s. */
OBJ_RAW(smart_u16s, {
    int length = gsmart1or2(buffer);
    for( int i = 0; i < length; i++ )
        g2_12(buffer);
})

#undef OBJ_RAW

/* Release the kept payloads and leave the list empty. */
static void
obj_raw_release(struct RSCache_Dat2ConfigObjRawOps* raw)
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
 * it always was.
 */
enum ObjModelShape
{
    OBJ_MODEL_U16,
    OBJ_MODEL_I32,
    OBJ_MODEL_VARUINT,
};

struct ObjLayout
{
    const struct RSCache_OpForm* form;
    enum ObjModelShape model;
    /* 23/25 carry a trailing offset byte; without one the offset must be 0. */
    bool worn_offset;
    /* Bit v set: stacking value v has an opcode here. */
    unsigned stack_values;
    /* 40/41 count: a byte, or (build 670) a short smart. */
    int pair_count_max;
    /* Byte-wide fields: the range the put's writer takes. */
    int wearpos_min, wearpos_max;
    int shift_min, shift_max;
    int item_type_min, item_type_max;
};

static bool
obj_in(int value, int lo, int hi)
{
    return value >= lo && value <= hi;
}

/* Does the layout write this field at all? A row with a put for it. */
static bool
obj_form_writes(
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

/* The form's 249 row states its key width (obj_params_put: 3 bytes): a key it
 * cannot state refuses the record, as any other value the layout cannot
 * carry; Pparams' abort is never reached through Encode. */
static bool
obj_params_keys_fit(
    const struct RSCache_OpForm* form,
    const struct RSCache_Params* params)
{
    const struct RSCache_OpRow* row = RSCache_OpFormRow(form, 249);

    if( !row || row->put != obj_params_put )
        return true;
    for( int i = 0; i < params->count; i++ )
    {
        if( params->keys[i] < 0 || params->keys[i] > 0xFFFFFF )
            return false;
    }
    return true;
}

/* The var-id width of the form's entity-ops put (its 200 PUT row). */
static enum RSCache_VarIdWidth
obj_form_var_width(const struct RSCache_OpForm* form)
{
    for( int i = 0; i < form->row_count; i++ )
    {
        if( form->rows[i].put == obj_entity_ops_i32_put )
            return RSCACHE_VAR_ID_I32;
    }
    return RSCACHE_VAR_ID_U16;
}

static bool
obj_layout_check(
    const struct ObjLayout* layout,
    const struct RSCache_Dat2ConfigObj* object)
{
    if( RSCache_PresenceHas(&object->present, RSCACHE_OBJ_FIELD_PARAMS) &&
        !obj_params_keys_fit(layout->form, &object->params) )
        return false;
    /* The conditional ops' varp and varbit at the width the form's put writes. */
    if( (RSCache_PresenceHas(&object->present, RSCACHE_OBJ_FIELD_ENTITY_COND_OPS) ||
         RSCache_PresenceHas(&object->present, RSCACHE_OBJ_FIELD_ENTITY_COND_SUB_OPS)) &&
        !RSCache_EntityOpsVarIdsFit(&object->entity_ops, obj_form_var_width(layout->form)) )
        return false;
    static const int k_model_fields[] = {
        RSCACHE_OBJ_FIELD_MODEL,     RSCACHE_OBJ_FIELD_MANWEAR,    RSCACHE_OBJ_FIELD_MANWEAR2,
        RSCACHE_OBJ_FIELD_WOMANWEAR, RSCACHE_OBJ_FIELD_WOMANWEAR2, RSCACHE_OBJ_FIELD_MANWEAR3,
        RSCACHE_OBJ_FIELD_WOMANWEAR3, RSCACHE_OBJ_FIELD_MANHEAD,   RSCACHE_OBJ_FIELD_WOMANHEAD,
        RSCACHE_OBJ_FIELD_MANHEAD2,  RSCACHE_OBJ_FIELD_WOMANHEAD2,
    };
    const int model_values[] = {
        object->inventory_model_id, object->male_model_0,      object->male_model_1,
        object->female_model_0,     object->female_model_1,    object->male_model_2,
        object->female_model_2,     object->male_head_model,   object->female_head_model,
        object->male_head_model_2,  object->female_head_model_2,
    };
    const struct RSCache_Presence* present = &object->present;

/* Stated, and written by this layout: only then does its value matter. */
#define OBJ_WRITES(FIELD)                                                                          \
    (RSCache_PresenceHas(present, RSCACHE_OBJ_FIELD_##FIELD) &&                                    \
     obj_form_writes(layout->form, RSCACHE_OBJ_FIELD_##FIELD))

    for( size_t i = 0; i < sizeof(k_model_fields) / sizeof(k_model_fields[0]); i++ )
    {
        if( !RSCache_PresenceHas(present, k_model_fields[i]) ||
            !obj_form_writes(layout->form, k_model_fields[i]) )
            continue;
        /* O1: past a u16 the pre-237 layouts have no opcode to write it with. */
        if( layout->model == OBJ_MODEL_U16 && model_values[i] > 0xFFFF )
            return false;
        if( layout->model == OBJ_MODEL_VARUINT && model_values[i] < 0 )
            return false;
    }

    /* O2: the offset is one unsigned byte, or absent from the layout. */
    if( OBJ_WRITES(MANWEAR) &&
        !(layout->worn_offset ? obj_in(object->male_offset, 0, 255) : object->male_offset == 0) )
        return false;
    if( OBJ_WRITES(WOMANWEAR) &&
        !(layout->worn_offset ? obj_in(object->female_offset, 0, 255) : object->female_offset == 0) )
        return false;

    /* O1: a stacking value the layout has no opcode for. */
    if( OBJ_WRITES(STACKABLE) &&
        !(obj_in(object->stacking_behaviour, 0, 2) &&
          (layout->stack_values & (1u << object->stacking_behaviour))) )
        return false;

    if( OBJ_WRITES(RECOL) &&
        (!obj_in(object->recolor_count, 0, layout->pair_count_max) ||
         (object->recolor_count > 0 && (!object->recolors_from || !object->recolors_to))) )
        return false;
    if( OBJ_WRITES(RETEX) &&
        (!obj_in(object->retexture_count, 0, layout->pair_count_max) ||
         (object->retexture_count > 0 && (!object->retextures_from || !object->retextures_to))) )
        return false;

    if( OBJ_WRITES(WEARPOS) &&
        !obj_in(object->wearpos_1, layout->wearpos_min, layout->wearpos_max) )
        return false;
    if( OBJ_WRITES(WEARPOS2) &&
        !obj_in(object->wearpos_2, layout->wearpos_min, layout->wearpos_max) )
        return false;
    if( OBJ_WRITES(WEARPOS3) &&
        !obj_in(object->wearpos_3, 0, 255) )
        return false;
    if( OBJ_WRITES(SHIFT_CLICK_DROP) &&
        !obj_in(object->shift_click_drop_index, layout->shift_min, layout->shift_max) )
        return false;
    if( OBJ_WRITES(RS2_ITEM_TYPE) &&
        !obj_in(object->item_type, layout->item_type_min, layout->item_type_max) )
        return false;
    if( OBJ_WRITES(TEAM) && !obj_in(object->team, 0, 255) )
        return false;
    if( OBJ_WRITES(AMBIENT) &&
        !obj_in(object->ambient, -128, 127) )
        return false;
    if( OBJ_WRITES(CONTRAST) &&
        !obj_in(object->contrast / 5, -128, 127) )
        return false;

    /* A kept payload is written only at a row that keeps payloads. */
    for( int i = 0; i < object->raw_ops.count; i++ )
    {
        int code = object->raw_ops.ops[i].code;
        if( code <= 0 || code > 255 )
            return false;
        const struct RSCache_OpRow* row = RSCache_OpFormRow(layout->form, code);
        if( !row || row->put != obj_raw_put )
            return false;
        if( object->raw_ops.ops[i].size < 0 ||
            (object->raw_ops.ops[i].size > 0 && !object->raw_ops.ops[i].bytes) )
            return false;
    }
#undef OBJ_WRITES
    return true;
}

#define OBJ_STACK(v) (1u << (v))

/* One check per layout: encode_check takes no form, so each names its own. */
#define OBJ_LAYOUT_CHECK(FORM, ...)                                                                \
    extern const struct RSCache_OpForm FORM;                                                       \
    static bool FORM##_encode_check(const void* record)                                            \
    {                                                                                              \
        static const struct ObjLayout k_layout = { .form = &FORM, __VA_ARGS__ };                   \
        return obj_layout_check(&k_layout, OBJ_CDEF(record));                                      \
    }

#define OBJ_OSRS_BYTES                                                                             \
    .worn_offset = true, .pair_count_max = 255, .wearpos_min = -128, .wearpos_max = 127,           \
    .shift_min = -128, .shift_max = 127, .item_type_min = 0, .item_type_max = -1

/* Stacking value 0 is every layout's default: where no opcode states it, the
 * absence of 11/160 does, so it is not a value the layout fails to carry. */
#define OBJ_STACK_01 (OBJ_STACK(0) | OBJ_STACK(1))
OBJ_LAYOUT_CHECK(obj_osrs_v1, .model = OBJ_MODEL_U16, .stack_values = OBJ_STACK_01, OBJ_OSRS_BYTES)
OBJ_LAYOUT_CHECK(obj_osrs_v2, .model = OBJ_MODEL_I32, .stack_values = OBJ_STACK_01, OBJ_OSRS_BYTES)
OBJ_LAYOUT_CHECK(obj_osrs_v3, .model = OBJ_MODEL_I32, .stack_values = OBJ_STACK_01, OBJ_OSRS_BYTES)
OBJ_LAYOUT_CHECK(
    obj_osrs_v4, .model = OBJ_MODEL_I32, .stack_values = OBJ_STACK_01 | OBJ_STACK(2), OBJ_OSRS_BYTES)
OBJ_LAYOUT_CHECK(
    obj_osrs_v5, .model = OBJ_MODEL_I32, .stack_values = OBJ_STACK_01 | OBJ_STACK(2), OBJ_OSRS_BYTES)
OBJ_LAYOUT_CHECK(
    obj_osrs_wide_v3, .model = OBJ_MODEL_I32, .stack_values = OBJ_STACK_01 | OBJ_STACK(2), OBJ_OSRS_BYTES)
OBJ_LAYOUT_CHECK(
    obj_osrs_param_v1, .model = OBJ_MODEL_I32, .stack_values = OBJ_STACK_01 | OBJ_STACK(2), OBJ_OSRS_BYTES)
OBJ_LAYOUT_CHECK(obj_osrs_wide_param_v3, .model = OBJ_MODEL_I32,
                 .stack_values = OBJ_STACK_01 | OBJ_STACK(2), OBJ_OSRS_BYTES)
/* RS2: no 13/14/27/42 in 530/634 (their wear positions are never written);
 * 96 signed in 530, unsigned in 634; 134 unsigned in 634, signed in 670. */
OBJ_LAYOUT_CHECK(obj_rs2_v1, .model = OBJ_MODEL_U16, .worn_offset = false,
                 .stack_values = OBJ_STACK_01, .pair_count_max = 255, .wearpos_min = -128,
                 .wearpos_max = 127, .shift_min = -128, .shift_max = 127, .item_type_min = -128,
                 .item_type_max = 127)
OBJ_LAYOUT_CHECK(obj_rs2_v2, .model = OBJ_MODEL_U16, .worn_offset = false,
                 .stack_values = OBJ_STACK_01, .pair_count_max = 255, .wearpos_min = -128,
                 .wearpos_max = 127, .shift_min = 0, .shift_max = 255, .item_type_min = 0,
                 .item_type_max = 255)
OBJ_LAYOUT_CHECK(obj_rs2_v3, .model = OBJ_MODEL_VARUINT, .worn_offset = false,
                 .stack_values = OBJ_STACK_01, .pair_count_max = 32767,
                 .wearpos_min = 0, .wearpos_max = 255, .shift_min = -128, .shift_max = 127,
                 .item_type_min = 0, .item_type_max = -1)

#undef OBJ_OSRS_BYTES
#undef OBJ_LAYOUT_CHECK
#undef OBJ_STACK_01
#undef OBJ_STACK

#undef OBJ_HAS
#undef OBJ_CDEF
#undef OBJ_DEF
