/*
 * Parts of the dat2 obj forms (obj_osrs_v1..v5, obj_rs2_v1..v3): one
 * `get`/`put` per opcode MEANING over `struct RSCache_Dat2ConfigObj`, listed by
 * every form whose layout has that meaning, whatever number the layout gives
 * it. A put writes `row->code`, and a handler over a family of consecutive
 * fields (ops 30-34, interface ops 35-39, the stack variants 100-109) finds
 * its slot from `row->field`, not from the code.
 *
 * Every body here is lifted from the pre-forms decoder/encoder
 * (dat2_config_obj.c at 7e3e560b) unchanged in effect: byte-identical output,
 * identical records, including the quirks noted inline. test/test_obj_forms.c
 * holds them to that against a verbatim copy of the old code.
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

#undef OBJ_SCALAR

/* The RS2 readings that differ only in signedness (decode-only). */
#define OBJ_SCALAR_GET(NAME, FIELD, GET)                                                           \
    static bool obj_##NAME##_get(                                                                  \
        void* record, struct RSCache_Buffer* buffer, struct RSCache_OpState* state)                \
    {                                                                                              \
        (void)state;                                                                               \
        OBJ_DEF(record)->FIELD = GET(buffer);                                                      \
        return true;                                                                               \
    }

/* build 670: wear positions unsigned. */
OBJ_SCALAR_GET(wearpos_u8, wearpos_1, g1)
OBJ_SCALAR_GET(wearpos2_u8, wearpos_2, g1)
/* 634 opcode 134: pick-size shift, unsigned (670's 0x86 reads it signed). */
OBJ_SCALAR_GET(shift_click_drop_u8, shift_click_drop_index, g1)
/* 530 opcode 96: 2009scape reads a signed byte; the 634 client reads it unsigned. */
OBJ_SCALAR_GET(item_type_s8, item_type, g1s)
OBJ_SCALAR_GET(item_type_u8, item_type, g1)
OBJ_SCALAR_GET(lend, lend_id, g2_12)
OBJ_SCALAR_GET(lend_template, lend_template_id, g2_12)

#undef OBJ_SCALAR_GET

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
 * RS2 0xA5 says 0. The encoder writes 11 at its position and 160 at its own,
 * chosen by the value; a 0 has no OldSchool opcode and is not written.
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

/* Also listed by obj_osrs_v1..v3, which cannot DECODE 160: the pre-forms
 * encoder wrote it whatever the revision (reported, kept). */
static void
obj_stackable2_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    if( OBJ_CDEF(record)->stacking_behaviour == 2 )
        p1(buffer, row->code);
}

/* ---- model ids ---------------------------------------------------------- */

/*
 * A model id has three wire shapes: u16 (the OldSchool narrow opcodes and RS2
 * up to 643), i32 (the rev-237 int opcodes 44-54) and varuint (RS2 build 670).
 * The encoder writes the int opcode whenever the layout has one (rev 237+
 * packs every model that way), and before 237 the narrow opcode -- unless the
 * id does not fit a u16, when it writes the int opcode anyway, which those
 * layouts cannot decode (reported, kept): so a pre-237 form lists the int
 * opcode as an encode-only PUT row beside the narrow ROW, and each put tests
 * the value so exactly one of the two writes.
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
        if( value > 0xFFFF )                                                                       \
            return;                                                                                \
        p1(buffer, row->code);                                                                     \
        p2_12(buffer, value);                                                                         \
    }                                                                                              \
    static void obj_##NAME##_wide_big_put(                                                         \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        int value = OBJ_CDEF(record)->FIELD;                                                       \
        if( value <= 0xFFFF )                                                                      \
            return;                                                                                \
        p1(buffer, row->code);                                                                     \
        p4_1234(buffer, value);                                                                         \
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
 * The put writes the offset only when it is >= 0: a negative offset (never
 * decoded -- the byte is g1 -- but writable by hand) silently loses its byte
 * and desynchronises the stream (reported, kept).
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
        if( OBJ_CDEF(record)->FIELD <= 0xFFFF && OBJ_CDEF(record)->OFFSET >= 0 )                   \
            p1(buffer, OBJ_CDEF(record)->OFFSET);                                                  \
    }                                                                                              \
    static void obj_##NAME##_wide_big_offset_put(                                                  \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        obj_##NAME##_wide_big_put(record, buffer, row);                                            \
        if( OBJ_CDEF(record)->FIELD > 0xFFFF && OBJ_CDEF(record)->OFFSET >= 0 )                    \
            p1(buffer, OBJ_CDEF(record)->OFFSET);                                                  \
    }                                                                                              \
    static void obj_##NAME##_wide_offset_put(                                                      \
        const void* record, struct RSCache_Buffer* buffer, const struct RSCache_OpRow* row)        \
    {                                                                                              \
        obj_##NAME##_wide_put(record, buffer, row);                                                \
        if( OBJ_CDEF(record)->OFFSET >= 0 )                                                        \
            p1(buffer, OBJ_CDEF(record)->OFFSET);                                                  \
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

/* OldSchool 9 and RS2 0xA4 (combine shard name): a string read and dropped.
 * Opcode 9 therefore cannot be written back. */
static bool
obj_skip_string_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    RSCACHE_FREE(gjstr(buffer));
    return true;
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
    RSCache_EntityOpsDecodeCondOp(&OBJ_DEF(record)->entity_ops, buffer);
    return true;
}

static bool
obj_entity_cond_sub_op_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_EntityOpsDecodeCondSubOp(&OBJ_DEF(record)->entity_ops, buffer);
    return true;
}

/* Each of 200/201/202 carries one entry, so a stated list is a non-empty one;
 * the three are written together in list order when any is stated (one
 * encode-only row: the three decode rows have no put). */
static void
obj_entity_ops_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigObj* object = OBJ_CDEF(record);
    (void)row;
    if( OBJ_HAS(object, ENTITY_SUB_OPS) || OBJ_HAS(object, ENTITY_COND_OPS) ||
        OBJ_HAS(object, ENTITY_COND_SUB_OPS) )
        RSCache_EntityOpsEncode(&object->entity_ops, buffer, 30, 200, 201, 202);
}

/* ---- params, rev 241 op161 ---------------------------------------------- */

static bool
obj_params_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    RSCache_BufferGparams(buffer, &OBJ_DEF(record)->params);
    return true;
}

static void
obj_params_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    pparams(buffer, &OBJ_CDEF(record)->params);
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

/* ---- RS2 opcodes consumed at the right width and dropped ---------------- */

/* Nothing in the struct holds these; reading them at the right width is what
 * keeps the record aligned. Decode-only. */

static bool
obj_skip_none_get(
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
obj_skip_u8_get(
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
obj_skip_u16_get(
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
obj_skip_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g4_1234(buffer);
    return true;
}

static bool
obj_skip_2i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g4_1234(buffer);
    g4_1234(buffer);
    return true;
}

/* Wear translate (125/126): three bytes. */
static bool
obj_skip_3u8_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    g1(buffer);
    g1(buffer);
    g1(buffer);
    return true;
}

/* 127-130: a byte and a u16. */
static bool
obj_skip_u8_u16_get(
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

/* 530/634 opcode 42: a u8 count of bytes. */
static bool
obj_skip_u8_bytes_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int count = g1(buffer);
    for( int i = 0; i < count; i++ )
        g1(buffer);
    return true;
}

/* 670 opcode 0x2A: recolour palette, a short-smart count of byte pairs. */
static bool
obj_skip_smart_byte_pairs_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int length = gsmart1or2(buffer);
    for( int i = 0; i < length; i++ )
    {
        g1(buffer);
        g1(buffer);
    }
    return true;
}

/* 634 opcode 132, quest ids: a u8 count of u16s. */
static bool
obj_skip_u8_u16s_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int count = g1(buffer);
    for( int i = 0; i < count; i++ )
        g2_12(buffer);
    return true;
}

/* 670 opcode 0x84, quest ids: a short-smart count of u16s. */
static bool
obj_skip_smart_u16s_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)record;
    (void)state;
    int length = gsmart1or2(buffer);
    for( int i = 0; i < length; i++ )
        g2_12(buffer);
    return true;
}

#undef OBJ_HAS
#undef OBJ_CDEF
#undef OBJ_DEF
