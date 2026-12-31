#include "dat2_config_inv.h"
#include "../forms/misc/param_record_forms.h"
#include "../forms/parts/opstream.h"
#include "../rscache_profile.h"
#include "../rscache_rev.h"
#include "../rscache_alloc.h"

#include <assert.h>
#include <stdlib.h>

bool
RSCache_Dat2ConfigInvDecodeOp(
    struct RSCache_Dat2ConfigInv* entry,
    int opcode,
    struct RSCache_Buffer* buffer)
{
    switch( opcode )
    {
    case 2:
        entry->size = g2_12(buffer);
        RSCache_PresenceSet(&entry->present, RSCACHE_INV_FIELD_SIZE);
        return true;
    case 249:
        RSCache_BufferGparams(buffer, &entry->params, RSCACHE_PARAM_KEY_U24);
        RSCache_PresenceSet(&entry->present, RSCACHE_INV_FIELD_PARAMS);
        return true;
    default:
        /* Declining stops the stream rather than guessing a width — see the
         * header. The caller's short `_consumed` is the signal. */
        return false;
    }
}

void
RSCache_Dat2ConfigInvDecode(
    struct RSCache_Dat2ConfigInv* entry,
    struct RSCache_Buffer* buffer)
{
    assert(entry);
    assert(buffer);

    /* Nothing stated until an opcode says so; the values keep the caller's
     * zeroed defaults. */
    RSCache_PresenceReset(&entry->present);

    for( ;; )
    {
        if( buffer->position >= buffer->size )
            break;

        int opcode = g1(buffer);
        if( opcode == 0 )
            break;

        if( !RSCache_Dat2ConfigInvDecodeOp(entry, opcode, buffer) )
            break;
    }
}

void
RSCache_Dat2ConfigInvDecodeInplace(
    struct RSCache_Dat2ConfigInv* entry,
    const void* data,
    int data_size)
{
    assert(entry);
    RSCache_PresenceReset(&entry->present);
    /* No bytes is the empty record: nothing stated. */
    if( data_size <= 0 )
        return;
    assert(data);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    RSCache_Dat2ConfigInvDecode(entry, &buffer);
    entry->_consumed = (int)buffer.position;
}

void
RSCache_Dat2ConfigInvFreeInplace(struct RSCache_Dat2ConfigInv* entry)
{
    int i;

    if( !entry )
        return;
    for( i = 0; i < entry->params.count; i++ )
        RSCACHE_FREE(entry->params.values[i]);
    RSCACHE_FREE(entry->params.keys);
    RSCACHE_FREE(entry->params.values);
    RSCACHE_FREE(entry->params.kinds);
    entry->params.keys = NULL;
    entry->params.values = NULL;
    entry->params.kinds = NULL;
    entry->params.count = 0;
    entry->params.capacity = 0;
}

uint32_t
RSCache_Dat2ConfigInvEncodeBound(const struct RSCache_Dat2ConfigInv* entry)
{
    /* Size opcode (1+2), params opcode (1) + its payload, terminator (1). */
    assert(entry);
    return 5u + RSCache_BufferParamsBound(&entry->params, RSCACHE_PARAM_KEY_U24);
}

uint32_t
RSCache_Dat2ConfigInvEncode(
    const struct RSCache_Dat2ConfigInv* entry,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(entry);
    assert(out);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    /* Exactly what the record stated: a size of 0 written explicitly is written
     * back, and a param map stated with no entries is written with count 0. */
    if( RSCache_PresenceHas(&entry->present, RSCACHE_INV_FIELD_SIZE) )
    {
        p1(&buffer, 2);
        p2_12(&buffer, entry->size);
    }

    if( RSCache_PresenceHas(&entry->present, RSCACHE_INV_FIELD_PARAMS) )
    {
        p1(&buffer, 249);
        pparams(&buffer, &entry->params, RSCACHE_PARAM_KEY_U24);
    }

    p1(&buffer, 0);
    return buffer.position;
}

/* ---- profile entry points ------------------------------------------------ */

static const struct RSCache_OpForm*
inv_profile_form(const struct RSCache* cache)
{
    const struct RSCache_OpForm* form = RSCache_ProfileRev(cache)->misc.inv;

    /* A dat1 revision has no dat2 inv records. */
    assert(form);
    return form;
}

void
RSCache_Dat2ConfigInvDecodeProfile(
    const struct RSCache* cache,
    struct RSCache_Dat2ConfigInv* entry,
    const void* data,
    int data_size)
{
    const struct RSCache_OpForm* form = inv_profile_form(cache);
    struct RSCache_Buffer buffer;

    assert(entry);
    if( data_size <= 0 )
    {
        form->record_init(entry);
        return;
    }
    assert(data);
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    RSCache_OpStreamDecode(form, entry, &buffer);
}

bool
RSCache_Dat2ConfigInvDecodeOpProfile(
    const struct RSCache* cache,
    struct RSCache_Dat2ConfigInv* entry,
    int opcode,
    struct RSCache_Buffer* buffer)
{
    const struct RSCache_OpForm* form = inv_profile_form(cache);
    struct RSCache_OpState state;

    assert(entry);
    assert(buffer);
    RSCache_OpStateInit(&state, form);
    return RSCache_OpStreamDecodeOp(form, entry, opcode, buffer, &state);
}

uint32_t
RSCache_Dat2ConfigInvEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigInv* entry,
    uint8_t* out,
    uint32_t out_capacity)
{
    const struct RSCache_OpForm* form = inv_profile_form(cache);
    struct RSCache_Buffer buffer;

    assert(entry);
    assert(out);
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(form, entry, &buffer);
}

uint32_t
RSCache_Dat2ConfigInvEncodeBoundProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigInv* entry)
{
    assert(entry);
    /* size opcode (1+2), params opcode (1) + the map in the form's key width,
     * terminator (1). */
    return 1u + 2u + 1u +
           RSCache_BufferParamsBound(&entry->params, RSCache_ParamRecordFormKey(inv_profile_form(cache))) +
           1u;
}
