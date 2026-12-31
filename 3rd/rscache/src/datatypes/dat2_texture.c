#include "dat2_texture.h"
#include "../rscache_alloc.h"

#include "../rscache_rev.h"

#include <assert.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Both record layouts are canonical forms (src/forms/gfx/texture_v*.c); the
 * profile's revision table names the one its cache stores. */
static const struct RSCache_TextureForm*
texture_form_for_profile(const struct RSCache* cache)
{
    const struct RSCache_TextureForm* form = RSCache_ProfileRev(cache)->gfx.texture;
    assert(form);
    return form;
}

uint32_t
RSCache_Dat2TextureEncodeProfile(
    const struct RSCache* cache,
    const struct RSCache_Dat2Texture* texture,
    uint8_t* out,
    uint32_t out_capacity)
{
    return texture_form_for_profile(cache)->encode(texture, out, out_capacity);
}

struct RSCache_Dat2Texture*
RSCache_Dat2TextureNewDecodeProfile(
    const struct RSCache* cache,
    char* data,
    int length)
{
    const struct RSCache_TextureForm* form = texture_form_for_profile(cache);

    struct RSCache_Dat2Texture* def = RSCACHE_MALLOC(sizeof(struct RSCache_Dat2Texture));
    assert(def);
    memset(def, 0, sizeof(struct RSCache_Dat2Texture));

    if( !form->decode(def, (const uint8_t*)data, length) )
    {
        RSCACHE_FREE(def);
        return NULL;
    }
    return def;
}

void
RSCache_Dat2TextureFree(struct RSCache_Dat2Texture* texture)
{
    if( !texture )
        return;
    RSCache_Dat2TextureFreeInplace(texture);
    RSCACHE_FREE(texture);
}

void
RSCache_Dat2TextureFreeInplace(struct RSCache_Dat2Texture* texture)
{
    if( !texture )
        return;

    RSCACHE_FREE(texture->sprite_ids);
    RSCACHE_FREE(texture->sprite_types);
    RSCACHE_FREE(texture->transforms);
    RSCACHE_FREE(texture->sprite_unread);
}

struct RSCache_Dat2Texture*
RSCache_Dat2TextureDecodeInplace(
    struct RSCache_Dat2Texture* def,
    char* data,
    int length)
{
    return RSCACHE_TEXTURE_V1.decode(def, (const uint8_t*)data, length);
}
