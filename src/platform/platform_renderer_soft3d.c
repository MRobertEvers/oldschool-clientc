#include "telemetry/telemetry.h"
#include "mem/torirs_mem.h"
#include "mem/torimem_toridraw.h"
#include "platform/platform_renderer_soft3d.h"
#include "perf/frame_stats.h"

#include "graphics/fb_clear.h"
#include "log/torirs_log.h"
#include "render/torirs_frame.h"
#include "toridraw.h"
#include "toridraw_2d.h"
#include "toridraw_font.h"
#include "toridraw_frame_ab.h"
#include "toridraw_model_sprite.h"
#include "toridraw_scene.h"
#include "toridraw_sprite.h"
#include "toridraw_types.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Every probe, census, ablation arm and environment knob this renderer has.
 * Each site below is a single call into it, and a default build takes one
 * predicted branch per frame or per model for the lot. */
#include "platform_renderer_soft3d_debug.u.c"

#define SOFT3D_SEGMENT_CACHES 4
#define SOFT3D_SEGMENT_TILE 16

struct Soft3DSegmentCache
{
    int out_w, out_h, layout_w, layout_h, mode;
    /* Per layout texel: the interface's colour where it drew, -1 where not. */
    int* encoded;
    /* Per output pixel: premultiplied colour, coverage in the top byte. */
    int* filtered;
    unsigned char* dirty;
    int has_coverage;
};

/*
 * One outlined/shadowed copy of a scene sprite. Keyed by the sprite's scene id
 * and atlas index as well as its pixel buffer, so a TORIRSRC_SPRITE_UNLOAD of
 * the id can find and drop what was baked from the pixels the scene just freed.
 */
struct Soft3DOutlineCacheEntry
{
    uint32_t const* src;
    int scene_id;
    int atlas_index;
    int sw, sh;
    int outline;
    int graphic_shadow;
    /* NULL: the slot is free and `next` links the free list. */
    uint32_t* pixels;
    int w, h;
    /* The Init that last drew it. @see soft3d_outline_cache_slot. */
    uint64_t used_frame;
    /* The next entry in this scene id's bucket, or in the free list; -1 ends. */
    int next;
};

/*
 * The cache holds every outlined sprite one frame draws, up to the ceiling.
 *
 * It was 256 slots with least-recently-used eviction, and the bank draws an
 * outlined, shadowed icon for each of its items -- 414 of them for a 400-item
 * bank, the ones scrolled out of view included. A frame that cycles through
 * more keys than an LRU holds evicts each entry just before it is asked for
 * again, so every icon was rebuilt every frame (2.8 ms of a 15 ms frame on the
 * N100) and nothing ever hit. Now the cache doubles whenever one frame has
 * used every slot, and only evicts what the current frame has not drawn.
 * Bound: SOFT3D_OUTLINE_CACHE_MAX_SLOTS entries, one sprite's pixels each
 * (an item icon with its shadow is 38x34, 5 KB: 10 MB at the ceiling).
 */
#define SOFT3D_OUTLINE_CACHE_MIN_SLOTS 256
#define SOFT3D_OUTLINE_CACHE_MAX_SLOTS 2048

/*
 * The renderer's frame-crossing working set (declared opaque in the header).
 * Init resets everything else on the struct every frame; this hangs off it and
 * lives from New to Free, because the outline cache is only worth anything if
 * it outlives a frame. Dense SETOBJECT grids with cc_setoutline(1) prefer a
 * pre-baked bordered icon; this cache covers the remaining draw-time
 * outline/shadow chrome.
 */
/* A depth-world model held for the translucent pass. `order` is its place in
 * the pass, so models at one depth keep the order they arrived in. */
struct Soft3DDepthTranslucent
{
    struct ToriRS_RenderCommand_Model cmd;
    int depth;
    int order;
};

struct ToriPlatform_Renderer_Soft3D_Scratch
{
    uint32_t* blit;
    size_t blit_cap;
    /* The half-resolution world's buffer (soft3d_half_begin), grown to fit. */
    int* half;
    size_t half_cap;
    /* Layout-sized canvas for the pieces drawn at layout resolution and then
     * scaled into the buffer. @see soft3d_layer_begin. */
    int* layer;
    size_t layer_cap;
    /* The region a begun layer covers, and the buffer it swapped out. */
    int layer_open;
    int layer_x0, layer_y0, layer_x1, layer_y1;
    int* layer_saved_pixels;
    int layer_saved_width, layer_saved_height, layer_saved_stride;
    /* The interface segment layer: what the 2D segment drew, over a marked
     * picture of the buffer. @see soft3d_segment_begin. */
    int* segment;
    size_t segment_cap;
    int segment_open;
    int* segment_saved_pixels;
    int segment_saved_width, segment_saved_height, segment_saved_stride;
    /* Per output column / row: the first tap's layout index and each tap's
     * weight in Q10, for the (output, layout, mode) they were built for. */
    int* taps_x;
    int* taps_y;
    size_t taps_x_cap;
    size_t taps_y_cap;
    int taps_x_key[3];
    int taps_y_key[3];
    /* One output row's vertical sums per layout column: r, g, b, coverage. */
    int* column_sums;
    size_t column_sums_cap;
    /* Filtered output kept across frames, one per segment in frame order.
     * @see soft3d_segment_end. */
    struct Soft3DSegmentCache segment_caches[SOFT3D_SEGMENT_CACHES];
    int segment_index;
    /* outline_cache_cap entries (a power of two, 0 before the first lookup)
     * and as many bucket heads, chained by scene id. [0, outline_cache_used)
     * have been handed out; the free list holds the ones dropped since. */
    struct Soft3DOutlineCacheEntry* outline_cache;
    int* outline_buckets;
    int outline_cache_cap;
    int outline_cache_used;
    int outline_free;
    /* Where the eviction sweep resumes. */
    int outline_hand;
    /* Counts Inits: a frame's draws all carry the same value. */
    uint64_t outline_frame;
    /* The scene the cached pixels came from; another scene empties it. */
    struct ToriDraw_Scene const* outline_scene;
    /* The rszbuffer world's models of the open 3D pass, in the order they
     * drew, for the translucent pass END_3D runs over them. Kept across
     * frames so a pass does not allocate. */
    struct ToriRS_RenderCommand_Model* rszbuffer_models;
    int rszbuffer_model_count;
    int rszbuffer_model_cap;
    /* The depth world's models with face alpha, of the open 3D pass, each with
     * its camera-space depth, for the back-to-front translucent pass END_3D
     * runs over them. Kept across frames so a pass does not allocate. */
    struct Soft3DDepthTranslucent* depth_translucent;
    int depth_translucent_count;
    int depth_translucent_cap;
    /* The painter's world of the open 3D pass, farthest first, for a frame kernel
     * that needs all of it (soft3d_world_record). */
    struct ToriDraw_FrameModel* world_models;
    int world_model_count;
    int world_model_cap;
    /* What frame kernels keep between frames. NULL until a frame is drawn through one
     * that keeps anything. */
    struct ToriDraw_FrameState* frame_state;
    /* Who draws with this thread, as told (SetWorkers); this thread alone until then. */
    struct ToriDraw_FrameWorkers workers;
};

/* floor(v * num / den) for a positive den, negative v included. */
static inline int
soft3d_floor_scale(long long v, int num, int den)
{
    long long const n = v * num;
    long long q = n / den;
    if( n % den != 0 && n < 0 )
        q--;
    return (int)q;
}

/* The layout pixel a (non-negative) buffer pixel belongs to: the largest v
 * whose edge soft3d_mx(v) is at or before p. The inverse that keeps every
 * layout pixel's own buffer pixels -- floor(p * layout / buf) gives the first
 * of them to the neighbour and loses one-pixel-wide ones. */
static inline int
soft3d_owner(long long p, int buf, int layout)
{
    return (int)(((p + 1) * layout + buf - 1) / buf) - 1;
}

/* A layout coordinate, in buffer pixels. Edges map with floor, so two
 * layout rects that share an edge share it in the buffer too. */
static inline int
soft3d_mx(struct ToriPlatform_Renderer_Soft3D const* soft, long long x)
{
    return soft->scaled ? soft3d_floor_scale(x, soft->width, soft->layout_w) : (int)x;
}

static inline int
soft3d_my(struct ToriPlatform_Renderer_Soft3D const* soft, long long y)
{
    return soft->scaled ? soft3d_floor_scale(y, soft->height, soft->layout_h) : (int)y;
}

/*
 * Emitted scissor -> raster clip rect, intersected with the pixel buffer.
 *
 * The clip an emitter produces is whatever the layout says (a RevConfig node
 * box, an IF3 parent's box); nothing guarantees it lies inside the canvas —
 * chrome anchored to a screen edge routinely extends past it. Every draw kind
 * funnels through here, so this is the one place that can promise a command
 * cannot write outside the buffer.
 */
static struct ToriDraw_ViewPort
viewport_from_scissor(
    struct ToriPlatform_Renderer_Soft3D const* soft,
    int scissor_x,
    int scissor_y,
    int scissor_w,
    int scissor_h)
{
    struct ToriDraw_ViewPort vp;
    /* The scissor is a layout rect; the clip is the buffer's. */
    int const left = soft3d_mx(soft, scissor_x);
    int const top = soft3d_my(soft, scissor_y);
    int const right = soft3d_mx(soft, (long long)scissor_x + scissor_w);
    int const bottom = soft3d_my(soft, (long long)scissor_y + scissor_h);

    memset(&vp, 0, sizeof(vp));
    vp.stride = soft->stride;
    vp.clip_left = left < 0 ? 0 : left;
    vp.clip_top = top < 0 ? 0 : top;
    vp.clip_right = right > soft->width ? soft->width : right;
    vp.clip_bottom = bottom > soft->height ? soft->height : bottom;
    /* An entirely off-canvas box collapses to empty rather than inverting. */
    if( vp.clip_right < vp.clip_left )
        vp.clip_right = vp.clip_left;
    if( vp.clip_bottom < vp.clip_top )
        vp.clip_bottom = vp.clip_top;
    return vp;
}

static uint32_t*
soft3d_scratch(
    struct ToriPlatform_Renderer_Soft3D* soft,
    size_t pixels)
{
    assert(soft);
    assert(soft->scratch);

    if( pixels == 0 )
        return NULL;
    if( pixels > soft->scratch->blit_cap )
    {
        uint32_t* grown = (uint32_t*)ToriMem_Realloc(
            ToriMem_Render(), soft->scratch->blit, pixels * sizeof(uint32_t));
        assert(grown);
        soft->scratch->blit = grown;
        soft->scratch->blit_cap = pixels;
    }
    return soft->scratch->blit;
}

static int
soft3d_outline_bucket(
    struct ToriPlatform_Renderer_Soft3D_Scratch const* scratch,
    int scene_id)
{
    uint32_t h = (uint32_t)scene_id * 0x9E3779B1u;

    h ^= h >> 15;
    return (int)(h & (uint32_t)(scratch->outline_cache_cap - 1));
}

static void
soft3d_outline_link(
    struct ToriPlatform_Renderer_Soft3D_Scratch* scratch,
    int index)
{
    int const b = soft3d_outline_bucket(scratch, scratch->outline_cache[index].scene_id);

    scratch->outline_cache[index].next = scratch->outline_buckets[b];
    scratch->outline_buckets[b] = index;
}

/* Unlink a live entry, free its pixels and put the slot on the free list. */
static void
soft3d_outline_release(
    struct ToriPlatform_Renderer_Soft3D_Scratch* scratch,
    int index)
{
    struct Soft3DOutlineCacheEntry* e = &scratch->outline_cache[index];
    int* link = &scratch->outline_buckets[soft3d_outline_bucket(scratch, e->scene_id)];

    assert(e->pixels);
    while( *link != index )
    {
        assert(*link >= 0);
        link = &scratch->outline_cache[*link].next;
    }
    *link = e->next;
    TORIDRAW_FREE(e->pixels); /* toridraw's outline/shadow output */
    memset(e, 0, sizeof(*e));
    e->next = scratch->outline_free;
    scratch->outline_free = index;
}

/* Size the table to `cap` slots and re-chain every live entry. */
static void
soft3d_outline_resize(
    struct ToriPlatform_Renderer_Soft3D_Scratch* scratch,
    int cap)
{
    struct Soft3DOutlineCacheEntry* grown;
    int* buckets;

    assert(cap > scratch->outline_cache_cap);
    assert((cap & (cap - 1)) == 0);
    grown = ToriMem_Realloc(
        ToriMem_Render(), scratch->outline_cache, (size_t)cap * sizeof(*scratch->outline_cache));
    assert(grown);
    memset(
        grown + scratch->outline_cache_cap,
        0,
        (size_t)(cap - scratch->outline_cache_cap) * sizeof(*grown));
    buckets = ToriMem_Realloc(
        ToriMem_Render(), scratch->outline_buckets, (size_t)cap * sizeof(*scratch->outline_buckets));
    assert(buckets);
    if( scratch->outline_cache_cap == 0 )
        scratch->outline_free = -1;
    scratch->outline_cache = grown;
    scratch->outline_buckets = buckets;
    scratch->outline_cache_cap = cap;
    for( int b = 0; b < cap; b++ )
        buckets[b] = -1;
    for( int i = 0; i < scratch->outline_cache_used; i++ )
    {
        if( grown[i].pixels )
            soft3d_outline_link(scratch, i);
    }
}

/*
 * A slot for a new entry: a free one, else one this frame has not drawn,
 * else -- every slot drawn this frame -- a doubled table, and only at the
 * ceiling one this frame has drawn.
 */
static int
soft3d_outline_cache_slot(struct ToriPlatform_Renderer_Soft3D_Scratch* scratch)
{
    int index;

    if( scratch->outline_free < 0 && scratch->outline_cache_used == scratch->outline_cache_cap )
    {
        int victim = -1;
        for( int k = 0; k < scratch->outline_cache_cap; k++ )
        {
            int const i = scratch->outline_hand;
            scratch->outline_hand = (i + 1) & (scratch->outline_cache_cap - 1);
            if( scratch->outline_cache[i].used_frame != scratch->outline_frame )
            {
                victim = i;
                break;
            }
        }
        if( victim < 0 && scratch->outline_cache_cap < SOFT3D_OUTLINE_CACHE_MAX_SLOTS )
            soft3d_outline_resize(scratch, scratch->outline_cache_cap * 2);
        else
            soft3d_outline_release(scratch, victim >= 0 ? victim : scratch->outline_hand);
    }
    if( scratch->outline_free >= 0 )
    {
        index = scratch->outline_free;
        scratch->outline_free = scratch->outline_cache[index].next;
        return index;
    }
    assert(scratch->outline_cache_used < scratch->outline_cache_cap);
    return scratch->outline_cache_used++;
}

/* Drop everything baked from scene sprite `scene_id`: the scene has freed
 * those pixels, and a new buffer may be handed the same address. */
static void
soft3d_outline_cache_forget(
    struct ToriPlatform_Renderer_Soft3D_Scratch* scratch,
    int scene_id)
{
    int i;

    assert(scratch);
    if( scratch->outline_cache_cap == 0 )
        return;
    i = scratch->outline_buckets[soft3d_outline_bucket(scratch, scene_id)];
    while( i >= 0 )
    {
        int const next = scratch->outline_cache[i].next;
        if( scratch->outline_cache[i].scene_id == scene_id )
            soft3d_outline_release(scratch, i);
        i = next;
    }
}

static void
soft3d_outline_cache_clear(struct ToriPlatform_Renderer_Soft3D_Scratch* scratch)
{
    assert(scratch);
    for( int i = 0; i < scratch->outline_cache_used; i++ )
    {
        if( scratch->outline_cache[i].pixels )
            soft3d_outline_release(scratch, i);
    }
}

static uint32_t*
soft3d_outline_cache_get(
    struct ToriPlatform_Renderer_Soft3D* soft,
    int scene_id,
    int atlas_index,
    uint32_t const* src,
    int sw,
    int sh,
    int outline,
    int graphic_shadow,
    int* out_w,
    int* out_h)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* scratch;
    struct Soft3DOutlineCacheEntry* e;
    int i;
    int slot;
    uint32_t const* outlined;
    uint32_t* final_px;
    int ow = 0;
    int oh = 0;
    int fw = 0;
    int fh = 0;

    assert(soft);
    assert(soft->scratch);
    assert(src);
    assert(out_w);
    assert(out_h);

    scratch = soft->scratch;
    if( scratch->outline_cache_cap == 0 )
        soft3d_outline_resize(scratch, SOFT3D_OUTLINE_CACHE_MIN_SLOTS);

    for( i = scratch->outline_buckets[soft3d_outline_bucket(scratch, scene_id)]; i >= 0; i = e->next )
    {
        e = &scratch->outline_cache[i];
        if( e->scene_id == scene_id && e->atlas_index == atlas_index && e->src == src &&
            e->sw == sw && e->sh == sh && e->outline == outline &&
            e->graphic_shadow == graphic_shadow )
        {
            e->used_frame = scratch->outline_frame;
            *out_w = e->w;
            *out_h = e->h;
            return e->pixels;
        }
    }

    outlined = src;
    ow = sw;
    oh = sh;
    final_px = NULL;

    if( outline > 0 )
    {
        outlined = ToriDraw_SpriteNewGraphicOutline(src, sw, sh, outline, &ow, &oh);
        if( !outlined )
            return NULL;
        final_px = (uint32_t*)outlined;
    }

    if( graphic_shadow != 0 )
    {
        uint32_t* shadowed =
            ToriDraw_SpriteNewGraphicShadow(outlined, ow, oh, graphic_shadow, &fw, &fh);
        if( final_px && final_px != src )
            TORIDRAW_FREE(final_px); /* the outline: toridraw's output */
        if( !shadowed )
            return NULL;
        final_px = shadowed;
        ow = fw;
        oh = fh;
    }
    else if( !final_px )
    {
        return NULL;
    }

    slot = soft3d_outline_cache_slot(scratch);
    e = &scratch->outline_cache[slot];
    e->src = src;
    e->scene_id = scene_id;
    e->atlas_index = atlas_index;
    e->sw = sw;
    e->sh = sh;
    e->outline = outline;
    e->graphic_shadow = graphic_shadow;
    e->pixels = final_px;
    e->w = ow;
    e->h = oh;
    e->used_frame = scratch->outline_frame;
    soft3d_outline_link(scratch, slot);
    *out_w = ow;
    *out_h = oh;
    return final_px;
}

static uint32_t*
soft3d_clamp_to_nominal(
    struct ToriPlatform_Renderer_Soft3D* soft,
    uint32_t const* src,
    int src_w,
    int src_h,
    int src_ox,
    int src_oy,
    int nominal_w,
    int nominal_h)
{
    uint32_t* dst;
    int y;
    int x;
    size_t n;

    if( nominal_w <= 0 || nominal_h <= 0 || src_w <= 0 || src_h <= 0 )
        return NULL;
    assert(src);

    n = (size_t)nominal_w * (size_t)nominal_h;
    dst = soft3d_scratch(soft, n);
    assert(dst);
    memset(dst, 0, n * sizeof(uint32_t));

    for( y = 0; y < src_h; y++ )
    {
        int dst_y = y + src_oy;
        if( dst_y < 0 || dst_y >= nominal_h )
            continue;
        for( x = 0; x < src_w; x++ )
        {
            int dst_x = x + src_ox;
            if( dst_x < 0 || dst_x >= nominal_w )
                continue;
            dst[dst_y * nominal_w + dst_x] = src[y * src_w + x];
        }
    }
    return dst;
}

static void
soft3d_scale_pixel_alpha(
    uint32_t* buf,
    size_t count,
    int alpha)
{
    size_t i;

    if( alpha >= 255 )
        return;
    assert(buf);
    if( alpha < 0 )
        alpha = 0;

    for( i = 0; i < count; i++ )
    {
        uint32_t p = buf[i];
        int a = (int)((p >> 24) & 0xFF);
        a = (a * alpha) / 255;
        buf[i] = (p & 0x00FFFFFFu) | ((uint32_t)a << 24);
    }
}

/*
 * The sprite blits, in layout pixels. Unscaled they are the ToriDraw calls
 * themselves; scaled, the layout box maps to its buffer box and the image is
 * stretched into it, so an image drawn 1:1 in layout lands at the interface
 * scale.
 */
static void
soft3d_blit_scaled_alpha(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriDraw_ViewPort* vp,
    int x,
    int y,
    int w,
    int h,
    uint32_t const* src,
    int src_w,
    int src_h,
    int alpha)
{
    int const x0 = soft3d_mx(soft, x);
    int const y0 = soft3d_my(soft, y);
    ToriDraw2D_BlitArgbScaledAlpha(
        vp,
        x0,
        y0,
        soft3d_mx(soft, (long long)x + w) - x0,
        soft3d_my(soft, (long long)y + h) - y0,
        src,
        src_w,
        src_h,
        alpha,
        soft->pixels);
}

static void
soft3d_blit_alpha(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriDraw_ViewPort* vp,
    int x,
    int y,
    uint32_t const* src,
    int src_w,
    int src_h,
    int alpha)
{
    if( !soft->scaled )
    {
        ToriDraw2D_BlitArgbAlpha(vp, x, y, src, src_w, src_h, alpha, soft->pixels);
        return;
    }
    soft3d_blit_scaled_alpha(soft, vp, x, y, src_w, src_h, src, src_w, src_h, alpha);
}

static void
soft3d_blit_tiled_alpha(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriDraw_ViewPort* vp,
    int x,
    int y,
    int w,
    int h,
    uint32_t const* src,
    int src_w,
    int src_h,
    int origin_x,
    int origin_y,
    int alpha)
{
    if( !soft->scaled )
    {
        ToriDraw2D_BlitArgbTiledAlpha(
            vp, x, y, w, h, src, src_w, src_h, origin_x, origin_y, alpha, soft->pixels);
        return;
    }
    ToriDraw2D_BlitArgbTiledScaledAlpha(
        vp,
        x,
        y,
        w,
        h,
        src,
        src_w,
        src_h,
        origin_x,
        origin_y,
        soft->width,
        soft->layout_w,
        soft->height,
        soft->layout_h,
        alpha,
        soft->pixels);
}

/*
 * The layer: a piece drawn at layout resolution by code that only knows how
 * to write 1:1 -- a rotated sprite, a model widget -- then scaled into the
 * buffer. The region starts as a layout-sized picture of the buffer under it,
 * marked SOFT3D_LAYER_UNDRAWN in each texel's top byte, and only texels a
 * writer replaced the byte of are copied back (the segment's scheme, @see
 * soft3d_segment_begin).
 *
 * The picture is what a writer that BLENDS needs. A model widget is one: a
 * face with alpha blends with the interface under it, as the reference draws
 * it straight into the frame (class144.method4901). The region used to start
 * as a sentinel colour, 0x00FE01FD, and the Stronghold of Security doors'
 * chatheads -- door_chathead fades their glow faces to 100..255 alpha --
 * drew that magenta through the glow on every scaled frame (the phone and
 * tablet layouts), 2026-11-15.
 */
#define SOFT3D_LAYER_UNDRAWN 0x01u

static int*
soft3d_layer_begin(struct ToriPlatform_Renderer_Soft3D* soft, int x0, int y0, int x1, int y1)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* scratch;
    size_t n;

    assert(soft);
    assert(soft->scratch);
    scratch = soft->scratch;
    assert(!scratch->layer_open);
    if( !soft->scaled )
        return soft->pixels;

    if( x0 < 0 )
        x0 = 0;
    if( y0 < 0 )
        y0 = 0;
    if( x1 > soft->layout_w )
        x1 = soft->layout_w;
    if( y1 > soft->layout_h )
        y1 = soft->layout_h;
    if( x1 < x0 )
        x1 = x0;
    if( y1 < y0 )
        y1 = y0;

    n = (size_t)soft->layout_w * (size_t)soft->layout_h;
    if( n > scratch->layer_cap )
    {
        int* grown = (int*)ToriMem_Realloc(ToriMem_Render(), scratch->layer, n * sizeof(int));
        assert(grown);
        scratch->layer = grown;
        scratch->layer_cap = n;
    }
    /* Sampled at each layout texel's centre, as the segment samples it. */
    for( int y = y0; y < y1; y++ )
    {
        int const by = (int)(((long long)y * 2 + 1) * soft->height / (2LL * soft->layout_h));
        int const* src = soft->pixels + (size_t)by * (size_t)soft->stride;
        int* row = scratch->layer + (size_t)y * (size_t)soft->layout_w;
        for( int x = x0; x < x1; x++ )
        {
            unsigned const under =
                (unsigned)src[((long long)x * 2 + 1) * soft->width / (2LL * soft->layout_w)];
            row[x] = (int)((under & 0xFFFFFFu) | (SOFT3D_LAYER_UNDRAWN << 24));
        }
    }

    scratch->layer_open = 1;
    scratch->layer_x0 = x0;
    scratch->layer_y0 = y0;
    scratch->layer_x1 = x1;
    scratch->layer_y1 = y1;
    scratch->layer_saved_pixels = soft->pixels;
    scratch->layer_saved_width = soft->width;
    scratch->layer_saved_height = soft->height;
    scratch->layer_saved_stride = soft->stride;
    /* Unscaled while it is open: the writer sees a layout-sized buffer. */
    soft->pixels = scratch->layer;
    soft->width = soft->layout_w;
    soft->height = soft->layout_h;
    soft->stride = soft->layout_w;
    soft->scaled = false;
    ToriDraw2D_FontSetOutputScale(1, 1, 1, 1);
    return scratch->layer;
}

static void
soft3d_layer_end(struct ToriPlatform_Renderer_Soft3D* soft)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* scratch;
    int bx0, by0, bx1, by1;

    assert(soft);
    assert(soft->scratch);
    scratch = soft->scratch;
    if( !scratch->layer_open )
        return;
    scratch->layer_open = 0;
    soft->pixels = scratch->layer_saved_pixels;
    soft->width = scratch->layer_saved_width;
    soft->height = scratch->layer_saved_height;
    soft->stride = scratch->layer_saved_stride;
    soft->scaled = true;
    ToriDraw2D_FontSetOutputScale(soft->width, soft->layout_w, soft->height, soft->layout_h);

    /* Composite only what was written. A layer can be far larger than its
     * content (a model widget's spans its whole enclosing clip), and the
     * composite below is paid in OUTPUT pixels while this scan is paid in
     * layout pixels. */
    {
        int wx0 = scratch->layer_x1;
        int wy0 = scratch->layer_y1;
        int wx1 = scratch->layer_x0;
        int wy1 = scratch->layer_y0;
        for( int y = scratch->layer_y0; y < scratch->layer_y1; y++ )
        {
            int const* row = scratch->layer + (size_t)y * (size_t)soft->layout_w;
            for( int x = scratch->layer_x0; x < scratch->layer_x1; x++ )
            {
                if( ((unsigned)row[x] >> 24) == SOFT3D_LAYER_UNDRAWN )
                    continue;
                if( x < wx0 )
                    wx0 = x;
                if( x >= wx1 )
                    wx1 = x + 1;
                if( y < wy0 )
                    wy0 = y;
                wy1 = y + 1;
            }
        }
        if( wx0 >= wx1 || wy0 >= wy1 )
            return;
        bx0 = soft3d_mx(soft, wx0);
        by0 = soft3d_my(soft, wy0);
        bx1 = soft3d_mx(soft, wx1);
        by1 = soft3d_my(soft, wy1);
    }
    if( bx1 > soft->width )
        bx1 = soft->width;
    if( by1 > soft->height )
        by1 = soft->height;
    if( bx0 >= bx1 || by0 >= by1 )
        return;

    {
        int const columns = bx1 - bx0;
        int* lx = ToriMem_Alloc(ToriMem_Frame(), (size_t)columns * sizeof(int));
        for( int x = 0; x < columns; x++ )
            lx[x] = soft3d_owner(bx0 + x, soft->width, soft->layout_w);
        for( int y = by0; y < by1; y++ )
        {
            int const ly = soft3d_owner(y, soft->height, soft->layout_h);
            int const* srow = scratch->layer + (size_t)ly * (size_t)soft->layout_w;
            int* drow = soft->pixels + (size_t)y * (size_t)soft->stride;
            for( int x = 0; x < columns; x++ )
            {
                int const v = srow[lx[x]];
                if( ((unsigned)v >> 24) != SOFT3D_LAYER_UNDRAWN )
                    drow[bx0 + x] = v;
            }
        }
        ToriMem_Free(ToriMem_Frame(), lx);
    }
}

static void
soft3d_draw_sprite(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_Sprite const* cmd)
{
    struct ToriDraw_Sprite** sprites;
    int count = 0;
    struct ToriDraw_Sprite* spr;
    struct ToriDraw_ViewPort vp;
    int atlas;
    int nominal_w;
    int nominal_h;
    int sw;
    int sh;
    int ox;
    int oy;
    size_t pixel_count;
    uint32_t* spr_px;
    int alpha;
    int angle_2d;
    int pre_rot_sw;
    int pre_rot_sh;
    int pre_rot_ox;
    int pre_rot_oy;

    assert(soft);
    assert(cmd);
    assert(soft->scene);

    if( cmd->scene_id <= 0 )
        return;
    sprites = ToriDraw_SceneSpriteGet(soft->scene, cmd->scene_id, &count);
    if( !sprites || count <= 0 )
        return;
    atlas = cmd->atlas_index;
    if( atlas < 0 || atlas >= count )
        atlas = 0;
    spr = sprites[atlas];
    if( !spr || !spr->pixels_argb || spr->width <= 0 || spr->height <= 0 )
        return;

    /* Chrome rotated by camera yaw (compass, minimap, scrollbar arrows): inverse-map
     * the destination box through the anchor pair instead of growing a pixel buffer.
     * Units here are 0..2047, not the IF3 spriteAngle scale used further down.
     * The rotator writes opaque pixels 1:1, so a scaled frame draws it into the
     * layer over its own box and scales that. */
    if( cmd->rotated )
    {
        struct ToriDraw_Sprite* mask_spr = NULL;
        int const box_w = cmd->w > 0 ? cmd->w : spr->width;
        int const box_h = cmd->h > 0 ? cmd->h : spr->height;
        bool const layered = soft->scaled;
        if( layered )
            (void)soft3d_layer_begin(soft, cmd->x, cmd->y, cmd->x + box_w, cmd->y + box_h);
        vp = viewport_from_scissor(
            soft, cmd->scissor_x, cmd->scissor_y, cmd->scissor_w, cmd->scissor_h);
        if( cmd->mask_scene_id > 0 )
        {
            int mask_count = 0;
            struct ToriDraw_Sprite** mask_sprites =
                ToriDraw_SceneSpriteGet(soft->scene, cmd->mask_scene_id, &mask_count);
            if( mask_sprites && cmd->mask_atlas_index >= 0 && cmd->mask_atlas_index < mask_count )
                mask_spr = mask_sprites[cmd->mask_atlas_index];
        }
        if( mask_spr && mask_spr->pixels_argb )
            ToriDraw2D_BlitSpriteRotatedMaskedEx(
                spr,
                mask_spr,
                cmd->mask_keep_opaque,
                &vp,
                cmd->x,
                cmd->y,
                cmd->w > 0 ? cmd->w : spr->width,
                cmd->h > 0 ? cmd->h : spr->height,
                cmd->dst_anchor_x,
                cmd->dst_anchor_y,
                cmd->src_anchor_x,
                cmd->src_anchor_y,
                cmd->rotation_r2pi2048,
                soft->pixels);
        else
            ToriDraw2D_BlitSpriteRotatedEx(
                spr,
                &vp,
                cmd->x,
                cmd->y,
                cmd->w > 0 ? cmd->w : spr->width,
                cmd->h > 0 ? cmd->h : spr->height,
                cmd->dst_anchor_x,
                cmd->dst_anchor_y,
                cmd->src_anchor_x,
                cmd->src_anchor_y,
                cmd->rotation_r2pi2048,
                soft->pixels);
        /* The writer clipped to the scissor, so what it did not write stays
         * empty and is not copied. */
        if( layered )
            soft3d_layer_end(soft);
        return;
    }

    vp =
        viewport_from_scissor(soft, cmd->scissor_x, cmd->scissor_y, cmd->scissor_w, cmd->scissor_h);

    nominal_w = spr->width;
    nominal_h = spr->height;
    sw = nominal_w;
    sh = nominal_h;
    ox = spr->crop_x;
    oy = spr->crop_y;
    pixel_count = (size_t)sw * (size_t)sh;

    /*
     * Fast path: no command below mutates pixels, so blit the scene's cached
     * sprite directly instead of cloning it.
     *
     * The general path allocates and copies the whole image up to four times
     * per sprite per frame (clone, flip, clamp-to-nominal, rotate). At rev230
     * gameframe sprite counts that clone traffic — and the calloc inside
     * soft3d_clamp_to_nominal in particular — was a top frame-time cost, and
     * every one of those copies is the identity when the sprite is drawn
     * plain, which is the overwhelmingly common case.
     */
    if( cmd->outline <= 0 && cmd->graphic_shadow == 0 && !cmd->flip_h && !cmd->flip_v &&
        cmd->sprite_angle_r2pi65536 == 0 )
    {
        alpha = 255 - cmd->trans;
        if( alpha < 0 )
            alpha = 0;
        else if( alpha > 255 )
            alpha = 255;

        if( cmd->tiled )
        {
            soft3d_blit_tiled_alpha(
                soft,
                &vp,
                cmd->x,
                cmd->y,
                cmd->w,
                cmd->h,
                spr->pixels_argb,
                sw,
                sh,
                cmd->x + ox,
                cmd->y + oy,
                alpha);
            return;
        }
        if( !cmd->if3 )
        {
            soft3d_dbg_sprite_census_note(spr, sw * sh);
            soft3d_blit_alpha(soft, &vp, cmd->x + ox, cmd->y + oy, spr->pixels_argb, sw, sh, alpha);
            return;
        }
        /* if3 scales the *nominal* box, so a crop offset is only skippable when
         * the sprite already sits at that box's origin — otherwise the offset
         * would have to scale with it and the general path has to run. */
        if( ox == 0 && oy == 0 )
        {
            int draw_w = cmd->w > 0 ? cmd->w : sw;
            int draw_h = cmd->h > 0 ? cmd->h : sh;
            soft3d_blit_scaled_alpha(
                soft, &vp, cmd->x, cmd->y, draw_w, draw_h, spr->pixels_argb, sw, sh, alpha);
            return;
        }
    }

    /*
     * Outlined/shadowed icons with no further pixel mutation: serve from the
     * renderer-lifetime LRU so idle chrome stops calloc/freeing every frame.
     */
    if( (cmd->outline > 0 || cmd->graphic_shadow != 0) && cmd->trans <= 0 && !cmd->flip_h &&
        !cmd->flip_v && cmd->sprite_angle_r2pi65536 == 0 && !cmd->tiled )
    {
        int cw = 0;
        int ch = 0;
        uint32_t* cached = soft3d_outline_cache_get(
            soft,
            cmd->scene_id,
            atlas,
            spr->pixels_argb,
            sw,
            sh,
            cmd->outline,
            cmd->graphic_shadow,
            &cw,
            &ch);
        if( cached )
        {
            int cox = ox;
            int coy = oy;
            if( cmd->if3 )
            {
                int draw_w = cmd->w > 0 ? cmd->w : nominal_w;
                int draw_h = cmd->h > 0 ? cmd->h : nominal_h;
                /* Outline is now same-size as the source (deob method9420);
                 * no pad offset to compensate. */
                if( cox == 0 && coy == 0 && cw == nominal_w && ch == nominal_h )
                {
                    soft3d_blit_scaled_alpha(
                        soft, &vp, cmd->x, cmd->y, draw_w, draw_h, cached, cw, ch, 255);
                    return;
                }
            }
            else
            {
                soft3d_blit_alpha(soft, &vp, cmd->x + cox, cmd->y + coy, cached, cw, ch, 255);
                return;
            }
        }
    }

    /* lib:toridraw: ToriDraw_SpriteTransformPixels may free this buffer and
     * hand back its own, so every buffer on this path is toridraw's. */
    spr_px = TORIDRAW_MALLOC(pixel_count * sizeof(uint32_t));
    assert(spr_px);
    memcpy(spr_px, spr->pixels_argb, pixel_count * sizeof(uint32_t));

    if( cmd->outline > 0 || cmd->graphic_shadow != 0 )
    {
        int sw2 = 0;
        int sh2 = 0;
        uint32_t* cached = soft3d_outline_cache_get(
            soft,
            cmd->scene_id,
            atlas,
            spr->pixels_argb,
            nominal_w,
            nominal_h,
            cmd->outline,
            cmd->graphic_shadow,
            &sw2,
            &sh2);
        if( cached )
        {
            size_t n = (size_t)sw2 * (size_t)sh2;
            uint32_t* copy = TORIDRAW_MALLOC(n * sizeof(uint32_t));
            assert(copy);
            memcpy(copy, cached, n * sizeof(uint32_t));
            TORIDRAW_FREE(spr_px);
            spr_px = copy;
            sw = sw2;
            sh = sh2;
        }
    }

    alpha = 255 - cmd->trans;
    if( alpha < 0 )
        alpha = 0;
    else if( alpha > 255 )
        alpha = 255;
    soft3d_scale_pixel_alpha(spr_px, (size_t)sw * (size_t)sh, alpha);

    angle_2d = cmd->sprite_angle_r2pi65536;
    pre_rot_sw = sw;
    pre_rot_sh = sh;
    pre_rot_ox = ox;
    pre_rot_oy = oy;

    if( cmd->if3 && !cmd->tiled )
    {
        ToriDraw_SpriteTransformPixels(&spr_px, &sw, &sh, cmd->flip_h, cmd->flip_v, 0);

        /* Identity when the sprite already fills its nominal box at the origin;
         * skipping it drops a full-image calloc+copy from the general path too
         * (a flipped or translucent sprite still usually needs no clamp). */
        if( ox != 0 || oy != 0 || sw != nominal_w || sh != nominal_h )
        {
            uint32_t* clamped =
                soft3d_clamp_to_nominal(soft, spr_px, sw, sh, ox, oy, nominal_w, nominal_h);
            if( clamped )
            {
                /* clamp writes into the renderer scratch — copy out so the
                 * later TransformPixels free stays well-defined. */
                size_t n = (size_t)nominal_w * (size_t)nominal_h;
                uint32_t* owned = TORIDRAW_MALLOC(n * sizeof(uint32_t));
                assert(owned);
                memcpy(owned, clamped, n * sizeof(uint32_t));
                TORIDRAW_FREE(spr_px);
                spr_px = owned;
                sw = nominal_w;
                sh = nominal_h;
                ox = 0;
                oy = 0;
            }
        }

        {
            int const unrot_w = sw;
            int const unrot_h = sh;
            int const box_w = cmd->w > 0 ? cmd->w : unrot_w;
            int const box_h = cmd->h > 0 ? cmd->h : unrot_h;
            int draw_x = cmd->x;
            int draw_y = cmd->y;
            int draw_w = box_w;
            int draw_h = box_h;

            ToriDraw_SpriteTransformPixels(&spr_px, &sw, &sh, 0, 0, angle_2d);

            /* Rotation grows the buffer past the nominal box (a square turned
             * 45 degrees needs sqrt(2) times the room). Scale by the *box*
             * ratio, not the rotated one, and keep the result centred on the
             * box: scale-then-rotate, so a spinning icon holds its size
             * instead of pumping smaller as it turns. */
            if( angle_2d != 0 && unrot_w > 0 && unrot_h > 0 )
            {
                draw_w = sw * box_w / unrot_w;
                draw_h = sh * box_h / unrot_h;
                draw_x = cmd->x + (box_w - draw_w) / 2;
                draw_y = cmd->y + (box_h - draw_h) / 2;
            }
            soft3d_blit_scaled_alpha(soft, &vp, draw_x, draw_y, draw_w, draw_h, spr_px, sw, sh, 255);
        }
    }
    else
    {
        ToriDraw_SpriteTransformPixels(&spr_px, &sw, &sh, cmd->flip_h, cmd->flip_v, angle_2d);

        if( cmd->tiled )
        {
            soft3d_blit_tiled_alpha(
                soft, &vp, cmd->x, cmd->y, cmd->w, cmd->h, spr_px, sw, sh, cmd->x + ox, cmd->y + oy,
                255);
        }
        else
        {
            int draw_x = cmd->x + ox;
            int draw_y = cmd->y + oy;
            if( angle_2d != 0 )
            {
                int center_x = cmd->x + pre_rot_ox + pre_rot_sw / 2;
                int center_y = cmd->y + pre_rot_oy + pre_rot_sh / 2;
                draw_x = center_x - sw / 2;
                draw_y = center_y - sh / 2;
            }
            soft3d_blit_alpha(soft, &vp, draw_x, draw_y, spr_px, sw, sh, 255);
        }
    }

    TORIDRAW_FREE(spr_px);
}

static void
soft3d_draw_font(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_Font const* cmd)
{
    struct ToriDraw_Font* font;
    struct ToriDraw_ViewPort vp;

    assert(soft);
    assert(cmd);
    if( cmd->font_id < 0 || !cmd->text )
        return;
    font = ToriDraw_SceneFontGet(soft->scene, cmd->font_id);
    if( !font )
        return;

    vp =
        viewport_from_scissor(soft, cmd->scissor_x, cmd->scissor_y, cmd->scissor_w, cmd->scissor_h);
    /* Plain is a baseline line (the chrome's), never a laid-out box. */
    assert(!cmd->plain || cmd->baseline);
    if( cmd->baseline && cmd->plain )
    {
        /* The chrome's text: every byte a glyph (ToriDraw2D_DrawStringPlain). */
        (void)ToriDraw2D_DrawStringPlain(
            font, &vp, cmd->x, cmd->y, cmd->text, cmd->color, cmd->center != 0, cmd->shadowed, soft->pixels);
        return;
    }
    if( cmd->baseline )
    {
        /* Baseline text (world overlays like hitsplats): y is the text bottom,
         * matching reference PixFont.drawString/centreString. Box alignment
         * (y_align, w/h) does not apply. */
        (void)ToriDraw2D_DrawString(
            font,
            &vp,
            cmd->x,
            cmd->y,
            cmd->text,
            cmd->color,
            cmd->center != 0,
            cmd->shadowed,
            soft->pixels);
        return;
    }
    (void)ToriDraw2D_DrawStringBox(
        font,
        &vp,
        cmd->x,
        cmd->y,
        cmd->w,
        cmd->h,
        cmd->text,
        cmd->color,
        cmd->center,
        cmd->y_align,
        cmd->line_height,
        cmd->shadowed,
        soft->pixels);
}

static void
soft3d_draw_fill_rect(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_FillRect const* cmd)
{
    struct ToriDraw_ViewPort vp;
    int x0;
    int y0;
    int x1;
    int y1;

    assert(soft);
    assert(cmd);
    vp =
        viewport_from_scissor(soft, cmd->scissor_x, cmd->scissor_y, cmd->scissor_w, cmd->scissor_h);
    x0 = soft3d_mx(soft, cmd->x);
    y0 = soft3d_my(soft, cmd->y);
    x1 = soft3d_mx(soft, (long long)cmd->x + cmd->w);
    y1 = soft3d_my(soft, (long long)cmd->y + cmd->h);
    if( cmd->filled )
        ToriDraw2D_FillRect(&vp, x0, y0, x1, y1, cmd->argb, soft->pixels);
    else if( !soft->scaled )
        ToriDraw2D_DrawRectOutline(&vp, x0, y0, x1, y1, cmd->argb, soft->pixels);
    else if( cmd->w > 0 && cmd->h > 0 )
    {
        /* The outline is one LAYOUT pixel: each edge is that pixel's strip. */
        int const inner_x0 = soft3d_mx(soft, (long long)cmd->x + 1);
        int const inner_y0 = soft3d_my(soft, (long long)cmd->y + 1);
        int const inner_x1 = soft3d_mx(soft, (long long)cmd->x + cmd->w - 1);
        int const inner_y1 = soft3d_my(soft, (long long)cmd->y + cmd->h - 1);
        ToriDraw2D_FillRect(&vp, x0, y0, x1, inner_y0, cmd->argb, soft->pixels);
        if( inner_y1 > inner_y0 )
        {
            ToriDraw2D_FillRect(&vp, x0, inner_y1, x1, y1, cmd->argb, soft->pixels);
            ToriDraw2D_FillRect(&vp, x0, inner_y0, inner_x0, inner_y1, cmd->argb, soft->pixels);
            ToriDraw2D_FillRect(&vp, inner_x1, inner_y0, x1, inner_y1, cmd->argb, soft->pixels);
        }
    }
}

static void
soft3d_draw_clear_rect(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_ClearRect const* cmd)
{
    struct ToriDraw_ViewPort vp;
    int x0;
    int y0;
    int x1;
    int y1;

    assert(soft);
    assert(cmd);
    vp = viewport_from_scissor(
        soft, 0, 0, soft->scaled ? soft->layout_w : soft->width, soft->scaled ? soft->layout_h : soft->height);
    x0 = soft3d_mx(soft, cmd->x);
    y0 = soft3d_my(soft, cmd->y);
    x1 = soft3d_mx(soft, (long long)cmd->x + cmd->w);
    y1 = soft3d_my(soft, (long long)cmd->y + cmd->h);
    ToriDraw2D_FillRect(&vp, x0, y0, x1, y1, TORIRS_SOFT3D_BG, soft->pixels);
}

/* The world's rectangle, black; after its pass. */
static void
soft3d_black_world(struct ToriPlatform_Renderer_Soft3D* soft)
{
    struct ToriDraw_ViewPort const* const world = &soft->view_port_3d;
    struct ToriDraw_ViewPort vp;

    assert(soft);
    assert(!soft->half_pass);
    vp = viewport_from_scissor(
        soft, 0, 0, soft->scaled ? soft->layout_w : soft->width, soft->scaled ? soft->layout_h : soft->height);
    ToriDraw2D_FillRect(
        &vp, world->clip_left, world->clip_top, world->clip_right, world->clip_bottom, (int)0xFF000000u, soft->pixels);
}

/* ---- convex polygon ------------------------------------------------------ *
 *
 * The shared decomposition (render/torirs_polygon.c) turns the polygon into
 * horizontal runs; this writes them. Blending is the same alpha the sprite path
 * uses, because a highlight is a wash over what is already drawn -- an opaque
 * fill would hide the very model it is marking.
 */

struct soft3d_span_ctx
{
    struct ToriPlatform_Renderer_Soft3D* soft;
    uint32_t argb;
    int trans;
};

static void
soft3d_polygon_span(
    void* user_data,
    int x,
    int y,
    int count)
{
    struct soft3d_span_ctx* ctx = user_data;
    struct ToriPlatform_Renderer_Soft3D* soft = ctx->soft;
    int* row;
    int alpha;

    if( y < 0 || y >= soft->height || count <= 0 )
        return;
    if( x < 0 )
    {
        count += x;
        x = 0;
    }
    if( x + count > soft->width )
        count = soft->width - x;
    if( count <= 0 )
        return;

    row = soft->pixels + (size_t)y * (size_t)soft->stride + (size_t)x;
    alpha = 255 - (ctx->trans & 0xFF);
    if( alpha >= 255 )
    {
        for( int i = 0; i < count; i++ )
            row[i] = (int)ctx->argb;
        return;
    }
    if( alpha <= 0 )
        return;

    {
        int const sr = (int)((ctx->argb >> 16) & 0xFF);
        int const sg = (int)((ctx->argb >> 8) & 0xFF);
        int const sb = (int)(ctx->argb & 0xFF);
        int const inv = 255 - alpha;
        for( int i = 0; i < count; i++ )
        {
            uint32_t const d = (uint32_t)row[i];
            int const dr = (int)((d >> 16) & 0xFF);
            int const dg = (int)((d >> 8) & 0xFF);
            int const db = (int)(d & 0xFF);
            row[i] = (int)(0xFF000000u | (uint32_t)(((sr * alpha + dr * inv) / 255) << 16) |
                           (uint32_t)(((sg * alpha + dg * inv) / 255) << 8) |
                           (uint32_t)((sb * alpha + db * inv) / 255));
        }
    }
}

static void
soft3d_polygon_end(struct ToriPlatform_Renderer_Soft3D* soft)
{
    struct soft3d_span_ctx ctx;
    int cx;
    int cy;
    int cw;
    int ch;

    assert(soft);
    if( !soft->polygon_open )
        return;
    soft->polygon_open = 0;

    ctx.soft = soft;
    ctx.argb = (uint32_t)soft->polygon.argb;
    ctx.trans = soft->polygon.trans;

    /* In layout pixels, as the command states it; the points were scaled as
     * they arrived and the scissor is scaled here. */
    {
        int const lx = soft->polygon.scissor_w > 0 ? soft->polygon.scissor_x : 0;
        int const ly = soft->polygon.scissor_w > 0 ? soft->polygon.scissor_y : 0;
        int const lw = soft->polygon.scissor_w > 0 ? soft->polygon.scissor_w
                                                   : (soft->scaled ? soft->layout_w : soft->width);
        int const lh = soft->polygon.scissor_h > 0 ? soft->polygon.scissor_h
                                                   : (soft->scaled ? soft->layout_h : soft->height);
        cx = soft3d_mx(soft, lx);
        cy = soft3d_my(soft, ly);
        cw = soft3d_mx(soft, (long long)lx + lw) - cx;
        ch = soft3d_my(soft, (long long)ly + lh) - cy;
    }

    ToriRS_PolygonFillConvex(
        soft->polygon_x,
        soft->polygon_y,
        soft->polygon_count,
        cx,
        cy,
        cw,
        ch,
        soft3d_polygon_span,
        &ctx);
}

static void
soft3d_draw_line(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_Line const* cmd)
{
    struct ToriDraw_ViewPort vp;
    int thickness;
    int x1;
    int y1;
    int x2;
    int y2;

    assert(soft);
    assert(cmd);
    vp =
        viewport_from_scissor(soft, cmd->scissor_x, cmd->scissor_y, cmd->scissor_w, cmd->scissor_h);
    thickness = cmd->line_width > 0 ? cmd->line_width : 1;

    if( cmd->line_direction )
    {
        x1 = cmd->x;
        y1 = cmd->y + cmd->h;
        x2 = cmd->x + cmd->w;
        y2 = cmd->y;
    }
    else
    {
        x1 = cmd->x;
        y1 = cmd->y;
        x2 = cmd->x + cmd->w;
        y2 = cmd->y + cmd->h;
    }

    if( soft->scaled )
    {
        x1 = soft3d_mx(soft, x1);
        y1 = soft3d_my(soft, y1);
        x2 = soft3d_mx(soft, x2);
        y2 = soft3d_my(soft, y2);
        thickness = (int)((long long)thickness * soft->height / soft->layout_h);
        if( thickness < 1 )
            thickness = 1;
    }
    ToriDraw2D_DrawLine(&vp, x1, y1, x2, y2, thickness, cmd->argb, soft->pixels);
}

static void
soft3d_segment_begin(struct ToriPlatform_Renderer_Soft3D* soft);

static void
soft3d_segment_end(struct ToriPlatform_Renderer_Soft3D* soft);

static void
soft3d_draw_model_widget(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_ModelWidget const* cmd)
{
    int draw_x = 0;
    int draw_y = 0;
    int out_w = 0;
    int out_h = 0;

    assert(soft);
    assert(cmd);
    if( !ToriDraw_ModelKindIsFull(cmd->model.kind) || !cmd->model.u.model.model )
        return;

    /* The widget raster writes opaque pixels 1:1 at layout resolution; a
     * scaled frame draws it into the layer over the SCISSOR, not the widget
     * box. A model overflows its box by design -- the 2004 character designer
     * centres a 168px-tall player on a box that holds only its legs, and the
     * reference clips it to the enclosing layer alone. A box-sized layer cut
     * off everything above the box, on this renderer only: the unscaled path
     * and GL3 both clip to the scissor. */
    bool const layered = soft->scaled;
    if( layered )
        (void)soft3d_layer_begin(
            soft,
            cmd->scissor_x,
            cmd->scissor_y,
            cmd->scissor_x + cmd->scissor_w,
            cmd->scissor_y + cmd->scissor_h);

    (void)ToriDraw_RenderModelExtentsAtWidget(
        soft->scene,
        cmd->model,
        cmd->model_zoom > 0 ? cmd->model_zoom : 2000,
        cmd->model_xan,
        cmd->model_yan,
        cmd->model_zan,
        cmd->model_x_offset,
        cmd->model_y_offset,
        cmd->model_center_y,
        cmd->model_orthog != 0,
        cmd->model_fixed_zoom != 0,
        (toripixel_t*)soft->pixels,
        soft->stride,
        soft->width,
        soft->height,
        cmd->x,
        cmd->y,
        cmd->w,
        cmd->h,
        cmd->scissor_x,
        cmd->scissor_y,
        cmd->scissor_x + cmd->scissor_w,
        cmd->scissor_y + cmd->scissor_h,
        &draw_x,
        &draw_y,
        &out_w,
        &out_h);
    if( layered )
        soft3d_layer_end(soft);
}

/*
 * Keep a depth-world model for the translucent pass, with the camera-space
 * depth of its origin, if it has face alpha.
 *
 * Called once the model is projected and visible: the depth is the one the
 * projection just left on the scene, and the pose -- which may be what gave
 * the model its alphas -- is already applied. Tiles too: a tile's translucent
 * faces are dropped by the opaque table like any other model's, so they have
 * to come back here.
 */
static void
soft3d_depth_record_translucent(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_Model const* cmd)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* const scratch = soft->scratch;
    struct Soft3DDepthTranslucent* held;

    assert(ToriDraw_ModelKindIsFull(cmd->model.kind));
    if( !ToriDraw_ModelRead(cmd->model)->face_alphas )
        return;

    if( scratch->depth_translucent_count == scratch->depth_translucent_cap )
    {
        int const cap = scratch->depth_translucent_cap ? scratch->depth_translucent_cap * 2 : 256;
        struct Soft3DDepthTranslucent* grown = ToriMem_Realloc(
            ToriMem_Render(), scratch->depth_translucent, (size_t)cap * sizeof(*grown));

        assert(grown);
        scratch->depth_translucent = grown;
        scratch->depth_translucent_cap = cap;
    }
    held = &scratch->depth_translucent[scratch->depth_translucent_count];
    held->cmd = *cmd;
    held->depth = soft->scene->projected_vertex.z;
    held->order = scratch->depth_translucent_count;
    scratch->depth_translucent_count++;
}

/* Back to front: the larger depth first, and arrival order at one depth. */
static int
soft3d_depth_translucent_cmp(
    const void* a,
    const void* b)
{
    const struct Soft3DDepthTranslucent* const x = a;
    const struct Soft3DDepthTranslucent* const y = b;

    if( x->depth != y->depth )
        return x->depth > y->depth ? -1 : 1;
    return x->order < y->order ? -1 : (x->order > y->order ? 1 : 0);
}

static void
soft3d_draw_model(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_Model const* cmd);

/*
 * The depth world's translucent pass: the models the pass held, back to front,
 * through the translucent table -- the painter's order over just the faces
 * that blend, against the depths every opaque face of the pass wrote.
 */
static void
soft3d_depth_translucent_pass(struct ToriPlatform_Renderer_Soft3D* soft)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* const scratch = soft->scratch;

    qsort(
        scratch->depth_translucent,
        (size_t)scratch->depth_translucent_count,
        sizeof(*scratch->depth_translucent),
        soft3d_depth_translucent_cmp);
    soft->translucent_pass = true;
    for( int i = 0; i < scratch->depth_translucent_count; i++ )
        soft3d_draw_model(soft, &scratch->depth_translucent[i].cmd);
    soft->translucent_pass = false;
    scratch->depth_translucent_count = 0;
}

/* ---- The painter's frame kernel ----------------------------------------- *
 *
 * The one ToriDraw recommends for the threads there are to draw with
 * (ToriDraw_KernelGetSoftwareForWorkers), unless the environment names another:
 * TORIRS_SOFT3D_FRAME=models|reverse|bands|sheets. The picture
 * is one and the same; toridraw_frame_kernel.h says how they differ.
 */

/* The painter's table with the named frame kernel, or NULL for a name that is none. */
static const struct ToriDraw_Kernel*
soft3d_painter_kernel_by_name(char const* name, size_t length)
{
    assert(name);
    if( length == 6 && memcmp(name, "models", 6) == 0 )
        return ToriDraw_KernelGetStock();
    if( length == 7 && memcmp(name, "reverse", 7) == 0 )
        return ToriDraw_KernelGetSoftwareReverse();
    if( length == 5 && memcmp(name, "bands", 5) == 0 )
        return ToriDraw_KernelGetSoftwareBands();
    if( length == 6 && memcmp(name, "sheets", 6) == 0 )
        return ToriDraw_KernelGetSoftwareSheets();
    return NULL;
}

/* The painter's world's table. Compatibility and the segment walk draw another
 * picture, which only the stock table has; neither is a frame kernel's to replace. */
static const struct ToriDraw_Kernel*
soft3d_painter_kernel(struct ToriPlatform_Renderer_Soft3D_Scratch const* scratch)
{
    static char const* name;
    static bool asked;
    const struct ToriDraw_Kernel* named;

    if( !asked )
    {
        asked = true;
        name = getenv("TORIRS_SOFT3D_FRAME");
        if( name && !soft3d_painter_kernel_by_name(name, strlen(name)) )
        {
            TORIRS_REPORT(
                "soft3d: TORIRS_SOFT3D_FRAME=%s is not one of models, reverse, bands, sheets\n", name);
            name = NULL;
        }
    }
    /* A probe that watches single models needs them drawn one at a time. */
    if( soft3d_dbg_needs_models() )
        return ToriDraw_KernelGetStock();
    if( !name )
        return ToriDraw_KernelGetSoftwareForWorkers(scratch->workers.count);
    if( ToriDraw_RasterGetCompat() || ToriDraw_RasterGetSegment() )
        return ToriDraw_KernelGetStock();
    named = soft3d_painter_kernel_by_name(name, strlen(name));
    assert(named);
    return named;
}

/* The table this frame's opaque world draws through. */
static const struct ToriDraw_Kernel*
soft3d_world_kernel(struct ToriPlatform_Renderer_Soft3D const* soft)
{
    if( !soft->depth && !soft->rszbuffer && ToriDraw_FrameAbEnabled() )
        return &soft->kernel_ab[ToriDraw_FrameAbArm()];
    return soft->kernel;
}

/*
 * Keep a model for a frame kernel that needs the whole frame.
 *
 * The model stands in its pose until the frame ends: a pose is the element's own, and
 * a frame hands an element over once (torirs_frame.c, "The one place a frame poses a
 * model"). A flattened deck model is the frame's own too. The pick cannot wait: the
 * frame kernel never projects a hidden model, and what is hidden from the eye is not
 * hidden from the menu.
 */
static void
soft3d_world_record(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_Model const* cmd,
    const struct ToriDraw_Kernel* kernel)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* const scratch = soft->scratch;

    if( soft->pick_enabled )
    {
        int const point[2] = { soft->pick_mouse_x, soft->pick_mouse_y };

        ToriRS_PickHitsTestModel(
            &soft->pick_hits, soft->scene, cmd, &soft->view_port_3d, &soft->camera_3d, point, kernel);
    }
    if( cmd->pick_only )
        return;
    if( scratch->world_model_count == 0 && soft3d_dbg_frame_check_armed() )
        soft3d_dbg_frame_check_begin(soft);
    if( scratch->world_model_count == scratch->world_model_cap )
    {
        /* By a quarter: a view holds from a few hundred models to some 1,500, and the
         * list stays as long as the longest one was. */
        int const cap = scratch->world_model_cap + scratch->world_model_cap / 4 + 256;
        struct ToriDraw_FrameModel* const grown = ToriMem_Realloc(
            ToriMem_Render(), scratch->world_models, (size_t)cap * sizeof(*grown));

        assert(grown);
        scratch->world_models = grown;
        scratch->world_model_cap = cap;
    }
    scratch->world_models[scratch->world_model_count].handle = cmd->model;
    scratch->world_models[scratch->world_model_count].position = cmd->position;
    scratch->world_model_count++;
}

/*
 * Draw the kept models. At END_3D, and in the middle of a pass whenever something that
 * is no model is about to be drawn: a tile mark lies between the ground under it and
 * whatever stands on it, so what came before it has to be in the picture and what
 * comes after goes over it. The next model starts a list of its own.
 */
static void
soft3d_world_draw(struct ToriPlatform_Renderer_Soft3D* soft)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* const scratch = soft->scratch;
    struct ToriDraw_Frame frame;

    if( scratch->world_model_count == 0 )
        return;
    /* ABLATION (TORIRS_ABL_NORASTER): everything decided, no pixels written. */
    if( soft3d_dbg_abl_noraster() )
    {
        scratch->world_model_count = 0;
        return;
    }
    if( !scratch->frame_state )
        scratch->frame_state = ToriDraw_FrameStateNew(&scratch->workers);
    memset(&frame, 0, sizeof(frame));
    frame.models = scratch->world_models;
    frame.model_count = scratch->world_model_count;
    frame.scene = soft->scene;
    frame.view_port = &soft->view_port_3d;
    frame.camera = &soft->camera_3d;
    frame.pixels = (toripixel_t*)soft->pixels;
    if( soft3d_dbg_frame_check_armed() )
        frame.pixels = (toripixel_t*)g_soft3d_frame_check.pixels;
    ToriDraw_RenderFrame(scratch->frame_state, &frame, soft3d_world_kernel(soft));
    if( soft3d_dbg_frame_check_armed() )
        soft3d_dbg_frame_check_end(soft, frame.model_count);
    scratch->world_model_count = 0;
}

static void
soft3d_draw_model(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_Model const* cmd)
{
    struct ToriDraw_Position position;
    int cull;
    const struct ToriDraw_Kernel* kernel;

    assert(soft);
    assert(cmd);
    if( !soft->has_3d )
        return;
    kernel = soft->translucent_pass ? soft->kernel_translucent : soft3d_world_kernel(soft);
    if( cmd->model.kind == TORIDRAWMK_NONE )
        return;

    /* ABLATION (TORIRS_ABL_NOMODELS): the whole 3D pass, deleted. */
    if( soft3d_dbg_abl_nomodels() )
        return;

    if( kernel->frame->flags & TORIDRAW_FRAME_KERNEL_FLAG_WHOLE_FRAME )
    {
        soft3d_world_record(soft, cmd, kernel);
        if( soft3d_dbg_frame_check_armed() && !cmd->pick_only )
            soft3d_dbg_frame_check_model(soft, cmd);
        return;
    }

    position = cmd->position;
    cull = ToriDraw_RenderModel1ProjectWithTable(
        cmd->model, soft->scene, &position, &soft->view_port_3d, &soft->camera_3d, kernel);
    soft3d_dbg_draw_trace_cull(cmd, &position, (int)cull);
    if( cull != TORIDRAW_CULL_VISIBLE )
    {
        return;
    }

    /* Hittest before the face sort: the scene scratch holds this model's
     * projection only until the next model projects, and a model whose faces
     * all sort away must still pick. */
    if( soft->pick_enabled && !soft->translucent_pass && cmd->pickable && cmd->element_id >= 0 )
    {
        bool hit;
        if( cmd->pick_aabb )
            hit = ToriDraw_ProjectedModelBoxHitTest(soft->scene, cmd->model, &soft->view_port_3d, soft->pick_mouse_x, soft->pick_mouse_y);
        else if( cmd->pick_terrain )
            hit = ToriDraw_ProjectedTileMouseHitTest(
                soft->scene,
                cmd->model,
                &soft->view_port_3d,
                soft->pick_mouse_x,
                soft->pick_mouse_y);
        else
            hit = ToriDraw_ProjectedModelMouseHitTest(
                soft->scene,
                cmd->model,
                &soft->view_port_3d,
                soft->pick_mouse_x,
                soft->pick_mouse_y);

        if( hit )
            ToriRS_PickHitsAdd(
                &soft->pick_hits,
                cmd->element_id,
                cmd->pick_terrain,
                cmd->pick_tile_x,
                cmd->pick_tile_z,
                cmd->pick_tile_level,
                cmd->pick_view);
    }

    if( cmd->pick_only )
        return;

    if( soft->depth && !soft->translucent_pass )
        soft3d_depth_record_translucent(soft, cmd);

    /* The depth table resolves faces per pixel and culls its own back faces,
     * so stage 2 does not run for it -- ToriDraw_RenderModelWithTable's rule. */
    if( kernel->raster->flags & TORIDRAW_RASTER_KERNEL_FLAG_NEEDS_FACE_SORTING )
    {
        int sorted = 0;
        /* Whether this leaves the batched walk's y-ordered stash behind is
         * the TABLE's answer, not ours -- and it has to be, because the arm
         * we hold changes under TORIDRAW_RASTER_SCANLINE and the frame A/B,
         * and only the branching kernel has a door that reads the stash. */
        sorted = ToriDraw_RenderModel2SortFacesWithTable(cmd->model, soft->scene, kernel);
        soft3d_dbg_draw_trace_sorted(cmd, sorted);
        /* Counted after the sort, not before: a model that survives both culls
         * has already paid its whole per-vertex projection by this point, so
         * `sorted <= 0` is work spent for no pixels and wants its own name. */
        if( sorted <= 0 )
        {
            return;
        }
    }
    /* ABLATION (TORIRS_ABL_NORASTER): everything decided, no pixels written. */
    if( soft3d_dbg_abl_noraster() )
        return;

    ToriDraw_RenderModel3RasterWithTable(
        soft->scene, &soft->view_port_3d, &soft->camera_3d, soft->pixels, kernel);
}

/*
 * The world at the buffer's resolution: the layout viewport mapped into the
 * buffer, and the projection scaled with it so the same scene fills the
 * larger rectangle. Interface scaling sizes the interface; this is what keeps
 * it from sizing the world.
 */
static void
soft3d_scale_world(struct ToriPlatform_Renderer_Soft3D* soft)
{
    struct ToriDraw_ViewPort* vp = &soft->view_port_3d;
    struct ToriDraw_Camera* camera = &soft->camera_3d;
    int const left = vp->x_center - vp->width / 2;
    int const top = vp->y_center - vp->height / 2;
    int const bleft = soft3d_mx(soft, left);
    int const btop = soft3d_my(soft, top);
    int const bw = soft3d_mx(soft, (long long)left + vp->width) - bleft;
    int const bh = soft3d_my(soft, (long long)top + vp->height) - btop;

    assert(soft->scaled);
    vp->width = bw;
    vp->height = bh;
    vp->x_center = bleft + bw / 2;
    vp->y_center = btop + bh / 2;
    vp->clip_left = soft3d_mx(soft, vp->clip_left);
    vp->clip_top = soft3d_my(soft, vp->clip_top);
    vp->clip_right = soft3d_mx(soft, vp->clip_right);
    vp->clip_bottom = soft3d_my(soft, vp->clip_bottom);
    if( vp->clip_right > soft->width )
        vp->clip_right = soft->width;
    if( vp->clip_bottom > soft->height )
        vp->clip_bottom = soft->height;

    /* One factor for both axes -- the projection has one -- taken from the
     * height, which is what the viewport's scale was derived from. */
    switch( camera->projection_mode )
    {
    case TORIDRAW_PROJECTION_MODE_PARALLEL:
        camera->parallel_zoom16 =
            (int)((long long)camera->parallel_zoom16 * soft->height / soft->layout_h);
        break;
    case TORIDRAW_PROJECTION_MODE_FOV:
    {
        /* An angle does not grow with the viewport; the equivalent linear
         * scale does. */
        int const cot16 = toridraw_projection_cot16_from_fov(camera->fov_rpi2048);
        camera->projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
        camera->projection_scale = (int)(((long long)cot16 * soft->height / soft->layout_h) >>
                                         TORIDRAW_PROJECTION_COT16_SHIFT);
        break;
    }
    default:
    {
        int const scale = camera->projection_scale > 0 ? camera->projection_scale
                                                       : TORIDRAW_PROJECTION_SCALE_DEFAULT;
        camera->projection_scale = (int)((long long)scale * soft->height / soft->layout_h);
        break;
    }
    }
}

/*
 * The half-resolution world, compatibility mode's other half (the flat
 * kernel being the first, ToriDraw_RasterGetCompat): a device too slow for
 * the game draws the 3D view at half its size each way, a quarter of the
 * pixels, and the frame doubles it. The interface is not touched -- it draws
 * after END_3D at full resolution, so text stays readable.
 *
 * BEGIN_3D, after the viewport is at the buffer's scale: the viewport becomes
 * a half-size one at the origin of scratch->half, the projection is halved
 * with it, and the buffer fields and the pick point are swapped to that
 * buffer so every draw and hit test of the pass works in it unchanged.
 * END_3D (soft3d_half_end) puts them back and doubles the half buffer into
 * the viewport's rectangle, inside its clip. Painter worlds only: a depth
 * world sizes its z-buffer from the buffer.
 */
static void
soft3d_half_begin(struct ToriPlatform_Renderer_Soft3D* soft)
{
    struct ToriDraw_ViewPort* vp = &soft->view_port_3d;
    struct ToriDraw_Camera* camera = &soft->camera_3d;
    int const left = vp->x_center - vp->width / 2;
    int const top = vp->y_center - vp->height / 2;
    int const hw = (vp->width + 1) / 2;
    int const hh = (vp->height + 1) / 2;
    size_t const need = (size_t)hw * (size_t)hh;

    if( hw <= 0 || hh <= 0 )
        return;
    if( soft->scratch->half_cap < need )
    {
        ToriMem_Free(ToriMem_Render(), soft->scratch->half);
        soft->scratch->half = ToriMem_Calloc(ToriMem_Render(), need, sizeof(int));
        assert(soft->scratch->half);
        soft->scratch->half_cap = need;
    }
    /* The world's background, as a clear of the viewport writes it. */
    for( size_t i = 0; i < need; i++ )
        soft->scratch->half[i] = (int)TORIRS_SOFT3D_BG;

    soft->half_pass = true;
    soft->half_left = left;
    soft->half_top = top;
    soft->half_w = vp->width;
    soft->half_h = vp->height;
    soft->half_clip_left = vp->clip_left;
    soft->half_clip_top = vp->clip_top;
    soft->half_clip_right = vp->clip_right;
    soft->half_clip_bottom = vp->clip_bottom;
    soft->half_saved_pixels = soft->pixels;
    soft->half_saved_width = soft->width;
    soft->half_saved_height = soft->height;
    soft->half_saved_stride = soft->stride;
    soft->half_saved_pick_x = soft->pick_mouse_x;
    soft->half_saved_pick_y = soft->pick_mouse_y;

    vp->x_center = (vp->x_center - left) / 2;
    vp->y_center = (vp->y_center - top) / 2;
    vp->width = hw;
    vp->height = hh;
    vp->clip_left = 0;
    vp->clip_top = 0;
    vp->clip_right = hw;
    vp->clip_bottom = hh;
    vp->stride = hw;
    soft->pixels = soft->scratch->half;
    soft->width = hw;
    soft->height = hh;
    soft->stride = hw;
    soft->pick_mouse_x = (soft->pick_mouse_x - left) / 2;
    soft->pick_mouse_y = (soft->pick_mouse_y - top) / 2;

    switch( camera->projection_mode )
    {
    case TORIDRAW_PROJECTION_MODE_PARALLEL:
        camera->parallel_zoom16 /= 2;
        break;
    case TORIDRAW_PROJECTION_MODE_FOV:
    {
        int const cot16 = toridraw_projection_cot16_from_fov(camera->fov_rpi2048);
        camera->projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
        camera->projection_scale = (cot16 / 2) >> TORIDRAW_PROJECTION_COT16_SHIFT;
        break;
    }
    default:
    {
        int const scale = camera->projection_scale > 0 ? camera->projection_scale
                                                       : TORIDRAW_PROJECTION_SCALE_DEFAULT;
        camera->projection_scale = scale / 2;
        break;
    }
    }
}

static void
soft3d_half_end(struct ToriPlatform_Renderer_Soft3D* soft)
{
    int const* const src = soft->scratch->half;
    int const hw = soft->width;
    int x0;
    int x1;
    int y0;
    int y1;

    assert(soft->half_pass);
    soft->pixels = soft->half_saved_pixels;
    soft->width = soft->half_saved_width;
    soft->height = soft->half_saved_height;
    soft->stride = soft->half_saved_stride;
    soft->pick_mouse_x = soft->half_saved_pick_x;
    soft->pick_mouse_y = soft->half_saved_pick_y;
    soft->half_pass = false;

    x0 = soft->half_left > soft->half_clip_left ? soft->half_left : soft->half_clip_left;
    y0 = soft->half_top > soft->half_clip_top ? soft->half_top : soft->half_clip_top;
    x1 = soft->half_left + soft->half_w;
    y1 = soft->half_top + soft->half_h;
    if( x1 > soft->half_clip_right )
        x1 = soft->half_clip_right;
    if( y1 > soft->half_clip_bottom )
        y1 = soft->half_clip_bottom;
    if( x1 > soft->width )
        x1 = soft->width;
    if( y1 > soft->height )
        y1 = soft->height;
    if( x0 < 0 )
        x0 = 0;
    if( y0 < 0 )
        y0 = 0;
    for( int y = y0; y < y1; y++ )
    {
        int const* row = src + ((y - soft->half_top) >> 1) * hw;
        int* out = soft->pixels + y * soft->stride;
        for( int x = x0; x < x1; x++ )
            out[x] = row[(x - soft->half_left) >> 1];
    }
}

struct ToriPlatform_Renderer_Soft3D*
ToriPlatform_Renderer_Soft3D_New(void)
{
    struct ToriPlatform_Renderer_Soft3D* soft = ToriMem_Calloc(ToriMem_Render(), 1, sizeof(*soft));

    assert(soft);
    soft->scratch = ToriMem_Calloc(ToriMem_Render(), 1, sizeof(*soft->scratch));
    assert(soft->scratch);
    soft->scratch->workers = *ToriDraw_FrameWorkersGetCaller();
    return soft;
}

void
ToriPlatform_Renderer_Soft3D_Free(struct ToriPlatform_Renderer_Soft3D* soft)
{
    if( !soft )
        return;
    if( soft->scratch )
    {
        soft3d_outline_cache_clear(soft->scratch);
        ToriMem_Free(ToriMem_Render(), soft->scratch->outline_cache);
        ToriMem_Free(ToriMem_Render(), soft->scratch->outline_buckets);
        ToriMem_Free(ToriMem_Render(), soft->scratch->blit);
        ToriMem_Free(ToriMem_Render(), soft->scratch->layer);
        ToriMem_Free(ToriMem_Render(), soft->scratch->segment);
        ToriMem_Free(ToriMem_Render(), soft->scratch->taps_x);
        ToriMem_Free(ToriMem_Render(), soft->scratch->taps_y);
        ToriMem_Free(ToriMem_Render(), soft->scratch->column_sums);
        ToriMem_Free(ToriMem_Render(), soft->scratch->rszbuffer_models);
        ToriMem_Free(ToriMem_Render(), soft->scratch->depth_translucent);
        ToriMem_Free(ToriMem_Render(), soft->scratch->world_models);
        ToriDraw_FrameStateFree(soft->scratch->frame_state);
        ToriMem_Free(ToriMem_Render(), soft->scratch->half);
        for( int i = 0; i < SOFT3D_SEGMENT_CACHES; i++ )
        {
            ToriMem_Free(ToriMem_Render(), soft->scratch->segment_caches[i].encoded);
            ToriMem_Free(ToriMem_Render(), soft->scratch->segment_caches[i].filtered);
            ToriMem_Free(ToriMem_Render(), soft->scratch->segment_caches[i].dirty);
        }
        ToriMem_Free(ToriMem_Render(), soft->scratch);
    }
    soft3d_dbg_pixowner_release();
    soft3d_dbg_frame_check_release();
    ToriMem_Free(ToriMem_Render(), soft);
}

void
ToriPlatform_Renderer_Soft3D_Init(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriDraw_Scene* scene,
    int* pixels,
    int width,
    int height)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* scratch;

    assert(soft);
    assert(scene);
    assert(pixels);
    assert(width > 0 && height > 0);
    /* New's, and the only thing that survives the reset -- an Init that threw
     * the outline cache away every frame would be the cache never existing. */
    assert(soft->scratch);

    scratch = soft->scratch;
    memset(soft, 0, sizeof(*soft));
    soft->scratch = scratch;
    /* The outline cache's frame: what it may evict is what this one has not
     * drawn. Pixels baked from another scene's sprites are not this one's. */
    scratch->outline_frame++;
    if( scratch->outline_scene != scene )
    {
        soft3d_outline_cache_clear(scratch);
        scratch->outline_scene = scene;
    }
    /* A frame's 2D segments are numbered from its first. */
    scratch->segment_index = 0;
    soft->scene = scene;
    /* Taking it is also checking it: ToriDraw_KernelTake validates the table
     * against this scene and provisions the scratch its three stages need, so
     * "I selected the presorting painter and did not get it" is a line on
     * stderr here rather than a shape in a profile later. */
    soft->kernel = ToriDraw_KernelTake(scene, soft3d_painter_kernel(scratch));
    soft3d_dbg_frame_ab_kernels_init(soft);
    soft->pixels = pixels;
    soft->width = width;
    soft->height = height;
    soft->stride = width;
    soft->layout_w = width;
    soft->layout_h = height;
    soft->scaled = false;
}

void
ToriPlatform_Renderer_Soft3D_SetLayout(
    struct ToriPlatform_Renderer_Soft3D* soft,
    int layout_w,
    int layout_h)
{
    assert(soft);
    assert(layout_w > 0);
    assert(layout_h > 0);
    soft->layout_w = layout_w;
    soft->layout_h = layout_h;
    soft->scaled = layout_w != soft->width || layout_h != soft->height;
}

int*
ToriPlatform_Renderer_Soft3D_LayerBegin(
    struct ToriPlatform_Renderer_Soft3D* soft,
    int x0,
    int y0,
    int x1,
    int y1)
{
    assert(soft);
    return soft3d_layer_begin(soft, x0, y0, x1, y1);
}

void
ToriPlatform_Renderer_Soft3D_LayerEnd(struct ToriPlatform_Renderer_Soft3D* soft)
{
    assert(soft);
    soft3d_layer_end(soft);
    ToriDraw2D_FontSetOutputScale(1, 1, 1, 1);
}

void
ToriPlatform_Renderer_Soft3D_SetPick(
    struct ToriPlatform_Renderer_Soft3D* soft,
    int mouse_x,
    int mouse_y)
{
    assert(soft);
    soft->pick_enabled = true;
    /* A layout point, tested against a world drawn at the buffer's pixels. */
    soft->pick_mouse_x = soft3d_mx(soft, mouse_x);
    soft->pick_mouse_y = soft3d_my(soft, mouse_y);
    /* Set inside a half-resolution pass: the point the pass tests is the
     * half buffer's, and the full one is what END_3D puts back. */
    if( soft->half_pass )
    {
        soft->half_saved_pick_x = soft->pick_mouse_x;
        soft->half_saved_pick_y = soft->pick_mouse_y;
        soft->pick_mouse_x = (soft->pick_mouse_x - soft->half_left) / 2;
        soft->pick_mouse_y = (soft->pick_mouse_y - soft->half_top) / 2;
    }
    ToriRS_PickHitsReset(&soft->pick_hits);
}

/*
 * Keep a model the rszbuffer world drew, for the translucent pass.
 *
 * Only one the translucent pass could draw anything of: the client neither
 * projects nor draws a model with no face alpha in that pass, nor any tile
 * [class174.method5690, class137.method5019] -- the raster would decide the
 * same, after paying a second projection. Tested after the opaque draw, whose
 * pose may have given the model its alphas.
 */
static void
soft3d_rszbuffer_record(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand_Model const* cmd)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* const scratch = soft->scratch;
    const struct ToriDraw_Model* model;

    if( !soft->has_3d || cmd->pick_only || !ToriDraw_ModelKindIsFull(cmd->model.kind) )
        return;
    model = ToriDraw_ModelRead(cmd->model);
    if( !model->face_alphas || (model->flags & TORIDRAW_MODEL_FLAG_TERRAIN) )
        return;

    if( scratch->rszbuffer_model_count == scratch->rszbuffer_model_cap )
    {
        int const cap = scratch->rszbuffer_model_cap ? scratch->rszbuffer_model_cap * 2 : 256;
        struct ToriRS_RenderCommand_Model* grown = ToriMem_Realloc(
            ToriMem_Render(), scratch->rszbuffer_models, (size_t)cap * sizeof(*grown));

        assert(grown);
        scratch->rszbuffer_models = grown;
        scratch->rszbuffer_model_cap = cap;
    }
    scratch->rszbuffer_models[scratch->rszbuffer_model_count++] = *cmd;
}

/* The client's second scene pass: the recorded models again, in the order they
 * drew, through the translucent table. */
static void
soft3d_rszbuffer_translucent_pass(struct ToriPlatform_Renderer_Soft3D* soft)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* const scratch = soft->scratch;

    soft->translucent_pass = true;
    for( int i = 0; i < scratch->rszbuffer_model_count; i++ )
        soft3d_draw_model(soft, &scratch->rszbuffer_models[i]);
    soft->translucent_pass = false;
    scratch->rszbuffer_model_count = 0;
}

/* True for the command kinds that put pixels in the framebuffer, as opposed to
 * state transitions and resource loads. Kept beside the dispatcher's switch so
 * the two cannot drift apart; the NOCHROME ablation reads it, and so does
 * the 3D pass, which draws what it has kept before anything else draws. */
static int
soft3d_cmd_is_draw(enum ToriRS_RenderCommandKind kind)
{
    switch( kind )
    {
    case TORIRSRC_DRAW_MODEL:
    case TORIRSRC_DRAW_MODEL_WIDGET:
    case TORIRSRC_SPRITE:
    case TORIRSRC_FONT:
    case TORIRSRC_LINE:
    case TORIRSRC_CLEAR_RECT:
    case TORIRSRC_FILL_RECT:
    case TORIRSRC_POLYGON_BEGIN:
    case TORIRSRC_POLYGON_POINT:
    case TORIRSRC_POLYGON_END:
        return 1;
    default:
        return 0;
    }
}

void
ToriPlatform_Renderer_Soft3D_Execute(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand const* cmd)
{
    assert(soft);
    assert(cmd);

    if( soft->has_3d && cmd->kind != TORIRSRC_DRAW_MODEL && soft3d_cmd_is_draw(cmd->kind) )
        soft3d_world_draw(soft);
    switch( cmd->kind )
    {
    case TORIRSRC_BEGIN_3D:
        soft->has_3d = true;
        soft->view_port_3d = cmd->u.begin_3d.view_port;
        soft->camera_3d = cmd->u.begin_3d.camera;
        if( soft->scaled )
            soft3d_scale_world(soft);
        ToriDraw_ScenePrepareProjectionCamera(soft->scene, &soft->camera_3d);
        if( soft->view_port_3d.stride <= 0 || soft->scaled )
            soft->view_port_3d.stride = soft->stride;
        /* Compatibility mode draws a painter world at half size
         * (soft3d_half_begin); the projection was prepared above at full
         * size, so it is prepared again for the halved camera. */
        if( ToriDraw_RasterGetCompat() && !soft->depth && !soft->rszbuffer )
        {
            soft3d_half_begin(soft);
            if( soft->half_pass )
                ToriDraw_ScenePrepareProjectionCamera(soft->scene, &soft->camera_3d);
        }
        /* One buffer for the whole pass, cleared here and nowhere else: the
         * models of a depth world are unordered, so each must see the depths
         * every earlier one wrote. */
        if( soft->depth || soft->rszbuffer )
            ToriDraw_SceneZBufferBeginPass(
                soft->scene, &soft->camera_3d, soft->view_port_3d.stride, soft->height);
        soft->scratch->rszbuffer_model_count = 0;
        soft->scratch->depth_translucent_count = 0;
        soft->scratch->world_model_count = 0;
        /* The skybox sits behind the painter's scene at the eye (deob
         * class135.method5696 at 0,0,0); a depth world has no such "behind". */
        if( cmd->u.begin_3d.skybox.kind != TORIDRAWMK_NONE && !soft->depth && !soft->rszbuffer )
        {
            struct ToriRS_RenderCommand_Model sky;

            memset(&sky, 0, sizeof(sky));
            sky.model = cmd->u.begin_3d.skybox;
            sky.element_id = -1;
            soft3d_draw_model(soft, &sky);
        }
        break;

    case TORIRSRC_WORLD_HOLD:
        /* It keeps no picture: black where one would stand. */
        if( cmd->u.world_hold.op == TORIRS_WORLD_HOLD_DRAW )
            soft3d_black_world(soft);
        break;

    case TORIRSRC_END_3D:
        soft3d_world_draw(soft);
        if( soft->rszbuffer )
            soft3d_rszbuffer_translucent_pass(soft);
        if( soft->depth )
            soft3d_depth_translucent_pass(soft);
        if( soft->depth || soft->rszbuffer )
            ToriDraw_SceneZBufferEndPass(soft->scene);
        ToriDraw_SceneClearProjectionCamera(soft->scene);
        if( soft->half_pass )
            soft3d_half_end(soft);
        soft->has_3d = false;
        break;

    case TORIRSRC_BEGIN_2D:
        if( soft->scaled && soft->interface_scale_mode != 0 )
            soft3d_segment_begin(soft);
        break;

    case TORIRSRC_END_2D:
        if( soft->scratch->segment_open )
            soft3d_segment_end(soft);
        break;

    case TORIRSRC_CLEAR_RECT:
        soft3d_draw_clear_rect(soft, &cmd->u.clear_rect);
        break;

    case TORIRSRC_FILL_RECT:
        soft3d_draw_fill_rect(soft, &cmd->u.fill_rect);
        break;

    case TORIRSRC_DRAW_MODEL:
        soft3d_draw_model(soft, &cmd->u.model);
        if( soft->rszbuffer )
            soft3d_rszbuffer_record(soft, &cmd->u.model);
        break;

    case TORIRSRC_DRAW_MODEL_WIDGET:
        soft3d_draw_model_widget(soft, &cmd->u.model_widget);
        break;

    case TORIRSRC_SPRITE:
        soft3d_draw_sprite(soft, &cmd->u.sprite);
        break;

    case TORIRSRC_FONT:
        soft3d_draw_font(soft, &cmd->u.font);
        break;

    case TORIRSRC_LINE:
        soft3d_draw_line(soft, &cmd->u.line);
        break;

    case TORIRSRC_POLYGON_BEGIN:
        soft->polygon = cmd->u.polygon_begin;
        soft->polygon_count = 0;
        soft->polygon_open = 1;
        break;

    case TORIRSRC_POLYGON_POINT:
        /* Points past the cap are dropped rather than growing the run: the
         * cap is far above any highlight, so hitting it means something is
         * wrong upstream, and a dropped tail distorts the shape less than a
         * wrapped write would destroy memory. */
        if( soft->polygon_open && soft->polygon_count < TORIRS_POLYGON_MAX_POINTS )
        {
            soft->polygon_x[soft->polygon_count] = soft3d_mx(soft, cmd->u.polygon_point.x);
            soft->polygon_y[soft->polygon_count] = soft3d_my(soft, cmd->u.polygon_point.y);
            soft->polygon_count++;
        }
        break;

    case TORIRSRC_POLYGON_END:
        soft3d_polygon_end(soft);
        break;

    /* The scene freed the sprite; what the outline cache baked from it goes
     * too. The sprites themselves are read straight out of the scene. */
    case TORIRSRC_SPRITE_UNLOAD:
        soft3d_outline_cache_forget(soft->scratch, cmd->u.sprite_load.element_id);
        break;

    case TORIRSRC_MODEL_LOAD:
    case TORIRSRC_MODEL_UNLOAD:
    case TORIRSRC_ANIM_LOAD:
    case TORIRSRC_ANIM_UNLOAD:
    case TORIRSRC_TEX_LOAD:
    case TORIRSRC_TEX_UNLOAD:
    case TORIRSRC_BRIGHTNESS: /* the palette is the one of now */
    case TORIRSRC_SPRITE_LOAD:
    case TORIRSRC_FONT_LOAD:
    case TORIRSRC_FONT_UNLOAD:
    /* The static world's zones: Soft3D reads the scene itself. The scene
     * queues none while it runs, but a scene reset's WORLD_CLEAR. */
    case TORIRSRC_BATCH3D_MODEL_ADD:
    case TORIRSRC_ZONE_BEGIN:
    case TORIRSRC_ZONE_END:
    case TORIRSRC_ZONE_DROP:
    case TORIRSRC_ZONE_UNBIND:
    case TORIRSRC_ZONE_KEEP:
    case TORIRSRC_WORLD_PRESENT:
    case TORIRSRC_WORLD_CLEAR:
    case TORIRSRC_TEX_BEGIN:
    case TORIRSRC_TEX_END:
    case TORIRSRC_SPRITE_BEGIN:
    case TORIRSRC_SPRITE_END:
    case TORIRSRC_FONT_BEGIN:
    case TORIRSRC_FONT_END:
    case TORIRSRC_NONE:
        break;
    }
}

/* `ToriPlatform_Renderer_Soft3D_Execute`, a world model's draw under the
 * editor's WORLD_DRAW phase (frame_stats.h). */
static void
soft3d_execute_measured(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_RenderCommand const* cmd)
{
    assert(soft);
    assert(cmd);

    /* END_3D among them: a world that was kept is drawn there. */
    if( cmd->kind == TORIRSRC_DRAW_MODEL || cmd->kind == TORIRSRC_DRAW_MODEL_WIDGET ||
        cmd->kind == TORIRSRC_END_3D )
    {
        uint64_t const t_model = FrameStats_Now();
        ToriPlatform_Renderer_Soft3D_Execute(soft, cmd);
        FrameStats_Span(FRAME_STATS_WORLD_DRAW, t_model);
        return;
    }
    ToriPlatform_Renderer_Soft3D_Execute(soft, cmd);
}

/*
 * Clear every frame. A census on the pinned bench found only 503 of 384,795
 * pixels still holding the clear colour at end of frame, which argued for
 * clearing once -- but that bench has no skybox, and a skybox that does not
 * cover every pixel shows whatever the clear would have removed. The bench
 * could not falsify the premise, so the saving was withdrawn. What stays is
 * the non-temporal clear below, which makes the clear cheaper without skipping
 * it.
 */

#if defined(__APPLE__)

static void
soft3d_clear_framebuffer(struct ToriPlatform_Renderer_Soft3D* soft)
{
    uint32_t bg = SOFT3D_DBG_CLEAR_COLOUR;

    assert(soft);
    assert(soft->pixels);

    memset_pattern4(soft->pixels, &bg, (size_t)soft->width * (size_t)soft->height * sizeof(int));
}

#else

/* Ordinary stores, four to the iteration -- the alternative both clears below
 * are weighed against. TORIDRAW_FB_CLEAR32 is the non-temporal one. */
static void
soft3d_clear_run_plain(
    uint32_t* p,
    size_t n,
    uint32_t bg)
{
    size_t i = 0;

    assert(p);

    for( ; i + 4 <= n; i += 4 )
    {
        p[i] = bg;
        p[i + 1] = bg;
        p[i + 2] = bg;
        p[i + 3] = bg;
    }
    for( ; i < n; i++ )
        p[i] = bg;
}

/*
 * 765x503x4 = 1.54 MB written every frame and never read back in this pass --
 * long, contiguous, aligned, write-only. That is the one shape in this
 * renderer where a non-temporal store pays: measured on the Pentium 4 target,
 * 1.296 GB/s normal against 3.060 GB/s non-temporal, so 1.19 ms of clear
 * against 0.50 ms.
 *
 * It is emphatically NOT the shape of a rasterizer span. The same probe
 * measured the same two sequences at the census's real span length of 7.24
 * pixels and found the non-temporal version NINE TIMES slower, because a
 * write-combine buffer evicted before it fills goes out as several
 * partial-line transactions. The kernels keep their ordinary stores; see
 * graphics/fb_clear_i686.S.
 */
static void
soft3d_clear_framebuffer(struct ToriPlatform_Renderer_Soft3D* soft)
{
    uint32_t* p;
    uint32_t bg = SOFT3D_DBG_CLEAR_COLOUR;
    size_t n;

    assert(soft);
    assert(soft->pixels);

    p = (uint32_t*)soft->pixels;
    n = (size_t)soft->width * (size_t)soft->height;

    if( soft3d_dbg_full_clear_nt() )
        TORIDRAW_FB_CLEAR32(p, n, bg);
    else
        soft3d_clear_run_plain(p, n, bg);
}

#endif


/* ---- interface segment layer -------------------------------------------- */

#define SOFT3D_TAPS_MAX 4
/* Stride of one axis-table entry: first tap, then SOFT3D_TAPS_MAX weights. */
#define SOFT3D_TAP_ENTRY (1 + SOFT3D_TAPS_MAX)
#define SOFT3D_WEIGHT_ONE 1024

static void
soft3d_grow_ints(int** buffer, size_t* cap, size_t needed)
{
    if( needed <= *cap )
        return;
    ToriMem_Free(ToriMem_Render(), *buffer);
    *buffer = (int*)ToriMem_Alloc(ToriMem_Render(), needed * sizeof(int));
    assert(*buffer);
    *cap = needed;
}

/*
 * Where each output pixel of one axis samples the layout: pixel centres map
 * to p = (o + 0.5) * layout / output - 0.5, the taps straddle floor(p), and
 * the weights are linear or Catmull-Rom in the fraction. Taps past an edge
 * clamp to it. Fixed point, and every row of weights sums to exactly one.
 */
static int*
soft3d_axis_taps(
    int** table,
    size_t* cap,
    int key[3],
    int output,
    int layout,
    int mode)
{
    int const taps = mode == 2 ? 4 : 2;

    if( key[0] == output && key[1] == layout && key[2] == mode && *table )
        return *table;
    soft3d_grow_ints(table, cap, (size_t)output * SOFT3D_TAP_ENTRY);
    for( int o = 0; o < output; o++ )
    {
        int* entry = *table + (size_t)o * SOFT3D_TAP_ENTRY;
        double const p = ((double)o + 0.5) * (double)layout / (double)output - 0.5;
        double const base_floor = floor(p);
        double const t = p - base_floor;
        double w[SOFT3D_TAPS_MAX] = { 0.0, 0.0, 0.0, 0.0 };
        int first;
        int sum = 0;

        if( taps == 4 )
        {
            double const t2 = t * t;
            double const t3 = t2 * t;
            w[0] = -0.5 * t3 + t2 - 0.5 * t;
            w[1] = 1.5 * t3 - 2.5 * t2 + 1.0;
            w[2] = -1.5 * t3 + 2.0 * t2 + 0.5 * t;
            w[3] = 0.5 * t3 - 0.5 * t2;
            first = (int)base_floor - 1;
        }
        else
        {
            w[0] = 1.0 - t;
            w[1] = t;
            first = (int)base_floor;
        }
        entry[0] = first;
        for( int k = 0; k < SOFT3D_TAPS_MAX; k++ )
        {
            int const q = (int)(w[k] * SOFT3D_WEIGHT_ONE + (w[k] < 0.0 ? -0.5 : 0.5));
            entry[1 + k] = k < taps ? q : 0;
            sum += entry[1 + k];
        }
        /* Rounding residue onto the heaviest tap. */
        entry[taps == 4 ? (t < 0.5 ? 2 : 3) : (t < 0.5 ? 1 : 2)] += SOFT3D_WEIGHT_ONE - sum;
    }
    key[0] = output;
    key[1] = layout;
    key[2] = mode;
    return *table;
}

static inline int
soft3d_clamp_index(int i, int n)
{
    return i < 0 ? 0 : (i >= n ? n - 1 : i);
}

/* The top byte of every layer texel nothing has drawn over. An xrgb8888
 * write leaves 0x00 there (alpha_blend masks it away) or 0xFF (an opaque
 * pack); no writer produces 0x01. */
#define SOFT3D_SEGMENT_UNDRAWN 0x01u

/*
 * Open a 2D segment in the layer. The layer starts as a layout-sized picture
 * of the buffer under it, so translucent interface blends against what is
 * really there, with SOFT3D_SEGMENT_UNDRAWN in each texel's top byte: any
 * draw replaces the byte, and that is what soft3d_segment_end reads as
 * coverage.
 *
 * Coverage is not "the texel changed". A player standing in the world
 * behind the character designer is the same model, lit the same way, as the
 * one on the panel, and every texel where the two agreed read as uncovered:
 * the filter rang around each hole and speckled the model's face seams.
 */
static void
soft3d_segment_begin(struct ToriPlatform_Renderer_Soft3D* soft)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* scratch = soft->scratch;
    int const lw = soft->layout_w;
    int const lh = soft->layout_h;
    size_t const n = (size_t)lw * (size_t)lh;

    assert(!scratch->segment_open);
    assert(!scratch->layer_open);
    soft3d_grow_ints(&scratch->segment, &scratch->segment_cap, n);
    for( int y = 0; y < lh; y++ )
    {
        int const by = (int)(((long long)y * 2 + 1) * soft->height / (2LL * lh));
        int const* src = soft->pixels + (size_t)by * (size_t)soft->stride;
        int* row = scratch->segment + (size_t)y * (size_t)lw;
        for( int x = 0; x < lw; x++ )
        {
            unsigned const under = (unsigned)src[((long long)x * 2 + 1) * soft->width / (2LL * lw)];
            row[x] = (int)((under & 0xFFFFFFu) | (SOFT3D_SEGMENT_UNDRAWN << 24));
        }
    }

    scratch->segment_open = 1;
    scratch->segment_saved_pixels = soft->pixels;
    scratch->segment_saved_width = soft->width;
    scratch->segment_saved_height = soft->height;
    scratch->segment_saved_stride = soft->stride;
    soft->pixels = scratch->segment;
    soft->width = lw;
    soft->height = lh;
    soft->stride = lw;
    soft->scaled = false;
    ToriDraw2D_FontSetOutputScale(1, 1, 1, 1);
}

/* One output row of one cached segment: filter the interface texels its taps
 * reach into `cache` for output columns [ox0, ox1). */
static void
soft3d_segment_filter_span(
    struct ToriPlatform_Renderer_Soft3D_Scratch* scratch,
    int const* encoded,
    int* cache_row,
    int const* yt,
    int const* tx,
    int taps,
    int lw,
    int lh,
    int ox0,
    int ox1)
{
    int* sums = scratch->column_sums;
    int const* first = tx + (size_t)ox0 * SOFT3D_TAP_ENTRY;
    int const* last = tx + (size_t)(ox1 - 1) * SOFT3D_TAP_ENTRY;
    int const cx0 = soft3d_clamp_index(first[0], lw);
    int const cx1 = soft3d_clamp_index(last[0] + taps - 1, lw) + 1;
    int rows[SOFT3D_TAPS_MAX];

    for( int k = 0; k < taps; k++ )
        rows[k] = soft3d_clamp_index(yt[0] + k, lh) * lw;

    for( int cx = cx0; cx < cx1; cx++ )
    {
        int r = 0;
        int g = 0;
        int b = 0;
        int a = 0;
        for( int k = 0; k < taps; k++ )
        {
            int const e = encoded[rows[k] + cx];
            int const w = yt[1 + k];
            if( e < 0 )
                continue;
            r += w * ((e >> 16) & 0xFF);
            g += w * ((e >> 8) & 0xFF);
            b += w * (e & 0xFF);
            a += w * 255;
        }
        sums[(size_t)cx * 4] = r;
        sums[(size_t)cx * 4 + 1] = g;
        sums[(size_t)cx * 4 + 2] = b;
        sums[(size_t)cx * 4 + 3] = a;
    }

    for( int ox = ox0; ox < ox1; ox++ )
    {
        int const* xt = tx + (size_t)ox * SOFT3D_TAP_ENTRY;
        long long r = 0;
        long long g = 0;
        long long b = 0;
        long long a = 0;
        int ai;
        for( int k = 0; k < taps; k++ )
        {
            size_t const c = (size_t)soft3d_clamp_index(xt[0] + k, lw) * 4;
            int const w = xt[1 + k];
            r += (long long)w * sums[c];
            g += (long long)w * sums[c + 1];
            b += (long long)w * sums[c + 2];
            a += (long long)w * sums[c + 3];
        }
        /* Q10 * Q10, rounded. Catmull-Rom overshoots, so clamp back into
         * premultiplied range. */
        a = (a + (1 << 19)) >> 20;
        if( a <= 0 )
        {
            cache_row[ox] = 0;
            continue;
        }
        ai = a > 255 ? 255 : (int)a;
        r = (r + (1 << 19)) >> 20;
        g = (g + (1 << 19)) >> 20;
        b = (b + (1 << 19)) >> 20;
        r = r < 0 ? 0 : (r > ai ? ai : r);
        g = g < 0 ? 0 : (g > ai ? ai : g);
        b = b < 0 ? 0 : (b > ai ? ai : b);
        cache_row[ox] = (int)(((unsigned)ai << 24) | ((unsigned)r << 16) | ((unsigned)g << 8) | (unsigned)b);
    }
}

/*
 * Close the segment: filter what the interface drew into the buffer.
 *
 * Per output pixel the filter sums weight * coverage and weight * coverage *
 * colour over the taps -- premultiplied, so an interface edge fades into the
 * full-resolution world instead of into the low-resolution backdrop, and
 * never darkens. Separable: one pass down the taps of each output row into
 * per-column sums, one pass across them.
 *
 * That is ~20 ms of a 2295x1509 frame for a full-screen interface, and almost
 * none of an interface changes between frames. So each segment (by its order
 * in the frame) keeps its interface texels and its filtered output; a frame
 * re-filters only the tiles whose texels changed, and composites the rest
 * from the cache.
 */
static void
soft3d_segment_end(struct ToriPlatform_Renderer_Soft3D* soft)
{
    struct ToriPlatform_Renderer_Soft3D_Scratch* scratch = soft->scratch;
    int const lw = soft->layout_w;
    int const lh = soft->layout_h;
    int const mode = soft->interface_scale_mode;
    int const taps = mode == 2 ? 4 : 2;
    int const tiles_w = (lw + SOFT3D_SEGMENT_TILE - 1) / SOFT3D_SEGMENT_TILE;
    int const tiles_h = (lh + SOFT3D_SEGMENT_TILE - 1) / SOFT3D_SEGMENT_TILE;
    struct Soft3DSegmentCache* cache;
    int bw;
    int bh;
    int x0 = lw;
    int y0 = lh;
    int x1 = 0;
    int y1 = 0;
    int any_dirty = 0;
    int const* tx;
    int const* ty;

    assert(scratch->segment_open);
    scratch->segment_open = 0;
    soft->pixels = scratch->segment_saved_pixels;
    soft->width = scratch->segment_saved_width;
    soft->height = scratch->segment_saved_height;
    soft->stride = scratch->segment_saved_stride;
    soft->scaled = true;
    ToriDraw2D_FontSetOutputScale(soft->width, soft->layout_w, soft->height, soft->layout_h);
    bw = soft->width;
    bh = soft->height;

    cache = &scratch->segment_caches[
        scratch->segment_index < SOFT3D_SEGMENT_CACHES ? scratch->segment_index
                                                        : SOFT3D_SEGMENT_CACHES - 1];
    scratch->segment_index++;
    if( cache->out_w != bw || cache->out_h != bh || cache->layout_w != lw ||
        cache->layout_h != lh || cache->mode != mode )
    {
        size_t const layout_n = (size_t)lw * (size_t)lh;
        size_t const out_n = (size_t)bw * (size_t)bh;
        ToriMem_Free(ToriMem_Render(), cache->encoded);
        ToriMem_Free(ToriMem_Render(), cache->filtered);
        ToriMem_Free(ToriMem_Render(), cache->dirty);
        cache->encoded = (int*)ToriMem_Alloc(ToriMem_Render(), layout_n * sizeof(int));
        cache->filtered = (int*)ToriMem_Calloc(ToriMem_Render(), out_n, sizeof(int));
        cache->dirty =
            (unsigned char*)ToriMem_Alloc(ToriMem_Render(), (size_t)tiles_w * (size_t)tiles_h);
        assert(cache->encoded);
        assert(cache->filtered);
        assert(cache->dirty);
        /* An encoding no texel can have, so the first frame is all dirty. */
        for( size_t i = 0; i < layout_n; i++ )
            cache->encoded[i] = -2;
        cache->out_w = bw;
        cache->out_h = bh;
        cache->layout_w = lw;
        cache->layout_h = lh;
        cache->mode = mode;
        cache->has_coverage = 0;
    }

    /* Encode each texel as its colour where the interface drew, -1 where it
     * did not; a tile is dirty where the encoding moved. */
    memset(cache->dirty, 0, (size_t)tiles_w * (size_t)tiles_h);
    for( int y = 0; y < lh; y++ )
    {
        int const* seg = scratch->segment + (size_t)y * (size_t)lw;
        int* enc = cache->encoded + (size_t)y * (size_t)lw;
        unsigned char* dirty_row = cache->dirty + (size_t)(y / SOFT3D_SEGMENT_TILE) * (size_t)tiles_w;
        for( int x = 0; x < lw; x++ )
        {
            int const e = ((unsigned)seg[x] >> 24) == SOFT3D_SEGMENT_UNDRAWN ? -1 : (seg[x] & 0xFFFFFF);
            if( e >= 0 )
            {
                if( x < x0 )
                    x0 = x;
                if( x >= x1 )
                    x1 = x + 1;
                if( y < y0 )
                    y0 = y;
                y1 = y + 1;
            }
            if( e != enc[x] )
            {
                enc[x] = e;
                dirty_row[x / SOFT3D_SEGMENT_TILE] = 1;
                any_dirty = 1;
            }
        }
    }
    if( x0 >= x1 && !cache->has_coverage )
        return;

    if( any_dirty )
    {
        /* The filter reads up to two texels past a changed one: grow each
         * dirty tile by one tile, which is wider than that. Marked 2 so the
         * growth does not feed itself. */
        for( int t = 0; t < tiles_h; t++ )
            for( int u = 0; u < tiles_w; u++ )
            {
                if( cache->dirty[t * tiles_w + u] != 1 )
                    continue;
                for( int dt = -1; dt <= 1; dt++ )
                    for( int du = -1; du <= 1; du++ )
                    {
                        int const tt = t + dt;
                        int const uu = u + du;
                        if( tt < 0 || uu < 0 || tt >= tiles_h || uu >= tiles_w )
                            continue;
                        if( !cache->dirty[tt * tiles_w + uu] )
                            cache->dirty[tt * tiles_w + uu] = 2;
                    }
            }

        tx = soft3d_axis_taps(&scratch->taps_x, &scratch->taps_x_cap, scratch->taps_x_key, bw, lw, mode);
        ty = soft3d_axis_taps(&scratch->taps_y, &scratch->taps_y_cap, scratch->taps_y_key, bh, lh, mode);
        soft3d_grow_ints(&scratch->column_sums, &scratch->column_sums_cap, (size_t)lw * 4);

        for( int oy = 0; oy < bh; oy++ )
        {
            /* The layout row this output row is centred in owns its tiles. */
            int const ly = (int)(((long long)oy * 2 + 1) * lh / (2LL * bh));
            unsigned char const* dirty_row =
                cache->dirty + (size_t)(ly / SOFT3D_SEGMENT_TILE) * (size_t)tiles_w;
            int* cache_row = cache->filtered + (size_t)oy * (size_t)bw;
            int u = 0;
            while( u < tiles_w )
            {
                int run_end;
                int ox0;
                int ox1;
                if( !dirty_row[u] )
                {
                    u++;
                    continue;
                }
                run_end = u;
                while( run_end < tiles_w && dirty_row[run_end] )
                    run_end++;
                ox0 = (int)((long long)u * SOFT3D_SEGMENT_TILE * bw / lw);
                ox1 = (int)((long long)run_end * SOFT3D_SEGMENT_TILE * bw / lw);
                if( run_end == tiles_w || ox1 > bw )
                    ox1 = bw;
                if( ox1 > ox0 )
                    soft3d_segment_filter_span(
                        scratch,
                        cache->encoded,
                        cache_row,
                        ty + (size_t)oy * SOFT3D_TAP_ENTRY,
                        tx,
                        taps,
                        lw,
                        lh,
                        ox0,
                        ox1);
                u = run_end;
            }
        }
    }
    cache->has_coverage = x0 < x1;
    if( !cache->has_coverage )
        return;

    /* Composite the cache over the buffer, where the interface can reach. */
    {
        int ox0 = (int)(((long long)x0 - SOFT3D_TAPS_MAX) * bw / lw);
        int ox1 = (int)((((long long)x1 + SOFT3D_TAPS_MAX) * bw + lw - 1) / lw);
        int oy0 = (int)(((long long)y0 - SOFT3D_TAPS_MAX) * bh / lh);
        int oy1 = (int)((((long long)y1 + SOFT3D_TAPS_MAX) * bh + lh - 1) / lh);
        ox0 = ox0 < 0 ? 0 : ox0;
        oy0 = oy0 < 0 ? 0 : oy0;
        ox1 = ox1 > bw ? bw : ox1;
        oy1 = oy1 > bh ? bh : oy1;
        for( int oy = oy0; oy < oy1; oy++ )
        {
            int const* src = cache->filtered + (size_t)oy * (size_t)bw;
            int* dst = soft->pixels + (size_t)oy * (size_t)soft->stride;
            for( int ox = ox0; ox < ox1; ox++ )
            {
                unsigned const c = (unsigned)src[ox];
                unsigned const a = c >> 24;
                if( a == 0 )
                    continue;
                if( a == 255 )
                    dst[ox] = (int)c;
                else
                {
                    unsigned const d = (unsigned)dst[ox];
                    unsigned const inv = 255u - a;
                    unsigned const r = ((d >> 16) & 0xFFu) * inv / 255u + ((c >> 16) & 0xFFu);
                    unsigned const g = ((d >> 8) & 0xFFu) * inv / 255u + ((c >> 8) & 0xFFu);
                    unsigned const b = (d & 0xFFu) * inv / 255u + (c & 0xFFu);
                    dst[ox] = (int)((d & 0xFF000000u) | (r << 16) | (g << 8) | b);
                }
            }
        }
    }
}

void
ToriPlatform_Renderer_Soft3D_SetInterfaceScaleMode(
    struct ToriPlatform_Renderer_Soft3D* soft,
    int mode)
{
    assert(soft);
    soft->interface_scale_mode = mode < 0 ? 0 : (mode > 2 ? 2 : mode);
}

void
ToriPlatform_Renderer_Soft3D_SetDepth(
    struct ToriPlatform_Renderer_Soft3D* soft,
    bool depth)
{
    assert(soft);
    assert(soft->scene);
    soft->depth = depth;
    /* Init already took the painter's table; only the depth world swaps it,
     * for two: the opaque faces as each model arrives, the translucent ones
     * back to front at END_3D. */
    if( !depth )
        return;
    soft->kernel = ToriDraw_KernelTake(soft->scene, ToriDraw_KernelGetSoftwareZBufferedOpaque());
    soft->kernel_translucent =
        ToriDraw_KernelTake(soft->scene, ToriDraw_KernelGetSoftwareZBufferedTranslucent());
}

void
ToriPlatform_Renderer_Soft3D_SetWorkers(
    struct ToriPlatform_Renderer_Soft3D* soft,
    const struct ToriDraw_FrameWorkers* workers)
{
    assert(soft);
    assert(soft->scratch);
    assert(workers);
    assert(workers->count > 0);
    assert(workers->run);
    assert(workers->yield);
    /* Between passes: the state holds the frame in hand. */
    assert(!soft->has_3d);
    ToriDraw_FrameStateFree(soft->scratch->frame_state);
    soft->scratch->frame_state = NULL;
    soft->scratch->workers = *workers;
}

void
ToriPlatform_Renderer_Soft3D_SetWorldKernel(
    struct ToriPlatform_Renderer_Soft3D* soft,
    const struct ToriDraw_Kernel* table)
{
    assert(soft);
    assert(soft->scene);
    assert(table);
    assert(!soft->depth);
    assert(!soft->rszbuffer);
    soft->kernel = ToriDraw_KernelTake(soft->scene, table);
}

void
ToriPlatform_Renderer_Soft3D_SetRsZBuffer(
    struct ToriPlatform_Renderer_Soft3D* soft,
    bool rszbuffer)
{
    assert(soft);
    assert(soft->scene);
    soft->rszbuffer = rszbuffer;
    if( !rszbuffer )
        return;
    /* The two tables share the projection and the scratch; taking both is
     * what provisions it. */
    soft->kernel = ToriDraw_KernelTake(soft->scene, ToriDraw_KernelGetSoftwareZBufferedOsrsOpaque());
    soft->kernel_translucent =
        ToriDraw_KernelTake(soft->scene, ToriDraw_KernelGetSoftwareZBufferedOsrsTranslucent());
}

static void
soft3d_run_commands(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_Frame* frame)
{
    struct ToriRS_RenderCommand cmd;

    assert(soft);
    assert(frame);

    /* A probe that has to watch or edit the stream drives it itself, so this
     * loop stays the shape it has when nothing is armed: one branch a frame,
     * none per command. */
    if( soft3d_dbg_frame_walk_armed() )
    {
        soft3d_dbg_frame_walk(soft, frame);
        return;
    }
    while( ToriRS_FrameNextCommand(frame, &cmd) )
        soft3d_execute_measured(soft, &cmd);
}

void
ToriPlatform_Renderer_Soft3D_RenderFrame(
    struct ToriPlatform_Renderer_Soft3D* soft,
    struct ToriRS_Frame* frame)
{
    assert(soft);
    assert(frame);
    assert(soft->pixels);
    assert(soft->width > 0 && soft->height > 0);

    soft3d_dbg_frame_ab_begin(soft);

    soft3d_clear_framebuffer(soft);

    soft->has_3d = false;
    soft->scratch->segment_index = 0;
    /* Text is the one writer that scales inside ToriDraw; its scale is this
     * frame's and ends with it. */
    ToriDraw2D_FontSetOutputScale(soft->width, soft->layout_w, soft->height, soft->layout_h);
    ToriRS_FrameBegin(frame);
    soft3d_run_commands(soft, frame);
    ToriRS_FrameEnd(frame);
    /* Every BEGIN_2D the stream emits is closed by an END_2D. */
    assert(!soft->scratch->segment_open);
    ToriDraw2D_FontSetOutputScale(1, 1, 1, 1);
    SOFT3D_DBG_FB_POISON_SCAN(soft);

    soft3d_dbg_frame_ab_end();
}
