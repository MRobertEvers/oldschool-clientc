/*
 * An actor's height, which its overheads hang from, is this frame's pose, and so
 * is what a plugin outlines.
 *
 * It was read off the model as the last draw had left it, so a health bar
 * followed the body one pose late, and on frames that are not drawn not at all.
 * No draw runs here: the height has to be right without one.
 *
 * Run: make -C src test-entity-height
 */

#include "app.h"
#include "app/app_internal.h"
#include "toridraw_animation.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"
#include "toridraw_scene.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures;

#define TEST_ASSERT(cond, what)                                                                    \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

#define BIND_HEIGHT 100
static int const g_rise[3] = { 0, 40, 75 };

static void*
make(size_t count, size_t size)
{
    void* block = calloc(count, size);

    assert(block);
    return block;
}

/* Two vertices on two bones: the feet at 0 and the head at the bind height. */
static struct ToriDraw_Model*
make_model(void)
{
    struct ToriDraw_Model* model = ToriDraw_ModelNew(2, 0, 0);
    struct ToriDraw_Bones* bones = make(1, sizeof(*bones));

    assert(model);
    model->vertices_x = make(2, sizeof(vertexint_t));
    model->vertices_y = make(2, sizeof(vertexint_t));
    model->vertices_z = make(2, sizeof(vertexint_t));
    model->vertices_y[1] = -BIND_HEIGHT;
    bones->bones_count = 2;
    bones->bones = make(2, sizeof(boneint_t*));
    bones->bones_sizes = make(2, sizeof(boneint_t));
    for( int i = 0; i < 2; i++ )
    {
        bones->bones[i] = make(1, sizeof(boneint_t));
        bones->bones[i][0] = (boneint_t)i;
        bones->bones_sizes[i] = 1;
    }
    ToriDraw_ModelColdWrite(model)->vertex_bones = bones;
    ToriDraw_ModelCaptureOriginalVertices(model);
    ToriDraw_ModelSetBoundsCylinder(model);
    return model;
}

/* Frame f lifts the head by g_rise[f]. */
static struct ToriDraw_Animation*
make_animation(void)
{
    struct ToriDraw_Animation* anim = make(1, sizeof(*anim));
    struct ToriDraw_AnimBase* base = make(1, sizeof(*base));

    base->length = 1;
    base->types = make(1, 1);
    base->types[0] = 1; /* translate */
    base->bone_groups = make(1, sizeof(uint8_t*));
    base->bone_groups[0] = make(1, 1);
    base->bone_groups[0][0] = 1;
    base->bone_group_lengths = make(1, sizeof(uint16_t));
    base->bone_group_lengths[0] = 1;
    anim->base = base;
    anim->frame_count = 3;
    anim->frames = make(3, sizeof(struct ToriDraw_AnimFrame));
    for( int f = 0; f < 3; f++ )
    {
        struct ToriDraw_AnimFrame* frame = &anim->frames[f];

        frame->length = 1;
        frame->groups = make(1, sizeof(int16_t));
        frame->x = make(1, sizeof(int16_t));
        frame->y = make(1, sizeof(int16_t));
        frame->z = make(1, sizeof(int16_t));
        frame->y[0] = (int16_t)-g_rise[f];
    }
    return anim;
}

int
main(void)
{
    struct App* app = make(1, sizeof(*app));
    struct ToriDraw_Animation* anim = make_animation();
    struct ToriDraw_SceneElement* element;
    struct ToriDraw_Model const* model;
    int id;

    app->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    assert(app->scene);
    id = ToriDraw_SceneElementAdd(app->scene);
    ToriDraw_SceneElementSetModel(app->scene, id, ToriDraw_ModelHandleOwned(make_model()));
    TEST_ASSERT(app_entity_model_height(app, id) == BIND_HEIGHT, "with no sequence, the bind pose is the pose");

    ToriDraw_SceneElementSetAnimation(app->scene, id, anim, true);
    element = ToriDraw_SceneElementGet(app->scene, id);
    model = ToriDraw_ModelRead(element->model);
    for( int f = 0; f < 6; f++ )
    {
        int const want = BIND_HEIGHT + g_rise[f % 3];

        ToriDraw_SceneElementSetAnimFrames(app->scene, id, f % 3, 0);
        TEST_ASSERT(app_entity_model_height(app, id) == want, "the height of the frame the world chose, undrawn");
        TEST_ASSERT(model->vertices_y[1] == -want, "and the model stands in it");
        /* The draw's own request finds the pose there. */
        ToriDraw_SceneElementApplyAnimation(app->scene, id, true, element->anim_frame);
        TEST_ASSERT(app_entity_model_height(app, id) == want, "which the draw leaves as it is");
    }
    /* A model swapped on (a transformation, a graphic merged into the body) is
     * mounted at its bind pose; its first height is the pose's all the same. */
    ToriDraw_SceneElementSetModel(app->scene, id, ToriDraw_ModelHandleOwned(make_model()));
    TEST_ASSERT(
        app_entity_model_height(app, id) == BIND_HEIGHT + g_rise[2], "a model just mounted stands in the frame's pose");
    /* An outline measures the model too, laid out before the draw as well. */
    App_WorldViewsInit(app);
    for( int f = 0; f < 2; f++ )
    {
        model = ToriDraw_ModelRead(element->model);
        ToriDraw_SceneElementSetAnimFrames(app->scene, id, f, 0);
        if( f == 0 )
            (void)app_overlay_outline_element_model_trans(app, id, 0xff0000, -1);
        else
            (void)app_overlay_outline_element_mesh_trans(app, id, 0xff0000, -1);
        TEST_ASSERT(model->vertices_y[1] == -(BIND_HEIGHT + g_rise[f]), "an outline is of the frame's pose");
    }
    if( g_failures )
    {
        printf("app_entity_height_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("app_entity_height_test: ok\n");
    return 0;
}
