/*
 * A frame picked without being drawn answers what the drawn one does.
 *
 * The software renderer draws the fixture's frame with its pick armed, and the
 * pick pass walks the same frame; every point of a grid over the canvas must
 * give the same hits in the same order. The world is ground, a post that
 * stands on it and a post whose sequence throws it to one side, so the bounds,
 * the pose and the order are all in the answer.
 *
 * Run: make -C src test-pick-pass
 */

#include "painters/painters.h"
#include "platform/platform_renderer_soft3d.h"
#include "render/torirs_frame.h"
#include "render/torirs_pick_pass.h"
#include "toridraw_animation.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"
#include "toridraw_scene.h"
#include "ui/uitree_emit.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The walk's link boundary, as in torirs_frame_tile_mark_test.c. */
struct World;
struct WorldEntity_NPC;
struct UITreeModelRenderCache;

static int g_ground = -1;

struct ToriDraw_ModelHandle
UITreeAnim_ModelForDraw(
    struct ToriDraw_Scene* scene,
    struct UITreeModelRenderCache* cache,
    int model,
    int sequence,
    int frame)
{
    (void)scene;
    (void)cache;
    (void)model;
    (void)sequence;
    (void)frame;
    abort();
}

int
World_TerrainElementAt(struct World* world, int x, int z, int level)
{
    (void)world;
    (void)x;
    (void)z;
    (void)level;
    return g_ground;
}

struct WorldEntity_NPC*
World_NpcGetByElementId(struct World* world, int element_id, int* out_index)
{
    (void)world;
    (void)element_id;
    (void)out_index;
    return NULL;
}

enum
{
    CANVAS_W = 320,
    CANVAS_H = 200,
    THROW = 260
};

static int g_failures;

#define CHECK(cond, what)                                                                          \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, (what));                                \
            g_failures++;                                                                          \
        }                                                                                          \
    } while( 0 )

static void*
make(size_t count, size_t size)
{
    void* block = calloc(count, size);

    assert(block);
    return block;
}

/* A quad between two corners, both faces wound to the eye; every vertex on
 * bone 0 when it is to be posed. */
static struct ToriDraw_Model*
quad(int x0, int y0, int z0, int x1, int y1, int z1, int boned)
{
    struct ToriDraw_Model* m = ToriDraw_ModelNew(4, 2, 0);
    int const xs[4] = { x0, x1, x1, x0 };
    int const ys[4] = { y0, y0, y1, y1 };
    int const zs[4] = { z0, z0, z1, z1 };

    assert(m);
    m->vertices_x = make(4, sizeof(vertexint_t));
    m->vertices_y = make(4, sizeof(vertexint_t));
    m->vertices_z = make(4, sizeof(vertexint_t));
    m->face_indices_a = make(2, sizeof(faceint_t));
    m->face_indices_b = make(2, sizeof(faceint_t));
    m->face_indices_c = make(2, sizeof(faceint_t));
    m->face_colors_a = make(2, sizeof(hsl16_t));
    m->face_colors_b = make(2, sizeof(hsl16_t));
    m->face_colors_c = make(2, sizeof(hsl16_t));
    for( int i = 0; i < 4; i++ )
    {
        m->vertices_x[i] = (vertexint_t)xs[i];
        m->vertices_y[i] = (vertexint_t)ys[i];
        m->vertices_z[i] = (vertexint_t)zs[i];
    }
    for( int i = 0; i < 2; i++ )
    {
        m->face_indices_a[i] = 0;
        m->face_indices_b[i] = (faceint_t)(i + 1);
        m->face_indices_c[i] = (faceint_t)(i + 2);
        m->face_colors_a[i] = m->face_colors_b[i] = m->face_colors_c[i] = 1234;
    }
    if( boned )
    {
        struct ToriDraw_Bones* bones = make(1, sizeof(*bones));

        bones->bones_count = 1;
        bones->bones = make(1, sizeof(boneint_t*));
        bones->bones_sizes = make(1, sizeof(boneint_t));
        bones->bones[0] = make(4, sizeof(boneint_t));
        for( int i = 0; i < 4; i++ )
            bones->bones[0][i] = (boneint_t)i;
        bones->bones_sizes[0] = 4;
        ToriDraw_ModelColdWrite(m)->vertex_bones = bones;
        ToriDraw_ModelCaptureOriginalVertices(m);
    }
    ToriDraw_ModelSetBoundsCylinder(m);
    return m;
}

/* One frame, which moves bone 0 aside. */
static struct ToriDraw_Animation*
aside(void)
{
    struct ToriDraw_Animation* anim = make(1, sizeof(*anim));
    struct ToriDraw_AnimBase* base = make(1, sizeof(*base));
    struct ToriDraw_AnimFrame* frame = make(1, sizeof(*frame));

    base->length = 1;
    base->types = make(1, 1);
    base->types[0] = 1; /* translate */
    base->bone_groups = make(1, sizeof(uint8_t*));
    base->bone_groups[0] = make(1, 1);
    base->bone_group_lengths = make(1, sizeof(uint16_t));
    base->bone_group_lengths[0] = 1;
    frame->length = 1;
    frame->groups = make(1, sizeof(int16_t));
    frame->x = make(1, sizeof(int16_t));
    frame->y = make(1, sizeof(int16_t));
    frame->z = make(1, sizeof(int16_t));
    frame->x[0] = THROW;
    anim->base = base;
    anim->frame_count = 1;
    anim->frames = frame;
    return anim;
}

static int
place(struct ToriDraw_Scene* scene, struct ToriDraw_Model* model, int x, int y, int z)
{
    int const id = ToriDraw_SceneElementAddPool(scene, TORIDRAW_SCENE_POOL_STATIC_VIEW(1));

    ToriDraw_SceneElementSetModel(scene, id, ToriDraw_ModelHandleOwned(model));
    ToriDraw_SceneElementSetPosition(scene, id, x, y, z, 0);
    return id;
}

int
main(void)
{
    static char world_storage[1];
    static int pixels[CANVAS_W * CANVAS_H];
    struct ToriPlatform_Renderer_Soft3D* soft = ToriPlatform_Renderer_Soft3D_New();
    struct ToriDraw_Scene* scene;
    struct ToriDraw_Animation* anim = aside();
    struct PaintersElementCommand commands[3];
    struct PaintersBuffer painters;
    struct UITreeEmitDesc desc;
    struct ToriDraw_Camera camera;
    struct ToriRS_Frame frame;
    struct ToriRS_PickHits hits;
    int still;
    int thrown;
    int seen_ground = 0;
    int seen_still = 0;
    int seen_thrown = 0;
    int seen_none = 0;

    ToriDraw_InitSinTable();
    ToriDraw_InitCosTable();
    assert(soft);
    scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    assert(scene);
    g_ground = place(scene, quad(-300, 0, -200, 300, 0, 400, 0), 0, 200, 900);
    still = place(scene, quad(-40, -200, 0, 40, 0, 0, 0), -100, 200, 900);
    thrown = place(scene, quad(-40, -200, 0, 40, 0, 0, 1), -100, 200, 900);
    ToriDraw_SceneElementSetAnimation(scene, thrown, anim, true);

    memset(commands, 0, sizeof(commands));
    commands[0]._bf_kind = PNTR_CMD_TERRAIN;
    commands[0]._element_id = g_ground;
    commands[1]._bf_kind = PNTR_CMD_ELEMENT;
    commands[1]._entity._bf_entity = (uint32_t)still;
    commands[1]._element_id = still;
    commands[2]._bf_kind = PNTR_CMD_ELEMENT;
    commands[2]._entity._bf_entity = (uint32_t)thrown;
    commands[2]._element_id = thrown;
    memset(&painters, 0, sizeof(painters));
    painters.commands = commands;
    painters.command_count = 3;
    memset(&desc, 0, sizeof(desc));
    desc.kind = UITREE_EMIT_WORLD;
    desc.w = CANVAS_W;
    desc.h = CANVAS_H;
    desc.clip.w = CANVAS_W;
    desc.clip.h = CANVAS_H;
    memset(&camera, 0, sizeof(camera));
    camera.projection_mode = TORIDRAW_PROJECTION_MODE_SCALE;
    camera.projection_scale = TORIDRAW_PROJECTION_SCALE_DEFAULT;
    camera.near_plane_z = 50;

    ToriRS_FrameInit(&frame);
    ToriRS_FrameSetScene(&frame, scene);
    ToriRS_FrameSetCanvas(&frame, CANVAS_W, CANVAS_H);
    ToriRS_FrameSetEmit(&frame, &desc, 1);
    ToriRS_FrameSetWorld(&frame, (struct World*)world_storage, &painters, &camera, 0, 0, 0);

    /* No pointer in the world: nothing is hit, and the pose is there. */
    ToriRS_PickPass(&frame, NULL, &hits);
    CHECK(hits.count == 0, "no point, no hits");
    CHECK(
        ToriDraw_ModelRead(ToriDraw_SceneElementGet(scene, thrown)->model)->vertices_x[0] == THROW - 40,
        "the models stand in the frame's pose");

    for( int y = 2; y < CANVAS_H; y += 4 )
        for( int x = 2; x < CANVAS_W; x += 4 )
        {
            int const point[2] = { x, y };
            struct ToriRS_PickHits const* drawn;
            int same;

            ToriRS_PickPass(&frame, point, &hits);
            ToriPlatform_Renderer_Soft3D_Init(soft, scene, pixels, CANVAS_W, CANVAS_H);
            ToriPlatform_Renderer_Soft3D_SetPick(soft, x, y);
            ToriPlatform_Renderer_Soft3D_RenderFrame(soft, &frame);
            drawn = &soft->pick_hits;
            same = drawn->count == hits.count;
            for( int i = 0; same && i < hits.count; i++ )
                same = drawn->items[i].element_id == hits.items[i].element_id &&
                       drawn->items[i].is_terrain == hits.items[i].is_terrain &&
                       drawn->items[i].view_id == hits.items[i].view_id;
            CHECK(same, "the pass and the draw hit the same models in the same order");
            seen_none += hits.count == 0;
            for( int i = 0; i < hits.count; i++ )
            {
                seen_ground += hits.items[i].element_id == g_ground;
                seen_still += hits.items[i].element_id == still;
                seen_thrown += hits.items[i].element_id == thrown;
            }
        }
    CHECK(seen_ground && seen_still && seen_thrown && seen_none, "every model was hit somewhere, and somewhere nothing");
    printf("hits: ground %d, still %d, thrown %d; points with none %d\n", seen_ground, seen_still, seen_thrown, seen_none);

    ToriPlatform_Renderer_Soft3D_Free(soft);
    ToriDraw_SceneFree(scene);
    if( g_failures )
    {
        printf("pick_pass_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("pick_pass_test: ok\n");
    return 0;
}
