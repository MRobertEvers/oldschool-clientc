/* A model's vertices for Direct3D 9 (platform/vertex_makers.c) are those for OpenGL 3 in another
 * format: v3's own functions make either, and a Mac can draw with the one alone. */
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "platform/vertex_makers.h"
#include "test/test_models.h"
#include "toridraw.h"
#include "worker/vertex_maker.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;
#define CHECK(condition)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(condition) )                                                                         \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition);                            \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

/* It has light on it: a colour for each corner. */
static struct ToriDraw_Model*
create_lit_model(int texture)
{
    enum
    {
        FACES = 2
    };
    struct ToriDraw_Model* const model = create_test_model(100, texture);

    model->face_colors_a = TORIDRAW_CALLOC(FACES, sizeof(*model->face_colors_a));
    model->face_colors_b = TORIDRAW_CALLOC(FACES, sizeof(*model->face_colors_b));
    model->face_colors_c = TORIDRAW_CALLOC(FACES, sizeof(*model->face_colors_c));
    for( int i = 0; i < FACES; i++ )
    {
        /* Of a textured face only the lightness is read, below 128. */
        model->face_colors_a[i] = (hsl16_t)(i == 0 && texture >= 0 ? 20 : 10000);
        model->face_colors_b[i] = (hsl16_t)(i == 0 && texture >= 0 ? 60 : 20040);
        model->face_colors_c[i] = (hsl16_t)(i == 0 && texture >= 0 ? 100 : 40100);
    }
    return model;
}

static void*
make_vertices(
    int maker_number,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    size_t* bytes)
{
    struct VertexMaker const* const maker = VertexMaker_GetByNumber(maker_number);
    void* out;

    *bytes = maker->measure_bytes(model);
    out = calloc(1, *bytes);
    maker->make_vertices(model, place, out);
    return out;
}

/* 0..1 as the byte that a graphics card makes of it. */
static int
to_byte(float value)
{
    return (int)(value * 255.0f + 0.5f);
}

static void
check_model(int texture)
{
    struct ToriDraw_ModelHandle const model = {
        .kind = TORIDRAWMK_MODEL,
        .u.model.model = create_lit_model(texture),
    };
    struct ToriDraw_Position const place = { .x = 64, .y = -20, .z = 192, .yaw = 512 };
    size_t d3d9_bytes;
    size_t gl3_bytes;
    D3d9Vertex* const d3d9 = make_vertices(VERTICES_D3D9, model, &place, &d3d9_bytes);
    Gl3Vertex* const gl3 = make_vertices(VERTICES_GL3, model, &place, &gl3_bytes);
    size_t const count = d3d9_bytes / sizeof(*d3d9);

    CHECK(count == 6 && gl3_bytes / sizeof(*gl3) == count);
    CHECK(VertexMaker_GetByNumber(VERTICES_D3D9)->face_bytes * 2 == d3d9_bytes);
    for( size_t i = 0; i < count; i++ )
    {
        CHECK(memcmp(d3d9[i].position, gl3[i].position, sizeof(d3d9[i].position)) == 0);
        CHECK(memcmp(d3d9[i].texcoord, gl3[i].texcoord, sizeof(d3d9[i].texcoord)) == 0);
        CHECK(d3d9[i].texdata[0] == gl3[i].tex_id && d3d9[i].texdata[1] == 0.0f);
        CHECK((int)d3d9[i].texdata[0] == (i < 3 ? texture : -1));
        /* A, R, G, B from the highest byte on. */
        CHECK(abs((int)(d3d9[i].color >> 24) - to_byte(gl3[i].color[3])) <= 1);
        CHECK(abs((int)(d3d9[i].color >> 16 & 0xff) - to_byte(gl3[i].color[0])) <= 1);
        CHECK(abs((int)(d3d9[i].color >> 8 & 0xff) - to_byte(gl3[i].color[1])) <= 1);
        CHECK(abs((int)(d3d9[i].color & 0xff) - to_byte(gl3[i].color[2])) <= 1);
    }
    free(d3d9);
    free(gl3);
    ToriDraw_ModelFree(model.u.model.model);
}

int
main(void)
{
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    VertexMakers_InstallAll();
    check_model(-1);
    check_model(17);
    ToriMem_PagePoolRelease();
    ToriMem_Shutdown();
    if( g_failures == 0 )
        printf("vertex_makers: PASS\n");
    return g_failures != 0;
}
