#include "dat2_framemap.h"
#include "../rscache_alloc.h"

#include "../dat2disk.h"
#include "../rscache_rev.h"

#include <assert.h>
#include <stdlib.h>

/*
 * Every layout is a canonical form (src/forms/anim/framemap_v*.c); these entry
 * points name one, ask the profile's revision table for it, or (Encode) take
 * the one the record carries.
 */

static const struct RSCache_FramemapForm*
framemap_form_for_profile(const struct RSCache* cache)
{
    const struct RSCache_FramemapForm* form = RSCache_ProfileRev(cache)->anim.framemap;
    assert(form);
    return form;
}

/* The layout a decoded record came from, by the optional arrays it carries:
 * [has_masks][has_transform_actor]. masks without transform_actor cannot come
 * from a decode; it encodes as framemap_v3, as it always did. */
static const struct RSCache_FramemapForm* const k_framemap_form_by_record[2][2] = {
    { &RSCACHE_FRAMEMAP_V1, &RSCACHE_FRAMEMAP_V2 },
    { &RSCACHE_FRAMEMAP_V3, &RSCACHE_FRAMEMAP_V3 },
};

static const struct RSCache_FramemapForm*
framemap_form_for_record(const struct RSCache_Dat2Framemap* def)
{
    assert(def);
    return k_framemap_form_by_record[def->has_masks ? 1 : 0][def->has_transform_actor ? 1 : 0];
}

struct RSCache_Dat2Framemap*
RSCache_Dat2FramemapNewFromArchive(
    struct RSCache_Dat2DiskArchive* archive,
    int framemap_id)
{
    assert(archive);

    return RSCache_Dat2FramemapNewDecode2(framemap_id, archive->data, archive->data_size);
}

struct RSCache_Dat2Framemap*
RSCache_Dat2FramemapNewFromArchiveProfile(
    const struct RSCache* cache,
    struct RSCache_Dat2DiskArchive* archive,
    int framemap_id)
{
    assert(archive);

    return RSCache_Dat2FramemapNewDecodeProfile(
        cache, framemap_id, archive->data, archive->data_size);
}

int
RSCache_Dat2FramemapIdFromFrameArchive(
    char* data,
    int data_size)
{
    /* F3: the size is the file's, which is data: one too short to hold the
     * id names no framemap (it read two bytes past it). */
    if( data_size < 2 )
        return -1;
    assert(data);
    int framemap_id = (data[0] & 0xFF) << 8 | (data[1] & 0xFF);
    return framemap_id;
}

struct RSCache_Dat2Framemap*
RSCache_Dat2FramemapNewDecodeForm(
    const struct RSCache_FramemapForm* form,
    int id,
    char* data,
    int data_size)
{
    assert(form);
    return form->new_decode(id, (const uint8_t*)data, data_size);
}

struct RSCache_Dat2Framemap*
RSCache_Dat2FramemapNewDecodeProfile(
    const struct RSCache* cache,
    int id,
    char* data,
    int data_size)
{
    return RSCache_Dat2FramemapNewDecodeForm(framemap_form_for_profile(cache), id, data, data_size);
}

struct RSCache_Dat2Framemap*
RSCache_Dat2FramemapNewDecode2(
    int id,
    char* data,
    int data_size)
{
    return RSCache_Dat2FramemapNewDecodeForm(&RSCACHE_FRAMEMAP_V1, id, data, data_size);
}

uint32_t
RSCache_Dat2FramemapEncodeBoundForm(
    const struct RSCache_FramemapForm* form,
    const struct RSCache_Dat2Framemap* def)
{
    assert(form);
    return form->encode_bound(def);
}

uint32_t
RSCache_Dat2FramemapEncodeBoundProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2Framemap* def)
{
    return RSCache_Dat2FramemapEncodeBoundForm(framemap_form_for_profile(cache), def);
}

uint32_t
RSCache_Dat2FramemapEncodeBound(const struct RSCache_Dat2Framemap* def)
{
    return RSCache_Dat2FramemapEncodeBoundForm(framemap_form_for_record(def), def);
}

uint32_t
RSCache_Dat2FramemapEncodeForm(
    const struct RSCache_FramemapForm* form,
    const struct RSCache_Dat2Framemap* def,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(form);
    return form->encode(def, out, out_capacity);
}

uint32_t
RSCache_Dat2FramemapEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2Framemap* def,
    uint8_t* out,
    uint32_t out_capacity)
{
    return RSCache_Dat2FramemapEncodeForm(framemap_form_for_profile(cache), def, out, out_capacity);
}

uint32_t
RSCache_Dat2FramemapEncode(
    const struct RSCache_Dat2Framemap* def,
    uint8_t* out,
    uint32_t out_capacity)
{
    return RSCache_Dat2FramemapEncodeForm(framemap_form_for_record(def), def, out, out_capacity);
}

void
RSCache_Dat2FramemapFree(struct RSCache_Dat2Framemap* def)
{
    if( !def )
        return;

    RSCACHE_FREE(def->types);

    if( def->bone_groups )
    {
        for( int i = 0; i < def->length; i++ )
            RSCACHE_FREE(def->bone_groups[i]);
        RSCACHE_FREE(def->bone_groups);
    }

    RSCACHE_FREE(def->bone_groups_lengths);
    RSCACHE_FREE(def->transform_actor);
    RSCACHE_FREE(def->masks);
    RSCACHE_FREE(def->tail);
    RSCACHE_FREE(def);
}
