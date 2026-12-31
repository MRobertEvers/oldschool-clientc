#ifndef TORIDRAW_IMPL_FRAME_MODEL_U_C
#define TORIDRAW_IMPL_FRAME_MODEL_U_C

/*
 * A model's faces, near to far: the sort's order walked from its end.
 *
 * This is a stage-3 walk like any other, reached through a raster kernel's
 * draw_model, so projection and sort are the table's own.
 */

#include "impl/frame/frame.triangle.u.c"

/** Triangle rows, near to far. The two shapes live apart. */
struct FrameRows
{
    /** Per triangle: its row in the array for its shape, times eight, plus kind. */
    uint32_t* entries;
    int count, capacity;
    int (*solid)[FRAME_SOLID_ROW];
    int solid_count, solid_capacity;
    int (*texture)[FRAME_TEXTURE_ROW];
    int texture_count, texture_capacity;
};

FRAME_INLINE enum FrameKind
frame_entry_kind(uint32_t entry)
{
    return (enum FrameKind)(entry & 7);
}

FRAME_INLINE const int*
frame_entry_row(const struct FrameRows* rows, uint32_t entry)
{
    return frame_kind_is_texture(frame_entry_kind(entry)) ? rows->texture[entry >> 3]
                                                          : rows->solid[entry >> 3];
}

/** Room for a whole model, so that a push need not ask. A face across the near plane
 *  becomes two triangles. */
static void
frame_rows_reserve(struct FrameRows* rows, int face_count)
{
    int const more = face_count * 2;
    frame_reserve(
        (void**)&rows->entries, &rows->capacity, rows->count + more, sizeof(*rows->entries));
    frame_reserve(
        (void**)&rows->solid, &rows->solid_capacity, rows->solid_count + more,
        sizeof(*rows->solid));
    frame_reserve(
        (void**)&rows->texture, &rows->texture_capacity, rows->texture_count + more,
        sizeof(*rows->texture));
}

FRAME_INLINE int*
frame_rows_push(struct FrameRows* rows, enum FrameKind kind)
{
    bool const texture = frame_kind_is_texture(kind);
    int const at = texture ? rows->texture_count++ : rows->solid_count++;
    rows->entries[rows->count++] = (uint32_t)at << 3 | (uint32_t)kind;
    return texture ? rows->texture[at] : rows->solid[at];
}

static void
frame_rows_free(struct FrameRows* rows)
{
    TORIDRAW_FREE(rows->entries);
    TORIDRAW_FREE(rows->solid);
    TORIDRAW_FREE(rows->texture);
}

/** What the walk does with a triangle: draw it, or keep it. */
struct FrameWalk
{
    struct FrameTarget* target;
    /** NULL: draw into `target` at once. */
    struct FrameRows* rows;
};

/* ---- One face ---------------------------------------------------------- */

struct FrameFace
{
    enum FrameKind kind;
    int alpha;
    const int* texels;
    int texture_width;
    int p, m, n;
};

/** ToriDraw_RasterModelFaceKernel's decisions for a textured face. */
static bool
frame_face_texture(
    struct ToriDrawModelRasterContext* ctx, int face, int texture_id, struct FrameFace* out)
{
    int const coord = ctx->face_texture_coords ? ctx->face_texture_coords[face] : -1;
    int render_type = 0;
    bool affine;
    if( ctx->skip_textured )
        return false;
    if( texture_id != ctx->cache_texture_id )
    {
        const struct ToriDraw_Texture* const texture =
            ctx->texture_map && texture_id >= 0 && texture_id < TORIDRAW_TEXTURE_ID_CAPACITY
                ? ToriDraw_TextureMapGet(ctx->texture_map, texture_id)
                : NULL;
        /* Not loaded yet: the face is not drawn. */
        if( !texture )
            return false;
        ctx->cache_texture_id = texture_id;
        ctx->cache_texels = texture->texels;
        ctx->cache_texture_size = texture->width;
        ctx->cache_texture_height = texture->height;
        ctx->cache_texture_opaque = texture->opaque;
    }
    if( !ctx->cache_texels || ctx->cache_texture_size <= 0 || ctx->cache_texture_height <= 0 )
        return false;
    out->p = ctx->face_indices_a[face];
    out->m = ctx->face_indices_b[face];
    out->n = ctx->face_indices_c[face];
    if( coord != -1 )
    {
        if( coord < 0 || coord >= ctx->num_textured_faces )
            return false;
        if( ctx->texture_render_types_nullable )
            render_type = ctx->texture_render_types_nullable[coord];
        if( render_type == 0 )
        {
            if( !ctx->face_p_coordinate_nullable || !ctx->face_m_coordinate_nullable ||
                !ctx->face_n_coordinate_nullable )
                return false;
            out->p = ctx->face_p_coordinate_nullable[coord];
            out->m = ctx->face_m_coordinate_nullable[coord];
            out->n = ctx->face_n_coordinate_nullable[coord];
        }
    }
    else if( ctx->texture_render_types_nullable && face < ctx->num_textured_faces )
        render_type = ctx->texture_render_types_nullable[face];
    if( out->p < 0 || out->p >= ctx->num_vertices || out->m < 0 || out->m >= ctx->num_vertices ||
        out->n < 0 || out->n >= ctx->num_vertices )
        return false;
    affine = ctx->affine_textures || render_type != 0;
    if( ctx->cache_texture_opaque )
        out->kind = affine ? FRAME_TEXTURE_AFFINE : FRAME_TEXTURE;
    else
        out->kind = affine ? FRAME_TEXTURE_AFFINE_KEYED : FRAME_TEXTURE_KEYED;
    out->texels = ctx->cache_texels;
    out->texture_width = ctx->cache_texture_size;
    return true;
}

/** Whether the face is drawn at all, and as what. */
FRAME_INLINE bool
frame_face_classify(struct ToriDrawModelRasterContext* ctx, int face, struct FrameFace* out)
{
    int const colour_c = ctx->colors_c[face];
    int const texture_id = ctx->face_textures ? ctx->face_textures[face] : -1;
    bool const flat = colour_c == TORIDRAWHSL16_FLAT;
    if( ctx->hidden_words && ToriDraw_FaceInfosWordsHidden(ctx->hidden_words, face) )
        return false;
    if( colour_c == TORIDRAWHSL16_HIDDEN )
        return false;
    if( texture_id != -1 )
        return frame_face_texture(ctx, face, texture_id, out);
    out->alpha = ctx->face_alphas_nullable ? 0xFF - ctx->face_alphas_nullable[face] : 0xFF;
    if( out->alpha <= 1 )
        return false;
    if( out->alpha == 0xFF )
        out->kind = flat ? FRAME_FLAT : FRAME_GOURAUD;
    else
        out->kind = flat ? FRAME_FLAT_ALPHA : FRAME_GOURAUD_ALPHA;
    return true;
}

/** `colour` is by corner, in `x` and `y`'s order; a flat face reads only the first. */
FRAME_INLINE void
frame_row_build(
    const struct ToriDrawModelRasterContext* ctx, const struct FrameFace* f, const int* x,
    const int* y, const int* colour, int* row)
{
    if( frame_kind_is_texture(f->kind) )
    {
        int const at[3] = { f->p, f->m, f->n };
        for( int k = 0; k < 3; k++ )
        {
            row[TORIDRAW_TEXBATCH_LANE_X + k] = x[k];
            row[TORIDRAW_TEXBATCH_LANE_Y + k] = y[k];
            row[TORIDRAW_TEXBATCH_LANE_OX + k] = ctx->orthographic_vertex_x_nullable[at[k]];
            row[TORIDRAW_TEXBATCH_LANE_OY + k] = ctx->orthographic_vertex_y_nullable[at[k]];
            row[TORIDRAW_TEXBATCH_LANE_OZ + k] = ctx->orthographic_vertex_z_nullable[at[k]];
            row[TORIDRAW_TEXBATCH_LANE_SHADE + k] = colour[k];
        }
        TORIDRAW_TEXBATCH_SET_TEXELS(row, f->texels);
        row[TORIDRAW_TEXBATCH_LANE_TW] = f->texture_width;
        return;
    }
    for( int k = 0; k < 3; k++ )
    {
        row[k] = x[k];
        row[FRAME_ROW_Y + k] = y[k];
        row[FRAME_ROW_COLOUR + k] = colour[k];
    }
    if( f->kind == FRAME_FLAT || f->kind == FRAME_FLAT_ALPHA )
        row[FRAME_ROW_FLAT_ALPHA] = f->alpha;
    else
        row[FRAME_ROW_GOURAUD_ALPHA] = f->alpha;
}

/** Corners in y order: draw the triangle, or keep its row. */
FRAME_INLINE void
frame_emit(
    const struct FrameWalk* walk, const struct ToriDrawModelRasterContext* ctx,
    const struct FrameFace* f, const int* x, const int* y, const int* colour)
{
    struct FrameTarget* const t = walk->target;
    int row[FRAME_TEXTURE_ROW];
    int xa, xb;
    bool small;
    frame_span_of(x, &xa, &xb);
    if( walk->rows )
    {
        /* Off screen, or no rows high. */
        if( xb <= 0 || xa >= t->width || y[0] >= t->height || y[2] <= 0 || y[0] == y[2] )
            return;
        frame_row_build(ctx, f, x, y, colour, frame_rows_push(walk->rows, f->kind));
        frame_box_add(t, xa - 1, xb, y[0], y[2]);
        return;
    }
    if( frame_triangle_hidden(t, f->kind, xa, xb, y[0], y[2], &small) )
        return;
    frame_row_build(ctx, f, x, y, colour, row);
    frame_triangle_draw(t, f->kind, small, row, xa, xb);
}

/* ---- Faces across the near plane --------------------------------------- */

/** The clippers' polygon, and the batched walk's staging, are static: cores take
 *  turns at both. Few faces get here. */
static int g_frame_lock;

static void
frame_lock(void)
{
    while( __atomic_exchange_n(&g_frame_lock, 1, __ATOMIC_ACQUIRE) )
        ;
}

static void
frame_unlock(void)
{
    __atomic_store_n(&g_frame_lock, 0, __ATOMIC_RELEASE);
}

/** Corners in the order the kernels' y ladder puts them, ties included: a row of
 *  g_toridraw_ysort_order. */
static int
frame_corner_order(const int* y)
{
    if( y[0] <= y[1] && y[0] <= y[2] )
        return y[1] <= y[2] ? 0 : 1;
    if( y[1] <= y[2] )
        return y[2] <= y[0] ? 2 : 3;
    return y[0] <= y[1] ? 4 : 5;
}

/** No projected coordinate is this. */
#define FRAME_NO_CORNER (INT32_MIN + 7)

/**
 * Clip a face, leaving its three or four corners in `cx`, `cy` and `cc`. Returns how
 * many, or zero if it faces away.
 *
 * The raster kernels' clippers build the polygon in g_toridraw_triangle_clip_* and
 * then draw it. Told that the screen is no rows high they only build it.
 */
static int
frame_clip_face(
    struct FrameTarget* t, struct ToriDrawModelRasterContext* ctx, int face,
    const struct FrameFace* f, int* cx, int* cy, int* cc)
{
    bool const flat = ctx->colors_c[face] == TORIDRAWHSL16_FLAT;
    int corners = 0;
    bool facing;
    frame_lock();
    for( int k = 0; k < 4; k++ )
        g_toridraw_triangle_clip_x[k] = FRAME_NO_CORNER;
    if( frame_kind_is_texture(f->kind) )
        ToriDraw_TriangleFaceTextureBlendOpaqueNearClipImpl(
            t->spare_row, ctx->stride, ctx->screen_width, 0, ctx->camera_cot16, face, f->p, f->m,
            f->n, ctx->face_indices_a, ctx->face_indices_b, ctx->face_indices_c, ctx->vertex_x,
            ctx->vertex_y, ctx->vertex_z, ctx->orthographic_vertex_x_nullable,
            ctx->orthographic_vertex_y_nullable, ctx->orthographic_vertex_z_nullable,
            ctx->colors_a, flat ? ctx->colors_a : ctx->colors_b,
            flat ? ctx->colors_a : ctx->colors_c, (int*)f->texels, f->texture_width,
            ctx->near_plane_z, ctx->offset_x, ctx->offset_y, false);
    else if( flat )
        ToriDraw_TriangleFaceFlatNearClipImpl(
            t->spare_row, face, ctx->face_indices_a, ctx->face_indices_b, ctx->face_indices_c,
            ctx->vertex_x, ctx->vertex_y, ctx->vertex_z, ctx->orthographic_vertex_x_nullable,
            ctx->orthographic_vertex_y_nullable, ctx->orthographic_vertex_z_nullable,
            ctx->colors_a, ctx->face_alphas_nullable, ctx->near_plane_z, ctx->camera_cot16,
            ctx->offset_x, ctx->offset_y, ctx->stride, ctx->screen_width, 0, false);
    else
        ToriDraw_TriangleFaceGouraudNearClipImpl(
            t->spare_row, face, ctx->face_indices_a, ctx->face_indices_b, ctx->face_indices_c,
            ctx->vertex_x, ctx->vertex_y, ctx->vertex_z, ctx->orthographic_vertex_x_nullable,
            ctx->orthographic_vertex_y_nullable, ctx->orthographic_vertex_z_nullable,
            ctx->colors_a, ctx->colors_b, ctx->colors_c, ctx->face_alphas_nullable,
            ctx->near_plane_z, ctx->camera_cot16, ctx->offset_x, ctx->offset_y, ctx->stride,
            ctx->screen_width, 0, false);
    while( corners < 4 && g_toridraw_triangle_clip_x[corners] != FRAME_NO_CORNER )
        corners++;
    facing = ToriDraw_TriangleClipFrontFacing(corners);
    memcpy(cx, g_toridraw_triangle_clip_x, 4 * sizeof(int));
    memcpy(cy, g_toridraw_triangle_clip_y, 4 * sizeof(int));
    memcpy(cc, g_toridraw_triangle_clip_color, 4 * sizeof(int));
    frame_unlock();
    return facing ? corners : 0;
}

/** A face across the near plane becomes one or two ordinary triangles. */
static __attribute__((noinline)) void
frame_emit_near_clipped(
    const struct FrameWalk* walk, struct ToriDrawModelRasterContext* ctx, int face,
    const struct FrameFace* f)
{
    /* The second half's corners, as each family's clipper orders them: it decides
     * which of two corners at one height comes first. */
    static const int halves[2][2][3] = {
        { { 0, 1, 2 }, { 0, 2, 3 } },
        { { 0, 1, 2 }, { 0, 3, 2 } },
    };
    bool const flat = ctx->colors_c[face] == TORIDRAWHSL16_FLAT;
    int cx[4], cy[4], cc[4];
    int corners;
    if( !ctx->allow_near_clip || !ctx->orthographic_vertex_x_nullable ||
        !ctx->orthographic_vertex_y_nullable || !ctx->orthographic_vertex_z_nullable )
        return;
    corners = frame_clip_face(walk->target, ctx, face, f, cx, cy, cc);
    if( corners < 3 )
        return;
    /* Near to far, so the half the kernels draw second goes first. */
    for( int half = corners - 3; half >= 0; half-- )
    {
        const int* const at = halves[frame_kind_is_texture(f->kind)][half];
        int const y[3] = { cy[at[0]], cy[at[1]], cy[at[2]] };
        const unsigned char* const order = g_toridraw_ysort_order[frame_corner_order(y)];
        int sx[3], sy[3], colour[3];
        for( int k = 0; k < 3; k++ )
        {
            int const corner = at[order[k]];
            sx[k] = cx[corner] + ctx->offset_x;
            sy[k] = cy[corner] + ctx->offset_y;
            colour[k] = flat ? ctx->colors_a[face] : cc[corner];
        }
        frame_emit(walk, ctx, f, sx, sy, colour);
    }
}

/* ---- One model --------------------------------------------------------- */

/** The draw_model of the frame kernels' raster kernel. `user_data` is a FrameWalk. */
static void
frame_walk_model(
    void* user_data, struct ToriDraw_Scene* scene, struct ToriDrawModelRasterContext* ctx)
{
    const struct FrameWalk* const walk = user_data;
    int const ox = ctx->offset_x, oy = ctx->offset_y;
    bool const kept = scene->sm_face_xy_valid != 0;
    walk->target->camera_cot16 = ctx->camera_cot16;
    for( int i = scene->tmp_face_order_count - 1; i >= 0; i-- )
    {
        int const face = scene->tmp_face_order[i];
        int const at[3] = { ctx->face_indices_a[face], ctx->face_indices_b[face],
                            ctx->face_indices_c[face] };
        const int* const x4 = kept ? &ctx->face_x4[(size_t)face * 4] : NULL;
        const int* const y4 = kept ? &ctx->face_y4[(size_t)face * 4] : NULL;
        const unsigned char* order;
        int x[3], y[3], colour[3];
        struct FrameFace f;
        if( !frame_face_classify(ctx, face, &f) )
            continue;
        /* A sort that keeps corners keeps the answer too, and for such a face nothing
         * else. */
        if( __builtin_expect(ctx->near_clipped, 0) &&
            (kept ? x4[3] != 0
                  : ctx->vertex_x[at[0]] == TORIDRAW_SCREEN_X_NEAR_CLIPPED ||
                        ctx->vertex_x[at[1]] == TORIDRAW_SCREEN_X_NEAR_CLIPPED ||
                        ctx->vertex_x[at[2]] == TORIDRAW_SCREEN_X_NEAR_CLIPPED) )
        {
            frame_emit_near_clipped(walk, ctx, face, &f);
            continue;
        }
        if( __builtin_expect(kept, 1) )
        {
            order = g_toridraw_ysort_order[y4[3]];
            for( int k = 0; k < 3; k++ )
            {
                x[k] = x4[k] + ox;
                y[k] = y4[k] + oy;
            }
        }
        else
        {
            int const plain[3] = { ctx->vertex_y[at[0]], ctx->vertex_y[at[1]],
                                   ctx->vertex_y[at[2]] };
            order = g_toridraw_ysort_order[frame_corner_order(plain)];
            for( int k = 0; k < 3; k++ )
            {
                x[k] = ctx->vertex_x[at[order[k]]] + ox;
                y[k] = plain[order[k]] + oy;
            }
        }
        if( ctx->colors_c[face] == TORIDRAWHSL16_FLAT )
            colour[0] = colour[1] = colour[2] = ctx->colors_a[face];
        else
        {
            int const plain[3] = { ctx->colors_a[face], ctx->colors_b[face], ctx->colors_c[face] };
            for( int k = 0; k < 3; k++ )
                colour[k] = plain[order[k]];
        }
        frame_emit(walk, ctx, &f, x, y, colour);
    }
}

/**
 * Whether everything a model could draw is covered already, before projecting it.
 *
 * Its bounds are an upright cylinder, which the camera's yaw leaves alone. In the
 * plane of the view's height and depth it is a rectangle; the projection takes that
 * to a convex shape whose extremes are its corners'. Camera space is rounded down
 * three times on the way, so the box is taken a little larger.
 */
#define FRAME_BOUNDS_SLOP 4

static bool
frame_model_hidden(
    const struct FrameTarget* t, const struct ToriDraw_Scene* scene,
    const struct ToriDraw_Model* model, const struct ToriDraw_Position* at,
    const struct ToriDraw_Camera* camera)
{
    const struct ToriDraw_ProjectionPreparedCamera* const c = &scene->projection_prepared_camera;
    const struct ToriDraw_BoundsCylinder* const b = &model->bounds_cylinder;
    float const unit = 1.0f / 65536.0f;
    float const cos_pitch = (float)c->cos_pitch[0] * unit, sin_pitch = (float)c->sin_pitch[0] * unit;
    float const cos_yaw = (float)c->cos_yaw[0] * unit, sin_yaw = (float)c->sin_yaw[0] * unit;
    float const r = (float)b->radius + FRAME_BOUNDS_SLOP;
    float const x = (float)at->x * cos_yaw + (float)at->z * sin_yaw;
    float const z = (float)at->z * cos_yaw - (float)at->x * sin_yaw;
    float const low = (float)(at->y + b->min_y) - FRAME_BOUNDS_SLOP;
    float const high = (float)(at->y + b->max_y) + FRAME_BOUNDS_SLOP;
    float const scale = (float)c->cot15[0] * (1.0f / 64.0f);
    float top = 1e9f, bottom = -1e9f, near = 1e9f, far = -1e9f;
    float left, right;
    assert(scene->projection_prepared_camera_source == camera);
    /* A cylinder that leans is not upright, and one without a size says nothing. */
    if( !model->has_bounds_cylinder || at->pitch || at->roll || camera->roll ||
        toridraw_projection_is_parallel(camera->projection_mode) )
        return false;
    for( int k = 0; k < 4; k++ )
    {
        float const vy = k & 1 ? high : low, vz = k & 2 ? z + r : z - r;
        float const depth = vy * sin_pitch + vz * cos_pitch;
        float const height = vy * cos_pitch - vz * sin_pitch;
        float on_screen;
        if( depth < (float)camera->near_plane_z + FRAME_BOUNDS_SLOP || depth < 1 )
            return false;
        on_screen = height / depth;
        top = on_screen < top ? on_screen : top;
        bottom = on_screen > bottom ? on_screen : bottom;
        near = depth < near ? depth : near;
        far = depth > far ? depth : far;
    }
    left = (x - r) / (x - r < 0 ? near : far) * scale + (float)(t->width >> 1);
    right = (x + r) / (x + r < 0 ? far : near) * scale + (float)(t->width >> 1);
    top = top * scale + (float)(t->height >> 1);
    bottom = bottom * scale + (float)(t->height >> 1);
    if( right < -2 || left > (float)t->width + 2 || bottom < -2 || top > (float)t->height + 2 )
        return true;
    left = left < -8 ? -8 : left;
    top = top < -8 ? -8 : top;
    right = right > (float)t->width ? (float)t->width : right;
    bottom = bottom > (float)t->height ? (float)t->height : bottom;
    return frame_box_hidden(t, (int)left - 2, (int)right + 2, (int)top - 2, (int)bottom + 2);
}

/**
 * The box of the model just projected, in the target's columns and rows. False if a
 * vertex is behind the near plane, which leaves the box without limits.
 */
static bool
frame_projected_box(
    const struct FrameTarget* t, const struct ToriDraw_Scene* scene, int* x0, int* x1, int* y0,
    int* y1)
{
    const int* const box = scene->projected_box;
    if( scene->near_clipped && box[0] == TORIDRAW_SCREEN_X_NEAR_CLIPPED )
        return false;
    /* One pixel is kept for textured spans, which start early. */
    *x0 = box[0] + (t->width >> 1) - 1;
    *x1 = box[1] + (t->width >> 1);
    *y0 = box[2] + (t->height >> 1);
    *y1 = box[3] + (t->height >> 1);
    return true;
}

#endif
