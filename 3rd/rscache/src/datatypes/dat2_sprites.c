#include "dat2_sprites.h"
#include "../rscache_alloc.h"

#include "../rsbuffer.h"
#include "../rscache_profile.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* No archive revision to fall back on: the sprites table is one group per sprite
 * and carries no per-type revision the profile tracks. An unidentified cache
 * therefore keeps the channel, which is the older and more conservative rule —
 * it can only make a sprite more transparent than the override would. */
enum RSCache_SpriteLoadFlags
RSCache_Dat2SpriteFlags(const struct RSCache* cache)
{
    if( cache && cache->game == RSCACHE_GAME_OLDSCHOOL &&
        cache->revision != RSCACHE_REVISION_UNKNOWN && cache->revision >= 232 )
        return RSCACHE_SPRITELOAD_FLAG_OPAQUE_INDEX;
    return RSCACHE_SPRITELOAD_FLAG_NONE;
}

static void
sprite_free_contents(struct RSCache_Dat2Sprite* sprite)
{
    RSCACHE_FREE(sprite->palette_pixels);
    RSCACHE_FREE(sprite->pixel_alphas);
    sprite->palette_pixels = NULL;
    sprite->pixel_alphas = NULL;
}

struct RSCache_Dat2SpritePack*
RSCache_Dat2SpritePackNewDecode(
    const unsigned char* data,
    int length,
    enum RSCache_SpriteLoadFlags decode_flags)
{
    struct RSCache_Dat2SpritePack* pack;
    struct RSCache_Buffer buffer;
    struct RSCache_Dat2Sprite* sprites;
    int* palette;
    int sprite_count;
    int memory_width;
    int memory_height;
    int palette_length;
    int i;

    if( length < 7 )
        return NULL;
    assert(data);

    pack = RSCACHE_CALLOC(1, sizeof(*pack));
    if( !pack )
        return NULL;

    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)length);

    buffer.position = (uint32_t)length - 2;
    sprite_count = g2_12(&buffer);
    pack->count = sprite_count;

    buffer.position = (uint32_t)(length - 7 - sprite_count * 8);

    memory_width = g2_12(&buffer);
    memory_height = g2_12(&buffer);
    palette_length = g1(&buffer) + 1;

    sprites = RSCACHE_CALLOC((size_t)sprite_count, sizeof(*sprites));
    if( !sprites )
    {
        RSCACHE_FREE(pack);
        return NULL;
    }
    pack->sprites = sprites;

    for( i = 0; i < sprite_count; i++ )
    {
        sprites[i].frame = i;
        sprites[i].width = memory_width;
        sprites[i].height = memory_height;
    }

    for( i = 0; i < sprite_count; i++ )
        sprites[i].offset_x = g2_12(&buffer);
    for( i = 0; i < sprite_count; i++ )
        sprites[i].offset_y = g2_12(&buffer);
    for( i = 0; i < sprite_count; i++ )
        sprites[i].crop_width = g2_12(&buffer);
    for( i = 0; i < sprite_count; i++ )
        sprites[i].crop_height = g2_12(&buffer);
    for( i = 0; i < sprite_count; i++ )
    {
        sprites[i].trim_width = sprites[i].crop_width;
        sprites[i].trim_height = sprites[i].crop_height;
    }

    buffer.position =
        (uint32_t)(length - 7 - sprite_count * 8 - (palette_length - 1) * 3);

    palette = RSCACHE_CALLOC((size_t)palette_length, sizeof(int));
    if( !palette )
    {
        RSCache_Dat2SpritePackFree(pack);
        return NULL;
    }
    pack->palette_length = palette_length;
    pack->palette = palette;

    for( i = 1; i < palette_length; i++ )
    {
        int palette_entry = g3_123(&buffer);
        if( palette_entry == 0 )
            palette_entry = 1;
        palette[i] = palette_entry;
    }

    buffer.position = 0;

    for( i = 0; i < sprite_count; i++ )
    {
        struct RSCache_Dat2Sprite* sprite = &sprites[i];
        int dimension = sprite->crop_width * sprite->crop_height;
        uint8_t* pixel_idx;
        uint8_t* pixel_alpha;
        int flags;
        int j;
        int k;

        pixel_idx = RSCACHE_CALLOC((size_t)dimension, sizeof(uint8_t));
        pixel_alpha = RSCACHE_CALLOC((size_t)dimension, sizeof(uint8_t));
        if( !pixel_idx || !pixel_alpha )
        {
            RSCACHE_FREE(pixel_idx);
            RSCACHE_FREE(pixel_alpha);
            RSCache_Dat2SpritePackFree(pack);
            return NULL;
        }

        flags = g1(&buffer);
        if( (flags & FLAG_VERTICAL) == 0 )
        {
            for( j = 0; j < dimension; j++ )
                pixel_idx[j] = (uint8_t)g1(&buffer);
        }
        else
        {
            for( j = 0; j < sprite->crop_width; j++ )
            {
                for( k = 0; k < sprite->crop_height; k++ )
                    pixel_idx[sprite->crop_width * k + j] = (uint8_t)g1(&buffer);
            }
        }

        if( (flags & FLAG_ALPHA) != 0 )
        {
            if( (flags & FLAG_VERTICAL) == 0 )
            {
                for( j = 0; j < dimension; j++ )
                    pixel_alpha[j] = (uint8_t)g1(&buffer);
            }
            else
            {
                /* Same crop-sized layout as palette indices — memory width/height
                 * would OOB-write the crop buffer and corrupt the heap. */
                for( j = 0; j < sprite->crop_width; j++ )
                {
                    for( k = 0; k < sprite->crop_height; k++ )
                        pixel_alpha[sprite->crop_width * k + j] = (uint8_t)g1(&buffer);
                }
            }
        }

        /* No alpha payload: derive the mask from the palette index, in both eras.
         * With one, OldSchool 232+ overrides it back to a mask while every older
         * client keeps it — see RSCACHE_SPRITELOAD_FLAG_OPAQUE_INDEX. */
        if( (flags & FLAG_ALPHA) == 0 || (decode_flags & RSCACHE_SPRITELOAD_FLAG_OPAQUE_INDEX) )
        {
            for( j = 0; j < dimension; j++ )
            {
                int index = pixel_idx[j] & 0xFF;
                if( index != 0 )
                    pixel_alpha[j] = (uint8_t)0xFF;
            }
        }

        sprite->pixel_alphas = pixel_alpha;
        sprite->palette_pixels = pixel_idx;
    }

    if( decode_flags & RSCACHE_SPRITELOAD_FLAG_NORMALIZE )
    {
        for( i = 0; i < sprite_count; i++ )
        {
            struct RSCache_Dat2Sprite* sprite = &sprites[i];
            if( sprite->width != sprite->crop_width || sprite->height != sprite->crop_height )
            {
                int dimension = sprite->width * sprite->height;
                uint8_t* pixel_idx = RSCACHE_CALLOC((size_t)dimension, sizeof(uint8_t));
                uint8_t* pixel_alphas = RSCACHE_CALLOC((size_t)dimension, sizeof(uint8_t));
                int index = 0;
                int y;
                int x;

                if( !pixel_idx || !pixel_alphas )
                {
                    RSCACHE_FREE(pixel_idx);
                    RSCACHE_FREE(pixel_alphas);
                    RSCache_Dat2SpritePackFree(pack);
                    return NULL;
                }

                for( y = 0; y < sprite->crop_height; y++ )
                {
                    for( x = 0; x < sprite->crop_width; x++ )
                    {
                        int y_idx = sprite->width * (y + sprite->offset_y);
                        int x_idx = x + sprite->offset_x;
                        pixel_idx[y_idx + x_idx] = sprite->palette_pixels[index];
                        pixel_alphas[y_idx + x_idx] = sprite->pixel_alphas[index];
                        index++;
                    }
                }
                RSCACHE_FREE(sprite->palette_pixels);
                RSCACHE_FREE(sprite->pixel_alphas);
                sprite->palette_pixels = pixel_idx;
                sprite->pixel_alphas = pixel_alphas;
                sprite->trim_x = sprite->offset_x;
                sprite->trim_y = sprite->offset_y;
                sprite->crop_width = sprite->width;
                sprite->crop_height = sprite->height;
                sprite->offset_x = 0;
                sprite->offset_y = 0;
            }
        }
    }

    return pack;
}

uint32_t
RSCache_Dat2SpritePackEncodeBound(const struct RSCache_Dat2SpritePack* pack)
{
    assert(pack);

    uint32_t total = 0;
    for( int i = 0; i < pack->count; i++ )
    {
        const struct RSCache_Dat2Sprite* sprite = &pack->sprites[i];
        uint32_t dimension = (uint32_t)sprite->crop_width * (uint32_t)sprite->crop_height;
        /* flags byte, palette indices, and alphas in the worst case. */
        total += 1u + dimension * 2u;
    }

    /* Palette, then the trailer: memory width/height, palette length, four u16
     * columns per sprite, and the sprite count. */
    total += (uint32_t)(pack->palette_length > 0 ? pack->palette_length - 1 : 0) * 3u;
    total += 5u + (uint32_t)pack->count * 8u + 2u;
    return total;
}

uint32_t
RSCache_Dat2SpritePackEncode(
    const struct RSCache_Dat2SpritePack* pack,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(pack);
    assert(out);
    if( pack->count <= 0 )
        return 0;
    if( out_capacity < RSCache_Dat2SpritePackEncodeBound(pack) )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    /* Pixel data first — the decoder reads it from offset 0 forward, and everything
     * else from the end backwards. */
    for( int i = 0; i < pack->count; i++ )
    {
        const struct RSCache_Dat2Sprite* sprite = &pack->sprites[i];
        int dimension = sprite->crop_width * sprite->crop_height;

        /*
         * The flags byte is not retained by the decoder, so it has to be chosen
         * rather than reproduced.
         *
         * FLAG_VERTICAL is never written: the column-major variant carries the same
         * pixels in a different order, and writing row-major is always valid. A
         * sprite that was stored vertically therefore round-trips semantically but
         * not byte-exactly.
         *
         * FLAG_ALPHA is written only when the alphas cannot be re-derived. With the
         * flag clear the decoder synthesises alpha as (index != 0 ? 0xFF : 0), so
         * whenever the stored alphas already match that rule the channel is pure
         * redundancy and omitting it is both smaller and byte-exact against a source
         * that omitted it too.
         */
        bool alpha_derivable = true;
        for( int j = 0; j < dimension; j++ )
        {
            uint8_t expected = sprite->palette_pixels[j] != 0 ? 0xFF : 0x00;
            if( sprite->pixel_alphas[j] != expected )
            {
                alpha_derivable = false;
                break;
            }
        }

        int flags = alpha_derivable ? 0 : FLAG_ALPHA;
        p1(&buffer, flags);

        for( int j = 0; j < dimension; j++ )
            p1(&buffer, sprite->palette_pixels[j]);

        if( !alpha_derivable )
        {
            for( int j = 0; j < dimension; j++ )
                p1(&buffer, sprite->pixel_alphas[j]);
        }
    }

    /* Palette. Index 0 is implicit and never stored. The decoder rewrites a stored 0
     * to 1, so a palette that legitimately held 0 cannot be reproduced — that
     * information is lost at decode. */
    for( int i = 1; i < pack->palette_length; i++ )
        p3_123(&buffer, pack->palette[i]);

    /* Trailer. Memory width/height are per-pack but stored on every sprite by the
     * decoder, so take them from the first. */
    p2_12(&buffer, pack->sprites[0].width);
    p2_12(&buffer, pack->sprites[0].height);
    p1(&buffer, pack->palette_length - 1);

    for( int i = 0; i < pack->count; i++ )
        p2_12(&buffer, pack->sprites[i].offset_x);
    for( int i = 0; i < pack->count; i++ )
        p2_12(&buffer, pack->sprites[i].offset_y);
    for( int i = 0; i < pack->count; i++ )
        p2_12(&buffer, pack->sprites[i].crop_width);
    for( int i = 0; i < pack->count; i++ )
        p2_12(&buffer, pack->sprites[i].crop_height);

    p2_12(&buffer, pack->count);

    return buffer.position;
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

    pixels = RSCACHE_CALLOC((size_t)pixel_count, sizeof(int));
    if( !pixels )
        return NULL;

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
