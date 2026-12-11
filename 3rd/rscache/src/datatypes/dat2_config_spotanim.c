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
    /* Scalar opcodes plus the recolour/retexture pairs and the one string. */
    uint32_t need = 128u;

    assert(spotanim);
    need += 10u * 4u * 2u;
    if( spotanim->name )
        need += (uint32_t)strlen(spotanim->name) + 2u;
    return need;
}
