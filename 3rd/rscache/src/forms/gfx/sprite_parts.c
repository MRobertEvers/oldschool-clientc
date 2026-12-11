/*
 * Shared parts of the sprite pack forms (sprite_pack_v1.c, sprite_pack_v2.c).
 *
 * One byte layout, read from both ends: pixel data from offset 0 forward; from
 * the end backwards the sprite count, the per-sprite columns, the pack size and
 * palette length, and the palette. The forms differ only in what a stored
 * alpha plane means, which each states as its `sprite_alpha_rule`. The bodies
 * are the pre-forms codec (src/datatypes/dat2_sprites.c at 290fbfdb) with three
 * guards it lacked: a sprite size that overflows an int, and a normalise step
 * whose offsets would place a sprite's art past the end of its padded buffer
 * (the old code wrote past it), both reject the pack; a trailer offset before
 * the start of the data reads as short (sprite_seek).
 */

#include "gfx_forms.h"

#include "../../rscache_alloc.h"
#include "../../rsbuffer.h"
#include "../../datatypes/dat2_sprites.h"

#include <assert.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

/**
 * What a sprite's alpha plane becomes after its bytes are read. `stored` says
 * the sprite carried an alpha plane (FLAG_ALPHA); without one the plane is
 * zero and every form derives it from the palette index.
 */
typedef void (*sprite_alpha_rule)(
    const uint8_t* pixel_idx,
    uint8_t* pixel_alpha,
    int dimension,
    bool stored);

/** Opaque wherever the palette index is non-zero. */
static void
sprite_alpha_from_index(
    const uint8_t* pixel_idx,
    uint8_t* pixel_alpha,
    int dimension)
{
    for( int j = 0; j < dimension; j++ )
    {
        int index = pixel_idx[j] & 0xFF;
        if( index != 0 )
            pixel_alpha[j] = (uint8_t)0xFF;
    }
}

/*
 * Seek to a trailer offset counted back from the end. When the counts put it
 * before the start of the data the old code stored the negative offset as a
 * u32: far below 0 every read then came back short (0), but within 3 bytes of
 * 0 the readers' `position + n > size` test wrapped and they read 4 GiB past
 * the buffer. Parking the position at the end gives the first behaviour for
 * every negative offset.
 */
static void
sprite_seek(
    struct RSCache_Buffer* buffer,
    int64_t position)
{
    if( position < 0 || position > (int64_t)buffer->size )
        position = buffer->size;
    buffer->position = (uint32_t)position;
}

static struct RSCache_Dat2SpritePack*
sprite_pack_get(
    const uint8_t* data,
    int length,
    sprite_alpha_rule alpha_rule)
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

    assert(alpha_rule);
    if( length < 7 )
        return NULL;
    assert(data);

    pack = RSCACHE_CALLOC(1, sizeof(*pack));
    assert(pack);

    RSCache_BufferInit(&buffer, (uint8_t*)data, (uint32_t)length);

    buffer.position = (uint32_t)length - 2;
    sprite_count = g2_12(&buffer);
    pack->count = sprite_count;

    sprite_seek(&buffer, (int64_t)length - 7 - (int64_t)sprite_count * 8);

    memory_width = g2_12(&buffer);
    memory_height = g2_12(&buffer);
    palette_length = g1(&buffer) + 1;

    sprites = RSCACHE_CALLOC((size_t)sprite_count, sizeof(*sprites));
    if( sprite_count > 0 )
        assert(sprites);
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

    sprite_seek(
        &buffer, (int64_t)length - 7 - (int64_t)sprite_count * 8 - (int64_t)(palette_length - 1) * 3);

    palette = RSCACHE_CALLOC((size_t)palette_length, sizeof(int));
    assert(palette);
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
        uint8_t* pixel_idx;
        uint8_t* pixel_alpha;
        int flags;
        int j;
        int k;

        /* The old code multiplied in int; a product past INT_MAX was undefined
         * there, and is rejected here. */
        int64_t wide = (int64_t)sprite->crop_width * (int64_t)sprite->crop_height;
        if( wide > INT_MAX )
        {
            RSCache_Dat2SpritePackFree(pack);
            return NULL;
        }
        int dimension = (int)wide;

        pixel_idx = RSCACHE_CALLOC((size_t)dimension, sizeof(uint8_t));
        pixel_alpha = RSCACHE_CALLOC((size_t)dimension, sizeof(uint8_t));
        if( dimension > 0 )
        {
            assert(pixel_idx);
            assert(pixel_alpha);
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

        bool stored = (flags & FLAG_ALPHA) != 0;
        if( stored )
        {
            if( (flags & FLAG_VERTICAL) == 0 )
            {
                for( j = 0; j < dimension; j++ )
                    pixel_alpha[j] = (uint8_t)g1(&buffer);
            }
            else
            {
                /* Same crop-sized layout as the palette indices. */
                for( j = 0; j < sprite->crop_width; j++ )
                {
                    for( k = 0; k < sprite->crop_height; k++ )
                        pixel_alpha[sprite->crop_width * k + j] = (uint8_t)g1(&buffer);
                }
            }
        }

        alpha_rule(pixel_idx, pixel_alpha, dimension, stored);

        sprite->pixel_alphas = pixel_alpha;
        sprite->palette_pixels = pixel_idx;
    }

    return pack;
}

/*
 * Pad every sprite out to the pack's memory size, placing its art at its
 * offsets (RSCACHE_SPRITELOAD_FLAG_NORMALIZE). False when a sprite's art does
 * not fit inside the pack at its offsets: the pack is then left as it was
 * (the caller frees it). The old code wrote past the buffer there.
 */
static bool
sprite_pack_normalize(struct RSCache_Dat2SpritePack* pack)
{
    assert(pack);

    for( int i = 0; i < pack->count; i++ )
    {
        const struct RSCache_Dat2Sprite* sprite = &pack->sprites[i];
        if( sprite->width == sprite->crop_width && sprite->height == sprite->crop_height )
            continue;
        int64_t dimension = (int64_t)sprite->width * sprite->height;
        if( dimension > INT_MAX )
            return false;
        if( sprite->crop_width <= 0 || sprite->crop_height <= 0 )
            continue;
        /* The last pixel the copy below writes. Offsets and sizes are u16s,
         * so the first is never below 0. */
        int64_t last = (int64_t)sprite->width * (sprite->offset_y + sprite->crop_height - 1) +
                       sprite->offset_x + sprite->crop_width - 1;
        if( last >= dimension )
            return false;
    }


    for( int i = 0; i < pack->count; i++ )
    {
        struct RSCache_Dat2Sprite* sprite = &pack->sprites[i];
        if( sprite->width == sprite->crop_width && sprite->height == sprite->crop_height )
            continue;

        int dimension = sprite->width * sprite->height;
        uint8_t* pixel_idx = RSCACHE_CALLOC((size_t)dimension, sizeof(uint8_t));
        uint8_t* pixel_alphas = RSCACHE_CALLOC((size_t)dimension, sizeof(uint8_t));
        if( dimension > 0 )
        {
            assert(pixel_idx);
            assert(pixel_alphas);
        }
        int index = 0;

        for( int y = 0; y < sprite->crop_height; y++ )
        {
            for( int x = 0; x < sprite->crop_width; x++ )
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
    return true;
}

static uint32_t
sprite_pack_put_bound(const struct RSCache_Dat2SpritePack* pack)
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

static uint32_t
sprite_pack_put(
    const struct RSCache_Dat2SpritePack* pack,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(pack);
    assert(out);
    if( pack->count <= 0 )
        return 0;
    if( out_capacity < sprite_pack_put_bound(pack) )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    /* Pixel data first: the decoder reads it from offset 0 forward, and
     * everything else from the end backwards. */
    for( int i = 0; i < pack->count; i++ )
    {
        const struct RSCache_Dat2Sprite* sprite = &pack->sprites[i];
        int dimension = sprite->crop_width * sprite->crop_height;

        /*
         * The flags byte is not retained by the decoder, so it is chosen:
         * FLAG_VERTICAL never (row-major is always valid), FLAG_ALPHA only when
         * the alphas are not exactly what the decoder derives without a plane
         * (index != 0 ? 0xFF : 0).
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

    /* Palette. Index 0 is implicit; a stored 0 was rewritten to 1 on decode. */
    for( int i = 1; i < pack->palette_length; i++ )
        p3_123(&buffer, pack->palette[i]);

    /* Trailer. Memory width/height are per pack, kept on every sprite. */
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
