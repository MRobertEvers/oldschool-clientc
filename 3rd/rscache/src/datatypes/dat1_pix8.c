#include "dat1_pix8.h"
#include "../rscache_alloc.h"

#include "../rsbuffer.h"

#include <stdlib.h>
#include <string.h>

// Client-TS Pix8.depack:
// index.pos = dat.g2_12();
// owi = index.g2_12(); ohi = index.g2_12();          // crop_width/crop_height
// bpalCount = index.g1();
// for (i = 0; i < bpalCount - 1; i++) bpal[i + 1] = index.g3_123();
// for (i = 0; i < sprite; i++) { index.pos += 2; dat.pos += index.g2_12() * index.g2_12(); index.pos +=
// 1; }
// xof = index.g1(); yof = index.g1(); wi = index.g2_12(); hi = index.g2_12();
// encoding = index.g1();
// encoding 0: row-major g1s stream; encoding 1: column-major.
struct RSCache_Dat1Pix8*
RSCache_Dat1Pix8New(
    void* data,
    int data_size,
    void* index_data,
    int index_data_size,
    int sprite_idx)
{
    struct RSCache_Dat1Pix8* pix8 = RSCACHE_MALLOC(sizeof(struct RSCache_Dat1Pix8));
    if( !pix8 )
        return NULL;
    memset(pix8, 0, sizeof(struct RSCache_Dat1Pix8));

    struct RSCache_Buffer databuf;
    struct RSCache_Buffer indexbuf;
    RSCache_BufferInit(&databuf, (uint8_t*)data, (uint32_t)data_size);
    RSCache_BufferInit(&indexbuf, (uint8_t*)index_data, (uint32_t)index_data_size);

    indexbuf.position = g2_12(&databuf);
    int crop_width = g2_12(&indexbuf);
    int crop_height = g2_12(&indexbuf);
    int palette_count = g1(&indexbuf);
    int* palette = RSCACHE_MALLOC(palette_count * sizeof(int));
    if( !palette )
    {
        RSCACHE_FREE(pix8);
        return NULL;
    }
    memset(palette, 0, palette_count * sizeof(int));
    // The first color (0) is reserved for transparency
    for( int i = 0; i < palette_count - 1; i++ )
    {
        int color = g3_123(&indexbuf);
        // black (0) would become transparent, make it black (1) so it's visible
        if( color == 0 )
            color = 1;
        palette[i + 1] = color;
    }

    // Advance to sprite
    for( int i = 0; i < sprite_idx; i++ )
    {
        indexbuf.position += 2;
        databuf.position += g2_12(&indexbuf) * g2_12(&indexbuf);
        indexbuf.position++;
    }

    if( databuf.position > databuf.size || indexbuf.position > indexbuf.size )
    {
        RSCACHE_FREE(palette);
        RSCACHE_FREE(pix8);
        return NULL;
    }

    int crop_x = g1(&indexbuf);
    int crop_y = g1(&indexbuf);
    int width = g2_12(&indexbuf);
    int height = g2_12(&indexbuf);
    int pixel_order = g1(&indexbuf);
    int pixel_count = width * height;

    uint8_t* pixels = RSCACHE_MALLOC(pixel_count * sizeof(uint8_t));
    if( !pixels )
    {
        RSCACHE_FREE(palette);
        RSCACHE_FREE(pix8);
        return NULL;
    }
    memset(pixels, 0, pixel_count * sizeof(uint8_t));

    if( pixel_order == 0 )
    {
        for( int i = 0; i < pixel_count; i++ )
            pixels[i] = g1s(&databuf);
    }
    else if( pixel_order == 1 )
    {
        for( int x = 0; x < width; x++ )
            for( int y = 0; y < height; y++ )
                pixels[x + y * width] = g1s(&databuf);
    }

    pix8->width = width;
    pix8->height = height;
    pix8->crop_width = crop_width;
    pix8->crop_height = crop_height;
    pix8->crop_x = crop_x;
    pix8->crop_y = crop_y;
    pix8->pixels = pixels;
    pix8->palette = palette;
    pix8->palette_count = palette_count;

    return pix8;
}

void
RSCache_Dat1Pix8Free(struct RSCache_Dat1Pix8* pix8)
{
    if( !pix8 )
        return;
    RSCACHE_FREE(pix8->pixels);
    RSCACHE_FREE(pix8->palette);
    RSCACHE_FREE(pix8);
}
