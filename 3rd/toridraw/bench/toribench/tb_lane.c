/*
 * One lane: the library, compiled for the flags this file is compiled with,
 * plus a replay entry for every kernel in it. See tb_lane.h.
 *
 * Including the unity file is what lets the replay call kernels that are
 * `static inline`, including the ones no kernel table reaches.
 */

#include "toridraw_unity.c"

#include "impl/raster/gouraudrgb/raster.gouraudrgb.nofacealpha.nomodulate.painter.branching.s4.scalar.c"
#include "impl/raster/gouraudrgb/raster.gouraudrgb.facealpha.nomodulate.painter.branching.s4.scalar.c"

#include "tb_lane.h"

#ifndef TB_LANE_NAME
#error "compile a lane with -DTB_LANE_NAME=\"...\""
#endif

/* ---- One replay loop per argument list -------------------------------- */

#define TB_LOOP(id, call)                                                                          \
    static void id(                                                                                \
        const struct TbReplayTarget* target, const struct TbTriangle* triangles, int count)        \
    {                                                                                              \
        assert(target);                                                                            \
        assert(triangles);                                                                         \
        for( int i = 0; i < count; i++ )                                                           \
        {                                                                                          \
            const struct TbTriangle* t = &triangles[i];                                            \
            call;                                                                                  \
        }                                                                                          \
    }

#define TB_SURFACE target->pixels, target->stride, target->width, target->height
#define TB_SURFACE_Z                                                                               \
    target->pixels, target->depth, target->stride, target->width, target->height
#define TB_XY t->x[0], t->x[1], t->x[2], t->y[0], t->y[1], t->y[2]
#define TB_HSL3 t->hsl[0], t->hsl[1], t->hsl[2]
#define TB_LIGHT3 t->light[0], t->light[1], t->light[2]
#define TB_KEYS t->key[0], t->key[1], t->key[2]
#define TB_FRAME                                                                                   \
    t->frame_x[0], t->frame_x[1], t->frame_x[2], t->frame_y[0], t->frame_y[1], t->frame_y[2],      \
        t->frame_z[0], t->frame_z[1], t->frame_z[2]
#define TB_MODEL                                                                                   \
    t->camera_z[0], t->camera_z[1], t->camera_z[2], t->model[0][0], t->model[0][1],                \
        t->model[0][2], t->model[1][0], t->model[1][1], t->model[1][2], t->model[2][0],            \
        t->model[2][1], t->model[2][2]

static inline struct ToriDraw_TexSampler
tb_sampler(const struct TbReplayTarget* target, const int* texels, int width)
{
    struct ToriDraw_TexSampler s;
    ToriDraw_TexSamplerInit(&s, texels, width);
    /* Neither neutral value, so a facealpha or modulate kernel does its work;
     * the kernels without those axes never read them. */
    s.face_alpha = target->opacity;
    s.tint_r = 230;
    s.tint_g = 200;
    s.tint_b = 170;
    return s;
}

/* First pass over the table: one loop per kernel. */
#define TB_FLAT(job, fn, file, r) TB_LOOP(tb_##fn, fn(TB_SURFACE, TB_XY, t->hsl[0]))
#define TB_FLAT_ALPHA(job, fn, file, r)                                                            \
    TB_LOOP(tb_##fn, fn(TB_SURFACE, TB_XY, t->hsl[0], target->opacity))
#define TB_GOURAUD(job, fn, file, r) TB_LOOP(tb_##fn, fn(TB_SURFACE, TB_XY, TB_HSL3))
#define TB_GOURAUD_ALPHA(job, fn, file, r)                                                         \
    TB_LOOP(tb_##fn, fn(TB_SURFACE, TB_XY, TB_HSL3, target->opacity))
#define TB_RGB(job, fn, file, r)                                                                   \
    TB_LOOP(tb_##fn, fn(TB_SURFACE, TB_XY, t->rgb[0], t->rgb[1], t->rgb[2]))
#define TB_RGB_ALPHA(job, fn, file, r)                                                             \
    TB_LOOP(tb_##fn, fn(TB_SURFACE, TB_XY, t->rgb[0], t->rgb[1], t->rgb[2], target->opacity))
#define TB_FLAT_Z(job, fn, file, r) TB_LOOP(tb_##fn, fn(TB_SURFACE_Z, TB_XY, t->hsl[0], TB_KEYS))
#define TB_FLAT_ALPHA_Z(job, fn, file, r)                                                          \
    TB_LOOP(tb_##fn, fn(TB_SURFACE_Z, TB_XY, t->hsl[0], target->opacity, TB_KEYS))
#define TB_GOURAUD_Z(job, fn, file, r) TB_LOOP(tb_##fn, fn(TB_SURFACE_Z, TB_XY, TB_HSL3, TB_KEYS))
#define TB_GOURAUD_ALPHA_Z(job, fn, file, r)                                                       \
    TB_LOOP(tb_##fn, fn(TB_SURFACE_Z, TB_XY, TB_HSL3, target->opacity, TB_KEYS))

#define TB_TEX(fn, texels)                                                                         \
    TB_LOOP(                                                                                       \
        tb_##fn,                                                                                   \
        fn(TB_SURFACE, target->camera_cot16, TB_XY, TB_FRAME, TB_LIGHT3, (int*)t->texels,          \
           t->texture_width))
#define TB_TEX_OPAQUE(job, fn, file, r) TB_TEX(fn, texels_opaque)
#define TB_TEX_KEYED(job, fn, file, r) TB_TEX(fn, texels_keyed)
/* Every segment texture kernel takes three lights and a coverage, and ignores
 * the ones its name does not mention. */
#define TB_SCANTEX(fn, texels)                                                                     \
    TB_LOOP(                                                                                       \
        tb_##fn,                                                                                   \
        fn(TB_SURFACE, target->camera_cot16, TB_XY, TB_FRAME, TB_LIGHT3, target->opacity,          \
           (int*)t->texels, t->texture_width))
#define TB_SCANTEX_OPAQUE(job, fn, file, r) TB_SCANTEX(fn, texels_opaque)
#define TB_SCANTEX_KEYED(job, fn, file, r) TB_SCANTEX(fn, texels_keyed)
#define TB_TEXFLAT(fn, texels)                                                                     \
    TB_LOOP(                                                                                       \
        tb_##fn,                                                                                   \
        fn(TB_SURFACE, target->camera_cot16, TB_XY, TB_FRAME, t->light[0], (int*)t->texels,        \
           t->texture_width))
#define TB_TEXFLAT_OPAQUE(job, fn, file, r) TB_TEXFLAT(fn, texels_opaque)
#define TB_TEXFLAT_KEYED(job, fn, file, r) TB_TEXFLAT(fn, texels_keyed)
#define TB_SAMPLED(fn, texels, call)                                                               \
    TB_LOOP(                                                                                       \
        tb_##fn, struct ToriDraw_TexSampler const s =                                              \
                     tb_sampler(target, t->texels, t->texture_width);                              \
        call)
#define TB_SAMPLER(fn, texels)                                                                     \
    TB_SAMPLED(                                                                                    \
        fn, texels, fn(TB_SURFACE, target->camera_cot16, TB_XY, TB_FRAME, TB_LIGHT3, &s))
#define TB_SAMPLER_Z(fn, texels)                                                                   \
    TB_SAMPLED(                                                                                    \
        fn, texels,                                                                                \
        fn(TB_SURFACE, target->camera_cot16, TB_XY, TB_FRAME, TB_LIGHT3, &s, TB_KEYS,              \
           target->depth))
#define TB_SAMPLER_OPAQUE(job, fn, file, r) TB_SAMPLER(fn, texels_opaque)
#define TB_SAMPLER_KEYED(job, fn, file, r) TB_SAMPLER(fn, texels_keyed)
#define TB_SAMPLER_ALPHA(job, fn, file, r) TB_SAMPLER(fn, texels_alpha)
#define TB_SAMPLER_Z_OPAQUE(job, fn, file, r) TB_SAMPLER_Z(fn, texels_opaque)
#define TB_SAMPLER_Z_KEYED(job, fn, file, r) TB_SAMPLER_Z(fn, texels_keyed)
#define TB_SAMPLER_Z_ALPHA(job, fn, file, r) TB_SAMPLER_Z(fn, texels_alpha)

#define TB_MAP(fn, texels, mapping)                                                                \
    TB_SAMPLED(fn, texels, fn(TB_SURFACE, TB_XY, TB_MODEL, TB_LIGHT3, mapping, &s))
#define TB_MAP_Z(fn, texels, mapping)                                                              \
    TB_SAMPLED(                                                                                    \
        fn, texels, fn(TB_SURFACE, TB_XY, TB_MODEL, TB_LIGHT3, mapping, &s, TB_KEYS, target->depth))
#define TB_PLANEMAP_OPAQUE(job, fn, file, r) TB_MAP(fn, texels_opaque, &t->plane)
#define TB_PLANEMAP_KEYED(job, fn, file, r) TB_MAP(fn, texels_keyed, &t->plane)
#define TB_PLANEMAP_ALPHA(job, fn, file, r) TB_MAP(fn, texels_alpha, &t->plane)
#define TB_PLANEMAP_Z_OPAQUE(job, fn, file, r) TB_MAP_Z(fn, texels_opaque, &t->plane)
#define TB_PLANEMAP_Z_KEYED(job, fn, file, r) TB_MAP_Z(fn, texels_keyed, &t->plane)
#define TB_PLANEMAP_Z_ALPHA(job, fn, file, r) TB_MAP_Z(fn, texels_alpha, &t->plane)
#define TB_MAPPED_OPAQUE(job, fn, file, r, k) TB_MAP(fn, texels_opaque, &target->mapping[k])
#define TB_MAPPED_KEYED(job, fn, file, r, k) TB_MAP(fn, texels_keyed, &target->mapping[k])
#define TB_MAPPED_ALPHA(job, fn, file, r, k) TB_MAP(fn, texels_alpha, &target->mapping[k])
#define TB_MAPPED_Z_OPAQUE(job, fn, file, r, k) TB_MAP_Z(fn, texels_opaque, &target->mapping[k])
#define TB_MAPPED_Z_KEYED(job, fn, file, r, k) TB_MAP_Z(fn, texels_keyed, &target->mapping[k])
#define TB_MAPPED_Z_ALPHA(job, fn, file, r, k) TB_MAP_Z(fn, texels_alpha, &target->mapping[k])

static struct ToriDraw_ZbufOsrsRaster
tb_client_raster(const struct TbReplayTarget* target)
{
    struct ToriDraw_ZbufOsrsRaster r = {
        .pixels = target->pixels,
        .zbuffer = target->depth,
        .stride = target->stride,
        .clip_width = target->width,
        .clip_height = target->height,
        .center_x = target->width / 2,
        .center_y = target->height / 2,
        .face_alpha = 0,
        .gouraud_blocks4 = true,
        .color_write_mask = -1,
        .depth_write_mask = -1,
        .projection_scale = target->projection_scale,
        .palette = g_hsl16_to_pixel_table,
        .texture_opaque = true,
    };
    return r;
}

static inline bool
tb_leaves_width(const struct TbReplayTarget* target, const struct TbTriangle* t)
{
    return t->x[0] < 0 || t->x[1] < 0 || t->x[2] < 0 || t->x[0] > target->width ||
           t->x[1] > target->width || t->x[2] > target->width;
}

#define TB_CLIENT(fn, ...)                                                                         \
    TB_LOOP(                                                                                       \
        tb_##fn, struct ToriDraw_ZbufOsrsRaster r = tb_client_raster(target);                        \
        r.clip_x = tb_leaves_width(target, t);                                                     \
        fn(&r, (float)t->y[0], (float)t->y[1], (float)t->y[2], (float)t->x[0], (float)t->x[1],     \
           (float)t->x[2], t->client_key[0], t->client_key[1], t->client_key[2], __VA_ARGS__))
#define TB_CLIENT_FLAT(job, fn, file, r_)                                                          \
    TB_CLIENT(fn, (int32_t)g_hsl16_to_pixel_table[t->hsl[0] & 0xFFFF])
#define TB_CLIENT_GOURAUD(job, fn, file, r_) TB_CLIENT(fn, TB_HSL3)
#define TB_CLIENT_TEX(job, fn, file, r_)                                                           \
    TB_CLIENT(                                                                                     \
        fn, TB_LIGHT3,                                                                             \
        (&(struct ToriDraw_ZbufOsrsTextureFrame){                                                    \
            .x = { t->frame_x[0], t->frame_x[1], t->frame_x[2] },                                  \
            .y = { t->frame_y[0], t->frame_y[1], t->frame_y[2] },                                  \
            .z = { t->frame_z[0], t->frame_z[1], t->frame_z[2] } }),                               \
        t->texels_opaque, true)

#include "tb_leaves.def"

/* The four-pixel blend no renderer calls. It has no triangle of its own, so it
 * is given the interior of each recorded triangle's rows, four pixels a time. */
static void
tb_raster_linear_alpha_s4(
    const struct TbReplayTarget* target, const struct TbTriangle* triangles, int count)
{
    assert(target);
    assert(triangles);
    for( int i = 0; i < count; i++ )
    {
        const struct TbTriangle* t = &triangles[i];
        int const y0 = t->y[0] < 0 ? 0 : t->y[0];
        int const x0 = t->x[0] < 0 ? 0 : t->x[0];
        int const rows = abs(t->y[1] - t->y[0]) / 2 + 1;
        int const blocks = abs(t->x[1] - t->x[0]) / 8 + 1;
        int const color = g_hsl16_to_pixel_table[t->hsl[0] & 0xFFFF];
        for( int y = y0; y < y0 + rows && y < target->height; y++ )
            for( int b = 0; b < blocks && x0 + b * 4 + 4 <= target->width; b++ )
                raster_linear_alpha_s4(
                    target->pixels, y * target->stride + x0 + b * 4, color, target->opacity);
    }
}

/* ---- The solid variants, one axis at a time --------------------------- */

#include "tb_variants.u.c"

/* ---- The assembly run doors ------------------------------------------- */

/*
 * A run door takes rows whose corners are already sorted by y, which in the
 * renderer is work the face sort did. Staging is inside the timed loop here:
 * the C kernels sort their own corners, so leaving it out would credit the
 * assembly with work somebody else still has to do.
 */
static inline void
tb_y_order(const struct TbTriangle* t, int order[3])
{
    order[0] = 0;
    order[1] = 1;
    order[2] = 2;
    if( t->y[order[0]] > t->y[order[1]] )
    {
        order[0] = 1;
        order[1] = 0;
    }
    if( t->y[order[1]] > t->y[order[2]] )
    {
        int const swap = order[1];
        order[1] = order[2];
        order[2] = swap;
        if( t->y[order[0]] > t->y[order[1]] )
        {
            int const again = order[0];
            order[0] = order[1];
            order[1] = again;
        }
    }
}

#define TB_RUN_ROWS 64
#define TB_RUN_ROW_INTS 12

#if defined(TORIDRAW_FLAT_PRESORTED_RUN) || defined(TORIDRAW_GOURAUD_PRESORTED_RUN)
#define TB_RUN_SOLID(id, door, FILL)                                                               \
    static void id(                                                                                \
        const struct TbReplayTarget* target, const struct TbTriangle* triangles, int count)        \
    {                                                                                              \
        _Alignas(16) int rows[TB_RUN_ROWS * TB_RUN_ROW_INTS] = { 0 };                              \
        assert(target);                                                                            \
        assert(triangles);                                                                         \
        for( int at = 0; at < count; at += TB_RUN_ROWS )                                           \
        {                                                                                          \
            int const n = count - at < TB_RUN_ROWS ? count - at : TB_RUN_ROWS;                     \
            for( int i = 0; i < n; i++ )                                                           \
            {                                                                                      \
                const struct TbTriangle* t = &triangles[at + i];                                   \
                int* const row = &rows[i * TB_RUN_ROW_INTS];                                       \
                int o[3];                                                                          \
                tb_y_order(t, o);                                                                  \
                for( int k = 0; k < 3; k++ )                                                       \
                {                                                                                  \
                    row[k] = t->x[o[k]];                                                           \
                    row[4 + k] = t->y[o[k]];                                                       \
                }                                                                                  \
                FILL;                                                                              \
            }                                                                                      \
            door(TB_SURFACE, rows, n);                                                             \
        }                                                                                          \
    }
#define TB_FILL_FLAT (row[8] = t->hsl[0], row[9] = target->opacity)
#define TB_FILL_GOURAUD                                                                            \
    (row[8] = t->hsl[o[0]], row[9] = t->hsl[o[1]], row[10] = t->hsl[o[2]],                         \
     row[11] = target->opacity)
#endif

#if defined(TORIDRAW_FLAT_PRESORTED_RUN)
_Static_assert(TORIDRAW_FLAT_PRESORTED_RUN_ROW_INTS == TB_RUN_ROW_INTS, "flat run row width");
TB_RUN_SOLID(tb_run_flat_opaque, TORIDRAW_FLAT_PRESORTED_RUN_OPAQUE, TB_FILL_FLAT)
TB_RUN_SOLID(tb_run_flat_alpha, TORIDRAW_FLAT_PRESORTED_RUN_ALPHA, TB_FILL_FLAT)
#endif
#if defined(TORIDRAW_GOURAUD_PRESORTED_RUN)
_Static_assert(TORIDRAW_GOURAUD_RUN_ROW_INTS == TB_RUN_ROW_INTS, "gouraud run row width");
TB_RUN_SOLID(tb_run_gouraud_opaque, TORIDRAW_GOURAUD_PRESORTED_RUN_OPAQUE, TB_FILL_GOURAUD)
TB_RUN_SOLID(tb_run_gouraud_alpha, TORIDRAW_GOURAUD_PRESORTED_RUN_ALPHA, TB_FILL_GOURAUD)
#endif

#if defined(TORIDRAW_TEXTRI_ASM) || defined(TORIDRAW_TEXTRI_NEON_ASM)
#define TB_TEXTURED_RUNS 1
#define TB_TEX_RUN_ROWS 32
#define TB_RUN_TEXTURED(id, door, tex, keyed, flat)                                                \
    static void id(                                                                                \
        const struct TbReplayTarget* target, const struct TbTriangle* triangles, int count)        \
    {                                                                                              \
        _Alignas(16) int rows[TB_TEX_RUN_ROWS * TORIDRAW_RASTER_TEXBATCH_ROW_INTS] = { 0 };        \
        assert(target);                                                                            \
        assert(triangles);                                                                         \
        for( int at = 0; at < count; at += TB_TEX_RUN_ROWS )                                       \
        {                                                                                          \
            int const n = count - at < TB_TEX_RUN_ROWS ? count - at : TB_TEX_RUN_ROWS;             \
            for( int i = 0; i < n; i++ )                                                           \
            {                                                                                      \
                const struct TbTriangle* t = &triangles[at + i];                                   \
                int* const row = &rows[i * TORIDRAW_RASTER_TEXBATCH_ROW_INTS];                     \
                int o[3];                                                                          \
                tb_y_order(t, o);                                                                  \
                for( int k = 0; k < 3; k++ )                                                       \
                {                                                                                  \
                    row[TORIDRAW_TEXBATCH_LANE_X + k] = t->x[o[k]];                                \
                    row[TORIDRAW_TEXBATCH_LANE_Y + k] = t->y[o[k]];                                \
                    row[TORIDRAW_TEXBATCH_LANE_OX + k] = t->frame_x[k];                            \
                    row[TORIDRAW_TEXBATCH_LANE_OY + k] = t->frame_y[k];                            \
                    row[TORIDRAW_TEXBATCH_LANE_OZ + k] = t->frame_z[k];                            \
                    row[TORIDRAW_TEXBATCH_LANE_SHADE + k] = t->light[(flat) ? 0 : o[k]];           \
                }                                                                                  \
                TORIDRAW_TEXBATCH_SET_TEXELS(row, t->tex);                                         \
                row[TORIDRAW_TEXBATCH_LANE_TW] = t->texture_width;                                 \
                row[TORIDRAW_TEXBATCH_LANE_GATE] = keyed;                                          \
                row[TORIDRAW_TEXBATCH_LANE_AFFINE] = 0;                                            \
            }                                                                                      \
            door(TB_SURFACE, target->camera_cot16, rows, n);                                       \
        }                                                                                          \
    }
TB_RUN_TEXTURED(
    tb_run_tex_opaque, toridraw_textri_opaque_lerp8_reciprocal_checked_presorted_run_xrgb8888_asm, texels_opaque, 0,
    false)
TB_RUN_TEXTURED(
    tb_run_tex_trans, toridraw_textri_trans_lerp8_reciprocal_checked_presorted_run_xrgb8888_asm, texels_keyed, 1,
    false)
TB_RUN_TEXTURED(
    tb_run_texflat_opaque, toridraw_textri_flat_opaque_lerp8_reciprocal_checked_presorted_run_xrgb8888_asm,
    texels_opaque, 0, true)
TB_RUN_TEXTURED(
    tb_run_texflat_trans, toridraw_textri_flat_trans_lerp8_reciprocal_checked_presorted_run_xrgb8888_asm,
    texels_keyed, 1, true)
#endif

/* ---- Second pass over the table: the rows ----------------------------- */

#include "tb_leaves_undef.h"
#define TB_ROW(job_, fn, file_, r, corpus_, depth_)                                                \
    { .job = job_, .name = #fn, .file = file_, .corpus = TB_CORPUS_##corpus_,                      \
      .depth = TB_DEPTH_##depth_, .reachable = r, .replay = tb_##fn },
#define TB_FLAT(j, f, p, r) TB_ROW(j, f, p, r, SOLID, NONE)
#define TB_FLAT_ALPHA(j, f, p, r) TB_ROW(j, f, p, r, SOLID, NONE)
#define TB_GOURAUD(j, f, p, r) TB_ROW(j, f, p, r, SOLID, NONE)
#define TB_GOURAUD_ALPHA(j, f, p, r) TB_ROW(j, f, p, r, SOLID, NONE)
#define TB_RGB(j, f, p, r) TB_ROW(j, f, p, r, SOLID, NONE)
#define TB_RGB_ALPHA(j, f, p, r) TB_ROW(j, f, p, r, SOLID, NONE)
#define TB_FLAT_Z(j, f, p, r) TB_ROW(j, f, p, r, SOLID, TORIDRAW)
#define TB_FLAT_ALPHA_Z(j, f, p, r) TB_ROW(j, f, p, r, SOLID, TORIDRAW)
#define TB_GOURAUD_Z(j, f, p, r) TB_ROW(j, f, p, r, SOLID, TORIDRAW)
#define TB_GOURAUD_ALPHA_Z(j, f, p, r) TB_ROW(j, f, p, r, SOLID, TORIDRAW)
#define TB_CLIENT_FLAT(j, f, p, r) TB_ROW(j, f, p, r, SOLID, CLIENT)
#define TB_CLIENT_GOURAUD(j, f, p, r) TB_ROW(j, f, p, r, SOLID, CLIENT)
#define TB_CLIENT_TEX(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, CLIENT)
#define TB_TEX_OPAQUE(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_TEX_KEYED(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_TEXFLAT_OPAQUE(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_TEXFLAT_KEYED(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_SCANTEX_OPAQUE(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_SCANTEX_KEYED(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_SAMPLER_OPAQUE(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_SAMPLER_KEYED(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_SAMPLER_ALPHA(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_SAMPLER_Z_OPAQUE(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, TORIDRAW)
#define TB_SAMPLER_Z_KEYED(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, TORIDRAW)
#define TB_SAMPLER_Z_ALPHA(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, TORIDRAW)
#define TB_PLANEMAP_OPAQUE(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_PLANEMAP_KEYED(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_PLANEMAP_ALPHA(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_PLANEMAP_Z_OPAQUE(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, TORIDRAW)
#define TB_PLANEMAP_Z_KEYED(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, TORIDRAW)
#define TB_PLANEMAP_Z_ALPHA(j, f, p, r) TB_ROW(j, f, p, r, TEXTURED, TORIDRAW)
#define TB_MAPPED_OPAQUE(j, f, p, r, k) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_MAPPED_KEYED(j, f, p, r, k) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_MAPPED_ALPHA(j, f, p, r, k) TB_ROW(j, f, p, r, TEXTURED, NONE)
#define TB_MAPPED_Z_OPAQUE(j, f, p, r, k) TB_ROW(j, f, p, r, TEXTURED, TORIDRAW)
#define TB_MAPPED_Z_KEYED(j, f, p, r, k) TB_ROW(j, f, p, r, TEXTURED, TORIDRAW)
#define TB_MAPPED_Z_ALPHA(j, f, p, r, k) TB_ROW(j, f, p, r, TEXTURED, TORIDRAW)

#if defined(__aarch64__)
#define TB_ASM_FILE(stem) "impl/raster/asm/" stem ".aarch64.S"
#elif defined(__arm__)
#define TB_ASM_FILE(stem) "impl/raster/asm/" stem ".aarch32.S"
#else
#define TB_ASM_FILE(stem) "impl/raster/asm/" stem ".i686.S"
#endif

static const struct TbLeaf g_leaves[] = {
#include "tb_leaves.def"
    { .job = "blend.linear4.alpha",
      .name = "raster_linear_alpha_s4",
#if defined(__ARM_NEON) && !defined(NEON_DISABLED)
      .file = "impl/raster/span/span.gouraudhsllightness.alpha.neon32.u.c",
#elif defined(__AVX2__) && !defined(AVX2_DISABLED)
      .file = "impl/raster/span/span.gouraudhsllightness.alpha.avx.u.c",
#elif defined(__SSE2__) && !defined(SSE2_DISABLED)
      .file = "impl/raster/span/span.gouraudhsllightness.alpha.sse2.u.c",
#else
      .file = "impl/raster/span/span.gouraudhsllightness.alpha.scalar.u.c",
#endif
      .corpus = TB_CORPUS_SOLID,
      .replay = tb_raster_linear_alpha_s4 },
#define TB_RUN_ROW(job_, fn, stem, corpus_)                                                        \
    { .job = job_, .name = #fn, .file = TB_ASM_FILE(stem), .corpus = TB_CORPUS_##corpus_,          \
      .reachable = true, .replay = tb_##fn },
#if defined(TORIDRAW_FLAT_PRESORTED_RUN)
    TB_RUN_ROW("flat.opaque", run_flat_opaque, "tri.flat", SOLID)
    TB_RUN_ROW("flat.alpha", run_flat_alpha, "tri.flat", SOLID)
#endif
#if defined(TORIDRAW_GOURAUD_PRESORTED_RUN)
    TB_RUN_ROW("gouraud.opaque", run_gouraud_opaque, "tri.gouraudhsllightness", SOLID)
    TB_RUN_ROW("gouraud.alpha", run_gouraud_alpha, "tri.gouraudhsllightness", SOLID)
#endif
#if defined(TB_TEXTURED_RUNS)
    TB_RUN_ROW("tex.plane.opaque", run_tex_opaque, "tri.tex", TEXTURED)
    TB_RUN_ROW("tex.plane.trans", run_tex_trans, "tri.tex", TEXTURED)
    TB_RUN_ROW("texflat.plane.opaque", run_texflat_opaque, "tri.tex", TEXTURED)
    TB_RUN_ROW("texflat.plane.trans", run_texflat_trans, "tri.tex", TEXTURED)
#endif
    TB_VARIANT_LIBRARY_ROWS
    TB_VARIANT_TEXTURE_LIBRARY_ROWS
#if defined(TORIDRAW_FLAT_PRESORTED_RUN)
    TBV_ASSEMBLY("variant.flat.opaque", run_flat_opaque)
    TBV_ASSEMBLY("variant.flat.alpha", run_flat_alpha)
#endif
#if defined(TORIDRAW_GOURAUD_PRESORTED_RUN)
    TBV_ASSEMBLY("variant.gouraud.opaque", run_gouraud_opaque)
    TBV_ASSEMBLY("variant.gouraud.alpha", run_gouraud_alpha)
#endif
#if defined(TB_TEXTURED_RUNS)
    TBT_ROW("variant.tex.opaque", "library: assembly", tb_run_tex_opaque, NULL)
    TBT_ROW("variant.tex.keyed", "library: assembly", tb_run_tex_trans, NULL)
#endif
    TB_VARIANT_ROWS
    TB_VARIANT_TEXTURE_ROWS
};

/* ---- The rest of the interface ---------------------------------------- */

static int
tb_projection_cot16(const struct ToriDraw_Camera* camera)
{
    assert(camera);
    return toridraw_projection_cot16(
        camera->projection_mode, camera->projection_scale, camera->fov_rpi2048);
}

static float
tb_depth_key(int camera_z)
{
    return toridraw_zdepth_key(camera_z, false);
}

static float
tb_client_depth_key(int camera_z)
{
    return zbuf_osrs_depth_key((float)camera_z);
}

static struct TbLaneApi g_api;

#if defined(_WIN32)
__declspec(dllexport)
#else
__attribute__((visibility("default")))
#endif
const struct TbLaneApi*
tb_lane_get(void)
{
    /* The getters resolve process knobs. Pin those knobs first, so a stray
     * TORIDRAW_* in the environment cannot change what a row's name means. */
    ToriDraw_FaceSortSetBitonicRadix(1);
    ToriDraw_RasterBatchSetArmed(1);
    g_api = (struct TbLaneApi){
        .abi = TB_LANE_ABI,
        .name = TB_LANE_NAME,
        .init = ToriDraw_Init,
        .scene_new = ToriDraw_SceneNew,
        .scene_free = ToriDraw_SceneFree,
        .set_texture = ToriDraw_SceneSetTexture,
        .prepare_camera = ToriDraw_ScenePrepareProjectionCamera,
        .ensure_scratch = ToriDraw_KernelEnsureScratch,
        .validate = ToriDraw_KernelValidate,
        .zbuffer_resize = ToriDraw_SceneZBufferResize,
        .zbuffer_begin = ToriDraw_SceneZBufferBeginPass,
        .zbuffer_end = ToriDraw_SceneZBufferEndPass,
        .project = ToriDraw_RenderModel1ProjectWithTable,
        .sort = ToriDraw_RenderModel2SortFacesWithTable,
        .render = ToriDraw_RenderModelWithTable,
        .render_hd = ToriDraw_RenderHDWithRasterKernel,
        .render_hd_depth = ToriDraw_RenderHDZBufferedWithRasterKernel,
        .walk_per_face = ToriDraw_RasterWalkPerFace,
        .set_bounds = ToriDraw_ModelSetBoundsCylinder,
        .cold_write = ToriDraw_ModelColdWrite,
        .build_mappings = ToriDraw_ModelBuildTextureMappings,
        .projection_cot16 = tb_projection_cot16,
        .depth_key = tb_depth_key,
        .client_depth_key = tb_client_depth_key,
        .palette = g_hsl16_to_pixel_table,
        .projection_prepared = ToriDraw_ProjectionKernelGetPrepared(),
        .projection_portable = ToriDraw_ProjectionKernelGetPortable(),
        .sort_bucket = ToriDraw_FaceCullSortKernelGetBucket(),
        .sort_bitonic_radix = ToriDraw_FaceCullSortKernelGetBitonicRadix(),
        .sd_branching = ToriDraw_RasterKernelSDGetBranching(),
        .sd_branching_perface = ToriDraw_RasterKernelSDGetBranchingPerFace(),
        .sd_smooth_branching = ToriDraw_RasterKernelSDGetSmoothBranching(),
        .sd_segment = ToriDraw_RasterKernelSDGetSegment(),
        .sd_smooth_segment = ToriDraw_RasterKernelSDGetSmoothSegment(),
        .sd_compat_flat = ToriDraw_RasterKernelSDGetCompatFlat(),
        .sd_zbuffered = ToriDraw_RasterKernelSDGetZBuffered(),
        .sd_smooth_zbuffered = ToriDraw_RasterKernelSDGetSmoothZBuffered(),
        .hd_branching = ToriDraw_RasterKernelHDGetBranching(),
        .hd_segment = ToriDraw_RasterKernelHDGetSegment(),
        .hd_zbuffered = ToriDraw_RasterKernelHDGetZBuffered(),
        .table_depth_opaque = ToriDraw_KernelGetSoftwareZBufferedOpaque(),
        .table_depth_translucent = ToriDraw_KernelGetSoftwareZBufferedTranslucent(),
        .table_client_opaque = ToriDraw_KernelGetSoftwareZBufferedOsrsOpaque(),
        .table_client_translucent = ToriDraw_KernelGetSoftwareZBufferedOsrsTranslucent(),
        .table_gpu = ToriDraw_KernelGetGpu(),
        .table_sprite_baker = ToriDraw_KernelGetSpriteBaker(),
        .frame_per_model = ToriDraw_FrameKernelGetPerModel(),
        .frame_reverse = ToriDraw_FrameKernelGetReverse(),
        .frame_bands = ToriDraw_FrameKernelGetBands(),
        .frame_sheets = ToriDraw_FrameKernelGetSheets(),
        .frame_state_new = ToriDraw_FrameStateNew,
        .frame_state_free = ToriDraw_FrameStateFree,
        .render_frame = ToriDraw_RenderFrame,
        .leaves = g_leaves,
        .leaf_count = (int)(sizeof(g_leaves) / sizeof(g_leaves[0])),
        .set_allocator = ToriDraw_SetAllocator,
        .allocator = &g_toridraw_allocator,
    };
    return &g_api;
}
