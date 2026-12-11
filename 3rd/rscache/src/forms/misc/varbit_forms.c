/*
 * varbit_osrs_v1, varbit_osrs_wide_v1 (varbit_forms.h). The wide form is the
 * base's rows with opcode 1's get and put replaced (RSCACHE_OP_ROWS_REPLACE).
 */

#include "varbit_forms.h"

#include "../../rsbuffer.h"
#include "../../rscache_alloc.h"

#include <assert.h>
#include <string.h>

static void
varbit_record_init(void* record)
{
    struct RSCache_Dat2ConfigVarbit* entry = record;

    entry->debugname = NULL;
    RSCache_Dat2ConfigVarbitInit(entry);
}

static void
varbit_finish_consumed(
    void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpState* state)
{
    (void)state;
    ((struct RSCache_Dat2ConfigVarbit*)record)->_consumed = (int)buffer->position;
}

/* Opcode 1: the base var at the form's width, then the two bit bytes. The
 * narrow basevar is kept as read (RSCache_Dat2ConfigVarbitDecodeOp's). */
static void
varbit_bits_read(
    struct RSCache_Dat2ConfigVarbit* entry,
    struct RSCache_Buffer* buffer,
    enum RSCache_VarIdWidth var_width)
{
    entry->basevar = var_width == RSCACHE_VAR_ID_I32 ? (int)g4_1234(buffer) : g2_12(buffer);
    entry->startbit = g1(buffer);
    entry->endbit = g1(buffer);
}

static void
varbit_bits_write(
    const struct RSCache_Dat2ConfigVarbit* entry,
    struct RSCache_Buffer* buffer,
    int code,
    enum RSCache_VarIdWidth var_width)
{
    p1(buffer, code);
    if( var_width == RSCACHE_VAR_ID_I32 )
        p4_1234(buffer, entry->basevar);
    else
        p2_12(buffer, entry->basevar);
    p1(buffer, entry->startbit);
    p1(buffer, entry->endbit);
}

static bool
varbit_bits_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    varbit_bits_read(record, buffer, RSCACHE_VAR_ID_U16);
    return true;
}

static void
varbit_bits_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    varbit_bits_write(record, buffer, row->code, RSCACHE_VAR_ID_U16);
}

static bool
varbit_bits_i32_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    (void)state;
    varbit_bits_read(record, buffer, RSCACHE_VAR_ID_I32);
    return true;
}

static void
varbit_bits_i32_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    varbit_bits_write(record, buffer, row->code, RSCACHE_VAR_ID_I32);
}

static bool
varbit_debugname_get(
    void* record,
    struct RSCache_Buffer* buffer,
    struct RSCache_OpState* state)
{
    struct RSCache_Dat2ConfigVarbit* entry = record;
    char* name = gjstr(buffer);

    (void)state;
    RSCACHE_FREE(entry->debugname);
    entry->debugname = name;
    return true;
}

static void
varbit_debugname_put(
    const void* record,
    struct RSCache_Buffer* buffer,
    const struct RSCache_OpRow* row)
{
    const struct RSCache_Dat2ConfigVarbit* entry = record;

    assert(entry->debugname);
    p1(buffer, row->code);
    pjstr(buffer, entry->debugname);
}

/* What the form can state: a stated base var at its width (the varp a varbit
 * names, never "none"), bit numbers a byte each, and a stated name. */
static bool
varbit_fits(
    const struct RSCache_Dat2ConfigVarbit* entry,
    enum RSCache_VarIdWidth var_width)
{
    if( RSCache_PresenceHas(&entry->present, RSCACHE_VARBIT_FIELD_BITS) )
    {
        if( entry->basevar < 0 )
            return false;
        if( var_width == RSCACHE_VAR_ID_U16 && entry->basevar > 0xFFFF )
            return false;
        if( entry->startbit < 0 || entry->startbit > 255 )
            return false;
        if( entry->endbit < 0 || entry->endbit > 255 )
            return false;
    }
    if( RSCache_PresenceHas(&entry->present, RSCACHE_VARBIT_FIELD_DEBUGNAME) && !entry->debugname )
        return false;
    return true;
}

static bool
varbit_osrs_v1_encode_check(const void* record)
{
    return varbit_fits(record, RSCACHE_VAR_ID_U16);
}

static bool
varbit_osrs_wide_v1_encode_check(const void* record)
{
    return varbit_fits(record, RSCACHE_VAR_ID_I32);
}

// clang-format off
#define VARBIT_OSRS_V1_ROWS(F, ROW, PUT) \
    ROW(F, 1,  RSCACHE_VARBIT_FIELD_BITS,      varbit_bits_get,      varbit_bits_put) \
    ROW(F, 10, RSCACHE_VARBIT_FIELD_DEBUGNAME, varbit_debugname_get, varbit_debugname_put)
#define VARBIT_OSRS_WIDE_V1_ROWS(F, ROW, PUT) \
    RSCACHE_OP_ROWS_REPLACE(VARBIT_OSRS_V1_ROWS, F, ROW, PUT, 1, varbit_bits_i32_get, varbit_bits_i32_put)
// clang-format on

RSCACHE_OP_FORM_TABLES(varbit_osrs_v1, VARBIT_OSRS_V1_ROWS)
RSCACHE_OP_FORM_TABLES(varbit_osrs_wide_v1, VARBIT_OSRS_WIDE_V1_ROWS)

const struct RSCache_OpForm varbit_osrs_v1 = {
    .name = "varbit_osrs_v1",
    RSCACHE_OP_FORM_ROWS(varbit_osrs_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigVarbit),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigVarbit, present),
    .record_init = varbit_record_init,
    .unknown = NULL,
    .finish = varbit_finish_consumed,
    .encode_check = varbit_osrs_v1_encode_check,
};

const struct RSCache_OpForm varbit_osrs_wide_v1 = {
    .name = "varbit_osrs_wide_v1",
    RSCACHE_OP_FORM_ROWS(varbit_osrs_wide_v1),
    .record_size = sizeof(struct RSCache_Dat2ConfigVarbit),
    .presence_offset = (int)offsetof(struct RSCache_Dat2ConfigVarbit, present),
    .record_init = varbit_record_init,
    .unknown = NULL,
    .finish = varbit_finish_consumed,
    .encode_check = varbit_osrs_wide_v1_encode_check,
};

enum RSCache_VarIdWidth
RSCache_VarbitFormVarWidth(const struct RSCache_OpForm* form)
{
    const struct RSCache_OpRow* row = RSCache_OpFormRow(form, 1);

    assert(row);
    if( row->put == varbit_bits_i32_put )
        return RSCACHE_VAR_ID_I32;
    assert(row->put == varbit_bits_put);
    return RSCACHE_VAR_ID_U16;
}
