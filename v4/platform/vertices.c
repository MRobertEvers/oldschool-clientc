#include "platform/vertices.h"

#include "core/trspk_vbo.h"
#include "core/trspk_zone.h"
#include "render/trspk_toridraw.h"
#include "worker/vertex_maker.h"

#include <assert.h>

/* ---- VERTICES_ES3 ---- */

static size_t
es3_bytes(struct ToriDraw_ModelHandle model)
{
    int const faces = model.kind == TORIDRAWMK_NONE ? 0 : trspk_toridraw_face_count(model);

    return trspk_zone_record_fits(faces) ? (size_t)faces * 3 * sizeof(Es3Vertex) : 0;
}

/* The bytes R, G, B, A in this order (v3's es3_argb_to_rgba_bytes). */
static uint32_t
rgba_of(uint32_t argb)
{
    return (argb & 0xff00ff00u) | (argb >> 16 & 0xffu) | (argb & 0xffu) << 16;
}

/* As v3's es3_bake_pose_vertices_os1, by the same functions for a face and for a vertex. */
static void
es3_make(
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    void* to)
{
    Es3Vertex* const out = to;
    uint32_t const faces = (uint32_t)(es3_bytes(model) / (3 * sizeof(*out)));
    struct TRSPK_VBO vertices = { .capacity = faces * 3u,
                                  .format = TRSPK_VERTEX_FORMAT_GLES2_V16,
                                  .stride = sizeof(*out),
                                  .small = (uint8_t*)out };
    struct TRSPK_WorldPlacement placement;

    trspk_toridraw_placement_init(&placement, place);
    for( uint32_t i = 0; i < faces; i++ )
    {
        struct TRSPK_ToriDrawBakeFaceVerts f;
        bool textured;

        if( !trspk_toridraw_bake_face_handle(
                model, i, &placement, NULL, true, TRSPK_BAKE_COLOR_ARGB, &f) )
            assert(0 && "every face of every sort of model is baked");
        textured = f.tex_id >= 0;
        /* A colour alone is that of the white tile, at its middle. */
        trspk_vbo_write_vertex_gles2_v16(
            &vertices,
            i * 3,
            f.wx_a,
            f.wy_a,
            f.wz_a,
            rgba_of(f.argb_a),
            textured ? f.uv.u1 : 0.5f,
            textured ? f.uv.v1 : 0.5f,
            0);
        trspk_vbo_write_vertex_gles2_v16(
            &vertices,
            i * 3 + 1,
            f.wx_b,
            f.wy_b,
            f.wz_b,
            rgba_of(f.argb_b),
            textured ? f.uv.u2 : 0.5f,
            textured ? f.uv.v2 : 0.5f,
            0);
        trspk_vbo_write_vertex_gles2_v16(
            &vertices,
            i * 3 + 2,
            f.wx_c,
            f.wy_c,
            f.wz_c,
            rgba_of(f.argb_c),
            textured ? f.uv.u3 : 0.5f,
            textured ? f.uv.v3 : 0.5f,
            0);
        if( textured )
            out[i * 3].tile = (int16_t)(1 + f.tex_id);
    }
}

/* ---- */

static struct VertexMaker const k_makers[VERTICES_COUNT] = {
    [VERTICES_ES3] = { .face_bytes = 3 * sizeof(Es3Vertex), .bytes = es3_bytes, .make = es3_make },
};

struct VertexMaker const*
VertexMaker_Get(int number)
{
    assert(number > VERTICES_NONE);
    assert(number < VERTICES_COUNT);
    return &k_makers[number];
}
