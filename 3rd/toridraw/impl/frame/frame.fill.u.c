#ifndef TORIDRAW_IMPL_FRAME_FILL_U_C
#define TORIDRAW_IMPL_FRAME_FILL_U_C

/*
 * Spans under a visibility word: bit k is pixel k of the span.
 *
 * What the raster kernels quantise stays anchored to the span's own start -- the
 * palette is looked up every four pixels, texture coordinates are worked out every
 * eight -- so hiding part of a span never changes the rest of it.
 */

#include "impl/frame/frame.coverage.u.c"

/* ---- Solid ------------------------------------------------------------- */

/** Every pixel of the span shows. */
FRAME_INLINE void
frame_fill_whole(toripixel_t* to, int n, int colour, int step4, bool flat)
{
    int rgb = flat ? colour : 0;
    while( n >= 4 )
    {
        if( !flat )
            rgb = ToriDraw_Hsl16Ish8ToPixel(colour);
        frame_pixels4_store(to, frame_pixels4_splat(rgb));
        to += 4;
        n -= 4;
        if( !flat )
            colour = toridraw_wrap_add(colour, step4);
    }
    if( n )
    {
        if( !flat )
            rgb = ToriDraw_Hsl16Ish8ToPixel(colour);
        to[0] = rgb;
        to[n > 1 ? 1 : 0] = rgb;
        to[n > 2 ? 2 : 0] = rgb;
    }
}

/** Some do. `visible` is not zero. `careful`: a write of four could reach a row
 *  that is another core's. */
FRAME_INLINE void
frame_fill_some(
    toripixel_t* to, uint64_t visible, int colour, int step4, bool flat, bool careful)
{
    do
    {
        int const block = frame_first_bit(visible) >> 2;
        unsigned int const bits = (unsigned int)(visible >> (block * 4)) & 15;
        int const rgb = flat ? colour
                             : ToriDraw_Hsl16Ish8ToPixel(toridraw_wrap_add(
                                   colour, toridraw_wrap_mul(block, step4)));
        toripixel_t* const at = to + block * 4;
        if( careful )
        {
            for( int k = 0; k < 4; k++ )
                if( bits >> k & 1 )
                    at[k] = rgb;
        }
        else
            frame_pixels4_store(
                at, frame_pixels4_select(
                        frame_pixels4_mask(bits), frame_pixels4_splat(rgb),
                        frame_pixels4_load(at)));
        visible &= ~(15ull << (block * 4));
    } while( visible );
}

/* ---- Translucent ------------------------------------------------------- */

static struct FrameFragment*
frame_fragment_push(struct FrameTarget* t)
{
    if( __builtin_expect(t->fragment_count == t->fragment_capacity, 0) )
        frame_reserve(
            (void**)&t->fragments, &t->fragment_capacity, t->fragment_count + 1,
            sizeof(*t->fragments));
    return &t->fragments[t->fragment_count++];
}

/** Blend one run over what is there. */
static void
frame_fragment_draw(struct FrameTarget* t, const struct FrameFragment* f)
{
    uint64_t visible = f->visible;
    uint32_t const alpha = (uint32_t)f->alpha, under = 0xFF - alpha;
    while( visible )
    {
        int const block = frame_first_bit(visible) >> 2;
        unsigned int const bits = (unsigned int)(visible >> (block * 4)) & 15;
        uint32_t const over = (uint32_t)ToriDraw_Hsl16Ish8ToPixel(
            toridraw_wrap_add(f->colour, toridraw_wrap_mul(block, f->step)));
        uint32_t const add = ((((over & 0xFF00FF) * alpha) >> 8) & 0xFF00FF) +
                             ((((over & 0xFF00) * alpha) >> 8) & 0xFF00);
        toripixel_t* const at = t->pixels + f->offset + block * 4;
        visible &= ~(15ull << (block * 4));
        if( __builtin_expect(f->x + block * 4 + 4 > t->x_room, 0) )
        {
            for( int k = 0; k < 4; k++ )
                if( bits >> k & 1 )
                {
                    uint32_t const base = (uint32_t)at[k];
                    at[k] = (toripixel_t)(((((base & 0xFF00FF) * under) >> 8) & 0xFF00FF) +
                                          ((((base & 0xFF00) * under) >> 8) & 0xFF00) + add);
                }
            continue;
        }
        {
            struct FramePixels4 const old = frame_pixels4_load(at);
            frame_pixels4_store(
                at, frame_pixels4_select(
                        frame_pixels4_mask(bits), frame_pixels4_blend(old, under, add), old));
        }
    }
}

/* ---- Textured ---------------------------------------------------------- */

struct FrameTexture
{
    int au, bv, cw;
    int au_x, bv_x, cw_x;
    int shade, shade_x;
    int* texels;
    int width;
};

/** A colour no textured span can produce: they leave the top byte zero. */
#define FRAME_UNTOUCHED 0xFFFFFFFFu

/** Eight texels along a line, shaded and written through a mask. Returns the
 *  pixels that became opaque. */
FRAME_INLINE unsigned int
frame_texture_line8(
    toripixel_t* to, const int* texels, int us, int vs, int su, int sv, int shift, int u_mask,
    int v_mask, int shade, unsigned int bits, bool keyed)
{
    uint32_t texel[8];
    struct FramePixels4 low, high;
    struct FramePixels4 low_mask = frame_pixels4_mask(bits & 15);
    struct FramePixels4 high_mask = frame_pixels4_mask(bits >> 4);
#pragma GCC unroll 8
    for( int k = 0; k < 8; k++ )
    {
        int const u = toridraw_wrap_add(us, toridraw_wrap_mul(su, k));
        int const v = toridraw_wrap_add(vs, toridraw_wrap_mul(sv, k));
        texel[k] = (uint32_t)texels[((u >> shift) & u_mask) + (v & v_mask)];
    }
    low = frame_pixels4_of(texel[0], texel[1], texel[2], texel[3]);
    high = frame_pixels4_of(texel[4], texel[5], texel[6], texel[7]);
    if( keyed )
    {
        low_mask = frame_pixels4_and(low_mask, frame_pixels4_not_zero(low));
        high_mask = frame_pixels4_and(high_mask, frame_pixels4_not_zero(high));
        bits = frame_pixels4_bits(low_mask) | frame_pixels4_bits(high_mask) << 4;
    }
    frame_pixels4_store(
        to, frame_pixels4_select(
                low_mask, frame_pixels4_shade(low, shade), frame_pixels4_load(to)));
    frame_pixels4_store(
        to + 4, frame_pixels4_select(
                    high_mask, frame_pixels4_shade(high, shade), frame_pixels4_load(to + 4)));
    return bits;
}

/*
 * Where a block starts and ends in the texture. The raster kernels have two ways to
 * divide, and the build picks one (tex_tri_asm.h); this follows it.
 */
FRAME_INLINE void
frame_texture_at(int au, int bv, int w, int width, int* u, int* v)
{
#if TORIDRAW_TEXTURE_DIVIDE
    *u = clamp(au / w, 0, width - 1);
    *v = bv / w;
#else
    float const inverse = 1.0f / (float)w;
    *u = tex_span_u_quotient(au, inverse, width);
    *v = tex_span_wrapped_quotient(bv, w, inverse);
#endif
}

/**
 * Part of a perspective span: from screen column `x`, the pixels in `visible`.
 * Returns those that became opaque.
 *
 * Whole blocks of eight, each through a mask, from the first that shows to the last.
 * The raster kernels end a span with a loop of one to seven pixels. Half of all
 * textured spans are nothing but that loop, and its length cannot be guessed; a
 * masked block costs the same whatever its length. Needs eight writable pixels past
 * the span.
 */
FRAME_INLINE uint64_t
frame_texture_perspective(
    const struct FrameTarget* t, const struct FrameTexture* tex, toripixel_t* row, int x,
    uint64_t visible, bool keyed)
{
    int const shift = tex->width == 128 ? 7 : 6;
    int const u_mask = tex->width - 1, v_mask = u_mask << shift;
    int const first = frame_first_bit(visible) >> 3;
    int const last = (63 - __builtin_clzll(visible)) >> 3;
    int const from_middle = x + first * 8 - (t->width >> 1);
    int au = toridraw_wrap_add(tex->au, toridraw_wrap_mul(tex->au_x, from_middle));
    int bv = toridraw_wrap_add(tex->bv, toridraw_wrap_mul(tex->bv_x, from_middle));
    int cw = toridraw_wrap_add(tex->cw, toridraw_wrap_mul(tex->cw_x, from_middle));
    int shade = toridraw_wrap_add(tex->shade, toridraw_wrap_mul(tex->shade_x, x + first * 8));
    int const au8 = toridraw_wrap_shl(tex->au_x, 3), bv8 = toridraw_wrap_shl(tex->bv_x, 3);
    int const cw8 = toridraw_wrap_shl(tex->cw_x, 3), shade8 = toridraw_wrap_shl(tex->shade_x, 3);
    uint64_t drawn = 0;
    int w = cw >> shift, u = 0, v = 0;
    if( w != 0 )
        frame_texture_at(au, bv, w, tex->width, &u, &v);
    for( int b = first; b <= last; b++ )
    {
        unsigned int const bits = (unsigned int)(visible >> (b * 8)) & 0xFF;
        toripixel_t* const to = row + x + b * 8;
        int const w_next = toridraw_wrap_add(cw, cw8) >> shift;
        int u_next = 0, v_next = 0;
        if( w_next != 0 )
            frame_texture_at(
                toridraw_wrap_add(au, au8), toridraw_wrap_add(bv, bv8), w_next, tex->width,
                &u_next, &v_next);
        if( __builtin_expect(
                w != 0 && w_next != 0 && tex_span_lerp8_fits(v, v_next, tex->width), 1) )
            drawn |= (uint64_t)frame_texture_line8(
                         to, tex->texels, toridraw_wrap_shl(u, shift),
                         tex_span_wrapped_scan_start(v, tex->width, shift),
                         toridraw_wrap_shl(u_next - u, shift - 3),
                         toridraw_wrap_shl(v_next - v, shift - 3), shift, u_mask, v_mask,
                         shade >> 8, bits, keyed)
                     << (b * 8);
        else if( w != 0 )
        {
            toripixel_t block[8];
            memset(block, 0xFF, sizeof(block));
            tex_span_exact_block(
                block, 0, tex->texels, 8, au, bv, cw, tex->au_x, tex->bv_x, tex->cw_x, shade >> 8,
                tex->width, shift, keyed);
            for( int k = 0; k < 8; k++ )
                if( (bits >> k & 1) && (uint32_t)block[k] != FRAME_UNTOUCHED )
                {
                    to[k] = block[k];
                    drawn |= 1ull << (b * 8 + k);
                }
        }
        w = w_next;
        u = u_next;
        v = v_next;
        au = toridraw_wrap_add(au, au8);
        bv = toridraw_wrap_add(bv, bv8);
        cw = toridraw_wrap_add(cw, cw8);
        shade = toridraw_wrap_add(shade, shade8);
    }
    return drawn;
}

/** An affine span: one line through the texture from end to end of the row. */
struct FrameTextureLine
{
    int us, vs, su, sv;
};

/** `x0` to `x1` is the whole span, whatever of it shows. */
static void
frame_texture_line_setup(
    const struct FrameTarget* t, const struct FrameTexture* tex, int x0, int x1,
    struct FrameTextureLine* line)
{
    int const shift = tex->width == 128 ? 7 : 6;
    int const from_middle = x0 - (t->width >> 1), width = x1 - x0;
    int const au = toridraw_wrap_add(tex->au, toridraw_wrap_mul(tex->au_x, from_middle));
    int const bv = toridraw_wrap_add(tex->bv, toridraw_wrap_mul(tex->bv_x, from_middle));
    int const cw = toridraw_wrap_add(tex->cw, toridraw_wrap_mul(tex->cw_x, from_middle));
    int const w = cw >> shift;
    int const w_end = toridraw_add_mul32(cw, tex->cw_x, width) >> shift;
    int u = 0, v = 0, u_end = 0, v_end = 0;
    if( w != 0 )
    {
        u = au / w;
        v = bv / w;
    }
    if( w_end != 0 )
    {
        u_end = toridraw_add_mul32(au, tex->au_x, width) / w_end;
        v_end = toridraw_add_mul32(bv, tex->bv_x, width) / w_end;
    }
    u = clamp(u, 0, tex->width - 1);
    u_end = clamp(u_end, 0, tex->width - 1);
    line->us = toridraw_wrap_shl(u, shift);
    line->vs = toridraw_wrap_shl(v, shift);
    line->su = toridraw_wrap_shl(u_end - u, shift) / width;
    line->sv = toridraw_wrap_shl(toridraw_wrap_sub(v_end, v), shift) / width;
}

/** frame_texture_perspective for an affine span that starts at `x0`. */
FRAME_INLINE uint64_t
frame_texture_affine(
    const struct FrameTexture* tex, const struct FrameTextureLine* line, toripixel_t* row, int x0,
    int x, uint64_t visible, bool keyed)
{
    int const shift = tex->width == 128 ? 7 : 6;
    int const u_mask = tex->width - 1, v_mask = u_mask << shift;
    int const first = frame_first_bit(visible) >> 3;
    int const last = (63 - __builtin_clzll(visible)) >> 3;
    uint64_t drawn = 0;
    for( int b = first; b <= last; b++ )
    {
        int const at = x + b * 8;
        unsigned int const bits = (unsigned int)(visible >> (b * 8)) & 0xFF;
        int const us = toridraw_wrap_add(line->us, toridraw_wrap_mul(line->su, at - x0));
        int const vs = toridraw_wrap_add(line->vs, toridraw_wrap_mul(line->sv, at - x0));
        int const shade = toridraw_wrap_add(tex->shade, toridraw_wrap_mul(tex->shade_x, at));
        drawn |= (uint64_t)frame_texture_line8(
                     row + at, tex->texels, us, vs, line->su, line->sv, shift, u_mask, v_mask,
                     shade >> 8, bits, keyed)
                 << (b * 8);
    }
    return drawn;
}

/** Either, against the right edge, where a block would run into the next row: drawn
 *  on a spare row, and only its own pixels copied. `line` is NULL for perspective. */
static __attribute__((noinline)) uint64_t
frame_texture_at_edge(
    struct FrameTarget* t, const struct FrameTexture* tex, const struct FrameTextureLine* line,
    toripixel_t* row, int x0, int x, uint64_t visible, bool keyed)
{
    toripixel_t* const spare = t->spare_row;
    uint64_t const drawn =
        line ? frame_texture_affine(tex, line, spare, x0, x, visible, keyed)
             : frame_texture_perspective(t, tex, spare, x, visible, keyed);
    for( uint64_t left = drawn; left; left &= left - 1 )
    {
        int const k = frame_first_bit(left);
        row[x + k] = spare[x + k];
    }
    return drawn;
}

#endif
