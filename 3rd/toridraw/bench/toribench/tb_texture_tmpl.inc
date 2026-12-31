/*
 * One textured triangle kernel (perspective, one light a corner): a WALK round
 * a ROW, both chosen by the includer. No include guard; tb_variants.u.c includes
 * it once per cell.
 *
 *   TBT_FN      the function's name
 *   TBT_WALK    1 branching, 2 sort, 3 segment
 *   TBT_DIVIDE  1 integer divides, 0 a float reciprocal
 *   TBT_CHECK   1 a block the straight line would smear is divided per pixel
 *   TBT_CARRY   1 a block starts from the last one's end, 0 it divides again
 *   TBT_KEYED   1 texel 0 is a hole
 *
 * Where the library has the same cell, tb_suite_check holds this to it pixel for
 * pixel. `sort` takes its pixels from `branching`: the library has no textured
 * sort kernel to copy.
 */

#define TBT_CAT_(a, b) a##b
#define TBT_CAT(a, b) TBT_CAT_(a, b)

#if TBT_DIVIDE
#define TBT_U(n, w) clamp((n) / (w), 0, texture_width - 1)
#define TBT_V(n, w) ((n) / (w))
#define TBT_INVERSE(name, w) ((void)0)
#else
#define TBT_U(n, w) tex_span_u_quotient(n, inverse, texture_width)
#define TBT_V(n, w) tex_span_wrapped_quotient(n, w, inverse)
#define TBT_INVERSE(name, w) float const name = 1.0f / (float)(w)
#endif

/** One run of pixels, already clipped; every plane is at its first pixel. */
static inline void
TBT_CAT(TBT_FN, _row)(
    toripixel_t* RESTRICT pixels,
    int offset,
    int count,
    int au,
    int bv,
    int cw,
    int step_au,
    int step_bv,
    int step_cw,
    int shade_ish8,
    int step_shade_ish8,
    const int* RESTRICT texels,
    int texture_width,
    int shift,
    int u_mask,
    int v_mask)
{
    int const step_au8 = toridraw_wrap_shl(step_au, 3);
    int const step_bv8 = toridraw_wrap_shl(step_bv, 3);
    int const step_cw8 = toridraw_wrap_shl(step_cw, 3);
    int const step_shade8 = toridraw_wrap_shl(step_shade_ish8, 3);
    int u = 0, v = 0;
#if TBT_CARRY
    bool have = false;
#else
    bool const have = false;
#endif
    (void)u_mask;
    for( ; count > 0; count -= 8 )
    {
        int const w = cw >> shift;
        int const pixels_here = count < 8 ? count : 8;
        if( w != 0 )
        {
            int const w_next = (cw + step_cw8) >> shift;
            int const shade = shade_ish8 >> 8;
            int u_next, v_next;
            if( !have )
            {
                TBT_INVERSE(inverse, w);
                u = TBT_U(au, w);
                v = TBT_V(bv, w);
            }
            u_next = u;
            v_next = v;
            if( w_next != 0 )
            {
                TBT_INVERSE(inverse, w_next);
                u_next = TBT_U(au + step_au8, w_next);
                v_next = TBT_V(bv + step_bv8, w_next);
            }
#if TBT_CHECK
            if( w_next == 0 || !tex_span_lerp8_fits(v, v_next, texture_width) )
                tex_span_exact_block(
                    pixels, offset, texels, pixels_here, au, bv, cw, step_au, step_bv, step_cw,
                    shade, texture_width, shift, TBT_KEYED);
            else
#endif
            {
                int const su = toridraw_wrap_shl(u_next - u, shift - 3);
                int const sv = toridraw_wrap_shl(v_next - v, shift - 3);
                int u_scan = toridraw_wrap_shl(u, shift);
                int v_scan = tex_span_wrapped_scan_start(v, texture_width, shift);
                if( pixels_here == 8 )
                {
#if TBT_KEYED
                    raster_linear_transparent_blend_lerp8(
#else
                    raster_linear_opaque_blend_lerp8(
#endif
                        pixels, offset, (const uint32_t*)texels, u_scan, v_scan, su, sv, shift,
                        shade);
                }
                else
                    for( int i = 0; i < pixels_here; i++ )
                    {
                        int const texel =
                            texels[((u_scan >> shift) & u_mask) + (v_scan & v_mask)];
                        if( !TBT_KEYED || texel != 0 )
                            pixels[offset + i] =
                                toritexel_to_pixel(toritexel_shade_blend(texel, shade));
                        u_scan += su;
                        v_scan += sv;
                    }
            }
            u = u_next;
            v = v_next;
#if TBT_CARRY
            have = w_next != 0;
#endif
        }
#if TBT_CARRY
        else
            have = false;
#endif
        au += step_au8;
        bv += step_bv8;
        cw += step_cw8;
        offset += 8;
        shade_ish8 = toridraw_wrap_add(shade_ish8, step_shade8);
    }
}

#define TBT_ARGUMENTS                                                                              \
    toripixel_t *RESTRICT pixels, int stride, int width, int height, int cot16, int x0, int x1,    \
        int x2, int y0, int y1, int y2, const struct ToriDraw_TexturePlane32 *plane, int shade0,   \
        int shade1, int shade2, const int *RESTRICT texels, int texture_width

/* What every walk does for a row whose ends are known. */
#define TBT_ROW_AT(first_, count_)                                                                 \
    do                                                                                             \
    {                                                                                              \
        int const at_ = (first_), n_ = (count_);                                                   \
        int const centered = at_ - (width >> 1);                                                   \
        if( n_ > 0 )                                                                               \
            TBT_CAT(TBT_FN, _row)(                                                                 \
                pixels, offset + at_, n_, au + plane->term[0].x * centered,                        \
                bv + plane->term[1].x * centered, cw + plane->term[2].x * centered,                \
                plane->term[0].x, plane->term[1].x, plane->term[2].x,                              \
                toridraw_wrap_add(shade_ish8, toridraw_wrap_mul(shade_x, at_)), shade_x, texels,   \
                texture_width, shift, texture_width - 1, v_mask);                                  \
        au += plane->term[0].y;                                                                    \
        bv += plane->term[1].y;                                                                    \
        cw += plane->term[2].y;                                                                    \
        shade_ish8 = toridraw_wrap_add(shade_ish8, shade_y);                                       \
        offset += stride;                                                                          \
    } while( 0 )

#if TBT_WALK != 3

/** Corners in order, top to bottom. */
static inline void
TBT_CAT(TBT_FN, _ordered)(TBT_ARGUMENTS)
{
    int const dx_AC = x2 - x0, dy_AC = y2 - y0, dx_AB = x1 - x0, dy_AB = y1 - y0;
    int const dy_BC = y2 - y1;
    int const sarea = dx_AC * dy_AB - dx_AB * dy_AC;
    int const shift = (texture_width & 0x80) ? 7 : 6;
    int const v_mask = shift == 7 ? 0x3F80 : 0x0FC0;
    int step_AC, step_AB, step_BC, edge_AC, edge_AB, edge_BC;
    int shade_x, shade_y, shade_ish8, au, bv, cw, offset;
    (void)cot16;
    if( sarea == 0 )
        return;
    step_AC = dy_AC > 0 ? toridraw_wrap_shl(dx_AC, 16) / dy_AC : 0;
    step_AB = dy_AB > 0 ? toridraw_wrap_shl(dx_AB, 16) / dy_AB : 0;
    step_BC = dy_BC > 0 ? toridraw_wrap_shl(x2 - x1, 16) / dy_BC : 0;
    {
        int const ab = shade1 - shade0, ac = shade2 - shade0;
        shade_y = toridraw_wrap_shl(dx_AC * ab - dx_AB * ac, 9) / sarea;
        shade_x = toridraw_wrap_shl(dy_AB * ac - dy_AC * ab, 9) / sarea;
    }
    shade_ish8 = toridraw_wrap_add(
        toridraw_wrap_sub(toridraw_wrap_shl(shade0, 9), toridraw_wrap_mul(shade_x, x0)), shade_x);
    edge_AC = toridraw_wrap_shl(x0, 16);
    edge_AB = toridraw_wrap_shl(x0, 16);
    edge_BC = toridraw_wrap_shl(x1, 16);
    if( y0 < 0 )
    {
        edge_AC -= step_AC * y0;
        if( y1 > 0 )
            edge_AB -= step_AB * y0;
        shade_ish8 = toridraw_wrap_sub(shade_ish8, toridraw_wrap_mul(shade_y, y0));
        y0 = 0;
    }
    if( y1 < 0 )
    {
        edge_BC -= step_BC * y1;
        y1 = 0;
    }
    au = plane->term[0].base + plane->term[0].y * (y0 - (height >> 1));
    bv = plane->term[1].base + plane->term[1].y * (y0 - (height >> 1));
    cw = plane->term[2].base + plane->term[2].y * (y0 - (height >> 1));
    offset = y0 * stride;
    if( y1 > height )
        y1 = y2 = height;
    else if( y2 > height )
        y2 = height;

#define TBT_CLIPPED_ROW(LEFT, RIGHT)                                                               \
    do                                                                                             \
    {                                                                                              \
        int first = ((LEFT) - 1) >> 16, last = (RIGHT) >> 16;                                      \
        if( first < 0 )                                                                            \
            first = 0;                                                                             \
        if( last >= width )                                                                        \
            last = width - 1;                                                                      \
        TBT_ROW_AT(first, last - first);                                                           \
    } while( 0 )

#if TBT_WALK == 1
#define TBT_HALF(rows_, LEFT, STEP_LEFT, RIGHT, STEP_RIGHT)                                        \
    for( int rows = (rows_); rows > 0; rows-- )                                                    \
    {                                                                                              \
        TBT_CLIPPED_ROW(LEFT, RIGHT);                                                              \
        LEFT += STEP_LEFT;                                                                         \
        RIGHT += STEP_RIGHT;                                                                       \
    }
    if( (y0 == y1 && step_AC <= step_BC) || (y0 != y1 && step_AC >= step_AB) )
    {
        TBT_HALF(y1 - y0, edge_AB, step_AB, edge_AC, step_AC)
        TBT_HALF(y2 - y1, edge_BC, step_BC, edge_AC, step_AC)
    }
    else
    {
        TBT_HALF(y1 - y0, edge_AC, step_AC, edge_AB, step_AB)
        TBT_HALF(y2 - y1, edge_AC, step_AC, edge_BC, step_BC)
    }
#else
#define TBT_HALF(rows_, OTHER, STEP_OTHER)                                                         \
    for( int rows = (rows_); rows > 0; rows-- )                                                    \
    {                                                                                              \
        TBT_CLIPPED_ROW(                                                                           \
            edge_AC < OTHER ? edge_AC : OTHER, edge_AC < OTHER ? OTHER : edge_AC);                 \
        edge_AC += step_AC;                                                                        \
        OTHER += STEP_OTHER;                                                                       \
    }
    TBT_HALF(y1 - y0, edge_AB, step_AB)
    TBT_HALF(y2 - y1, edge_BC, step_BC)
#endif
#undef TBT_HALF
#undef TBT_CLIPPED_ROW
}

static inline void
TBT_CAT(TBT_FN, _walk)(TBT_ARGUMENTS)
{
#define TBT_GO(a, b, c)                                                                            \
    do                                                                                             \
    {                                                                                              \
        if( y##c < 0 || y##a > height )                                                            \
            return;                                                                                \
        TBT_CAT(TBT_FN, _ordered)(                                                                 \
            pixels, stride, width, height, cot16, x##a, x##b, x##c, y##a, y##b, y##c, plane,       \
            shade##a, shade##b, shade##c, texels, texture_width);                                  \
    } while( 0 )
#if TBT_WALK == 1
    if( y0 <= y1 && y0 <= y2 )
    {
        if( y1 <= y2 )
            TBT_GO(0, 1, 2);
        else
            TBT_GO(0, 2, 1);
    }
    else if( y1 <= y2 )
    {
        if( y2 <= y0 )
            TBT_GO(1, 2, 0);
        else
            TBT_GO(1, 0, 2);
    }
    else
    {
        if( y0 <= y1 )
            TBT_GO(2, 0, 1);
        else
            TBT_GO(2, 1, 0);
    }
#else
#define TBT_SWAP(a, b)                                                                             \
    if( y##a > y##b )                                                                              \
    {                                                                                              \
        int t = y##a;                                                                              \
        y##a = y##b;                                                                               \
        y##b = t;                                                                                  \
        t = x##a;                                                                                  \
        x##a = x##b;                                                                               \
        x##b = t;                                                                                  \
        t = shade##a;                                                                              \
        shade##a = shade##b;                                                                       \
        shade##b = t;                                                                              \
    }
    TBT_SWAP(0, 1)
    TBT_SWAP(1, 2)
    TBT_SWAP(0, 1)
#undef TBT_SWAP
    TBT_GO(0, 1, 2);
#endif
#undef TBT_GO
}

#else

static inline void
TBT_CAT(TBT_FN, _walk)(TBT_ARGUMENTS)
{
    struct SegmentTri tri;
    struct SegmentEdges edges;
    int const shift = (texture_width & 0x80) ? 7 : 6;
    int const v_mask = shift == 7 ? 0x3F80 : 0x0FC0;
    int const shades[3] = { shade0, shade1, shade2 };
    int shade_x, shade_y, shade_base;
    (void)cot16;
    if( !segment_tri_build(&tri, x0, x1, x2, y0, y1, y2) ||
        !segment_edges_build(&edges, &tri, height) )
        return;
    {
        int const sarea = tri.parity ? -tri.sarea : tri.sarea;
        int const ab = shade1 - shade0, ac = shade2 - shade0;
        shade_x = toridraw_wrap_shl(ab * (y2 - y0) - ac * (y1 - y0), 9) / sarea;
        shade_y = toridraw_wrap_shl(ac * (x1 - x0) - ab * (x2 - x0), 9) / sarea;
    }
    shade_base = toridraw_wrap_add(
        toridraw_wrap_sub(
            toridraw_wrap_shl(shades[tri.perm[0]], 9), toridraw_wrap_mul(shade_x, tri.xa)),
        shade_x);
    for( int half = 0; half < 2; half++ )
    {
        int rows = edges.rows[half];
        int left = edges.l_ish16[half], right = edges.r_ish16[half];
        int const step_left = edges.l_step[half], step_right = edges.r_step[half];
        int const dy = edges.y0[half] - (height >> 1);
        int offset = edges.y0[half] * stride;
        int au = plane->term[0].base + plane->term[0].y * dy;
        int bv = plane->term[1].base + plane->term[1].y * dy;
        int cw = plane->term[2].base + plane->term[2].y * dy;
        int shade_ish8 = toridraw_wrap_add(
            shade_base, toridraw_wrap_mul(shade_y, edges.y0[half] - tri.ya));
        int const inside = segment_no_hclip(left, step_left, right, step_right, rows, width);
        while( rows-- > 0 )
        {
            int first = left >> 16, count = (right >> 16) - first;
            if( !inside )
                count = segment_row_clip(left, right, width, &first);
            TBT_ROW_AT(first, count);
            left += step_left;
            right += step_right;
        }
    }
}
#endif

/** The library's argument list. */
static inline void
TBT_FN(
    toripixel_t* RESTRICT pixels,
    int stride,
    int width,
    int height,
    int cot16,
    int x0,
    int x1,
    int x2,
    int y0,
    int y1,
    int y2,
    int ox,
    int ux,
    int vx,
    int oy,
    int uy,
    int vy,
    int oz,
    int uz,
    int vz,
    int shade0,
    int shade1,
    int shade2,
    int* RESTRICT texels,
    int texture_width)
{
    int const Ux = ux - ox, Uy = uy - oy, Uz = uz - oz;
    int const Vx = vx - ox, Vy = vy - oy, Vz = vz - oz;
    struct ToriDraw_TexturePlane32 plane = {
        .term = {
            { oy * Vz - oz * Vy, oz * Vx - ox * Vz, ox * Vy - oy * Vx, 0 },
            { Uy * oz - Uz * oy, Uz * ox - Ux * oz, Ux * oy - Uy * ox, 0 },
            { Uz * Vy - Uy * Vz, Ux * Vz - Uz * Vx, Uy * Vx - Ux * Vy, 0 },
        },
    };
    if( (x1 - x0) * (y2 - y0) == (x2 - x0) * (y1 - y0) )
        return;
    if( !ToriDraw_TexturePlanePrepare32(&plane, width, height, cot16) )
        return;
    TBT_CAT(TBT_FN, _walk)(
        pixels, stride, width, height, cot16, x0, x1, x2, y0, y1, y2, &plane, shade0, shade1,
        shade2, texels, texture_width);
}

#undef TBT_ARGUMENTS
#undef TBT_ROW_AT
#undef TBT_U
#undef TBT_V
#undef TBT_INVERSE
#undef TBT_CAT
#undef TBT_CAT_
#undef TBT_FN
#undef TBT_WALK
#undef TBT_DIVIDE
#undef TBT_CHECK
#undef TBT_CARRY
#undef TBT_KEYED
