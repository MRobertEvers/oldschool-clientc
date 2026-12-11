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

    int64_t palette_start =
        (int64_t)length - 7 - (int64_t)sprite_count * 8 - (int64_t)(palette_length - 1) * 3;
    sprite_seek(&buffer, palette_start);

    palette = RSCACHE_CALLOC((size_t)palette_length, sizeof(int));
    assert(palette);
    pack->palette_length = palette_length;
    pack->palette = palette;

    for( i = 1; i < palette_length; i++ )
    {
        int palette_entry = g3_123(&buffer);
        if( palette_entry == 0 )
        {
            /* Kept for the encoder (G5): 0 is transparent, so it reads as 1. */
            pack->palette_stored_zero[i >> 3] |= (uint8_t)(1u << (i & 7));
            palette_entry = 1;
        }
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
        /* Every pixel is a stored byte: a sprite larger than what is left of
         * the pack cannot be one, and must not size an allocation (up to
         * 2 x 4 GiB from two u16s). */
        if( wide > INT_MAX || wide > (int64_t)RSCache_BufferRemaining(&buffer) )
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

        /* G5: keep the stored plane when the alpha rule rewrites any of it,
         * so the pack re-encodes as it was stored. */
        uint8_t* source_alphas = NULL;
        if( stored && dimension > 0 )
        {
            source_alphas = RSCACHE_MALLOC((size_t)dimension);
            assert(source_alphas);
            memcpy(source_alphas, pixel_alpha, (size_t)dimension);
        }

        alpha_rule(pixel_idx, pixel_alpha, dimension, stored);

        if( source_alphas && memcmp(source_alphas, pixel_alpha, (size_t)dimension) == 0 )
        {
            RSCACHE_FREE(source_alphas);
            source_alphas = NULL;
        }

        sprite->source_flags = flags;
        sprite->source_alphas = source_alphas;
        sprite->pixel_alphas = pixel_alpha;
        sprite->palette_pixels = pixel_idx;
    }

    /* A read that ran past the end (a header, palette or plane the pack does
     * not hold) is a truncated pack, not one padded with zeros; so are planes
     * that do not end exactly where the palette starts (the trailer, found
     * from the end, does not describe the bytes before it: a pack that lost
     * bytes from its start, or from between its parts). Every sprite pack of
     * the OldSchool 184..243 caches ends its planes there. */
    if( buffer.short_read || (int64_t)buffer.position != palette_start )
    {
        RSCache_Dat2SpritePackFree(pack);
        return NULL;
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
        /* The stored plane is crop-sized; the padded sprite no longer is. */
        RSCACHE_FREE(sprite->source_alphas);
        sprite->source_alphas = NULL;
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

/*
 * Whether every field of `pack` fits the byte layout: u16 sizes, offsets and
 * count, a u8 palette length, u24 colours, and one memory size for the whole
 * pack (the trailer stores it once). The encoder refuses a pack that does not
 * (D3: the fixed-width writers assert on a value that does not fit).
 */
static bool
sprite_pack_fits(const struct RSCache_Dat2SpritePack* pack)
{
    if( pack->count <= 0 || pack->count > 0xFFFF )
        return false;
    if( pack->palette_length < 1 || pack->palette_length > 256 )
        return false;
    assert(pack->sprites);
    assert(pack->palette);
    for( int i = 1; i < pack->palette_length; i++ )
    {
        if( pack->palette[i] < 0 || pack->palette[i] > 0xFFFFFF )
            return false;
    }
    for( int i = 0; i < pack->count; i++ )
    {
        const struct RSCache_Dat2Sprite* sprite = &pack->sprites[i];
        if( sprite->width != pack->sprites[0].width || sprite->height != pack->sprites[0].height )
            return false;
        const int values[] = { sprite->width,      sprite->height,      sprite->offset_x,
                               sprite->offset_y,   sprite->crop_width,  sprite->crop_height };
        for( size_t k = 0; k < sizeof(values) / sizeof(values[0]); k++ )
        {
            if( values[k] < 0 || values[k] > 0xFFFF )
                return false;
        }
    }
    return true;
}

/** The alpha plane to store for `sprite`, or NULL for none (FLAG_ALPHA clear). */
static const uint8_t*
sprite_put_alphas(const struct RSCache_Dat2Sprite* sprite, int dimension)
{
    if( dimension <= 0 )
        return NULL;
    if( sprite->source_flags & FLAG_ALPHA )
    {
        /* The stored plane, as long as the alphas are still what the form's
         * rule made of it: verbatim, or forced opaque at index != 0. */
        if( sprite->source_alphas )
        {
            bool same = true;
            for( int j = 0; j < dimension && same; j++ )
            {
                uint8_t a = sprite->pixel_alphas[j];
                same = a == sprite->source_alphas[j] ||
                       (sprite->palette_pixels[j] != 0 && a == 0xFF);
            }
            if( same )
                return sprite->source_alphas;
        }
        return sprite->pixel_alphas;
    }
    /* No stored plane: one is needed only when the alphas are not what the
     * decoder derives without one (index != 0 ? 0xFF : 0). */
    for( int j = 0; j < dimension; j++ )
    {
        uint8_t expected = sprite->palette_pixels[j] != 0 ? 0xFF : 0x00;
        if( sprite->pixel_alphas[j] != expected )
            return sprite->pixel_alphas;
    }
    return NULL;
}

/** Write a crop-sized plane in the order `vertical` names. */
static void
sprite_put_plane(
    struct RSCache_Buffer* buffer,
    const struct RSCache_Dat2Sprite* sprite,
    const uint8_t* plane,
    bool vertical)
{
    if( !vertical )
    {
        for( int j = 0; j < sprite->crop_width * sprite->crop_height; j++ )
            p1(buffer, plane[j]);
        return;
    }
    for( int x = 0; x < sprite->crop_width; x++ )
    {
        for( int y = 0; y < sprite->crop_height; y++ )
            p1(buffer, plane[sprite->crop_width * y + x]);
    }
}

static uint32_t
sprite_pack_put_bound(const struct RSCache_Dat2SpritePack* pack)
{
    assert(pack);

    /* Saturated at UINT32_MAX for a pack too large to write. */
    uint64_t total = 0;
    for( int i = 0; i < pack->count; i++ )
    {
        const struct RSCache_Dat2Sprite* sprite = &pack->sprites[i];
        uint64_t dimension = (uint64_t)sprite->crop_width * (uint64_t)sprite->crop_height;
        /* flags byte, palette indices, and alphas in the worst case. */
        total += 1u + dimension * 2u;
    }

    /* Palette, then the trailer: memory width/height, palette length, four u16
     * columns per sprite, and the sprite count. */
    total += (uint64_t)(pack->palette_length > 0 ? pack->palette_length - 1 : 0) * 3u;
    total += 5u + (uint64_t)pack->count * 8u + 2u;
    return total > UINT32_MAX ? UINT32_MAX : (uint32_t)total;
}

static uint32_t
sprite_pack_put(
    const struct RSCache_Dat2SpritePack* pack,
    uint8_t* out,
    uint32_t out_capacity)
{
    assert(pack);
    assert(out);
    if( !sprite_pack_fits(pack) )
        return 0;
    uint32_t bound = sprite_pack_put_bound(pack);
    if( bound == UINT32_MAX || out_capacity < bound )
        return 0;

    struct RSCache_Buffer buffer;
    RSCache_BufferInit(&buffer, out, out_capacity);

    /* Pixel data first: the decoder reads it from offset 0 forward, and
     * everything else from the end backwards. The flags byte is the source's
     * (G5), with FLAG_ALPHA set whenever a plane has to be stored. */
    for( int i = 0; i < pack->count; i++ )
    {
        const struct RSCache_Dat2Sprite* sprite = &pack->sprites[i];
        int dimension = sprite->crop_width * sprite->crop_height;
        if( dimension > 0 )
        {
            assert(sprite->palette_pixels);
            assert(sprite->pixel_alphas);
        }

        const uint8_t* alphas = sprite_put_alphas(sprite, dimension);
        bool vertical = (sprite->source_flags & FLAG_VERTICAL) != 0;
        /* Bits the decoder ignores are kept too; so is FLAG_ALPHA on a sprite
         * with no pixels, where it stores nothing. */
        int flags = sprite->source_flags & 0xFF & ~FLAG_ALPHA;
        if( alphas || (dimension <= 0 && (sprite->source_flags & FLAG_ALPHA)) )
            flags |= FLAG_ALPHA;
        p1(&buffer, flags);

        if( dimension > 0 )
            sprite_put_plane(&buffer, sprite, sprite->palette_pixels, vertical);
        if( alphas )
            sprite_put_plane(&buffer, sprite, alphas, vertical);
    }

    /* Palette. Index 0 is implicit; an entry stored as 0 reads as 1 and is
     * written back as 0 while it still is 1 (G5). */
    for( int i = 1; i < pack->palette_length; i++ )
    {
        int colour = pack->palette[i];
        if( colour == 1 && (pack->palette_stored_zero[i >> 3] & (1u << (i & 7))) )
            colour = 0;
        p3_123(&buffer, colour);
    }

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
