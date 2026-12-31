#ifndef TORIDRAW_IMPL_FRAME_TRIANGLE_U_C
#define TORIDRAW_IMPL_FRAME_TRIANGLE_U_C

/*
 * One triangle under coverage.
 *
 * The arithmetic is the `branching` kernels' C, edge for edge: the same divides, the
 * same left/right decision, the same clipping. Only what happens to a row differs.
 *
 * A triangle arrives as a ROW: twelve ints for a solid one, twenty-four for a
 * textured one, corners in y order, laid out as the presorted-run assembly has them
 * (tex_tri_asm.h, TORIDRAW_TEXBATCH_LANE_*).
 */

#include "impl/frame/frame.fill.u.c"

enum FrameKind
{
    FRAME_GOURAUD = 0,
    FRAME_FLAT = 1,
    FRAME_GOURAUD_ALPHA = 2,
    FRAME_FLAT_ALPHA = 3,
    FRAME_TEXTURE = 4,
    FRAME_TEXTURE_KEYED = 5,
    FRAME_TEXTURE_AFFINE = 6,
    FRAME_TEXTURE_AFFINE_KEYED = 7,
};

#define FRAME_SOLID_ROW 12
#define FRAME_TEXTURE_ROW 24
/** Where a solid row keeps what is not a coordinate. */
#define FRAME_ROW_Y 4
#define FRAME_ROW_COLOUR 8
#define FRAME_ROW_FLAT_ALPHA 9
#define FRAME_ROW_GOURAUD_ALPHA 11

FRAME_INLINE bool
frame_kind_is_texture(enum FrameKind kind)
{
    return kind >= FRAME_TEXTURE;
}

FRAME_INLINE const int*
frame_row_y(enum FrameKind kind, const int* row)
{
    return row + (frame_kind_is_texture(kind) ? TORIDRAW_TEXBATCH_LANE_Y : FRAME_ROW_Y);
}

struct FrameShade
{
    int colour, step_x, step_y;
    int alpha;
    struct FrameTexture tex;
    int au_y, bv_y, cw_y;
};

FRAME_INLINE int
frame_slope(int dx, int dy)
{
    /* Correctly rounded in double and then truncated: the integer divide. */
    return dy > 0 ? (int)((double)toridraw_wrap_shl(dx, 16) / (double)dy) : 0;
}

/** Rows [y, y_end) between two edges. */
FRAME_INLINE void
frame_rows_fill(
    struct FrameTarget* t, enum FrameKind kind, int y, int y_end, int left, int left_step,
    int right, int right_step, struct FrameShade* s)
{
    bool const tex = frame_kind_is_texture(kind);
    bool const affine = kind >= FRAME_TEXTURE_AFFINE;
    bool const keyed = kind == FRAME_TEXTURE_KEYED || kind == FRAME_TEXTURE_AFFINE_KEYED;
    bool const flat = kind == FRAME_FLAT || kind == FRAME_FLAT_ALPHA;
    bool const alpha = kind == FRAME_GOURAUD_ALPHA || kind == FRAME_FLAT_ALPHA;
    int const last = t->width - 1;
    int const step4 = flat || tex ? 0 : toridraw_wrap_shl(s->step_x, 2);
    uint8_t* cover = t->cover + (ptrdiff_t)y * t->cover_stride;
    toripixel_t* row = t->pixels + (ptrdiff_t)y * t->stride;

    for( ; y < y_end; y++ )
    {
        /* A textured span starts a pixel early when its edge falls on one. */
        int x0 = tex ? ((left < 0 ? 0 : left) - 1) >> 16 : left >> 16;
        int x1 = right >> 16;
        struct FrameTextureLine line;
        bool line_ready = false;
        x0 = x0 < 0 ? 0 : x0;
        x1 = x1 > last ? last : x1;
        if( affine && left == right )
            x1 = x0;
        left = toridraw_wrap_add(left, left_step);
        right = toridraw_wrap_add(right, right_step);
        for( int x = x0; x < x1; x += FRAME_PIECE )
        {
            int const n = x1 - x < FRAME_PIECE ? x1 - x : FRAME_PIECE;
            uint8_t* const at = cover + (x >> 3);
            uint64_t const word = frame_load64(at);
            uint64_t const all = (1ull << n) - 1;
            uint64_t const visible = ~(word >> (x & 7)) & all;
            int colour;
            if( !visible )
                continue;
            if( tex )
            {
                bool const room = x + n + 8 <= t->x_room;
                uint64_t drawn;
                if( affine && !line_ready )
                {
                    frame_texture_line_setup(t, &s->tex, x0, x1, &line);
                    line_ready = true;
                }
                if( __builtin_expect(!room, 0) )
                    drawn = frame_texture_at_edge(
                        t, &s->tex, affine ? &line : NULL, row, x0, x, visible, keyed);
                else if( affine )
                    drawn = frame_texture_affine(&s->tex, &line, row, x0, x, visible, keyed);
                else
                    drawn = frame_texture_perspective(t, &s->tex, row, x, visible, keyed);
                frame_store64(at, word | drawn << (x & 7));
                continue;
            }
            colour = flat ? s->colour
                          : toridraw_wrap_add(s->colour, toridraw_wrap_mul(x, s->step_x));
            if( alpha )
            {
                struct FrameFragment* const f = frame_fragment_push(t);
                f->visible = visible;
                f->offset = (int)(row - t->pixels) + x;
                f->x = x;
                f->colour = colour;
                f->step = step4;
                f->alpha = s->alpha;
                continue;
            }
            frame_store64(at, word | all << (x & 7));
            if( visible == all )
                frame_fill_whole(row + x, n, colour, step4, flat);
            else
                frame_fill_some(row + x, visible, colour, step4, flat, x + n + 4 > t->x_room);
        }
        if( tex )
        {
            s->tex.au = toridraw_wrap_add(s->tex.au, s->au_y);
            s->tex.bv = toridraw_wrap_add(s->tex.bv, s->bv_y);
            s->tex.cw = toridraw_wrap_add(s->tex.cw, s->cw_y);
            s->tex.shade = toridraw_wrap_add(s->tex.shade, s->step_y);
        }
        else if( !flat )
            s->colour = toridraw_wrap_add(s->colour, s->step_y);
        cover += t->cover_stride;
        row += t->stride;
    }
}

/** The texture plane, exactly as the texshadeblend kernels set it up. */
static bool
frame_texture_setup(const struct FrameTarget* t, const int* row, int area, struct FrameShade* s)
{
    const int* const x = row + TORIDRAW_TEXBATCH_LANE_X;
    const int* const y = row + TORIDRAW_TEXBATCH_LANE_Y;
    const int* const px = row + TORIDRAW_TEXBATCH_LANE_OX;
    const int* const py = row + TORIDRAW_TEXBATCH_LANE_OY;
    const int* const pz = row + TORIDRAW_TEXBATCH_LANE_OZ;
    const int* const shade = row + TORIDRAW_TEXBATCH_LANE_SHADE;
    int const ox = px[0], oy = py[0], oz = pz[0];
    int const ux = px[1] - ox, uy = py[1] - oy, uz = pz[1] - oz;
    int const vx = px[2] - ox, vy = py[2] - oy, vz = pz[2] - oz;
    struct ToriDraw_TexturePlane32 plane = {
        .term = {
            { oy * vz - oz * vy, oz * vx - ox * vz, ox * vy - oy * vx, 0 },
            { uy * oz - uz * oy, uz * ox - ux * oz, ux * oy - uy * ox, 0 },
            { uz * vy - uy * vz, ux * vz - uz * vx, uy * vx - ux * vy, 0 },
        },
    };
    int const dx_ac = x[2] - x[0], dx_ab = x[1] - x[0];
    int const dy_ac = y[2] - y[0], dy_ab = y[1] - y[0];
    int const ab = shade[1] - shade[0], ac = shade[2] - shade[0];
    if( !ToriDraw_TexturePlanePrepare32(&plane, t->width, t->height, t->camera_cot16) )
        return false;
    s->tex.au = plane.term[0].base;
    s->tex.bv = plane.term[1].base;
    s->tex.cw = plane.term[2].base;
    s->tex.au_x = plane.term[0].x;
    s->tex.bv_x = plane.term[1].x;
    s->tex.cw_x = plane.term[2].x;
    s->au_y = plane.term[0].y;
    s->bv_y = plane.term[1].y;
    s->cw_y = plane.term[2].y;
    /* This family's area has the other sign from the solid ones'. */
    s->step_y = toridraw_wrap_shl(dx_ac * ab - dx_ab * ac, 9) / -area;
    s->tex.shade_x = toridraw_wrap_shl(dy_ab * ac - dy_ac * ab, 9) / -area;
    s->tex.shade = toridraw_wrap_add(
        toridraw_wrap_sub(
            toridraw_wrap_shl(shade[0], 9), toridraw_wrap_mul(s->tex.shade_x, x[0])),
        s->tex.shade_x);
    s->tex.texels = (int*)TORIDRAW_TEXBATCH_GET_TEXELS(row);
    s->tex.width = row[TORIDRAW_TEXBATCH_LANE_TW];
    return true;
}

/** A gouraud triangle's colour at the start of its first row, and its steps. */
FRAME_INLINE int
frame_gouraud_setup(
    const int* row, int dx_ab, int dx_ac, int dy_ab, int dy_ac, int area, int* step_x, int* step_y)
{
    int const a = row[FRAME_ROW_COLOUR];
    int const ab = row[FRAME_ROW_COLOUR + 1] - a, ac = row[FRAME_ROW_COLOUR + 2] - a;
    gouraudhsllightness_recip_t const recip = gouraudhsllightness_barycentric_recip(area);
    *step_x = gouraudhsllightness_barycentric_hsl_step_ish8(ab * dy_ac - ac * dy_ab, recip);
    *step_y = gouraudhsllightness_barycentric_hsl_step_ish8(ac * dx_ab - ab * dx_ac, recip);
    return toridraw_wrap_sub(
        toridraw_wrap_add(*step_x, a << 8), toridraw_wrap_mul(row[0], *step_x));
}

FRAME_INLINE void
frame_triangle(struct FrameTarget* t, enum FrameKind kind, const int* row)
{
    bool const tex = frame_kind_is_texture(kind);
    bool const gouraud = kind == FRAME_GOURAUD || kind == FRAME_GOURAUD_ALPHA;
    const int* const corner_y = frame_row_y(kind, row);
    int const x0 = row[0], x1 = row[1], x2 = row[2];
    int y0 = corner_y[0], y1 = corner_y[1], y2 = corner_y[2];
    int const dy_ac = y2 - y0, dy_ab = y1 - y0, dy_bc = y2 - y1;
    int const dx_ac = x2 - x0, dx_ab = x1 - x0, dx_bc = x2 - x1;
    int const area = dx_ab * dy_ac - dx_ac * dy_ab;
    int ac, ab, bc, step_ac, step_ab, step_bc;
    bool ac_right;
    struct FrameShade s;

    if( dy_ac == 0 || area == 0 || y0 >= t->y_to || y2 <= t->y_from )
        return;
    step_ac = frame_slope(dx_ac, dy_ac);
    step_ab = frame_slope(dx_ab, dy_ab);
    step_bc = frame_slope(dx_bc, dy_bc);
    if( tex )
    {
        if( !frame_texture_setup(t, row, area, &s) )
            return;
    }
    else if( gouraud )
    {
        s.colour = frame_gouraud_setup(
            row, dx_ab, dx_ac, dy_ab, dy_ac, area, &s.step_x, &s.step_y);
        s.alpha = row[FRAME_ROW_GOURAUD_ALPHA];
    }
    else
    {
        /* The blend looks its colour up in the palette itself. */
        s.colour = kind == FRAME_FLAT ? g_hsl16_to_pixel_table[row[FRAME_ROW_COLOUR]]
                                      : row[FRAME_ROW_COLOUR] << 8;
        s.alpha = row[FRAME_ROW_FLAT_ALPHA];
        s.step_x = s.step_y = 0;
    }

    ac = toridraw_wrap_shl(x0, 16);
    ab = ac;
    bc = toridraw_wrap_shl(x1, 16);
    /* Left and right are decided after clipping to the SCREEN; a band must not
     * change that answer, so clip to the screen first. */
    if( y0 < 0 )
    {
        ac = toridraw_wrap_sub(ac, toridraw_wrap_mul(step_ac, y0));
        if( y1 > 0 )
            ab = toridraw_wrap_sub(ab, toridraw_wrap_mul(step_ab, y0));
        if( gouraud )
            s.colour = toridraw_wrap_sub(s.colour, toridraw_wrap_mul(s.step_y, y0));
        if( tex )
            s.tex.shade = toridraw_wrap_sub(s.tex.shade, toridraw_wrap_mul(s.step_y, y0));
        y0 = 0;
    }
    if( y1 < 0 )
    {
        bc = toridraw_wrap_sub(bc, toridraw_wrap_mul(step_bc, y1));
        y1 = 0;
    }
    y1 = y1 > t->height ? t->height : y1;
    y2 = y2 > t->height ? t->height : y2;
    ac_right = y0 == y1 ? step_ac <= step_bc : step_ac >= step_ab;
    if( y0 < t->y_from )
    {
        int const down = t->y_from - y0;
        int const down1 = y1 < t->y_from ? t->y_from - y1 : 0;
        ac = toridraw_wrap_add(ac, toridraw_wrap_mul(step_ac, down));
        ab = toridraw_wrap_add(ab, toridraw_wrap_mul(step_ab, down));
        bc = toridraw_wrap_add(bc, toridraw_wrap_mul(step_bc, down1));
        if( gouraud )
            s.colour = toridraw_wrap_add(s.colour, toridraw_wrap_mul(s.step_y, down));
        if( tex )
            s.tex.shade = toridraw_wrap_add(s.tex.shade, toridraw_wrap_mul(s.step_y, down));
        y0 = t->y_from;
        y1 = y1 < y0 ? y0 : y1;
    }
    y1 = y1 > t->y_to ? t->y_to : y1;
    y2 = y2 > t->y_to ? t->y_to : y2;
    if( tex )
    {
        int const down = y0 - (t->height >> 1);
        s.tex.au = toridraw_wrap_add(s.tex.au, toridraw_wrap_mul(s.au_y, down));
        s.tex.bv = toridraw_wrap_add(s.tex.bv, toridraw_wrap_mul(s.bv_y, down));
        s.tex.cw = toridraw_wrap_add(s.tex.cw, toridraw_wrap_mul(s.cw_y, down));
    }

    if( ac_right )
        frame_rows_fill(t, kind, y0, y1, ab, step_ab, ac, step_ac, &s);
    else
        frame_rows_fill(t, kind, y0, y1, ac, step_ac, ab, step_ab, &s);
    ac = toridraw_wrap_add(ac, toridraw_wrap_mul(step_ac, y1 - y0));
    if( ac_right )
        frame_rows_fill(t, kind, y1, y2, bc, step_bc, ac, step_ac, &s);
    else
        frame_rows_fill(t, kind, y1, y2, ac, step_ac, bc, step_bc, &s);
}

/**
 * A small opaque triangle wholly on screen, its box `x` to `x` + 4 * `blocks`.
 *
 * Rows are where the time goes: a span averages three pixels, and a wrong guess
 * about one costs more than drawing it. So nothing here is a question. Both halves
 * are one loop, left and right are selected and not branched on, and every row
 * writes the same number of four-pixel blocks through a mask.
 */
FRAME_INLINE void
frame_small(struct FrameTarget* t, bool flat, int blocks, const int* row, int x)
{
    int const x0 = row[0], x1 = row[1], x2 = row[2];
    int const y0 = row[FRAME_ROW_Y], y1 = row[FRAME_ROW_Y + 1], y2 = row[FRAME_ROW_Y + 2];
    int const dy_ac = y2 - y0, dy_ab = y1 - y0;
    int const dx_ac = x2 - x0, dx_ab = x1 - x0;
    int const area = dx_ab * dy_ac - dx_ac * dy_ab;
    int const shift = x & 7;
    int step_ac, step_ab, step_bc;
    int left, left_step, right, right_step, left2, left2_step, right2, right2_step;
    int colour, step_x = 0, step_y = 0;
    bool ac_right;
    uint8_t* cover = t->cover + (ptrdiff_t)y0 * t->cover_stride + (x >> 3);
    toripixel_t* pixels = t->pixels + (ptrdiff_t)y0 * t->stride;

    if( area == 0 )
        return;
    step_ac = frame_slope(dx_ac, dy_ac);
    step_ab = frame_slope(dx_ab, dy_ab);
    step_bc = frame_slope(x2 - x1, y2 - y1);
    if( flat )
        colour = g_hsl16_to_pixel_table[row[FRAME_ROW_COLOUR]];
    else
        colour = frame_gouraud_setup(row, dx_ab, dx_ac, dy_ab, dy_ac, area, &step_x, &step_y);
    ac_right = dy_ab == 0 ? step_ac <= step_bc : step_ac >= step_ab;
    {
        int const top = toridraw_wrap_shl(x0, 16), middle = toridraw_wrap_shl(x1, 16);
        int const ac_middle = toridraw_wrap_add(top, toridraw_wrap_mul(step_ac, dy_ab));
        left = right = top;
        left_step = ac_right ? step_ab : step_ac;
        right_step = ac_right ? step_ac : step_ab;
        left2 = ac_right ? middle : ac_middle;
        right2 = ac_right ? ac_middle : middle;
        left2_step = ac_right ? step_bc : step_ac;
        right2_step = ac_right ? step_ac : step_bc;
    }
    for( int k = 0; k < dy_ac; k++ )
    {
        bool const turn = k == dy_ab;
        int from, n, c;
        uint64_t word, all, visible;
        left = turn ? left2 : left;
        right = turn ? right2 : right;
        left_step = turn ? left2_step : left_step;
        right_step = turn ? right2_step : right_step;
        from = left >> 16;
        n = (right >> 16) - from;
        n = n < 0 ? 0 : n;
        left = toridraw_wrap_add(left, left_step);
        right = toridraw_wrap_add(right, right_step);
        word = frame_load64(cover);
        all = ((1ull << n) - 1) << (from - x);
        visible = (all & ~(word >> shift)) >> (from - x);
        frame_store64(cover, word | all << shift);
        c = flat ? colour : toridraw_wrap_add(colour, toridraw_wrap_mul(from, step_x));
        for( int b = 0; b < blocks; b++ )
        {
            int const rgb = flat ? c : ToriDraw_Hsl16Ish8ToPixel(c);
            toripixel_t* const at = pixels + from + b * 4;
            frame_pixels4_store(
                at, frame_pixels4_select(
                        frame_pixels4_mask((unsigned int)(visible >> (b * 4)) & 15),
                        frame_pixels4_splat(rgb), frame_pixels4_load(at)));
            if( !flat )
                c = toridraw_wrap_add(c, toridraw_wrap_shl(step_x, 2));
        }
        colour = flat ? colour : toridraw_wrap_add(colour, step_y);
        cover += t->cover_stride;
        pixels += t->stride;
    }
}

#define FRAME_SMALL_KERNEL(name, flat, blocks)                                                     \
    static __attribute__((noinline)) void name(struct FrameTarget* t, const int* row, int x)       \
    {                                                                                              \
        frame_small(t, flat, blocks, row, x);                                                      \
    }
FRAME_SMALL_KERNEL(frame_small_gouraud_1, false, 1)
FRAME_SMALL_KERNEL(frame_small_gouraud_2, false, 2)
FRAME_SMALL_KERNEL(frame_small_gouraud_4, false, 4)
FRAME_SMALL_KERNEL(frame_small_flat_1, true, 1)
FRAME_SMALL_KERNEL(frame_small_flat_2, true, 2)
FRAME_SMALL_KERNEL(frame_small_flat_4, true, 4)
#undef FRAME_SMALL_KERNEL

typedef void (*FrameSmallFn)(struct FrameTarget*, const int*, int);
/** By kind, then by the box's width in blocks of four, less one. */
static const FrameSmallFn g_frame_small[2][4] = {
    { frame_small_gouraud_1, frame_small_gouraud_2, frame_small_gouraud_4, frame_small_gouraud_4 },
    { frame_small_flat_1, frame_small_flat_2, frame_small_flat_4, frame_small_flat_4 },
};

/** By kind. */
typedef void (*FrameTriangleFn)(struct FrameTarget*, const int*);

#define FRAME_TRIANGLE(name, kind)                                                                 \
    static __attribute__((noinline)) void name(struct FrameTarget* t, const int* row)              \
    {                                                                                              \
        frame_triangle(t, kind, row);                                                              \
    }
FRAME_TRIANGLE(frame_triangle_gouraud, FRAME_GOURAUD)
FRAME_TRIANGLE(frame_triangle_flat, FRAME_FLAT)
FRAME_TRIANGLE(frame_triangle_gouraud_alpha, FRAME_GOURAUD_ALPHA)
FRAME_TRIANGLE(frame_triangle_flat_alpha, FRAME_FLAT_ALPHA)
FRAME_TRIANGLE(frame_triangle_texture, FRAME_TEXTURE)
FRAME_TRIANGLE(frame_triangle_texture_keyed, FRAME_TEXTURE_KEYED)
FRAME_TRIANGLE(frame_triangle_texture_affine, FRAME_TEXTURE_AFFINE)
FRAME_TRIANGLE(frame_triangle_texture_affine_keyed, FRAME_TEXTURE_AFFINE_KEYED)
#undef FRAME_TRIANGLE

static const FrameTriangleFn g_frame_triangle[8] = {
    [FRAME_GOURAUD] = frame_triangle_gouraud,
    [FRAME_FLAT] = frame_triangle_flat,
    [FRAME_GOURAUD_ALPHA] = frame_triangle_gouraud_alpha,
    [FRAME_FLAT_ALPHA] = frame_triangle_flat_alpha,
    [FRAME_TEXTURE] = frame_triangle_texture,
    [FRAME_TEXTURE_KEYED] = frame_triangle_texture_keyed,
    [FRAME_TEXTURE_AFFINE] = frame_triangle_texture_affine,
    [FRAME_TEXTURE_AFFINE_KEYED] = frame_triangle_texture_affine_keyed,
};

/** Whether a box takes the small kernels: on screen, with room to write past. */
FRAME_INLINE bool
frame_is_small(const struct FrameTarget* t, int xa, int xb, int y0, int y2)
{
    return xb - xa <= FRAME_SMALL && xa >= 0 && xb + FRAME_SMALL < t->width && y0 >= t->y_from &&
           y0 < y2 && y2 <= t->y_to;
}

/**
 * Whether the triangle's box, `xa` to `xb` and `y0` to `y2`, says there is nothing to
 * draw. `*small`: the small kernels take it.
 */
FRAME_INLINE bool
frame_triangle_hidden(
    const struct FrameTarget* t, enum FrameKind kind, int xa, int xb, int y0, int y2, bool* small)
{
    /* Textured spans may start one pixel early. */
    int const early = frame_kind_is_texture(kind);
    *small = false;
    if( frame_is_small(t, xa - early, xb, y0, y2) )
    {
        *small = kind <= FRAME_FLAT;
        return frame_small_hidden(t, xa - early, xb - xa + early, y0, y2);
    }
    return t->full && frame_box_hidden(t, xa - early, xb - 1, y0, y2 - 1);
}

FRAME_INLINE void
frame_triangle_draw(
    struct FrameTarget* t, enum FrameKind kind, bool small, const int* row, int xa, int xb)
{
    const int* const y = frame_row_y(kind, row);
    if( small )
        g_frame_small[kind][(xb - xa - 1) >> 2 & 3](t, row, xa);
    else
        g_frame_triangle[kind](t, row);
    frame_box_add(t, xa - 1, xb, y[0], y[2]);
}

/** The columns three corners lie between. */
FRAME_INLINE void
frame_span_of(const int* x, int* low, int* high)
{
    int a = x[0] < x[1] ? x[0] : x[1], b = x[0] > x[1] ? x[0] : x[1];
    *low = x[2] < a ? x[2] : a;
    *high = x[2] > b ? x[2] : b;
}

/** Draw a row that is already built. */
FRAME_INLINE void
frame_row_draw(struct FrameTarget* t, enum FrameKind kind, const int* row)
{
    const int* const y = frame_row_y(kind, row);
    int xa, xb;
    bool small;
    frame_span_of(row, &xa, &xb);
    if( !frame_triangle_hidden(t, kind, xa, xb, y[0], y[2], &small) )
        frame_triangle_draw(t, kind, small, row, xa, xb);
}

#endif
