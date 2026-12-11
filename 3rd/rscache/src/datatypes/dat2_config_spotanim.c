#include "dat2_config_spotanim.h"
#include "../rscache_alloc.h"

#include "../rscache_rev.h"
#include "../rsbuffer.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t
spotanim_encode_form(
    const struct RSCache_OpForm* form,
    const struct RSCache_Dat2ConfigSpotanim* spotanim,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(spotanim);
    assert(out);

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);
    return RSCache_OpStreamEncode(form, spotanim, &buffer);
}

uint32_t
RSCache_Dat2ConfigSpotanimEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2ConfigSpotanim* spotanim,
    uint8_t* out,
    uint32_t out_capacity)
{
    const struct RSCache_OpForm* form = RSCache_ProfileRev(cache)->misc.spotanim_encode;
    assert(form);
    return spotanim_encode_form(form, spotanim, out, out_capacity);
}

uint32_t
RSCache_Dat2ConfigSpotanimEncode(
    const struct RSCache_Dat2ConfigSpotanim* spotanim,
    uint8_t* out,
    uint32_t out_capacity)
{
    return spotanim_encode_form(&spotanim_osrs_v1, spotanim, out, out_capacity);
}

struct RSCache_Dat2ConfigSpotanim*
RSCache_Dat2ConfigSpotanimNewDecode(int revision, char* data, int data_size)
{
    struct RSCache_Dat2ConfigSpotanim* s;
    struct RSCache_Buffer buffer;

    (void)revision;

    s = RSCACHE_CALLOC(1, sizeof(*s));
    assert(s);
    RSCache_Dat2ConfigSpotanimDecodeInplace(s, data, data_size);
    (void)buffer;
    return s;
}

struct RSCache_Dat2ConfigSpotanim*
RSCache_Dat2ConfigSpotanimNewDecodeProfile(
    const struct RSCache* cache,
    char* data,
    int data_size)
{
    struct RSCache_Dat2ConfigSpotanim* s = RSCACHE_CALLOC(1, sizeof(*s));
    assert(s);
    RSCache_Dat2ConfigSpotanimDecodeInplaceProfile(s, cache, data, data_size);
    return s;
}

void
RSCache_Dat2ConfigSpotanimInit(struct RSCache_Dat2ConfigSpotanim* spotanim)
{
    assert(spotanim);
    spotanim_set_defaults(spotanim);
}

void
RSCache_Dat2ConfigSpotanimDecodeInplace(
    struct RSCache_Dat2ConfigSpotanim* spotanim,
    const void* data,
    int data_size)
{
    struct RSCache_Buffer buffer;

    assert(spotanim);
    RSCache_Dat2ConfigSpotanimInit(spotanim);
    if( data_size <= 0 )
        return;
    assert(data);
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    RSCache_OpStreamDecode(&spotanim_osrs_v1, spotanim, &buffer);
}

void
RSCache_Dat2ConfigSpotanimDecodeInplaceProfile(
    struct RSCache_Dat2ConfigSpotanim* spotanim,
    const struct RSCache* cache,
    const void* data,
    int data_size)
{
    struct RSCache_Buffer buffer;

    assert(spotanim);
    RSCache_Dat2ConfigSpotanimInit(spotanim);
    if( data_size <= 0 )
        return;
    assert(data);
    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)data_size);
    const struct RSCache_OpForm* form = RSCache_ProfileRev(cache)->misc.spotanim;
    assert(form);
    RSCache_OpStreamDecode(form, spotanim, &buffer);
}

void
RSCache_Dat2ConfigSpotanimFreeInplace(struct RSCache_Dat2ConfigSpotanim* spotanim)
{
    if( !spotanim )
        return;
    RSCACHE_FREE(spotanim->name);
    spotanim->name = NULL;
    spotanim_colour_list_release(&spotanim->recol_s, &spotanim->recol_d, &spotanim->recol_count);
    spotanim_colour_list_release(&spotanim->retex_s, &spotanim->retex_d, &spotanim->retex_count);
}

void
RSCache_Dat2ConfigSpotanimFree(struct RSCache_Dat2ConfigSpotanim* spotanim)
{
    if( !spotanim )
        return;
    RSCache_Dat2ConfigSpotanimFreeInplace(spotanim);
    RSCACHE_FREE(spotanim);
}

uint32_t
RSCache_Dat2ConfigSpotanimEncodeBound(const struct RSCache_Dat2ConfigSpotanim* spotanim)
{
    /* Scalar opcodes plus the recolour/retexture pairs and the one string.
     * The lists were once capped at 10 pairs each (the old `10 * 4 * 2`); they
     * now carry every pair, two bytes a side plus the opcode and count. */
    uint32_t need = 128u;

    assert(spotanim);
    uint32_t pairs = 0;
    if( spotanim->recol_count > 0 )
        pairs += (uint32_t)spotanim->recol_count;
    if( spotanim->retex_count > 0 )
        pairs += (uint32_t)spotanim->retex_count;
    need += pairs * 4u > 10u * 4u * 2u ? pairs * 4u : 10u * 4u * 2u;
    if( spotanim->name )
        need += (uint32_t)strlen(spotanim->name) + 2u;
    return need;
}
