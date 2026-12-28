/*
 * Solid triangles, one axis at a time.
 *
 * The library fills a third of this grid, and never two cells that differ in one
 * thing: its opaque gouraud kernels are "branching, s4" and "sort, s1", so a gap
 * between them says nothing about branching or about s4. These are all the
 * cells, made from the library's own walks and fills. They exist only here.
 *
 *     walk   branching | sort | segment
 *     step   s1 | s4 | s8       pixels drawn for each palette lookup
 *
 * A flat triangle has one colour, so its step is only how far the store loop is
 * unrolled, and a compiler may undo or redo that.
 *
 * The s4 fills of gouraud_span_fill.h are here too, each inside the branching
 * walk: `short` is the one the library uses.
 */

#include "tb_lane.h"

#define TBV_DECLARE_STEP(S)                                                                        \
    static inline void tbv_flat_opaque_s##S(                                                       \
        toripixel_t* RESTRICT dst, int count, int hsl, int step, int alpha)                        \
    {                                                                                              \
        toripixel_t const rgb = g_hsl16_to_pixel_table[hsl & 0xFFFF];                              \
        (void)step;                                                                                \
        (void)alpha;                                                                               \
        for( ; count >= S; count -= S, dst += S )                                                  \
            for( int i = 0; i < S; i++ )                                                           \
                dst[i] = rgb;                                                                      \
        for( int i = 0; i < count; i++ )                                                           \
            dst[i] = rgb;                                                                          \
    }                                                                                              \
    static inline void tbv_flat_alpha_s##S(                                                        \
        toripixel_t* RESTRICT dst, int count, int hsl, int step, int alpha)                        \
    {                                                                                              \
        int const rgb = g_hsl16_to_pixel_table[hsl & 0xFFFF];                                      \
        (void)step;                                                                                \
        for( ; count >= S; count -= S, dst += S )                                                  \
            for( int i = 0; i < S; i++ )                                                           \
                dst[i] = alpha_blend(alpha, dst[i], rgb);                                          \
        for( int i = 0; i < count; i++ )                                                           \
            dst[i] = alpha_blend(alpha, dst[i], rgb);                                              \
    }                                                                                              \
    static inline void tbv_gouraud_opaque_s##S(                                                    \
        toripixel_t* RESTRICT dst, int count, int hsl_ish8, int step, int alpha)                   \
    {                                                                                              \
        int const leap = toridraw_wrap_mul(step, S);                                               \
        (void)alpha;                                                                               \
        for( ; count >= S; count -= S, dst += S )                                                  \
        {                                                                                          \
            toripixel_t const rgb = ToriDraw_Hsl16Ish8ToPixel(hsl_ish8);                           \
            for( int i = 0; i < S; i++ )                                                           \
                dst[i] = rgb;                                                                      \
            hsl_ish8 = toridraw_wrap_add(hsl_ish8, leap);                                          \
        }                                                                                          \
        if( count > 0 )                                                                            \
        {                                                                                          \
            toripixel_t const rgb = ToriDraw_Hsl16Ish8ToPixel(hsl_ish8);                           \
            for( int i = 0; i < count; i++ )                                                       \
                dst[i] = rgb;                                                                      \
        }                                                                                          \
    }                                                                                              \
    static inline void tbv_gouraud_alpha_s##S(                                                     \
        toripixel_t* RESTRICT dst, int count, int hsl_ish8, int step, int alpha)                   \
    {                                                                                              \
        int const leap = toridraw_wrap_mul(step, S);                                               \
        for( ; count >= S; count -= S, dst += S )                                                  \
        {                                                                                          \
            int const rgb = ToriDraw_Hsl16Ish8ToPixel(hsl_ish8);                                   \
            for( int i = 0; i < S; i++ )                                                           \
                dst[i] = alpha_blend(alpha, dst[i], rgb);                                          \
            hsl_ish8 = toridraw_wrap_add(hsl_ish8, leap);                                          \
        }                                                                                          \
        if( count > 0 )                                                                            \
        {                                                                                          \
            int const rgb = ToriDraw_Hsl16Ish8ToPixel(hsl_ish8);                                   \
            for( int i = 0; i < count; i++ )                                                       \
                dst[i] = alpha_blend(alpha, dst[i], rgb);                                          \
        }                                                                                          \
    }
TBV_DECLARE_STEP(1)
TBV_DECLARE_STEP(4)
TBV_DECLARE_STEP(8)
#undef TBV_DECLARE_STEP

// clang-format off
#define TBV_FN tbv_flat_opaque_branching_s1
#define TBV_WALK 1
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_opaque_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_opaque_branching_s4
#define TBV_WALK 1
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_opaque_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_opaque_branching_s8
#define TBV_WALK 1
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_opaque_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_opaque_sort_s1
#define TBV_WALK 2
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_opaque_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_opaque_sort_s4
#define TBV_WALK 2
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_opaque_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_opaque_sort_s8
#define TBV_WALK 2
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_opaque_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_opaque_segment_s1
#define TBV_WALK 3
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_opaque_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_opaque_segment_s4
#define TBV_WALK 3
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_opaque_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_opaque_segment_s8
#define TBV_WALK 3
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_opaque_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_alpha_branching_s1
#define TBV_WALK 1
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_alpha_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_alpha_branching_s4
#define TBV_WALK 1
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_alpha_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_alpha_branching_s8
#define TBV_WALK 1
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_alpha_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_alpha_sort_s1
#define TBV_WALK 2
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_alpha_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_alpha_sort_s4
#define TBV_WALK 2
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_alpha_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_alpha_sort_s8
#define TBV_WALK 2
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_alpha_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_alpha_segment_s1
#define TBV_WALK 3
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_alpha_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_alpha_segment_s4
#define TBV_WALK 3
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_alpha_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_flat_alpha_segment_s8
#define TBV_WALK 3
#define TBV_GOURAUD 0
#define TBV_FILL(dst, count, hsl, step) tbv_flat_alpha_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_branching_s1
#define TBV_WALK 1
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_opaque_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_branching_s4
#define TBV_WALK 1
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_opaque_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_branching_s8
#define TBV_WALK 1
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_opaque_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_sort_s1
#define TBV_WALK 2
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_opaque_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_sort_s4
#define TBV_WALK 2
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_opaque_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_sort_s8
#define TBV_WALK 2
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_opaque_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_segment_s1
#define TBV_WALK 3
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_opaque_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_segment_s4
#define TBV_WALK 3
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_opaque_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_segment_s8
#define TBV_WALK 3
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_opaque_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_alpha_branching_s1
#define TBV_WALK 1
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_alpha_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_alpha_branching_s4
#define TBV_WALK 1
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_alpha_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_alpha_branching_s8
#define TBV_WALK 1
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_alpha_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_alpha_sort_s1
#define TBV_WALK 2
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_alpha_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_alpha_sort_s4
#define TBV_WALK 2
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_alpha_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_alpha_sort_s8
#define TBV_WALK 2
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_alpha_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_alpha_segment_s1
#define TBV_WALK 3
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_alpha_s1(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_alpha_segment_s4
#define TBV_WALK 3
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_alpha_s4(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_alpha_segment_s8
#define TBV_WALK 3
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) tbv_gouraud_alpha_s8(dst, count, hsl, step, alpha)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_fill_ref
#define TBV_WALK 1
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) toridraw_gouraud_span_fill_ref(dst, 0, count, hsl, step)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_fill_short
#define TBV_WALK 1
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) toridraw_gouraud_span_fill_short(dst, 0, count, hsl, step)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_fill_edge
#define TBV_WALK 1
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) toridraw_gouraud_span_fill_edge(dst, 0, count, hsl, step)
#include "tb_variants_tmpl.inc"

#define TBV_FN tbv_gouraud_opaque_fill_run
#define TBV_WALK 1
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) toridraw_gouraud_span_fill_run(dst, 0, count, hsl, step)
#include "tb_variants_tmpl.inc"

#if defined(TORIDRAW_GOURAUD_SPAN_HAS_SSE2)
#define TBV_FN tbv_gouraud_opaque_fill_sse2
#define TBV_WALK 1
#define TBV_GOURAUD 1
#define TBV_FILL(dst, count, hsl, step) toridraw_gouraud_span_fill_sse2(dst, 0, count, hsl, step)
#include "tb_variants_tmpl.inc"

#endif
#define TBV_REPLAY(fn)                                                                             \
    TB_LOOP(replay_##fn, fn(TB_SURFACE, TB_XY, TB_HSL3, target->opacity))
/* A flat face has one colour, whichever corner a walk puts first. */
#define TBV_REPLAY_FLAT(fn)                                                                        \
    TB_LOOP(                                                                                       \
        replay_##fn,                                                                               \
        fn(TB_SURFACE, TB_XY, t->hsl[0], t->hsl[0], t->hsl[0], target->opacity))
TBV_REPLAY_FLAT(tbv_flat_opaque_branching_s1)
TBV_REPLAY_FLAT(tbv_flat_opaque_branching_s4)
TBV_REPLAY_FLAT(tbv_flat_opaque_branching_s8)
TBV_REPLAY_FLAT(tbv_flat_opaque_sort_s1)
TBV_REPLAY_FLAT(tbv_flat_opaque_sort_s4)
TBV_REPLAY_FLAT(tbv_flat_opaque_sort_s8)
TBV_REPLAY_FLAT(tbv_flat_opaque_segment_s1)
TBV_REPLAY_FLAT(tbv_flat_opaque_segment_s4)
TBV_REPLAY_FLAT(tbv_flat_opaque_segment_s8)
TBV_REPLAY_FLAT(tbv_flat_alpha_branching_s1)
TBV_REPLAY_FLAT(tbv_flat_alpha_branching_s4)
TBV_REPLAY_FLAT(tbv_flat_alpha_branching_s8)
TBV_REPLAY_FLAT(tbv_flat_alpha_sort_s1)
TBV_REPLAY_FLAT(tbv_flat_alpha_sort_s4)
TBV_REPLAY_FLAT(tbv_flat_alpha_sort_s8)
TBV_REPLAY_FLAT(tbv_flat_alpha_segment_s1)
TBV_REPLAY_FLAT(tbv_flat_alpha_segment_s4)
TBV_REPLAY_FLAT(tbv_flat_alpha_segment_s8)
TBV_REPLAY(tbv_gouraud_opaque_branching_s1)
TBV_REPLAY(tbv_gouraud_opaque_branching_s4)
TBV_REPLAY(tbv_gouraud_opaque_branching_s8)
TBV_REPLAY(tbv_gouraud_opaque_sort_s1)
TBV_REPLAY(tbv_gouraud_opaque_sort_s4)
TBV_REPLAY(tbv_gouraud_opaque_sort_s8)
TBV_REPLAY(tbv_gouraud_opaque_segment_s1)
TBV_REPLAY(tbv_gouraud_opaque_segment_s4)
TBV_REPLAY(tbv_gouraud_opaque_segment_s8)
TBV_REPLAY(tbv_gouraud_alpha_branching_s1)
TBV_REPLAY(tbv_gouraud_alpha_branching_s4)
TBV_REPLAY(tbv_gouraud_alpha_branching_s8)
TBV_REPLAY(tbv_gouraud_alpha_sort_s1)
TBV_REPLAY(tbv_gouraud_alpha_sort_s4)
TBV_REPLAY(tbv_gouraud_alpha_sort_s8)
TBV_REPLAY(tbv_gouraud_alpha_segment_s1)
TBV_REPLAY(tbv_gouraud_alpha_segment_s4)
TBV_REPLAY(tbv_gouraud_alpha_segment_s8)
TBV_REPLAY(tbv_gouraud_opaque_fill_ref)
TBV_REPLAY(tbv_gouraud_opaque_fill_short)
TBV_REPLAY(tbv_gouraud_opaque_fill_edge)
TBV_REPLAY(tbv_gouraud_opaque_fill_run)
#if defined(TORIDRAW_GOURAUD_SPAN_HAS_SSE2)
TBV_REPLAY(tbv_gouraud_opaque_fill_sse2)
#endif
#undef TBV_REPLAY
#undef TBV_REPLAY_FLAT

/* ---- Textured: every walk with every row ------------------------------- */

#define TBT_FN tbt_opaque_branching_reciprocal_checked
#define TBT_WALK 1
#define TBT_DIVIDE 0
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_branching_reciprocal_unchecked
#define TBT_WALK 1
#define TBT_DIVIDE 0
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_branching_divide_checked
#define TBT_WALK 1
#define TBT_DIVIDE 1
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_branching_divide_unchecked
#define TBT_WALK 1
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_branching_divide_twice
#define TBT_WALK 1
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 0
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_sort_reciprocal_checked
#define TBT_WALK 2
#define TBT_DIVIDE 0
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_sort_reciprocal_unchecked
#define TBT_WALK 2
#define TBT_DIVIDE 0
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_sort_divide_checked
#define TBT_WALK 2
#define TBT_DIVIDE 1
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_sort_divide_unchecked
#define TBT_WALK 2
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_sort_divide_twice
#define TBT_WALK 2
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 0
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_segment_reciprocal_checked
#define TBT_WALK 3
#define TBT_DIVIDE 0
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_segment_reciprocal_unchecked
#define TBT_WALK 3
#define TBT_DIVIDE 0
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_segment_divide_checked
#define TBT_WALK 3
#define TBT_DIVIDE 1
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_segment_divide_unchecked
#define TBT_WALK 3
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_opaque_segment_divide_twice
#define TBT_WALK 3
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 0
#define TBT_KEYED 0
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_branching_reciprocal_checked
#define TBT_WALK 1
#define TBT_DIVIDE 0
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_branching_reciprocal_unchecked
#define TBT_WALK 1
#define TBT_DIVIDE 0
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_branching_divide_checked
#define TBT_WALK 1
#define TBT_DIVIDE 1
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_branching_divide_unchecked
#define TBT_WALK 1
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_branching_divide_twice
#define TBT_WALK 1
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 0
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_sort_reciprocal_checked
#define TBT_WALK 2
#define TBT_DIVIDE 0
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_sort_reciprocal_unchecked
#define TBT_WALK 2
#define TBT_DIVIDE 0
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_sort_divide_checked
#define TBT_WALK 2
#define TBT_DIVIDE 1
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_sort_divide_unchecked
#define TBT_WALK 2
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_sort_divide_twice
#define TBT_WALK 2
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 0
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_segment_reciprocal_checked
#define TBT_WALK 3
#define TBT_DIVIDE 0
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_segment_reciprocal_unchecked
#define TBT_WALK 3
#define TBT_DIVIDE 0
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_segment_divide_checked
#define TBT_WALK 3
#define TBT_DIVIDE 1
#define TBT_CHECK 1
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_segment_divide_unchecked
#define TBT_WALK 3
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 1
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"
#define TBT_FN tbt_keyed_segment_divide_twice
#define TBT_WALK 3
#define TBT_DIVIDE 1
#define TBT_CHECK 0
#define TBT_CARRY 0
#define TBT_KEYED 1
#include "tb_texture_tmpl.inc"

#define TBT_REPLAY(fn, texels_)                                                                    \
    TB_LOOP(                                                                                       \
        replay_##fn, fn(TB_SURFACE, target->camera_cot16, TB_XY, TB_FRAME, TB_LIGHT3,              \
                        (int*)(texels_), t->texture_width))
TBT_REPLAY(tbt_opaque_branching_reciprocal_checked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_branching_reciprocal_unchecked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_branching_divide_checked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_branching_divide_unchecked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_branching_divide_twice, t->texels_opaque)
TBT_REPLAY(tbt_opaque_sort_reciprocal_checked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_sort_reciprocal_unchecked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_sort_divide_checked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_sort_divide_unchecked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_sort_divide_twice, t->texels_opaque)
TBT_REPLAY(tbt_opaque_segment_reciprocal_checked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_segment_reciprocal_unchecked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_segment_divide_checked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_segment_divide_unchecked, t->texels_opaque)
TBT_REPLAY(tbt_opaque_segment_divide_twice, t->texels_opaque)
TBT_REPLAY(tbt_keyed_branching_reciprocal_checked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_branching_reciprocal_unchecked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_branching_divide_checked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_branching_divide_unchecked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_branching_divide_twice, t->texels_keyed)
TBT_REPLAY(tbt_keyed_sort_reciprocal_checked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_sort_reciprocal_unchecked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_sort_divide_checked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_sort_divide_unchecked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_sort_divide_twice, t->texels_keyed)
TBT_REPLAY(tbt_keyed_segment_reciprocal_checked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_segment_reciprocal_unchecked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_segment_divide_checked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_segment_divide_unchecked, t->texels_keyed)
TBT_REPLAY(tbt_keyed_segment_divide_twice, t->texels_keyed)
#undef TBT_REPLAY

#define TBT_ROW(job_, name_, replay_, same_)                                                       \
    { .job = job_, .name = name_, .file = "bench/toribench/tb_variants.u.c",                       \
      .corpus = TB_CORPUS_TEXTURED, .same_as = same_, .replay = replay_ },
#define TB_VARIANT_TEXTURE_LIBRARY_ROWS                                                            \
    TBT_ROW("variant.tex.opaque", "library: branching", tb_raster_texshadeblend_persp_texopaque_branching_lerp8_reciprocal_checked, NULL) \
    TBT_ROW("variant.tex.opaque", "library: segment", tb_raster_texshadeblend_persp_texopaque_segment_lerp8_divide_unchecked, NULL) \
    TBT_ROW("variant.tex.keyed", "library: branching", tb_raster_texshadeblend_persp_textrans_branching_lerp8_reciprocal_checked, NULL) \
    TBT_ROW("variant.tex.keyed", "library: segment", tb_raster_texshadeblend_persp_textrans_segment_lerp8_divide_unchecked, NULL)
#define TB_VARIANT_TEXTURE_ROWS                                                                    \
    TBT_ROW("variant.tex.opaque", "branching, reciprocal, checked", replay_tbt_opaque_branching_reciprocal_checked, "raster_texshadeblend_persp_texopaque_branching_lerp8_reciprocal_checked") \
    TBT_ROW("variant.tex.opaque", "branching, reciprocal, unchecked", replay_tbt_opaque_branching_reciprocal_unchecked, NULL) \
    TBT_ROW("variant.tex.opaque", "branching, divide, checked", replay_tbt_opaque_branching_divide_checked, NULL) \
    TBT_ROW("variant.tex.opaque", "branching, divide, unchecked", replay_tbt_opaque_branching_divide_unchecked, NULL) \
    TBT_ROW("variant.tex.opaque", "branching, divide twice, unchecked", replay_tbt_opaque_branching_divide_twice, NULL) \
    TBT_ROW("variant.tex.opaque", "sort, reciprocal, checked", replay_tbt_opaque_sort_reciprocal_checked, "raster_texshadeblend_persp_texopaque_branching_lerp8_reciprocal_checked") \
    TBT_ROW("variant.tex.opaque", "sort, reciprocal, unchecked", replay_tbt_opaque_sort_reciprocal_unchecked, NULL) \
    TBT_ROW("variant.tex.opaque", "sort, divide, checked", replay_tbt_opaque_sort_divide_checked, NULL) \
    TBT_ROW("variant.tex.opaque", "sort, divide, unchecked", replay_tbt_opaque_sort_divide_unchecked, NULL) \
    TBT_ROW("variant.tex.opaque", "sort, divide twice, unchecked", replay_tbt_opaque_sort_divide_twice, NULL) \
    TBT_ROW("variant.tex.opaque", "segment, reciprocal, checked", replay_tbt_opaque_segment_reciprocal_checked, NULL) \
    TBT_ROW("variant.tex.opaque", "segment, reciprocal, unchecked", replay_tbt_opaque_segment_reciprocal_unchecked, NULL) \
    TBT_ROW("variant.tex.opaque", "segment, divide, checked", replay_tbt_opaque_segment_divide_checked, NULL) \
    TBT_ROW("variant.tex.opaque", "segment, divide, unchecked", replay_tbt_opaque_segment_divide_unchecked, "raster_texshadeblend_persp_texopaque_segment_lerp8_divide_unchecked") \
    TBT_ROW("variant.tex.opaque", "segment, divide twice, unchecked", replay_tbt_opaque_segment_divide_twice, "raster_texshadeblend_persp_texopaque_segment_lerp8_divide_unchecked") \
    TBT_ROW("variant.tex.keyed", "branching, reciprocal, checked", replay_tbt_keyed_branching_reciprocal_checked, "raster_texshadeblend_persp_textrans_branching_lerp8_reciprocal_checked") \
    TBT_ROW("variant.tex.keyed", "branching, reciprocal, unchecked", replay_tbt_keyed_branching_reciprocal_unchecked, NULL) \
    TBT_ROW("variant.tex.keyed", "branching, divide, checked", replay_tbt_keyed_branching_divide_checked, NULL) \
    TBT_ROW("variant.tex.keyed", "branching, divide, unchecked", replay_tbt_keyed_branching_divide_unchecked, NULL) \
    TBT_ROW("variant.tex.keyed", "branching, divide twice, unchecked", replay_tbt_keyed_branching_divide_twice, NULL) \
    TBT_ROW("variant.tex.keyed", "sort, reciprocal, checked", replay_tbt_keyed_sort_reciprocal_checked, "raster_texshadeblend_persp_textrans_branching_lerp8_reciprocal_checked") \
    TBT_ROW("variant.tex.keyed", "sort, reciprocal, unchecked", replay_tbt_keyed_sort_reciprocal_unchecked, NULL) \
    TBT_ROW("variant.tex.keyed", "sort, divide, checked", replay_tbt_keyed_sort_divide_checked, NULL) \
    TBT_ROW("variant.tex.keyed", "sort, divide, unchecked", replay_tbt_keyed_sort_divide_unchecked, NULL) \
    TBT_ROW("variant.tex.keyed", "sort, divide twice, unchecked", replay_tbt_keyed_sort_divide_twice, NULL) \
    TBT_ROW("variant.tex.keyed", "segment, reciprocal, checked", replay_tbt_keyed_segment_reciprocal_checked, NULL) \
    TBT_ROW("variant.tex.keyed", "segment, reciprocal, unchecked", replay_tbt_keyed_segment_reciprocal_unchecked, NULL) \
    TBT_ROW("variant.tex.keyed", "segment, divide, checked", replay_tbt_keyed_segment_divide_checked, NULL) \
    TBT_ROW("variant.tex.keyed", "segment, divide, unchecked", replay_tbt_keyed_segment_divide_unchecked, "raster_texshadeblend_persp_textrans_segment_lerp8_divide_unchecked") \
    TBT_ROW("variant.tex.keyed", "segment, divide twice, unchecked", replay_tbt_keyed_segment_divide_twice, "raster_texshadeblend_persp_textrans_segment_lerp8_divide_unchecked")

/* The rows of the leaf table. */
#define TBV_ROW(job_, fn, name_, same_)                                                            \
    { .job = job_, .name = name_, .file = "bench/toribench/tb_variants.u.c",                       \
      .corpus = TB_CORPUS_SOLID, .same_as = same_, .replay = replay_##fn },

#define TB_VARIANT_ROWS                                                                            \
    TBV_ROW("variant.flat.opaque", tbv_flat_opaque_branching_s1, "branching, s1", NULL)  \
    TBV_ROW("variant.flat.opaque", tbv_flat_opaque_branching_s4, "branching, s4", "raster_flat_screen_opaque_branching_s4")  \
    TBV_ROW("variant.flat.opaque", tbv_flat_opaque_branching_s8, "branching, s8", NULL)  \
    TBV_ROW("variant.flat.opaque", tbv_flat_opaque_sort_s1, "sort, s1", NULL)  \
    TBV_ROW("variant.flat.opaque", tbv_flat_opaque_sort_s4, "sort, s4", "raster_flat_screen_opaque_sort_s4")  \
    TBV_ROW("variant.flat.opaque", tbv_flat_opaque_sort_s8, "sort, s8", NULL)  \
    TBV_ROW("variant.flat.opaque", tbv_flat_opaque_segment_s1, "segment, s1", NULL)  \
    TBV_ROW("variant.flat.opaque", tbv_flat_opaque_segment_s4, "segment, s4", NULL)  \
    TBV_ROW("variant.flat.opaque", tbv_flat_opaque_segment_s8, "segment, s8", "raster_flat_screen_opaque_segment_s8")  \
    TBV_ROW("variant.flat.alpha", tbv_flat_alpha_branching_s1, "branching, s1", NULL)  \
    TBV_ROW("variant.flat.alpha", tbv_flat_alpha_branching_s4, "branching, s4", "raster_flat_screen_alpha_branching_s4")  \
    TBV_ROW("variant.flat.alpha", tbv_flat_alpha_branching_s8, "branching, s8", NULL)  \
    TBV_ROW("variant.flat.alpha", tbv_flat_alpha_sort_s1, "sort, s1", NULL)  \
    TBV_ROW("variant.flat.alpha", tbv_flat_alpha_sort_s4, "sort, s4", "raster_flat_screen_alpha_sort_s4")  \
    TBV_ROW("variant.flat.alpha", tbv_flat_alpha_sort_s8, "sort, s8", NULL)  \
    TBV_ROW("variant.flat.alpha", tbv_flat_alpha_segment_s1, "segment, s1", NULL)  \
    TBV_ROW("variant.flat.alpha", tbv_flat_alpha_segment_s4, "segment, s4", NULL)  \
    TBV_ROW("variant.flat.alpha", tbv_flat_alpha_segment_s8, "segment, s8", "raster_flat_screen_alpha_segment_s8")  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_branching_s1, "branching, s1", NULL)  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_branching_s4, "branching, s4", "raster_gouraudhsllightness_screen_opaque_bary_branching_s4")  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_branching_s8, "branching, s8", NULL)  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_sort_s1, "sort, s1", "raster_gouraudhsllightness_screen_opaque_bary_sort_s1")  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_sort_s4, "sort, s4", NULL)  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_sort_s8, "sort, s8", NULL)  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_segment_s1, "segment, s1", NULL)  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_segment_s4, "segment, s4", "raster_gouraudhsllightness_screen_opaque_bary_segment_s4")  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_segment_s8, "segment, s8", NULL)  \
    TBV_ROW("variant.gouraud.alpha", tbv_gouraud_alpha_branching_s1, "branching, s1", "raster_gouraudhsllightness_screen_alpha_bary_branching_s1")  \
    TBV_ROW("variant.gouraud.alpha", tbv_gouraud_alpha_branching_s4, "branching, s4", "raster_gouraudhsllightness_screen_alpha_bary_branching_s4")  \
    TBV_ROW("variant.gouraud.alpha", tbv_gouraud_alpha_branching_s8, "branching, s8", NULL)  \
    TBV_ROW("variant.gouraud.alpha", tbv_gouraud_alpha_sort_s1, "sort, s1", NULL)  \
    TBV_ROW("variant.gouraud.alpha", tbv_gouraud_alpha_sort_s4, "sort, s4", NULL)  \
    TBV_ROW("variant.gouraud.alpha", tbv_gouraud_alpha_sort_s8, "sort, s8", NULL)  \
    TBV_ROW("variant.gouraud.alpha", tbv_gouraud_alpha_segment_s1, "segment, s1", NULL)  \
    TBV_ROW("variant.gouraud.alpha", tbv_gouraud_alpha_segment_s4, "segment, s4", "raster_gouraudhsllightness_screen_alpha_bary_segment_s4")  \
    TBV_ROW("variant.gouraud.alpha", tbv_gouraud_alpha_segment_s8, "segment, s8", NULL)  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_fill_ref, "branching, s4, ref fill", "raster_gouraudhsllightness_screen_opaque_bary_branching_s4")  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_fill_short, "branching, s4, short fill", "raster_gouraudhsllightness_screen_opaque_bary_branching_s4")  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_fill_edge, "branching, s4, edge fill", "raster_gouraudhsllightness_screen_opaque_bary_branching_s4")  \
    TBV_ROW("variant.gouraud.opaque", tbv_gouraud_opaque_fill_run, "branching, s4, run fill", NULL)  \
    TB_VARIANT_SSE2_ROW
#if defined(TORIDRAW_GOURAUD_SPAN_HAS_SSE2)
#define TB_VARIANT_SSE2_ROW                                                                        \
    TBV_ROW(                                                                                       \
        "variant.gouraud.opaque", tbv_gouraud_opaque_fill_sse2, "branching, s4, sse2 fill", NULL)
#else
#define TB_VARIANT_SSE2_ROW
#endif

/* The library's own kernels, in the same contests. The first is the reference. */
#define TBV_LIBRARY(job_, name_, fn)                                                               \
    { .job = job_, .name = name_, .file = "bench/toribench/tb_variants.u.c",                       \
      .corpus = TB_CORPUS_SOLID, .replay = tb_##fn },
#define TB_VARIANT_LIBRARY_ROWS                                                                    \
    TBV_LIBRARY("variant.flat.opaque", "library: branching, s4", raster_flat_screen_opaque_branching_s4) \
    TBV_LIBRARY("variant.flat.opaque", "library: sort, s4", raster_flat_screen_opaque_sort_s4) \
    TBV_LIBRARY("variant.flat.opaque", "library: segment, s8", raster_flat_screen_opaque_segment_s8) \
    TBV_LIBRARY("variant.flat.alpha", "library: branching, s4", raster_flat_screen_alpha_branching_s4) \
    TBV_LIBRARY("variant.flat.alpha", "library: sort, s4", raster_flat_screen_alpha_sort_s4) \
    TBV_LIBRARY("variant.flat.alpha", "library: segment, s8", raster_flat_screen_alpha_segment_s8) \
    TBV_LIBRARY("variant.gouraud.opaque", "library: branching, s4", raster_gouraudhsllightness_screen_opaque_bary_branching_s4) \
    TBV_LIBRARY("variant.gouraud.opaque", "library: sort, s1", raster_gouraudhsllightness_screen_opaque_bary_sort_s1) \
    TBV_LIBRARY("variant.gouraud.opaque", "library: segment, s4", raster_gouraudhsllightness_screen_opaque_bary_segment_s4) \
    TBV_LIBRARY("variant.gouraud.alpha", "library: branching, s4", raster_gouraudhsllightness_screen_alpha_bary_branching_s4) \
    TBV_LIBRARY("variant.gouraud.alpha", "library: branching, s1", raster_gouraudhsllightness_screen_alpha_bary_branching_s1) \
    TBV_LIBRARY("variant.gouraud.alpha", "library: segment, s4", raster_gouraudhsllightness_screen_alpha_bary_segment_s4)
#define TBV_ASSEMBLY(job_, fn)                                                                     \
    { .job = job_, .name = "library: assembly, s4", .file = "bench/toribench/tb_variants.u.c",     \
      .corpus = TB_CORPUS_SOLID, .reachable = true, .replay = tb_##fn },
// clang-format on
