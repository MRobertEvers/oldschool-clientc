/*
 * An actor's height, which its overheads hang from, is this frame's pose, and so
 * is what a plugin outlines.
 *
 * It was read off the model as the last draw had left it, so a health bar
 * followed the body one pose late, and on frames that are not drawn not at all.
 * No draw runs here: the height has to be right without one.
 *
 * And it is asked for no other actor: a scene has a hundred, most of them out of
 * view with nothing over their heads, and to pose them all took a phone 6 % of
 * its frame. The overhead pass runs here over three npcs.
 *
 * Run: make -C src test-entity-height
 */

#include "app.h"
#include "app/app_internal.h"
#include "game/rs_entity_overlay.h"
#include "plugin/torirs_plugin_host.h"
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

/* Nothing it asks for ever comes: no font, no sprite. */
static enum AssetStart
asked(
    void* data,
    struct Assets* assets,
    struct AssetKey key)
{
    (void)data;
    (void)assets;
    (void)key;
    return ASSET_START_FAILED;
}

static bool
no_asset(
    void* data,
    struct AssetKey key)
{
    (void)data;
    (void)key;
    return false;
}

/* An npc in the frame `frame` of its sequence, its model still at the bind pose. */
static int
make_npc(
    struct App* app,
    struct ToriDraw_Animation* anim,
    int slot,
    int frame)
{
    struct WorldEntityFacet_IdleAnimations const idle = { 0 };
    int const element = ToriDraw_SceneElementAdd(app->scene);
    int npc;

    ToriDraw_SceneElementSetModel(app->scene, element, ToriDraw_ModelHandleOwned(make_model()));
    ToriDraw_SceneElementSetAnimation(app->scene, element, anim, true);
    ToriDraw_SceneElementSetAnimFrames(app->scene, element, frame, 0);
    npc = World_NpcSpawn(app->world, element, slot, 0, 20 + slot, 20, 1, idle);
    TEST_ASSERT(npc >= 0, "the npc is in the world");
    return npc;
}

static int
head_of(
    struct App* app,
    struct WorldEntity_NPC const* npc)
{
    struct ToriDraw_SceneElement const* const element = ToriDraw_SceneElementGet(app->scene, npc->element_id);

    return -(int)ToriDraw_ModelRead(element->model)->vertices_y[1];
}

static void
test_the_overhead_pass_poses_what_it_shows(void)
{
    static enum AssetKind const kinds[] = { ASSET_KIND_MODEL, ASSET_KIND_TEXTURE, ASSET_KIND_OBJ_MODEL, ASSET_KIND_CONFIG };
    struct CacheProviderVTable vtable = { 0 };
    struct CacheProvider provider = { .vtable = &vtable };
    struct App* app = make(1, sizeof(*app));
    struct ToriDraw_Animation* anim = make_animation();
    struct ToriRS_PluginEngine engine;
    struct UITreeEntityOverlay const* items;
    struct AppOverhead over;
    struct WorldEntity_NPC* plain;
    struct WorldEntity_NPC* barred;
    struct WorldEntity_NPC* talks;
    int talker;

    CacheProvider_InitEngineCaches(&provider);
    app->provider = &provider;
    app->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    app->tree = UITree_New(4);
    UITreeSceneBridge_Init(&app->bridge, app->scene, &provider);
    App_AssetsInit(app);
    for( size_t i = 0; i < sizeof(kinds) / sizeof(kinds[0]); i++ )
        App_AssetsSetLoader(app, kinds[i], asked, no_asset);
    App_WorldViewsInit(app);
    app->side_apps = SideApps_New(&app->cfg.side_app_bindings);
    engine = app_plugin_engine(app);
    app->plugins = PluginHost_New(&engine);
    app->world = World_New();
    app->world->load_complete = true;
    app->world_views.emit_valid = true;

    plain = World_EntityPoolGet(&app->world->entities.npc, make_npc(app, anim, 0, 1));
    barred = World_EntityPoolGet(&app->world->entities.npc, make_npc(app, anim, 1, 1));
    talker = make_npc(app, anim, 2, 2);
    talks = World_EntityPoolGet(&app->world->entities.npc, talker);
    barred->combat.healthbar_type = -1;
    barred->combat.combat_cycle = app->world->cycle + 400;
    barred->combat.health = 5;
    barred->combat.total_health = 10;
    World_NpcSetChat(app->world, talker, "Quack", 0, 0);

    (void)app_build_entity_overlays(app, &items);
    TEST_ASSERT(head_of(app, plain) == BIND_HEIGHT, "an npc with nothing over its head is not posed");
    TEST_ASSERT(head_of(app, barred) == BIND_HEIGHT + g_rise[1], "one with a bar stands in its frame's pose");
    /* No font has come, so the pass has no words to place either. */
    TEST_ASSERT(head_of(app, talks) == BIND_HEIGHT, "one that talks is not, with no font to say it in");
    over = app_overhead_of_npc(talks, NULL);
    app_overlay_build_chat(app, &over, &talks->chat, 1);
    TEST_ASSERT(over.height_known && over.height == BIND_HEIGHT + g_rise[2], "its words hang from its frame's pose");
    TEST_ASSERT(head_of(app, talks) == BIND_HEIGHT + g_rise[2], "which it then stands in");
}

/* A script's overlay on an npc: the layer of `items` rectangles, made as
 * RS_CS2Host makes one. */
static void
overlay_on(
    struct App* app,
    int slot,
    int items)
{
    int const index = RS_OverlayCreateEntity(
        &app->host.tables->overlay, RS_OVERLAY_ANCHOR_NPC, slot, 0, RS_OVERLAY_BAND_ABOVE, 60, 60);
    int const layer = UITree_EntityOverlayCreateLayer(app->tree, index, 60, 60);

    assert(index >= 0);
    assert(layer >= 0);
    RS_OverlayGetMut(&app->host.tables->overlay, index)->component_id = UITree_CompComponentId(app->tree, layer);
    for( int i = 0; i < items; i++ )
    {
        struct UITreeNodeSpec spec = { .type = UIELEM_RS_RECT, .component_id = 900 + slot, .width = 10, .height = 10 };

        spec.u.rs_rect.color = 0xff0000;
        spec.u.rs_rect.filled = 1;
        (void)UITree_Push(app->tree, layer, &spec);
    }
}

/* Scripts keep an overlay on every npc of the scene, most with nothing in it. */
static void
test_an_empty_overlay_poses_nobody(void)
{
    struct App* app = make(1, sizeof(*app));
    struct ToriDraw_Animation* anim = make_animation();
    struct UITreeNodeSpec spec = { .type = UIELEM_BUILTIN_ENTITY_OVERLAY, .component_id = 6, .width = 700, .height = 500 };
    struct WorldEntity_NPC* npc[2];

    app->scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    app->tree = UITree_New(4);
    (void)UITree_Push(app->tree, -1, &spec);
    app->host.tables = make(1, sizeof(*app->host.tables));
    RS_OverlayReset(&app->host.tables->overlay);
    App_WorldViewsInit(app);
    app->world = World_New();
    app->world_views.emit_valid = true;
    for( int i = 0; i < 2; i++ )
    {
        int const index = make_npc(app, anim, i, 1);

        World_NpcSetServerSlot(app->world, index, i);
        overlay_on(app, i, i);
        npc[i] = World_EntityPoolGet(&app->world->entities.npc, index);
    }
    app_entity_overlay_layout(app);
    TEST_ASSERT(head_of(app, npc[0]) == BIND_HEIGHT, "an npc under an empty overlay is not posed");
    TEST_ASSERT(head_of(app, npc[1]) == BIND_HEIGHT + g_rise[1], "one under an overlay that shows something is");
    TEST_ASSERT(RS_OverlayCount(&app->host.tables->overlay) == 2, "and both overlays stay");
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
    test_the_overhead_pass_poses_what_it_shows();
    test_an_empty_overlay_poses_nobody();
    if( g_failures )
    {
        printf("app_entity_height_test: %d failure(s)\n", g_failures);
        return 1;
    }
    printf("app_entity_height_test: ok\n");
    return 0;
}
