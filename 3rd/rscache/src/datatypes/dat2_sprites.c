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

bool
RSCache_Dat2SpriteHasPixels(
    struct RSCache_Dat2Sprite const* sprite,
    int palette_length)
{
    int count;

    assert(sprite);
    /* Pixel buffers are always crop-sized (normalize expands crop to memory size). */
    count = sprite->crop_width * sprite->crop_height;
    if( count <= 0 )
        return false;
    assert(sprite->palette_pixels);
    assert(sprite->pixel_alphas);
    /* G1: an index past the palette is malformed data, not a colour. */
    for( int i = 0; i < count; i++ )
        if( (sprite->palette_pixels[i] & 0xFF) >= palette_length )
            return false;
    return true;
}

void
RSCache_Dat2SpriteWritePixels(
    struct RSCache_Dat2Sprite const* sprite,
    int const* palette,
    int* pixels)
{
    int count;

    assert(sprite);
    assert(palette);
    assert(pixels);
    count = sprite->crop_width * sprite->crop_height;
    for( int i = 0; i < count; i++ )
    {
        int const index = sprite->palette_pixels[i] & 0xFF;
        uint8_t const alpha = sprite->pixel_alphas[i];

        /* Palette index 0 is always transparent. */
        pixels[i] = index == 0 || alpha == 0 ? 0 : (int)((uint32_t)alpha << 24 | (uint32_t)palette[index]);
    }
}

int*
RSCache_Dat2SpriteGetPixels(
    struct RSCache_Dat2Sprite* sprite,
    int* palette,
    int palette_length,
    int brightness)
{
    int* pixels;

    assert(sprite);
    assert(palette);
    (void)brightness;
    if( !RSCache_Dat2SpriteHasPixels(sprite, palette_length) )
        return NULL;
    pixels = RSCACHE_CALLOC((size_t)sprite->crop_width * (size_t)sprite->crop_height, sizeof(int));
    assert(pixels);
    RSCache_Dat2SpriteWritePixels(sprite, palette, pixels);
    return pixels;
}

void
RSCache_Dat2SpritePixelsFree(int* pixels)
{
    RSCACHE_FREE(pixels);
}
