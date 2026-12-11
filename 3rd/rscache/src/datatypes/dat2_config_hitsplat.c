#include "dat2_config_hitsplat.h"

#include "../forms/misc/hitsplat_forms.h"
#include "../forms/parts/opstream.h"
#include "../rscache_profile.h"
#include "../rscache_rev.h"

#include <assert.h>
#include <string.h>

/*
 * The flag word RSCache_Dat2ConfigHitsplatFlags answers, and the per-opcode
 * entry point takes, for each form: the one way the opcode-codec registry
 * (src/opcode_codec.c `flags_for`) still names a layout.
 */
static const struct
{
    int flags;
    const struct RSCache_OpForm* form;
} k_hitsplat_forms[] = {
    { RSCACHE_CONFIG_HITSPLAT_DECODE_OSRS, &hitsplat_osrs_v1 },
    { 0, &hitsplat_absent_v1 },
};
#define HITSPLAT_FORM_COUNT ((int)(sizeof(k_hitsplat_forms) / sizeof(k_hitsplat_forms[0])))

static const struct RSCache_OpForm*
hitsplat_form_for_flags(unsigned flags)
{
    for( int i = 0; i < HITSPLAT_FORM_COUNT; i++ )
    {
        if( (unsigned)k_hitsplat_forms[i].flags == flags )
            return k_hitsplat_forms[i].form;
    }
    assert(!"not a flag word RSCache_Dat2ConfigHitsplatFlags answers");
    return &hitsplat_absent_v1;
}

static const struct RSCache_OpForm*
hitsplat_form_for_profile(const struct RSCache* cache)
{
    const struct RSCache_OpForm* form = RSCache_ProfileRev(cache)->misc.hitsplat;
    assert(form);
    return form;
}

int
RSCache_Dat2ConfigHitsplatFlags(const struct RSCache* cache)
{
    const struct RSCache_OpForm* form = hitsplat_form_for_profile(cache);
    for( int i = 0; i < HITSPLAT_FORM_COUNT; i++ )
    {
        if( k_hitsplat_forms[i].form == form )
            return k_hitsplat_forms[i].flags;
    }
    assert(!"hitsplat slot names a form with no flag word");
    return 0;
}

void
RSCache_Dat2ConfigHitsplatDecode(
    struct RSCache_Dat2ConfigHitsplat* entry,
    struct RSCache_Buffer* buffer)
{
    assert(entry);
    assert(buffer);
    RSCache_OpStreamDecode(&hitsplat_osrs_v1, entry, buffer);
}

void
RSCache_Dat2ConfigHitsplatInit(struct RSCache_Dat2ConfigHitsplat* entry)
{
    hitsplat_set_defaults(entry);
}

bool
RSCache_Dat2ConfigHitsplatDecodeOp(
    struct RSCache_Dat2ConfigHitsplat* entry,
    int opcode,
    struct RSCache_Buffer* buffer,
    unsigned flags)
{
    const struct RSCache_OpForm* form = hitsplat_form_for_flags(flags);
    struct RSCache_OpState state;
    assert(entry);
    assert(buffer);
    RSCache_OpStateInit(&state, form);
    return RSCache_OpStreamDecodeOp(form, entry, opcode, buffer, &state);
}

static void
hitsplat_decode_with(
    const struct RSCache_OpForm* form,
    struct RSCache_Dat2ConfigHitsplat* entry,
    const void* data,
    int data_size)
{
    assert(entry);
    /* No bytes is the empty record: the defaults, nothing stated. */
    if( data_size <= 0 )
    {
        hitsplat_set_defaults(entry); /* `_consumed` 0 with the rest (H1) */
        return;
    }
    assert(data);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    RSCache_OpStreamDecode(form, entry, &buffer);
    entry->_consumed = (int)buffer.position;
}

void
RSCache_Dat2ConfigHitsplatDecodeInplace(
    struct RSCache_Dat2ConfigHitsplat* entry,
    const void* data,
    int data_size)
{
    hitsplat_decode_with(&hitsplat_osrs_v1, entry, data, data_size);
}

void
RSCache_Dat2ConfigHitsplatDecodeInplaceProfile(
    const struct RSCache* cache,
    struct RSCache_Dat2ConfigHitsplat* entry,
    const void* data,
    int data_size)
{
    hitsplat_decode_with(hitsplat_form_for_profile(cache), entry, data, data_size);
}

uint32_t
RSCache_Dat2ConfigHitsplatEncodeBound(const struct RSCache_Dat2ConfigHitsplat* entry)
{
    (void)entry;
    /* Eleven scalar opcodes at up to 4 bytes each, opcode 8's tag + marker +
     * string + NUL, opcode 17/18's tag + three u16 + count + the array, and the
     * terminator. */
    return (11u * 4u) + (2u + RSCACHE_HITSPLAT_MAX_TEXT) +
           (8u + (uint32_t)RSCACHE_HITSPLAT_MAX_VARIANTS * 2u) + 1u;
}

uint32_t
RSCache_Dat2ConfigHitsplatEncode(
    const struct RSCache_Dat2ConfigHitsplat* entry,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(entry);
    assert(out);
    /* The fallback is opcode 18's third u16: there is no stating it without the
     * selector it belongs to. */
    assert(!RSCache_PresenceHas(&entry->present, RSCACHE_HITSPLAT_FIELD_VARIANT_FALLBACK) ||
           RSCache_PresenceHas(&entry->present, RSCACHE_HITSPLAT_FIELD_VARIANTS));
    if( out_capacity < RSCache_Dat2ConfigHitsplatEncodeBound(entry) )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(&hitsplat_osrs_v1, entry, &buffer);
}
