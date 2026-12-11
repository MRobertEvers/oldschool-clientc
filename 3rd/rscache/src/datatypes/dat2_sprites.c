#include "dat2_sprites.h"
#include "../rscache_alloc.h"

#include "../rsbuffer.h"
#include "../rscache_rev.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void
sprite_free_contents(struct RSCache_Dat2Sprite* sprite)
{
    RSCACHE_FREE(sprite->palette_pixels);
    RSCACHE_FREE(sprite->pixel_alphas);
    RSCACHE_FREE(sprite->source_alphas);
    sprite->palette_pixels = NULL;
    sprite->pixel_alphas = NULL;
    sprite->source_alphas = NULL;
}

/*
 * The byte layout and both readings of it are canonical forms
 * (src/forms/gfx/sprite_parts.c, sprite_pack_v*.c); the encoder is shared.
 */

struct RSCache_Dat2SpritePack*
RSCache_Dat2SpritePackNewDecodeForm(
    const struct RSCache_SpritePackForm* form,
    const unsigned char* data,
    int length,
    enum RSCache_SpriteLoadFlags options)
{
    assert(form);
    struct RSCache_Dat2SpritePack* pack = form->new_decode((const uint8_t*)data, length);
    if( !pack )
        return NULL;

    if( (options & RSCACHE_SPRITELOAD_FLAG_NORMALIZE) && !sprite_pack_normalize(pack) )
    {
        RSCache_Dat2SpritePackFree(pack);
        return NULL;
    }
    return pack;
}

struct RSCache_Dat2SpritePack*
RSCache_Dat2SpritePackNewDecode(
    const unsigned char* data,
    int length,
    enum RSCache_SpriteLoadFlags flags)
{
    return RSCache_Dat2SpritePackNewDecodeForm(&RSCACHE_SPRITE_PACK_V1, data, length, flags);
}

struct RSCache_Dat2SpritePack*
RSCache_Dat2SpritePackNewDecodeProfile(
    const struct RSCache* cache,
    const unsigned char* data,
    int length,
    enum RSCache_SpriteLoadFlags flags)
{
    const struct RSCache_SpritePackForm* form = RSCache_ProfileRev(cache)->gfx.sprites;
    assert(form);
    return RSCache_Dat2SpritePackNewDecodeForm(form, data, length, flags);
}

uint32_t
RSCache_Dat2SpritePackEncodeBound(const struct RSCache_Dat2SpritePack* pack)
{
    return RSCACHE_SPRITE_PACK_V1.encode_bound(pack);
}

uint32_t
RSCache_Dat2SpritePackEncode(
    const struct RSCache_Dat2SpritePack* pack,
    uint8_t* out,
    uint32_t out_capacity)
{
    return RSCACHE_SPRITE_PACK_V1.encode(pack, out, out_capacity);
}

void
RSCache_Dat2SpritePackFree(struct RSCache_Dat2SpritePack* pack)
{
    int i;

    if( !pack )
        return;

    RSCACHE_FREE(pack->palette);
    if( pack->sprites )
    {
        for( i = 0; i < pack->count; i++ )
            sprite_free_contents(&pack->sprites[i]);
        RSCACHE_FREE(pack->sprites);
    }
    RSCACHE_FREE(pack);
}

int*
RSCache_Dat2SpriteGetPixels(
    struct RSCache_Dat2Sprite* sprite,
    int* palette,
    int palette_length,
    int brightness)
{
    int* pixels;
    int pixel_count;
    int pixel_index;

    assert(sprite);
    assert(palette);
    (void)brightness;

    /* Pixel buffers are always crop-sized (normalize expands crop to memory size). */
    pixel_count = sprite->crop_width * sprite->crop_height;
    if( pixel_count <= 0 )
        return NULL;
    assert(sprite->palette_pixels);
    assert(sprite->pixel_alphas);

    /* G1: an index past the palette is malformed data, not a colour. */
    for( pixel_index = 0; pixel_index < pixel_count; pixel_index++ )
    {
        if( (sprite->palette_pixels[pixel_index] & 0xFF) >= palette_length )
            return NULL;
    }

    pixels = RSCACHE_CALLOC((size_t)pixel_count, sizeof(int));
    assert(pixels);

    for( pixel_index = 0; pixel_index < pixel_count; pixel_index++ )
    {
        int palette_index = sprite->palette_pixels[pixel_index] & 0xFF;
        uint8_t alpha;

        /* Palette index 0 is always transparent. */
        if( palette_index == 0 )
            continue;

        alpha = sprite->pixel_alphas[pixel_index];
        if( alpha == 0 )
            continue;

        pixels[pixel_index] = (int)((uint32_t)alpha << 24 | (uint32_t)palette[palette_index]);
    }

    return pixels;
}

void
RSCache_Dat2SpritePixelsFree(int* pixels)
{
    RSCACHE_FREE(pixels);
}
