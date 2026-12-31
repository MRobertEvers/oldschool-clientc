/*
 * How a body is put together, by itself: no cache, no Scene, no GameCore. The models are made by
 * hand (`make -C v4 test-bodies_alone`). modelbuilder_test.c holds thousands of real ones against
 * v3's.
 */
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "modelbuilder/model_build.h"
#include "modelbuilder/model_build_steps.h"
#include "test/test_models.h"
#include "toridraw.h"
#include "toridraw_scene.h"

#include <stdio.h>
#include <stdlib.h>

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )
#define COUNT(array) ((int)(sizeof(array) / sizeof((array)[0])))

static struct ToriDraw_Scene* g_drawn;

static void
finish(struct ModelBuild* b)
{
    while( ModelBuild_RunSteps(b) )
        ;
}

static void
test_merge(void)
{
    int const steps[] = { STEP_ADD_MODEL,
                          11,
                          STEP_ADD_MODEL,
                          12,
                          STEP_ADD_MODEL,
                          11,
                          STEP_MERGE,
                          0,
                          STEP_REPLACE_COLOUR,
                          1000,
                          50,
                          STEP_MOVE,
                          5,
                          0,
                          0 };
    struct ModelBuild* const b = ModelBuild_New(steps, COUNT(steps), g_drawn);
    struct ToriDraw_Model* model;

    CHECK(ModelBuild_GetModelId(b, 0) == 11);
    CHECK(ModelBuild_GetModelId(b, 1) == 12);
    CHECK(ModelBuild_GetModelId(b, 2) == 11);
    CHECK(ModelBuild_GetModelId(b, 3) == -1);
    for( int i = 0; i < 3; i++ )
        ModelBuild_SetModel(b, i, create_test_model(100 * (i + 1), -1));
    CHECK(ModelBuild_FindNextTexture(b, -1) == -1);
    finish(b);
    model = ModelBuild_TakeModel(b);
    CHECK(model->face_count == 6);
    for( int i = 0; i < 6; i++ )
        CHECK(model->face_colors[i] == 50);
    CHECK(model->vertices_x[model->face_indices_c[4]] == 305);
    ToriDraw_ModelFree(model);
    ModelBuild_Free(b);
    printf("ok   three models are one, and what follows is done to all of it\n");
}

/* Those that its models have, and those that a step gives. */
static void
test_textures(void)
{
    int const steps[] = { STEP_ADD_MODEL, 1, STEP_REPLACE_TEXTURE, 9, 2047, STEP_LIGHT, 0, 0, 0 };

    for( int forbid = 0; forbid < 2; forbid++ )
    {
        struct ModelBuild* const b = ModelBuild_New(steps, COUNT(steps), g_drawn);
        struct ToriDraw_Model* model;

        ModelBuild_SetModel(b, 0, create_test_model(100, 9));
        CHECK(ModelBuild_FindNextTexture(b, -1) == 9);
        CHECK(ModelBuild_FindNextTexture(b, 9) == 2047);
        CHECK(ModelBuild_FindNextTexture(b, 2047) == -1);
        if( forbid )
            ModelBuild_DisableTexture(b, 2047);
        finish(b);
        model = ModelBuild_TakeModel(b);
        CHECK((int)model->face_textures[0] == (forbid ? -1 : 2047));
        CHECK((int)model->face_textures[1] == -1);
        ToriDraw_ModelFree(model);
        ModelBuild_Free(b);
    }
    printf("ok   a texture that is not for this client is taken off before it is lit\n");
}

static void
test_icon(void)
{
    /* A note: what it is of, over its paper. */
    int const steps[] = { STEP_ADD_MODEL, 1, STEP_LIGHT, 0, 0, 0, STEP_ICON,
                          1000,           0, 0,          0, 0, 0, SCENE_ICON_BLACK,
                          STEP_ADD_MODEL, 2, STEP_LIGHT, 0, 0, 0, STEP_ICON,
                          1000,           0, 0,          0, 0, 0, SCENE_ICON_SHADOW };
    struct ModelBuild* const b = ModelBuild_New(steps, COUNT(steps), g_drawn);
    struct ToriDraw_Sprite* icon;

    ModelBuild_SetModel(b, 0, create_test_model(40, -1));
    ModelBuild_SetModel(b, 1, create_test_model(80, -1));
    finish(b);
    icon = ModelBuild_TakeIcon(b);
    CHECK(icon->width == 36);
    CHECK(icon->height == 32);
    ToriDraw_SpriteFree(icon);
    ModelBuild_Free(b);
    printf("ok   an icon\n");
}

/* It may be left at any time; and without a step it is a model of nothing. */
static void
test_empty_and_unfinished(void)
{
    int const steps[] = { STEP_ADD_MODEL, 1, STEP_ADD_MODEL, 2, STEP_MERGE, 0 };
    struct ModelBuild* b = ModelBuild_New(steps, COUNT(steps), g_drawn);
    struct ToriDraw_Model* model;

    ModelBuild_SetModel(b, 1, create_test_model(10, -1));
    ModelBuild_Free(b);
    b = ModelBuild_New(steps, 0, g_drawn);
    CHECK(ModelBuild_GetModelId(b, 0) == -1);
    finish(b);
    model = ModelBuild_TakeModel(b);
    CHECK(model->vertex_count == 0);
    ToriDraw_ModelFree(model);
    ModelBuild_Free(b);
    ModelBuild_Free(NULL);
    printf("ok   left before its end, and made of nothing\n");
}

/* The largest is made in pieces, of steps and not less. */
static void
test_turns(void)
{
    enum
    {
        TURNS = 4000
    };
    static int steps[2 + TURNS * 2] = { STEP_ADD_MODEL, 1 };
    struct ModelBuild* const b = ModelBuild_New(steps, COUNT(steps), g_drawn);
    struct ToriDraw_Model* model;
    int pieces = 1;

    for( int i = 0; i < TURNS; i++ )
    {
        steps[2 + i * 2] = STEP_ROTATE;
        steps[3 + i * 2] = 1;
    }
    ModelBuild_SetModel(b, 0, create_test_model(10, -1));
    while( ModelBuild_RunSteps(b) )
        pieces++;
    CHECK(pieces > 1);
    model = ModelBuild_TakeModel(b);
    CHECK(model->vertices_x[2] == 10); /* so often round is as it was */
    ToriDraw_ModelFree(model);
    ModelBuild_Free(b);
    printf("ok   %d steps in %d pieces\n", TURNS, pieces);
}

int
main(void)
{
    intptr_t before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    before = ToriMem_LiveTotal();
    g_drawn = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER,
        TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    test_merge();
    test_textures();
    test_icon();
    test_empty_and_unfinished();
    test_turns();
    ToriDraw_SceneFree(g_drawn);
    ToriDraw_NormalsPoolDrain();
    ToriMem_PagePoolRelease();
    if( ToriMem_LiveTotal() != before )
    {
        ToriMem_DumpTree(stdout);
        printf("FAIL %ld bytes are left\n", (long)(ToriMem_LiveTotal() - before));
        return 1;
    }
    printf("bodies_alone: PASS\n");
    return 0;
}
