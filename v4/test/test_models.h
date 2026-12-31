#ifndef V4_TEST_TEST_MODELS_H
#define V4_TEST_TEST_MODELS_H

/* Models and sprites for a test that has no cache. */
#include "toridraw_alloc.h"
#include "toridraw_model.h"
#include "toridraw_sprite.h"

#include <assert.h>

/* A roof of two faces, `size` wide and high, its first one with `texture` (-1: with none has it any
 * textures). */
static struct ToriDraw_Model*
create_test_model(
    int size,
    int texture)
{
    enum
    {
        VERTICES = 4,
        FACES = 2
    };
    struct ToriDraw_Model* const model = ToriDraw_ModelNew(VERTICES, FACES, 0);
    int const x[VERTICES] = { -size, 0, size, 0 };
    int const y[VERTICES] = { 0, -size, 0, 0 };
    int const z[VERTICES] = { 0, 0, 0, size };

    assert(model);
    model->vertices_x = TORIDRAW_CALLOC(VERTICES, sizeof(*model->vertices_x));
    model->vertices_y = TORIDRAW_CALLOC(VERTICES, sizeof(*model->vertices_y));
    model->vertices_z = TORIDRAW_CALLOC(VERTICES, sizeof(*model->vertices_z));
    model->face_indices_a = TORIDRAW_CALLOC(FACES, sizeof(*model->face_indices_a));
    model->face_indices_b = TORIDRAW_CALLOC(FACES, sizeof(*model->face_indices_b));
    model->face_indices_c = TORIDRAW_CALLOC(FACES, sizeof(*model->face_indices_c));
    model->face_colors = TORIDRAW_CALLOC(FACES, sizeof(*model->face_colors));
    for( int i = 0; i < VERTICES; i++ )
    {
        model->vertices_x[i] = (vertexint_t)x[i];
        model->vertices_y[i] = (vertexint_t)y[i];
        model->vertices_z[i] = (vertexint_t)z[i];
    }
    for( int i = 0; i < FACES; i++ )
    {
        model->face_indices_a[i] = 0;
        model->face_indices_b[i] = 1;
        model->face_indices_c[i] = (faceint_t)(2 + i);
        model->face_colors[i] = 1000;
    }
    if( texture >= 0 )
    {
        model->face_textures = TORIDRAW_CALLOC(FACES, sizeof(*model->face_textures));
        model->face_textures[0] = (faceint_t)texture;
        model->face_textures[1] = (faceint_t)-1;
    }
    return model;
}

#endif
