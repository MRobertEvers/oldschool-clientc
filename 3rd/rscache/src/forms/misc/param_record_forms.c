/*
 * struct_osrs_v1, struct_osrs_param_v1, inv_osrs_v1, inv_osrs_param_v1
 * (param_record_forms.h). The param variants are their base's rows with
 * 249's get and put replaced (RSCACHE_OP_ROWS_REPLACE).
 */

#include "param_record_forms.h"

#include "../../rsbuffer.h"
#include "../../rscache_alloc.h"

#include <assert.h>
#include <string.h>

/* A param map, read into `params` with the form's key width. A repeated 249
 * replaces the earlier map. A map that runs out part way latches a short read
 * (RSCache_BufferGparams), which ends the record. */
static bool
param_record_params_read(
    struct RSCache_Params* params,
    struct RSCache_Buffer* buffer,
    enum RSCache_ParamKey key_width)
{
    for( int i = 0; i < params->count; i++ )
        RSCACHE_FREE(params->values[i]);
    RSCACHE_FREE(params->keys);
    RSCACHE_FREE(params->values);
    RSCACHE_FREE(params->kinds);
    memset(params, 0, sizeof(*params));
    RSCache_BufferGparams(buffer, params, key_width);
    return true;
}

/* ---- struct ------------------------------------------------------------- */

static void
struct_record_init(void* record)
{
    struct RSCache_Dat2ConfigStruct* entry = record;

    memset(&entry->params, 0, sizeof(entry->params));
    RSCache_PresenceReset(&entry->present);
}

static bool
struct_params_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return param_record_params_read(
        &((struct RSCache_Dat2ConfigStruct*)record)->params, buffer, RSCACHE_PARAM_KEY_U24);
}

static void
struct_params_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    pparams(buffer, &((const struct RSCache_Dat2ConfigStruct*)record)->params,
            RSCACHE_PARAM_KEY_U24);
}

static bool
struct_params_u32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return param_record_params_read(
        &((struct RSCache_Dat2ConfigStruct*)record)->params, buffer, RSCACHE_PARAM_KEY_U32);
}

static void
struct_params_u32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    pparams(buffer, &((const struct RSCache_Dat2ConfigStruct*)record)->params,
            RSCACHE_PARAM_KEY_U32);
}

/* The keys a 3-byte form can state; anything else refuses the record. */
static bool
param_record_keys_u24(const struct RSCache_Params* params)
{
    for( int i = 0; i < params->count; i++ )
    {
        if( params->keys[i] < 0 || params->keys[i] > 0xFFFFFF )
            return false;
    }
    return true;
}

static bool
struct_osrs_v1_encode_check(const void* record)
{
    return param_record_keys_u24(&((const struct RSCache_Dat2ConfigStruct*)record)->params);
}

// clang-format off
#define STRUCT_OSRS_V1_ROWS(F, ROW, PUT) \
    ROW(F, 249, RSCACHE_STRUCT_FIELD_PARAMS, struct_params_get, struct_params_put)
#define STRUCT_OSRS_PARAM_V1_ROWS(F, ROW, PUT) \
    RSCACHE_OP_ROWS_REPLACE(STRUCT_OSRS_V1_ROWS, F, ROW, PUT, 249, struct_params_u32_get, struct_params_u32_put)
// clang-format on

RSCACHE_OP_FORM_TABLES(struct_osrs_v1, STRUCT_OSRS_V1_ROWS)
RSCACHE_OP_FORM_TABLES(struct_osrs_param_v1, STRUCT_OSRS_PARAM_V1_ROWS)

const struct RSCache_OpForm struct_osrs_v1 = {
    .name = "struct_osrs_v1",
    RSCACHE_OP_FORM_ROWS(struct_osrs_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigStruct),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigStruct, present),
    .record_init = struct_record_init,
    .unknown = NULL,
    .finish = NULL,
    .encode_check = struct_osrs_v1_encode_check,
};

const struct RSCache_OpForm struct_osrs_param_v1 = {
    .name = "struct_osrs_param_v1",
    RSCACHE_OP_FORM_ROWS(struct_osrs_param_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigStruct),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigStruct, present),
    .record_init = struct_record_init,
    .unknown = NULL,
    .finish = NULL,
    .encode_check = NULL,
};

/* ---- inv ---------------------------------------------------------------- */

static void
inv_record_init(void* record)
{
    struct RSCache_Dat2ConfigInv* entry = record;

    /* Nothing stated until an opcode says so; `size` keeps the caller's
     * default (RSCache_Dat2ConfigInvDecode), and there is no map yet. */
    memset(&entry->params, 0, sizeof(entry->params));
    RSCache_PresenceReset(&entry->present);
}

static void
inv_finish_consumed(
    void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state)
{
    (void)state;
    ((struct RSCache_Dat2ConfigInv*)record)->_consumed = (int)buffer->position;
}

static bool
inv_size_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    ((struct RSCache_Dat2ConfigInv*)record)->size = g2_12(buffer);
    return true;
}

static void
inv_size_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    p2_12(buffer, ((const struct RSCache_Dat2ConfigInv*)record)->size);
}

static bool
inv_params_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return param_record_params_read(
        &((struct RSCache_Dat2ConfigInv*)record)->params, buffer, RSCACHE_PARAM_KEY_U24);
}

static void
inv_params_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    pparams(buffer, &((const struct RSCache_Dat2ConfigInv*)record)->params, RSCACHE_PARAM_KEY_U24);
}

static bool
inv_params_u32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    return param_record_params_read(
        &((struct RSCache_Dat2ConfigInv*)record)->params, buffer, RSCACHE_PARAM_KEY_U32);
}

static void
inv_params_u32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    p1(buffer, row->code);
    pparams(buffer, &((const struct RSCache_Dat2ConfigInv*)record)->params, RSCACHE_PARAM_KEY_U32);
}

static bool
inv_osrs_v1_encode_check(const void* record)
{
    const struct RSCache_Dat2ConfigInv* entry = record;

    if( entry->size < 0 || entry->size > 0xFFFF )
        return false;
    return param_record_keys_u24(&entry->params);
}

static bool
inv_osrs_param_v1_encode_check(const void* record)
{
    const struct RSCache_Dat2ConfigInv* entry = record;

    return entry->size >= 0 && entry->size <= 0xFFFF;
}

// clang-format off
#define INV_OSRS_V1_ROWS(F, ROW, PUT) \
    ROW(F, 2,   RSCACHE_INV_FIELD_SIZE,   inv_size_get,   inv_size_put) \
    ROW(F, 249, RSCACHE_INV_FIELD_PARAMS, inv_params_get, inv_params_put)
#define INV_OSRS_PARAM_V1_ROWS(F, ROW, PUT) \
    RSCACHE_OP_ROWS_REPLACE(INV_OSRS_V1_ROWS, F, ROW, PUT, 249, inv_params_u32_get, inv_params_u32_put)
// clang-format on

RSCACHE_OP_FORM_TABLES(inv_osrs_v1, INV_OSRS_V1_ROWS)
RSCACHE_OP_FORM_TABLES(inv_osrs_param_v1, INV_OSRS_PARAM_V1_ROWS)

const struct RSCache_OpForm inv_osrs_v1 = {
    .name = "inv_osrs_v1",
    RSCACHE_OP_FORM_ROWS(inv_osrs_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigInv),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigInv, present),
    .record_init = inv_record_init,
    .unknown = NULL,
    .finish = inv_finish_consumed,
    .encode_check = inv_osrs_v1_encode_check,
};

const struct RSCache_OpForm inv_osrs_param_v1 = {
    .name = "inv_osrs_param_v1",
    RSCACHE_OP_FORM_ROWS(inv_osrs_param_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigInv),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigInv, present),
    .record_init = inv_record_init,
    .unknown = NULL,
    .finish = inv_finish_consumed,
    .encode_check = inv_osrs_param_v1_encode_check,
};

enum RSCache_ParamKey
RSCache_ParamRecordFormKey(const struct RSCache_OpForm* form)
{
    const struct RSCache_OpRow* row = RSCache_OpFormRow(form, 249);

    assert(row);
    if( row->put == struct_params_u32_put || row->put == inv_params_u32_put )
        return RSCACHE_PARAM_KEY_U32;
    assert(row->put == struct_params_put || row->put == inv_params_put);
    return RSCACHE_PARAM_KEY_U24;
}
