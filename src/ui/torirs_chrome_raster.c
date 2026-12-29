#include "ui/torirs_chrome_raster.h"

#include "mem/torirs_mem.h"
#include "ui/torirs_chrome_bake.h"
#include "ui/torirs_chrome_picture.h"

#include <assert.h>
#include <math.h>
#include <string.h>

/* A face at a size. The theme uses six; more means the scale has changed, and
 * the old sizes are given back. */
#define RASTER_STRIKE_MAX 12

struct RasterStrike
{
    int face;
    int size;
    /** NULL until a picture shows the byte. */
    struct ToriRSChromeUiGlyph* glyphs[256];
};

struct RasterImage
{
    uint32_t id;
    int w;
    int h;
    uint32_t* argb;
};

struct ToriRSChromeRaster
{
    struct RasterStrike* strikes[RASTER_STRIKE_MAX];
    int strike_count;
    struct RasterImage* images;
    int image_count;
    int image_capacity;
};

/** Where a picture goes, and the clip as left, top, right, bottom. */
struct RasterTarget
{
    uint32_t* argb;
    int w;
    int h;
    int x0;
    int y0;
    int x1;
    int y1;
};

/* ---- glyphs -------------------------------------------------------------- */

static void
raster_drop_strikes(struct ToriRSChromeRaster* raster)
{
    for( int i = 0; i < raster->strike_count; i++ )
    {
        for( int c = 0; c < 256; c++ )
            if( raster->strikes[i]->glyphs[c] )
            {
                ToriMem_Free(ToriMem_Ui(), raster->strikes[i]->glyphs[c]->coverage);
                ToriMem_Free(ToriMem_Ui(), raster->strikes[i]->glyphs[c]);
            }
        ToriMem_Free(ToriMem_Ui(), raster->strikes[i]);
    }
    raster->strike_count = 0;
}

static struct RasterStrike*
raster_strike(struct ToriRSChromeRaster* raster, int face, int size)
{
    struct RasterStrike* strike;

    for( int i = 0; i < raster->strike_count; i++ )
        if( raster->strikes[i]->face == face && raster->strikes[i]->size == size )
            return raster->strikes[i];
    if( raster->strike_count == RASTER_STRIKE_MAX )
        raster_drop_strikes(raster);
    strike = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*strike));
    strike->face = face;
    strike->size = size;
    raster->strikes[raster->strike_count++] = strike;
    return strike;
}

static struct ToriRSChromeUiGlyph const*
raster_glyph(struct RasterStrike* strike, unsigned char byte)
{
    if( !strike->glyphs[byte] )
    {
        strike->glyphs[byte] = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*strike->glyphs[byte]));
        ToriRSChromeGlyphs_UiGlyph(
            strike->face, (float)strike->size / TORIRS_CHROME_TEXT_SIZE_ONE, byte,
            strike->glyphs[byte]);
    }
    return strike->glyphs[byte];
}

/* ---- pixels -------------------------------------------------------------- */

static inline uint32_t
raster_div255(uint32_t v)
{
    return (v + 128 + ((v + 128) >> 8)) >> 8;
}

/** `argb`, straight alpha, over a premultiplied pixel, `coverage` 0..255. */
static inline void
raster_over(uint32_t* at, uint32_t argb, uint32_t coverage)
{
    uint32_t const a = raster_div255((argb >> 24) * coverage);
    uint32_t const keep = 255 - a;
    uint32_t const under = *at;
    uint32_t out;

    if( a == 0 )
        return;
    if( a == 255 )
    {
        *at = argb;
        return;
    }
    out = (a + raster_div255((under >> 24) * keep)) << 24;
    for( int shift = 0; shift <= 16; shift += 8 )
        out |= raster_div255((argb >> shift & 0xFF) * a + (under >> shift & 0xFF) * keep) << shift;
    *at = out;
}

static void
raster_box(struct RasterTarget const* t, int x0, int y0, int x1, int y1, uint32_t argb)
{
    x0 = x0 > t->x0 ? x0 : t->x0;
    y0 = y0 > t->y0 ? y0 : t->y0;
    x1 = x1 < t->x1 ? x1 : t->x1;
    y1 = y1 < t->y1 ? y1 : t->y1;
    for( int y = y0; y < y1; y++ )
    {
        uint32_t* const row = t->argb + (size_t)y * (size_t)t->w;

        if( argb >> 24 == 255 )
            for( int x = x0; x < x1; x++ )
                row[x] = argb;
        else
            for( int x = x0; x < x1; x++ )
                raster_over(&row[x], argb, 255);
    }
}

/** How much of the pixel (px, py) a round box covers, 0..1. */
static float
raster_round_cover(float x, float y, float w, float h, float r, int px, int py)
{
    float const cx = (float)px + 0.5f - x;
    float const cy = (float)py + 0.5f - y;
    float const dx = cx < r ? r - cx : cx > w - r ? cx - (w - r) : 0.0f;
    float const dy = cy < r ? r - cy : cy > h - r ? cy - (h - r) : 0.0f;
    float cover;

    if( w <= 0.0f || h <= 0.0f || cx < 0.0f || cy < 0.0f || cx > w || cy > h )
        return 0.0f;
    if( dx <= 0.0f || dy <= 0.0f )
        return 1.0f;
    cover = r - sqrtf(dx * dx + dy * dy) + 0.5f;
    return cover < 0.0f ? 0.0f : cover > 1.0f ? 1.0f : cover;
}

static float
raster_radius(int radius, float w, float h)
{
    float const most = (w < h ? w : h) / 2.0f;

    return (float)radius < most ? (float)radius : most;
}

/**
 * The ring between a round box and the one `width` inside it, over the part
 * x0..x1, y0..y1. A width of 0 is no ring but the whole box.
 */
static void
raster_round_part(
    struct RasterTarget const* t, int32_t const* box, float r, int width, uint32_t argb, int x0,
    int y0, int x1, int y1)
{
    float const w = (float)box[2];
    float const h = (float)box[3];
    float const inner = r > (float)width ? r - (float)width : 0.0f;

    x0 = x0 > t->x0 ? x0 : t->x0;
    y0 = y0 > t->y0 ? y0 : t->y0;
    x1 = x1 < t->x1 ? x1 : t->x1;
    y1 = y1 < t->y1 ? y1 : t->y1;
    for( int y = y0; y < y1; y++ )
        for( int x = x0; x < x1; x++ )
        {
            float cover = raster_round_cover((float)box[0], (float)box[1], w, h, r, x, y);

            if( width > 0 )
                cover -= raster_round_cover(
                    (float)(box[0] + width), (float)(box[1] + width), w - 2.0f * (float)width,
                    h - 2.0f * (float)width, inner, x, y);
            if( cover > 0.0f )
                raster_over(
                    &t->argb[(size_t)y * (size_t)t->w + (size_t)x], argb,
                    (uint32_t)(cover * 255.0f + 0.5f));
        }
}

static void
raster_fill(struct RasterTarget const* t, int32_t const* a)
{
    uint32_t const argb = (uint32_t)a[5];
    int const right = a[0] + a[2];
    int const bottom = a[1] + a[3];
    float const r = raster_radius(a[4], (float)a[2], (float)a[3]);
    int const c = (int)ceilf(r);

    if( a[2] <= 0 || a[3] <= 0 )
        return;
    if( c <= 0 )
    {
        raster_box(t, a[0], a[1], right, bottom, argb);
        return;
    }
    /* The rows with a corner in them, then the plain ones. */
    raster_round_part(t, a, r, 0, argb, a[0], a[1], right, a[1] + c);
    raster_box(t, a[0], a[1] + c, right, bottom - c, argb);
    raster_round_part(
        t, a, r, 0, argb, a[0], bottom - c > a[1] + c ? bottom - c : a[1] + c, right, bottom);
}

static void
raster_stroke(struct RasterTarget const* t, int32_t const* a)
{
    uint32_t const argb = (uint32_t)a[6];
    int const width = a[5];
    int const right = a[0] + a[2];
    int const bottom = a[1] + a[3];
    float const r = raster_radius(a[4], (float)a[2], (float)a[3]);
    int band = (int)ceilf(r);
    int middle;

    if( a[2] <= 0 || a[3] <= 0 )
        return;
    band = band > width ? band : width;
    middle = bottom - band > a[1] + band ? bottom - band : a[1] + band;
    raster_round_part(t, a, r, width, argb, a[0], a[1], right, a[1] + band);
    raster_round_part(t, a, r, width, argb, a[0], middle, right, bottom);
    if( 2 * width >= a[2] )
    {
        raster_box(t, a[0], a[1] + band, right, bottom - band, argb);
        return;
    }
    raster_box(t, a[0], a[1] + band, a[0] + width, bottom - band, argb);
    raster_box(t, right - width, a[1] + band, right, bottom - band, argb);
}

/** The part of a pixel within `reach` of a middle line, `off` from it. */
static float
raster_line_cover(float off, float reach)
{
    float const cover = reach + 0.5f - fabsf(off);

    return cover < 0.0f ? 0.0f : cover > 1.0f ? 1.0f : cover;
}

static void
raster_line(struct RasterTarget const* t, int32_t const* a)
{
    float const dx = (float)(a[2] - a[0]);
    float const dy = (float)(a[3] - a[1]);
    float const length = sqrtf(dx * dx + dy * dy);
    int const pad = a[4] / 2 + 1;
    int x0 = (a[0] < a[2] ? a[0] : a[2]) - pad;
    int y0 = (a[1] < a[3] ? a[1] : a[3]) - pad;
    int x1 = (a[0] > a[2] ? a[0] : a[2]) + pad;
    int y1 = (a[1] > a[3] ? a[1] : a[3]) + pad;

    if( length <= 0.0f )
        return;
    x0 = x0 > t->x0 ? x0 : t->x0;
    y0 = y0 > t->y0 ? y0 : t->y0;
    x1 = x1 < t->x1 ? x1 : t->x1;
    y1 = y1 < t->y1 ? y1 : t->y1;
    for( int y = y0; y < y1; y++ )
        for( int x = x0; x < x1; x++ )
        {
            float const px = (float)x + 0.5f - (float)a[0];
            float const py = (float)y + 0.5f - (float)a[1];
            float const across = (px * dy - py * dx) / length;
            float const along = (px * dx + py * dy) / length - length / 2.0f;
            float const cover = raster_line_cover(across, (float)a[4] / 2.0f) *
                                raster_line_cover(along, length / 2.0f);

            if( cover > 0.0f )
                raster_over(
                    &t->argb[(size_t)y * (size_t)t->w + (size_t)x], (uint32_t)a[5],
                    (uint32_t)(cover * 255.0f + 0.5f));
        }
}

static void
raster_text(
    struct ToriRSChromeRaster* raster, struct RasterTarget const* t, int32_t const* a, int count)
{
    struct RasterStrike* const strike = raster_strike(raster, a[0], a[1]);

    for( int i = TORIRS_CHROME_OP_TEXT_WORDS; i < count; i++ )
    {
        struct ToriRSChromeUiGlyph const* const glyph =
            raster_glyph(strike, (unsigned char)(a[i] & 0xFF));
        int const left = a[2] + (a[i] >> 8) + glyph->x;
        int const top = a[3] + glyph->y;
        int const x0 = left > t->x0 ? left : t->x0;
        int const y0 = top > t->y0 ? top : t->y0;
        int const x1 = left + glyph->w < t->x1 ? left + glyph->w : t->x1;
        int const y1 = top + glyph->h < t->y1 ? top + glyph->h : t->y1;

        for( int y = y0; y < y1; y++ )
        {
            uint8_t const* const cover = glyph->coverage + (size_t)(y - top) * (size_t)glyph->w;
            uint32_t* const row = t->argb + (size_t)y * (size_t)t->w;

            for( int x = x0; x < x1; x++ )
                if( cover[x - left] )
                    raster_over(&row[x], (uint32_t)a[4], cover[x - left]);
        }
    }
}

static void
raster_image(
    struct ToriRSChromeRaster const* raster, struct RasterTarget const* t, int32_t const* a)
{
    struct RasterImage const* image = NULL;
    int const x0 = a[0] > t->x0 ? a[0] : t->x0;
    int const y0 = a[1] > t->y0 ? a[1] : t->y0;
    int const x1 = a[0] + a[2] < t->x1 ? a[0] + a[2] : t->x1;
    int const y1 = a[1] + a[3] < t->y1 ? a[1] + a[3] : t->y1;

    for( int i = 0; i < raster->image_count && !image; i++ )
        if( raster->images[i].id == (uint32_t)a[4] )
            image = &raster->images[i];
    if( !image )
        return;
    for( int y = y0; y < y1; y++ )
    {
        uint32_t const* const from =
            image->argb + (size_t)((y - a[1]) * image->h / a[3]) * (size_t)image->w;
        uint32_t* const row = t->argb + (size_t)y * (size_t)t->w;

        for( int x = x0; x < x1; x++ )
            raster_over(&row[x], from[(x - a[0]) * image->w / a[2]], (uint32_t)a[5]);
    }
}

static void
raster_clip(struct RasterTarget* t, int x, int y, int w, int h)
{
    t->x0 = x > 0 ? x : 0;
    t->y0 = y > 0 ? y : 0;
    t->x1 = x + w < t->w ? x + w : t->w;
    t->y1 = y + h < t->h ? y + h : t->h;
}

/* ---- the painter --------------------------------------------------------- */

struct ToriRSChromeRaster*
ToriRSChromeRaster_New(void)
{
    return ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(struct ToriRSChromeRaster));
}

void
ToriRSChromeRaster_Free(struct ToriRSChromeRaster* raster)
{
    if( !raster )
        return;
    raster_drop_strikes(raster);
    for( int i = 0; i < raster->image_count; i++ )
        ToriMem_Free(ToriMem_Ui(), raster->images[i].argb);
    ToriMem_Free(ToriMem_Ui(), raster->images);
    ToriMem_Free(ToriMem_Ui(), raster);
}

void
ToriRSChromeRaster_SetImage(
    struct ToriRSChromeRaster* raster, struct ToriRSChromeImage const* image)
{
    struct RasterImage* keep;
    size_t bytes;
    int at = 0;

    assert(raster);
    assert(image);
    assert(image->argb);
    assert(image->w > 0);
    assert(image->h > 0);
    while( at < raster->image_count && raster->images[at].id != image->id )
        at++;
    if( at == raster->image_capacity )
    {
        raster->image_capacity = raster->image_capacity ? raster->image_capacity * 2 : 16;
        raster->images = ToriMem_Realloc(
            ToriMem_Ui(), raster->images, (size_t)raster->image_capacity * sizeof(*raster->images));
    }
    keep = &raster->images[at];
    if( at == raster->image_count )
        raster->image_count++;
    else
        ToriMem_Free(ToriMem_Ui(), keep->argb);
    bytes = (size_t)image->w * (size_t)image->h * sizeof(*keep->argb);
    keep->id = image->id;
    keep->w = image->w;
    keep->h = image->h;
    keep->argb = ToriMem_Calloc(ToriMem_Ui(), 1, bytes);
    memcpy(keep->argb, image->argb, bytes);
}

void
ToriRSChromeRaster_Paint(
    struct ToriRSChromeRaster* raster, int32_t const* words, int count, uint32_t* argb, int w,
    int h)
{
    struct RasterTarget t = { argb, w, h, 0, 0, w, h };
    int32_t const* a;
    int n;
    int at = 0;
    int op;

    assert(raster);
    assert(argb);
    assert(w > 0);
    assert(h > 0);
    while( (op = ToriRSChromePicture_Next(words, count, &at, &a, &n)) != 0 )
    {
        switch( op )
        {
        case TORIRS_CHROME_OP_CLIP:
            raster_clip(&t, a[0], a[1], a[2], a[3]);
            break;
        case TORIRS_CHROME_OP_FILL:
            raster_fill(&t, a);
            break;
        case TORIRS_CHROME_OP_STROKE:
            raster_stroke(&t, a);
            break;
        case TORIRS_CHROME_OP_LINE:
            raster_line(&t, a);
            break;
        case TORIRS_CHROME_OP_TEXT:
            raster_text(raster, &t, a, n);
            break;
        case TORIRS_CHROME_OP_IMAGE:
            raster_image(raster, &t, a);
            break;
        default:
            break;
        }
    }
}
