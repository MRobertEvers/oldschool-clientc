#include "dat2_frame.h"
#include "../rscache_alloc.h"

#include "../rscache_rev.h"

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>

/*
 * Every layout is a canonical form (src/forms/anim/frame_v*.c); these entry
 * points name one, or ask the profile's revision table for it.
 */

static const struct RSCache_FrameForm*
frame_form_for_profile(const struct RSCache* cache)
{
    const struct RSCache_FrameForm* form = RSCache_ProfileRev(cache)->anim.frame;
    assert(form);
    return form;
}

struct RSCache_Dat2Frame*
RSCache_Dat2FrameNewDecodeForm(
    const struct RSCache_FrameForm* form,
    int id,
    struct RSCache_Dat2Framemap* framemap,
    char* data,
    int data_size)
{
    assert(form);
    return form->new_decode(id, framemap, (const uint8_t*)data, data_size);
}

struct RSCache_Dat2Frame*
RSCache_Dat2FrameNewDecodeProfile(
    const struct RSCache* cache,
    int id,
    struct RSCache_Dat2Framemap* framemap,
    char* data,
    int data_size)
{
    return RSCache_Dat2FrameNewDecodeForm(
        frame_form_for_profile(cache), id, framemap, data, data_size);
}

struct RSCache_Dat2Frame*
RSCache_Dat2FrameNewDecode2(
    int id,
    struct RSCache_Dat2Framemap* framemap,
    char* data,
    int data_size)
{
    return RSCache_Dat2FrameNewDecodeForm(&RSCACHE_FRAME_V1, id, framemap, data, data_size);
}

uint32_t
RSCache_Dat2FrameEncodeBoundForm(
    const struct RSCache_FrameForm* form,
    const struct RSCache_Dat2Frame* def)
{
    assert(form);
    return form->encode_bound(def);
}

uint32_t
RSCache_Dat2FrameEncodeBoundProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2Frame* def)
{
    return RSCache_Dat2FrameEncodeBoundForm(frame_form_for_profile(cache), def);
}

uint32_t
RSCache_Dat2FrameEncodeBound(const struct RSCache_Dat2Frame* def)
{
    return RSCache_Dat2FrameEncodeBoundForm(&RSCACHE_FRAME_V1, def);
}

uint32_t
RSCache_Dat2FrameEncodeForm(
    const struct RSCache_FrameForm* form,
    const struct RSCache_Dat2Frame* def,
    const struct RSCache_Dat2Framemap* framemap_nullable,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(form);
    return form->encode(def, framemap_nullable, out, out_capacity);
}

uint32_t
RSCache_Dat2FrameEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2Frame* def,
    const struct RSCache_Dat2Framemap* framemap_nullable,
    uint8_t* out,
    uint32_t out_capacity)
{
    return RSCache_Dat2FrameEncodeForm(
        frame_form_for_profile(cache), def, framemap_nullable, out, out_capacity);
}

uint32_t
RSCache_Dat2FrameEncode(
    const struct RSCache_Dat2Frame* def,
    uint8_t* out,
    uint32_t out_capacity)
{
    return RSCache_Dat2FrameEncodeForm(&RSCACHE_FRAME_V1, def, NULL, out, out_capacity);
}

int
RSCache_Dat2FrameFramemapIdFromFileForm(
    const struct RSCache_FrameForm* form,
    char* data,
    int data_size)
{
    assert(form);
    return form->framemap_id((const uint8_t*)data, data_size);
}

int
RSCache_Dat2FrameFramemapIdFromFileProfile(
    const struct RSCache* cache,
    char* data,
    int data_size)
{
    return RSCache_Dat2FrameFramemapIdFromFileForm(frame_form_for_profile(cache), data, data_size);
}

int
RSCache_Dat2FrameFramemapIdFromFile(
    char* data,
    int data_size)
{
    return RSCache_Dat2FrameFramemapIdFromFileForm(&RSCACHE_FRAME_V1, data, data_size);
}

void
RSCache_Dat2FrameFree(struct RSCache_Dat2Frame* def)
{
    if( !def )
        return;

    RSCACHE_FREE(def->index_frame_ids);
    RSCACHE_FREE(def->translator_arg_x);
    RSCACHE_FREE(def->translator_arg_y);
    RSCACHE_FREE(def->translator_arg_z);
    RSCACHE_FREE(def->bone_flags);
    RSCACHE_FREE(def->synthesized);
    RSCACHE_FREE(def->trailing);

    RSCACHE_FREE(def);
}
