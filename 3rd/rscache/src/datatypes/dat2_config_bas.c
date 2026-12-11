#include "dat2_config_bas.h"
#include "../rscache_alloc.h"

#include "../forms/parts/opstream.h"
#include "../forms/seq/seq_forms.h"
#include "../rsbuffer.h"
#include "../rscache_profile.h"
#include "../rscache_rev.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

/*
 * The layouts are canonical forms now: src/forms/seq/bas_rs2_v1.c (u16
 * sequence references) and bas_rs2_v2.c (BigSmart, rev 727), over the parts
 * in bas_parts.c, run by the opcode-stream driver (src/forms/parts/opstream.h).
 * What stays here is the public API, forwarding to the form the profile's
 * revision names (`cache->rev->seq.bas`).
 */

static const struct
{
    int codec;
    const struct RSCache_OpForm* form;
} k_bas_codec_forms[] = {
    { RSCACHE_CODEC_BAS_RS2_U16, &bas_rs2_v1 },
    { RSCACHE_CODEC_BAS_RS2_727, &bas_rs2_v2 },
};

#define BAS_CODEC_FORM_COUNT ((int)(sizeof(k_bas_codec_forms) / sizeof(k_bas_codec_forms[0])))

static const struct RSCache_OpForm*
bas_form_for_codec(int codec_version)
{
    for( int i = 0; i < BAS_CODEC_FORM_COUNT; i++ )
    {
        if( k_bas_codec_forms[i].codec == codec_version )
            return k_bas_codec_forms[i].form;
    }
    /* Not one of RSCACHE_CODEC_BAS_*. */
    assert(!"unknown bas codec version");
    return NULL;
}

static int
bas_codec_for_form(const struct RSCache_OpForm* form)
{
    for( int i = 0; i < BAS_CODEC_FORM_COUNT; i++ )
    {
        if( k_bas_codec_forms[i].form == form )
            return k_bas_codec_forms[i].codec;
    }
    /* A revision's `seq.bas` slot names a form with no codec id. */
    assert(!"bas form has no codec id");
    return RSCACHE_CODEC_BAS_RS2_U16;
}

/*
 * LEGACY-PROFILE BRIDGE -- delete when a NULL `cache->rev` is refused.
 *
 * For a profile with no revision table: BigSmart from RS2 rev 727, u16
 * otherwise (no archive-revision fallback), then any `cache.codec[]` pin.
 */
static int
bas_legacy_profile_codec(const struct RSCache* cache)
{
    assert(cache);
    int derived = RSCache_RevisionAtLeastRs2(
                      cache, RSCACHE_TYPE_BAS, 727, RSCACHE_GROUP_REVISION_UNKNOWN, false)
                      ? RSCACHE_CODEC_BAS_RS2_727
                      : RSCACHE_CODEC_BAS_RS2_U16;
    return RSCache_CodecVersionOr(cache, RSCACHE_TYPE_BAS, derived);
}

static const struct RSCache_OpForm*
bas_form_for_profile(const struct RSCache* cache)
{
    assert(cache);
    if( cache->rev )
    {
        const struct RSCache_OpForm* form = cache->rev->seq.bas;
        assert(form);
        assert(form->record_size == sizeof(struct RSCache_Dat2ConfigBas));
        return form;
    }
    return bas_form_for_codec(bas_legacy_profile_codec(cache));
}

int
RSCache_Dat2ConfigBasCodecVersion(const struct RSCache* cache)
{
    assert(cache);
    if( cache->rev )
        return bas_codec_for_form(bas_form_for_profile(cache));
    return bas_legacy_profile_codec(cache);
}

static struct RSCache_Dat2ConfigBas*
bas_new_decode(
    const struct RSCache_OpForm* form,
    char* data,
    int data_size)
{
    struct RSCache_Dat2ConfigBas* bas = RSCACHE_CALLOC(1, sizeof(*bas));
    assert(bas);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    /* The form sets the -1 defaults (its record_init) and `_consumed`. */
    enum RSCache_OpEnd end = RSCache_OpStreamDecode(form, bas, &buffer);
    /* An unknown code (already logged by the form) means the bytes are not a
     * record of this layout: what was read before it is not to be trusted
     * either, so the record is refused (Fix 9). */
    if( end == RSCACHE_OP_END_UNKNOWN || end == RSCACHE_OP_END_REJECTED )
    {
        RSCACHE_FREE(bas);
        return NULL;
    }
    return bas;
}

struct RSCache_Dat2ConfigBas*
RSCache_Dat2ConfigBasNewDecode(
    char* data,
    int data_size)
{
    /* No profile: the u16 layout, as it always was. */
    return bas_new_decode(&bas_rs2_v1, data, data_size);
}

struct RSCache_Dat2ConfigBas*
RSCache_Dat2ConfigBasNewDecodeProfile(
    const struct RSCache* cache,
    char* data,
    int data_size)
{
    return bas_new_decode(bas_form_for_profile(cache), data, data_size);
}

uint32_t
RSCache_Dat2ConfigBasEncodeBound(const struct RSCache_Dat2ConfigBas* bas)
{
    assert(bas);
    /* opcode 1 (1+2+2), up to three direction opcodes (1+2 each), terminator;
     * a BigSmart (bas_rs2_v2) takes 2 more bytes for a value of 32767 or more. */
    int refs[5];
    uint32_t need = 5u + 3u * 3u + 1u;
    bas_seq_refs(bas, refs);
    for( int i = 0; i < 5; i++ )
    {
        if( refs[i] >= 32767 )
            need += 2u;
    }
    return need;
}

static uint32_t
bas_encode(
    const struct RSCache_OpForm* form,
    const struct RSCache_Dat2ConfigBas* bas,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(bas);
    assert(out);
    if( out_capacity < RSCache_Dat2ConfigBasEncodeBound(bas) )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(form, bas, &buffer);
}

uint32_t
RSCache_Dat2ConfigBasEncode(
    const struct RSCache_Dat2ConfigBas* bas,
    uint8_t* out,
    uint32_t out_capacity)
{
    /* No profile: the u16 layout, the inverse of RSCache_Dat2ConfigBasNewDecode. */
    return bas_encode(&bas_rs2_v1, bas, out, out_capacity);
}

uint32_t
RSCache_Dat2ConfigBasEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigBas* bas,
    uint8_t* out,
    uint32_t out_capacity)
{
    return bas_encode(bas_form_for_profile(cache), bas, out, out_capacity);
}

void
RSCache_Dat2ConfigBasFree(struct RSCache_Dat2ConfigBas* bas)
{
    RSCACHE_FREE(bas);
}
