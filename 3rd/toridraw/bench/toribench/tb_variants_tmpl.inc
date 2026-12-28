/*
 * One solid triangle kernel: a WALK round a span FILL, both chosen by the
 * includer. No include guard; tb_variants.u.c includes it once per cell.
 *
 *   TBV_FN       the function's name
 *   TBV_WALK     1 branching, 2 sort, 3 segment
 *   TBV_GOURAUD  1 when the colour changes along the row
 *   TBV_FILL(dst, count, hsl_ish8, step_ish8)   draw one row; `alpha` is in scope
 *
 * The walks are the library's, line for line where it matters:
 *
 *   branching  a six-way test finds the y order and calls an ordered body, which
 *              decides once which edge is on the left and has a loop for each
 *   sort       swaps the corners into order, and orders each ROW's ends
 *   segment   the library's own segment_tri_build and segment_edges_build
 *
 * Where the library has the same cell, tb_suite_check holds this to it pixel for
 * pixel.
 */

#define TBV_CAT_(a, b) a##b
#define TBV_CAT(a, b) TBV_CAT_(a, b)

#if TBV_WALK == 1

static inline void
TBV_CAT(TBV_FN, _ordered)(
    toripixel_t* RESTRICT pixels,
    int stride,
    int width,
    int height,
    int x0,
    int x1,
    int x2,
    int y0,
    int y1,
    int y2,
    int hsl0,
    int hsl1,
    int hsl2,
    int alpha)
{
    int const dx_AC = x2 - x0, dy_AC = y2 - y0, dx_AB = x1 - x0, dy_AB = y1 - y0;
    int const sarea = dx_AB * dy_AC - dx_AC * dy_AB;
    int step_AC, step_AB, step_BC, edge_AC, edge_AB, edge_BC, offset;
    int hsl_ish8 = hsl0, step_x = 0, step_y = 0;
    int swapped;

    (void)alpha;
    if( dy_AC == 0 || sarea == 0 )
        return;
#if TBV_GOURAUD
    {
        int const d_AB = hsl1 - hsl0, d_AC = hsl2 - hsl0;
        gouraudhsllightness_recip_t const recip = gouraudhsllightness_barycentric_recip(sarea);
        step_x = gouraudhsllightness_barycentric_hsl_step_ish8(d_AB * dy_AC - d_AC * dy_AB, recip);
        step_y = gouraudhsllightness_barycentric_hsl_step_ish8(d_AC * dx_AB - d_AB * dx_AC, recip);
        hsl_ish8 = toridraw_wrap_sub(
            toridraw_wrap_add(step_x, hsl0 << 8), toridraw_wrap_mul(x0, step_x));
    }
#else
    (void)hsl1;
    (void)hsl2;
    (void)step_y;
#endif
    step_AC = dy_AC > 0 ? toridraw_wrap_shl(dx_AC, 16) / dy_AC : 0;
    step_AB = dy_AB > 0 ? toridraw_wrap_shl(dx_AB, 16) / dy_AB : 0;
    step_BC = y2 != y1 ? toridraw_wrap_shl(x2 - x1, 16) / (y2 - y1) : 0;
    edge_AC = toridraw_wrap_shl(x0, 16);
    edge_AB = toridraw_wrap_shl(x0, 16);
    edge_BC = toridraw_wrap_shl(x1, 16);
    if( y0 < 0 )
    {
        edge_AC -= step_AC * y0;
        if( y1 > 0 )
            edge_AB -= step_AB * y0;
        hsl_ish8 = toridraw_wrap_sub(hsl_ish8, toridraw_wrap_mul(step_y, y0));
        y0 = 0;
    }
    if( y1 < 0 )
    {
        edge_BC -= step_BC * y1;
        y1 = 0;
    }
    offset = y0 * stride;
    if( y1 > height )
        y1 = y2 = height;
    else if( y2 > height )
        y2 = height;

/* One half, with its left and right edges known. */
#define TBV_HALF(rows_, LEFT, STEP_LEFT, RIGHT, STEP_RIGHT)                                        \
    do                                                                                             \
    {                                                                                              \
        int rows = (rows_) < 0 ? 0 : (rows_);                                                      \
        int const inside = flat_screen_fixed_edges_no_hclip(                                       \
            LEFT, STEP_LEFT, RIGHT, STEP_RIGHT, rows, width);                                      \
        while( rows-- > 0 )                                                                        \
        {                                                                                          \
            int x_start = LEFT >> 16, x_end = RIGHT >> 16;                                         \
            if( !inside )                                                                          \
            {                                                                                      \
                if( x_end >= width )                                                               \
                    x_end = width - 1;                                                             \
                if( x_start < 0 )                                                                  \
                    x_start = 0;                                                                   \
            }                                                                                      \
            if( x_start < x_end )                                                                  \
                TBV_FILL(                                                                          \
                    pixels + offset + x_start, x_end - x_start,                                    \
                    toridraw_wrap_add(hsl_ish8, toridraw_wrap_mul(x_start, step_x)), step_x);      \
            LEFT += STEP_LEFT;                                                                     \
            RIGHT += STEP_RIGHT;                                                                   \
            hsl_ish8 = toridraw_wrap_add(hsl_ish8, step_y);                                        \
            offset += stride;                                                                      \
        }                                                                                          \
    } while( 0 )

    swapped = (y0 == y1 && step_AC <= step_BC) || (y0 != y1 && step_AC >= step_AB);
    if( swapped )
    {
        TBV_HALF(y1 - y0, edge_AB, step_AB, edge_AC, step_AC);
        TBV_HALF(y2 - y1, edge_BC, step_BC, edge_AC, step_AC);
    }
    else
    {
        TBV_HALF(y1 - y0, edge_AC, step_AC, edge_AB, step_AB);
        TBV_HALF(y2 - y1, edge_AC, step_AC, edge_BC, step_BC);
    }
#undef TBV_HALF
}

static inline void
TBV_FN(
    toripixel_t* RESTRICT pixels,
    int stride,
    int width,
    int height,
    int x0,
    int x1,
    int x2,
    int y0,
    int y1,
    int y2,
    int hsl0,
    int hsl1,
    int hsl2,
    int alpha)
{
#define TBV_ORDERED(a, b, c)                                                                       \
    do                                                                                             \
    {                                                                                              \
        if( y##a >= height || y##c < 0 )                                                           \
            return;                                                                                \
        TBV_CAT(TBV_FN, _ordered)(                                                                 \
            pixels, stride, width, height, x##a, x##b, x##c, y##a, y##b, y##c, hsl##a, hsl##b,     \
            hsl##c, alpha);                                                                        \
    } while( 0 )
    if( y0 <= y1 && y0 <= y2 )
    {
        if( y1 <= y2 )
            TBV_ORDERED(0, 1, 2);
        else
            TBV_ORDERED(0, 2, 1);
    }
    else if( y1 <= y2 )
    {
        if( y2 <= y0 )
            TBV_ORDERED(1, 2, 0);
        else
            TBV_ORDERED(1, 0, 2);
    }
    else
    {
        if( y0 <= y1 )
            TBV_ORDERED(2, 0, 1);
        else
            TBV_ORDERED(2, 1, 0);
    }
#undef TBV_ORDERED
}

#elif TBV_WALK == 2

static inline void
TBV_FN(
    toripixel_t* RESTRICT pixels,
    int stride,
    int width,
    int height,
    int x0,
    int x1,
    int x2,
    int y0,
    int y1,
    int y2,
    int hsl0,
    int hsl1,
    int hsl2,
    int alpha)
{
    int step_AC, step_AB, step_BC, edge_AC, edge_AB, edge_BC, offset;
    int hsl_ish8, step_x = 0, step_y = 0;

    (void)alpha;
#define TBV_SWAP(a, b)                                                                             \
    do                                                                                             \
    {                                                                                              \
        int const x_ = x##a, y_ = y##a, hsl_ = hsl##a;                                             \
        x##a = x##b;                                                                               \
        y##a = y##b;                                                                               \
        hsl##a = hsl##b;                                                                           \
        x##b = x_;                                                                                 \
        y##b = y_;                                                                                 \
        hsl##b = hsl_;                                                                             \
    } while( 0 )
    if( y0 > y1 )
        TBV_SWAP(0, 1);
    if( y1 > y2 )
        TBV_SWAP(1, 2);
    if( y0 > y1 )
        TBV_SWAP(0, 1);
#undef TBV_SWAP
    if( y2 == y0 || (x0 == x1 && x1 == x2) )
        return;
#if TBV_GOURAUD
    {
        int const dx_AC = x2 - x0, dy_AC = y2 - y0, dx_AB = x1 - x0, dy_AB = y1 - y0;
        int const sarea = dx_AB * dy_AC - dx_AC * dy_AB;
        int const d_AB = hsl1 - hsl0, d_AC = hsl2 - hsl0;
        gouraudhsllightness_recip_t recip;
        if( sarea == 0 )
            return;
        recip = gouraudhsllightness_barycentric_recip(sarea);
        step_x = gouraudhsllightness_barycentric_hsl_step_ish8(d_AB * dy_AC - d_AC * dy_AB, recip);
        step_y = gouraudhsllightness_barycentric_hsl_step_ish8(d_AC * dx_AB - d_AB * dx_AC, recip);
        hsl_ish8 = toridraw_wrap_sub(
            toridraw_wrap_add(step_x, hsl0 << 8), toridraw_wrap_mul(x0, step_x));
    }
#else
    hsl_ish8 = hsl0;
#endif
    step_AC = toridraw_wrap_shl(x2 - x0, 16) / (y2 - y0);
    step_AB = y1 > y0 ? toridraw_wrap_shl(x1 - x0, 16) / (y1 - y0) : 0;
    step_BC = y2 > y1 ? toridraw_wrap_shl(x2 - x1, 16) / (y2 - y1) : 0;
    edge_AC = toridraw_wrap_shl(x0, 16);
    edge_AB = toridraw_wrap_shl(x0, 16);
    edge_BC = toridraw_wrap_shl(x1, 16);
    if( y0 < 0 )
    {
        edge_AC -= step_AC * y0;
        if( y1 > 0 )
            edge_AB -= step_AB * y0;
        hsl_ish8 = toridraw_wrap_sub(hsl_ish8, toridraw_wrap_mul(step_y, y0));
        y0 = 0;
    }
    if( y1 < 0 )
    {
        edge_BC -= step_BC * y1;
        y1 = 0;
    }
    y1 = y1 > height ? height : y1;
    y2 = y2 > height ? height : y2;
    offset = y0 * stride;

/* The ends of each row are put in order as it is drawn. The library's flat sort
 * also decides once whether a half can touch the sides; its gouraud sort clips
 * every row. */
#if TBV_GOURAUD
#define TBV_INSIDE(OTHER, STEP_OTHER, rows) false
#else
#define TBV_INSIDE(OTHER, STEP_OTHER, rows)                                                        \
    (flat_screen_fixed_edges_no_hclip(edge_AC, step_AC, OTHER, STEP_OTHER, rows, width) &&         \
     flat_screen_fixed_edges_no_hclip(OTHER, STEP_OTHER, edge_AC, step_AC, rows, width))
#endif
#define TBV_HALF(first, last, OTHER, STEP_OTHER)                                                   \
    do                                                                                             \
    {                                                                                              \
        int const rows = (last) > (first) ? (last) - (first) : 0;                                  \
        bool const inside = TBV_INSIDE(OTHER, STEP_OTHER, rows);                                   \
        for( int row = 0; row < rows; row++ )                                                      \
        {                                                                                          \
            int x_start = (edge_AC < OTHER ? edge_AC : OTHER) >> 16;                               \
            int x_end = (edge_AC < OTHER ? OTHER : edge_AC) >> 16;                                 \
            if( !inside )                                                                          \
            {                                                                                      \
                if( x_end >= width )                                                               \
                    x_end = width - 1;                                                             \
                if( x_start < 0 )                                                                  \
                    x_start = 0;                                                                   \
            }                                                                                      \
            if( x_start < x_end )                                                                  \
                TBV_FILL(                                                                          \
                    pixels + offset + x_start, x_end - x_start,                                    \
                    toridraw_wrap_add(hsl_ish8, toridraw_wrap_mul(x_start, step_x)), step_x);      \
            edge_AC += step_AC;                                                                    \
            OTHER += STEP_OTHER;                                                                   \
            hsl_ish8 = toridraw_wrap_add(hsl_ish8, step_y);                                        \
            offset += stride;                                                                      \
        }                                                                                          \
    } while( 0 )
    TBV_HALF(y0, y1, edge_AB, step_AB);
    TBV_HALF(y1, y2, edge_BC, step_BC);
#undef TBV_INSIDE
#undef TBV_HALF
}

#else

static inline void
TBV_FN(
    toripixel_t* RESTRICT pixels,
    int stride,
    int width,
    int height,
    int x0,
    int x1,
    int x2,
    int y0,
    int y1,
    int y2,
    int hsl0,
    int hsl1,
    int hsl2,
    int alpha)
{
    struct SegmentTri tri;
    struct SegmentEdges edges;
    int step_x = 0, step_y = 0, base = hsl0;

    (void)alpha;
    if( !segment_tri_build(&tri, x0, x1, x2, y0, y1, y2) )
        return;
    if( !segment_edges_build(&edges, &tri, height) )
        return;
#if TBV_GOURAUD
    {
        struct SegmentGouraudPlane plane;
        segment_gouraud_plane(&plane, &tri, x0, x1, x2, y0, y1, y2, hsl0, hsl1, hsl2);
        step_x = plane.step_x_ish8;
        step_y = plane.step_y_ish8;
        base = plane.base_ish8;
    }
#else
    (void)hsl1;
    (void)hsl2;
#endif
    for( int seg = 0; seg < 2; seg++ )
    {
        int rows = edges.rows[seg];
        int left = edges.l_ish16[seg], right = edges.r_ish16[seg];
        int const l_step = edges.l_step[seg], r_step = edges.r_step[seg];
        int offset = edges.y0[seg] * stride;
        int hsl_ish8 =
            toridraw_wrap_add(base, toridraw_wrap_mul(step_y, edges.y0[seg] - tri.ya));
        bool inside;
        if( rows <= 0 )
            continue;
        inside = segment_no_hclip(left, l_step, right, r_step, rows, width);
        while( rows-- > 0 )
        {
            int x_start = left >> 16;
            int const count = inside ? (right >> 16) - x_start
                                     : segment_row_clip(left, right, width, &x_start);
            if( count > 0 )
                TBV_FILL(pixels + offset + x_start, count, hsl_ish8 + x_start * step_x, step_x);
            left += l_step;
            right += r_step;
            hsl_ish8 = toridraw_wrap_add(hsl_ish8, step_y);
            offset += stride;
        }
    }
}

#endif

#undef TBV_CAT
#undef TBV_CAT_
#undef TBV_FN
#undef TBV_WALK
#undef TBV_GOURAUD
#undef TBV_FILL
