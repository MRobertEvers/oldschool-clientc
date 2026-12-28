#ifndef TORIDRAW_IMPL_FRAME_COVERAGE_U_C
#define TORIDRAW_IMPL_FRAME_COVERAGE_U_C

/*
 * Coverage: one bit per pixel, and above it one bit per 8x8 block.
 *
 * The bit rows are addressed by BYTE. An unaligned 64-bit load at x >> 3,
 * shifted by x & 7, holds at least 57 pixels from x on, so a span of up to
 * FRAME_PIECE pixels is one load, one test and one store whatever it straddles.
 *
 * The block bits are brought up to date once per model, over the box the model
 * touched. Late is safe: a stale block bit says "maybe visible".
 *
 * Everything here is in the clip rectangle's own coordinates: (0, 0) is its top
 * left, as it is for the raster kernels.
 */

#include "impl/frame/frame.pixels4.dispatch.h"

/** Pixels handled per coverage word. A multiple of the 4- and 8-pixel phases. */
#define FRAME_PIECE 56

/** A run of pixels waiting for what is behind it. */
struct FrameFragment
{
    uint64_t visible;
    int offset;
    int x;
    int colour;
    int step;
    /** FRAME_FRAGMENT_MODEL: not a run but the deferred model `offset`. */
    int alpha;
};
#define FRAME_FRAGMENT_MODEL (-1)

/**
 * A model that has to see what is behind it to draw itself: one with a depth
 * buffer of its own. It is drawn at the end, over a copy, and the pixels nothing
 * nearer covered are copied back.
 */
struct FrameDeferred
{
    const struct ToriDraw_FrameModel* model;
    int x0, x1, y0, y1;
    /** Its rows of visible bits in `deferred_bits`: x0 is a multiple of eight. */
    size_t bits;
    int bits_stride;
};

/** Where triangles go: the picture, a band of it, or a sheet. */
struct FrameTarget
{
    int width, height;
    /** Rows that may be written. */
    int y_from, y_to;
    toripixel_t* pixels;
    int stride;
    /** Vector writes may touch, and leave alone, pixels left of this column. */
    int x_room;
    uint8_t* cover;
    int cover_stride;
    /** NULL for a sheet, which is too small to be worth blocks. */
    uint64_t* full;
    int block_words;
    int camera_cot16;

    /** What the model in hand has touched. */
    int box_x0, box_x1, box_y0, box_y1;

    struct FrameFragment* fragments;
    int fragment_count, fragment_capacity;
    struct FrameDeferred* deferred;
    int deferred_count, deferred_capacity;
    uint8_t* deferred_bits;
    size_t deferred_bits_used, deferred_bits_capacity;
    /** One row, for spans that would run past x_room. */
    toripixel_t* spare_row;
    int spare_row_capacity;
};

/** Grow `*items` to hold `count`, by at least half as much again. */
static void
frame_reserve(void** items, int* capacity, int count, size_t size)
{
    int grown;
    if( count <= *capacity )
        return;
    grown = *capacity + *capacity / 2;
    grown = grown < count ? count : grown;
    grown = grown < 64 ? 64 : grown;
    *items = TORIDRAW_REALLOC(*items, (size_t)grown * size);
    assert(*items);
    *capacity = grown;
}

FRAME_INLINE uint64_t
frame_load64(const uint8_t* p)
{
    uint64_t v;
    memcpy(&v, p, sizeof(v));
    return v;
}

FRAME_INLINE void
frame_store64(uint8_t* p, uint64_t v)
{
    memcpy(p, &v, sizeof(v));
}

static int
frame_first_bit(uint64_t v)
{
    return __builtin_ctzll(v);
}

/** Room for a 64-bit load at the last pixel. */
static int
frame_cover_stride(int width)
{
    return (width + 63) / 64 * 8 + 8;
}

static void
frame_coverage_clear(struct FrameTarget* t)
{
    int const blocks_high = (t->height + 7) / 8, rows = blocks_high * 8;
    int const last = t->width - 1;
    memset(t->cover, 0, (size_t)rows * (size_t)t->cover_stride);
    memset(t->full, 0, (size_t)blocks_high * (size_t)t->block_words * sizeof(*t->full));
    /* No raster kernel writes the last column (x_end clamps to width - 1), and
     * nothing writes past the edges. Calling those pixels covered is what lets a
     * block on the border become full. */
    for( int y = 0; y < rows; y++ )
    {
        uint8_t* const row = t->cover + (size_t)y * (size_t)t->cover_stride;
        if( y >= t->height )
        {
            memset(row, 0xFF, (size_t)t->cover_stride);
            continue;
        }
        row[last >> 3] |= (uint8_t)(0xFF << (last & 7));
        memset(row + (last >> 3) + 1, 0xFF, (size_t)(t->cover_stride - (last >> 3) - 1));
    }
}

/** One bit per byte of `v` that is all ones. */
FRAME_INLINE uint64_t
frame_full_bytes(uint64_t v)
{
    v &= v >> 4;
    v &= v >> 2;
    v &= v >> 1;
    v &= 0x0101010101010101ull;
    return (v * 0x0102040810204080ull) >> 56;
}

FRAME_INLINE void
frame_box_reset(struct FrameTarget* t)
{
    t->box_x0 = t->box_y0 = INT32_MAX;
    t->box_x1 = t->box_y1 = INT32_MIN;
}

FRAME_INLINE void
frame_box_add(struct FrameTarget* t, int x0, int x1, int y0, int y1)
{
    t->box_x0 = x0 < t->box_x0 ? x0 : t->box_x0;
    t->box_x1 = x1 > t->box_x1 ? x1 : t->box_x1;
    t->box_y0 = y0 < t->box_y0 ? y0 : t->box_y0;
    t->box_y1 = y1 > t->box_y1 ? y1 : t->box_y1;
}

/** Bring the block bits under the box up to date. */
static void
frame_coverage_refresh(struct FrameTarget* t)
{
    int const x0 = t->box_x0 < 0 ? 0 : t->box_x0;
    int const x1 = t->box_x1 >= t->width ? t->width - 1 : t->box_x1;
    int const y0 = t->box_y0 < t->y_from ? t->y_from : t->box_y0;
    int const y1 = t->box_y1 >= t->y_to ? t->y_to - 1 : t->box_y1;
    if( x0 > x1 || y0 > y1 )
        return;
    for( int row = y0 >> 3; row <= y1 >> 3; row++ )
    {
        const uint8_t* const rows = t->cover + (size_t)(row * 8) * (size_t)t->cover_stride;
        uint64_t* const full = t->full + row * t->block_words;
        for( int w = x0 >> 6; w <= x1 >> 6; w++ )
        {
            int const shift = (w & 7) * 8;
            const uint8_t* const p = rows + w * 8;
            uint64_t all;
            if( ((full[w >> 3] >> shift) & 0xFF) == 0xFF )
                continue;
            all = frame_load64(p);
            for( int k = 1; k < 8; k++ )
                all &= frame_load64(p + k * t->cover_stride);
            full[w >> 3] |= frame_full_bytes(all) << shift;
        }
    }
}

/** Whether nothing inside the box can show. Inclusive; may lie off screen. */
FRAME_INLINE bool
frame_box_hidden(const struct FrameTarget* t, int x0, int x1, int y0, int y1)
{
    int b0, b1;
    x0 = x0 < 0 ? 0 : x0;
    x1 = x1 >= t->width ? t->width - 1 : x1;
    y0 = y0 < t->y_from ? t->y_from : y0;
    y1 = y1 >= t->y_to ? t->y_to - 1 : y1;
    if( x0 > x1 || y0 > y1 )
        return true;
    b0 = x0 >> 3;
    b1 = x1 >> 3;
    for( int row = y0 >> 3; row <= y1 >> 3; row++ )
    {
        const uint64_t* const full = t->full + row * t->block_words;
        for( int w = b0 >> 6; w <= b1 >> 6; w++ )
        {
            uint64_t want = ~0ull;
            if( w == b0 >> 6 )
                want &= ~0ull << (b0 & 63);
            if( w == b1 >> 6 )
                want &= ~0ull >> (63 - (b1 & 63));
            if( want & ~full[w] )
                return false;
        }
    }
    return true;
}

/** The widest box the small kernels take. */
#define FRAME_SMALL 16

FRAME_INLINE uint64_t
frame_open_rows(const uint8_t* at, int stride, uint64_t want, int rows)
{
    uint64_t open = 0;
    /* Always eight reads: how high a triangle is cannot be guessed. Past its last
     * row the read stays put; the next row may be another core's. */
#pragma GCC unroll 8
    for( int k = 1; k <= 8; k++ )
    {
        uint32_t word;
        memcpy(&word, at, sizeof(word));
        open |= ~(uint64_t)word;
        at += k < rows ? stride : 0;
    }
    return open & want;
}

/**
 * frame_box_hidden asked of the pixels, for a small box wholly on screen. No branch
 * but the loop's own: a box is a handful of rows, and a test that leaves early costs
 * a misprediction, which is dearer than the rows it saves.
 */
FRAME_INLINE bool
frame_small_hidden(const struct FrameTarget* t, int x, int width, int y0, int y1)
{
    const uint8_t* at = t->cover + (ptrdiff_t)y0 * t->cover_stride + (x >> 3);
    uint64_t const want = ((1ull << width) - 1) << (x & 7);
    uint64_t open = 0;
    int rows = y1 - y0;
    if( __builtin_expect(rows <= 8, 1) )
        return frame_open_rows(at, t->cover_stride, want, rows) == 0;
    for( ; rows > 0; rows -= 8, at += 8 * t->cover_stride )
        open |= frame_open_rows(at, t->cover_stride, want, rows);
    return open == 0;
}

#endif
