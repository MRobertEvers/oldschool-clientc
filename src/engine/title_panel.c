#include "mem/torirs_mem.h"
#include "engine/title_panel.h"

#include "engine/jpeg_decode.h"
#include "engine/png_decode.h"
#include "engine/torirs_types.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/*
 * The panel is the half and its mirror sharing their seam column: 2w - 1 by
 * h. Every cache from 245.2 on stores 383x503, so 765x503; 225's applet was
 * 789x532 and its title.dat a 395x532 half (client.loadTitle blits it at 0
 * and its mirror at 394). Decode geometry, not layout: where the backdrop is
 * PUT is the layout row's business.
 */

/* Blit `src` into the `dst_w`x`dst_h` panel at (dst_x, 0), clipped, optionally
 * mirrored. The only two placements the reference uses are the unmirrored left
 * and the mirrored right. */
static void
blit_half(
    uint32_t* dst,
    int dst_w,
    int dst_h,
    uint32_t const* src,
    int src_w,
    int src_h,
    int dst_x,
    int mirrored)
{
    assert(dst);
    assert(src);

    for( int y = 0; y < src_h && y < dst_h; y++ )
    {
        for( int x = 0; x < src_w; x++ )
        {
            int out_x = dst_x + (mirrored ? (src_w - 1 - x) : x);
            if( out_x < 0 || out_x >= dst_w )
                continue;
            dst[(size_t)y * dst_w + out_x] = src[(size_t)y * src_w + x];
        }
    }
}

/* One frame of `w`x`h` holding `panel`, which the sprite takes over. */
static struct ToriRS_Sprite*
title_panel_sprite(
    uint32_t* panel,
    int w,
    int h)
{
    struct ToriRS_Sprite* sprite;
    struct ToriRS_SpriteFrame* frame;

    assert(panel);
    frame = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*frame));
    assert(frame);
    frame->pixels_argb = panel;
    frame->width = w;
    frame->height = h;
    frame->crop_width = w;
    frame->crop_height = h;

    sprite = ToriMem_Calloc(ToriMem_Assets(), 1, sizeof(*sprite));
    assert(sprite);
    sprite->frames = frame;
    sprite->frame_count = 1;
    return sprite;
}

struct ToriRS_Sprite*
ToriRS_TitlePanelFromJpeg(
    void const* data,
    int data_size)
{
    uint32_t* panel;
    uint32_t* half = NULL;
    int half_w = 0;
    int half_h = 0;
    int panel_w;
    int panel_h;

    assert(data);
    if( data_size <= 0 )
        return NULL;

    if( !JpegDecode_ArgbRsCache(ToriMem_Frame(), data, data_size, &half_w, &half_h, &half) )
        return NULL;

    if( half_w <= 0 || half_h <= 0 )
    {
        ToriMem_Free(ToriMem_Frame(), half);
        return NULL;
    }
    panel_w = half_w * 2 - 1;
    panel_h = half_h;
    panel = ToriMem_Calloc(ToriMem_Assets(), (size_t)panel_w * panel_h, sizeof(*panel));
    assert(panel);

    /* The stored half at the left, its mirror butted against the right edge.
     * Anchoring the mirror to the right edge rather than to the first half's
     * width is what makes the seam land on a shared column: at the reference's
     * 383 the two overlap by one, and a cache that stored a different width
     * still fills the panel instead of leaving a gap or running over. */
    blit_half(panel, panel_w, panel_h, half, half_w, half_h, 0, /*mirrored=*/0);
    blit_half(panel, panel_w, panel_h, half, half_w, half_h, panel_w - half_w, /*mirrored=*/1);
    ToriMem_Free(ToriMem_Frame(), half); /* the decode; the panel above holds the copy */
    return title_panel_sprite(panel, panel_w, panel_h);
}

struct ToriRS_Sprite*
ToriRS_TitleWidePanelFromPng(
    void const* data,
    int data_size)
{
    uint32_t* panel;
    uint32_t* half = NULL;
    int half_w = 0;
    int half_h = 0;
    int panel_w;

    assert(data);
    if( data_size <= 0 )
        return NULL;

    /* Argb, keeping the file's alpha (0xFF throughout titlewide.png): an
     * opaque backdrop, as JpegDecode_Argb writes title.jpg's -- not 0x00RRGGBB,
     * whose black would blit as the sprite's transparent colour. */
    if( !PngDecode_Argb(ToriMem_Frame(), data, data_size, &half_w, &half_h, &half) )
        return NULL;
    if( half_w <= 0 || half_h <= 0 )
    {
        ToriMem_Free(ToriMem_Frame(), half);
        return NULL;
    }

    /* client.method1991: the mirror at `x + width - 1`, so the halves share
     * their seam column exactly as title.jpg's do. */
    panel_w = half_w * 2 - 1;
    panel = ToriMem_Calloc(ToriMem_Assets(), (size_t)panel_w * half_h, sizeof(*panel));
    assert(panel);
    blit_half(panel, panel_w, half_h, half, half_w, half_h, 0, /*mirrored=*/0);
    blit_half(panel, panel_w, half_h, half, half_w, half_h, half_w - 1, /*mirrored=*/1);
    ToriMem_Free(ToriMem_Frame(), half);
    return title_panel_sprite(panel, panel_w, half_h);
}
