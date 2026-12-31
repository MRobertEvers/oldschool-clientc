/*
 * Scene's bodies over cache.osrs243: `make -C v4 test-bodies`. What Scene makes of a recipe is
 * compared, array by array, with what v3's own code makes of the same type: npcs, players as they
 * were dressed in recordings, locs, items, icons, graphics, heads; and then in poses. v3's builders
 * that live in src/app cannot be linked: they stand here as they are there, less the App ("as v3").
 *
 *     v4/build/B/test/bodies                    all of it, of the long lists a sample
 *     v4/build/B/test/bodies locs 0/4           one part, of its ids every fourth from 0
 */
#include "configs/configs.h"
#include "datatypes/dat2_config_sequence.h"
#include "engine/asset_cache_loaders.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/entity_model_build.h"
#include "engine/store_read.h"
#include "engine/toridraw_element_anim.h"
#include "engine/toridraw_model_from_torirs.h"
#include "engine/torirs_types.h"
#include "engine/uitree_scene_bridge.h"
#include "engine/world_builder/world_asset_source.h"
#include "engine/world_builder/world_builder.h"
#include "features/features.h"
#include "game/entity_info_scratch.h"
#include "game/game_config.h"
#include "game/game_host.h"
#include "game/revision_rules.h"
#include "game/scene_loads.h"
#include "mem/torirs_mem.h"
#include "mem/torirs_mem_libs.h"
#include "modelfacts/modelfacts.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/packets/pkt_player_appearance.h"
#include "net/rev/revpacket.h"
#include "net/rsprox_recording.h"
#include "platform/platform_x_io.h"
#include "recipes/recipes.h"
#include "revision/revision.h"
#include "scene/scene.h"
#include "scheduler/game_core_scheduler.h"
#include "streams/rsprot_info.h"
#include "test/run_frame.h"
#include "toridraw.h"
#include "toridraw_animation.h"
#include "toridraw_light_model.h"
#include "toridraw_model.h"
#include "toridraw_model_transform.h"
#include "toridraw_scene.h"
#include "toridraw_sprite.h"
#include "varp/varp_manager.h"
#include "world/entity_tint.h"
#include "world/entity_transparency.h"
#include "world/map/heightmap.h"
#include "world/world.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MANIFEST "manifests/manifest_osrs243_replay.ini"
#define MB ((size_t)1048576)

#define CHECK(is)                                                                                  \
    do                                                                                             \
    {                                                                                              \
        if( !(is) )                                                                                \
        {                                                                                          \
            printf("FAIL line %d: %s\n", __LINE__, #is);                                           \
            exit(1);                                                                               \
        }                                                                                          \
    } while( 0 )

/* v3's bridge asks its App. */
int
app_tex_trace_enabled(void);
int
app_tex_trace_enabled(void)
{
    return 0;
}

static struct PlatformX_IO* g_px;

static uint64_t
now_us(void* user)
{
    return clock_gettime_nsec_np(CLOCK_MONOTONIC) / 1000u;
}

static void
serve(
    void* user,
    struct ToriRS_IODoor* door)
{
    PlatformX_IO_Process(g_px, door);
}

static IoServer g_serves = serve;

static struct GameHost const k_host = { .now_us = now_us };

/* ---- the rig: Scene, and v3's code beside it, over the same types and models ---- */

static struct
{
    struct GameCoreScheduler* scheduler;
    struct Background* background;
    struct Revision* revision;
    struct CacheReader* cache_reader;
    struct Configs* configs;
    struct VarPManager varps;
    struct CacheProvider* provider;
    int colour_counts[5];
    struct ToriRS_FeatureTable const* features;
    struct Scene* scene;
    struct ToriDraw_Scene* v3;
    struct UITreeSceneBridge bridge;
    struct World* world;
    struct WorldBuilder* builder;
    struct ModelFacts* facts;
} R;

/* Which ids of a list are looked at: every `g_step`th from `g_first`; 0: the test's own sample. */
static int g_step;
static int g_first;

static int
step_of(int sample)
{
    return g_step ? g_step : sample;
}

static uint32_t g_most_us;

static void
frame(uint64_t us)
{
    struct ToriRS_Task* load;

    while( R.scene && (load = SceneLoads_CreateNextTask(R.scene, R.provider)) )
        GameCoreScheduler_StartTask(R.scheduler, load);
    run_frame_alone(R.scheduler, R.background, now_us(NULL) + us);
    if( GameCoreScheduler_GuaranteedTurnsUs(R.scheduler) > g_most_us )
        g_most_us = GameCoreScheduler_GuaranteedTurnsUs(R.scheduler);
}

static void
settle(void)
{
    for( int i = 0; i < 3; i++ )
        do
            frame(1000000);
        while( GameCoreScheduler_CountTasks(R.scheduler) > 0 );
}

static void
run(struct ToriRS_Task* task)
{
    if( task )
        GameCoreScheduler_StartTask(R.scheduler, task);
    while( GameCoreScheduler_CountTasks(R.scheduler) > 0 )
        frame(1000000);
}

static SceneId
moving_group(void)
{
    SceneId const group = Scene_BeginGroup(R.scene, SCENE_GROUP_DYNAMIC, NULL);

    Scene_EndGroup(R.scene, group);
    return group;
}

/* ---- how long a Load's turns are ---- */

struct Longest
{
    uint32_t us;
    int id;
    int over;
    int count;
};

/* One body alone, a turn in a frame: so a frame is as long as its longest turn. */
static SceneId
timed(
    struct SceneRecipe const* recipe,
    int id,
    struct Longest* longest)
{
    SceneId const at = Scene_LockRecipe(R.scene, recipe);

    g_most_us = 0;
    do
        frame(0);
    while( GameCoreScheduler_CountTasks(R.scheduler) > 0 );
    longest->count++;
    longest->over += g_most_us > 1000;
    if( g_most_us > longest->us )
    {
        longest->us = g_most_us;
        longest->id = id;
    }
    return at;
}

static void
say_longest(
    char const* what,
    int same,
    struct Longest const* l)
{
    printf(
        "bodies: %d %s as v3 has them; the longest turn of a Load %.2f ms (%d), %d of %d had one "
        "over 1 ms\n",
        same,
        what,
        l->us / 1000.0,
        l->id,
        l->over,
        l->count);
}

/* ---- the same? ---- */

static bool
same(
    void const* a,
    void const* b,
    int count,
    size_t size)
{
    if( !a || !b )
        return !a == !b;
    return memcmp(a, b, (size_t)count * size) == 0;
}

/* The first array that differs, or NULL. */
static char const*
model_differs(
    struct ToriDraw_Model const* a,
    struct ToriDraw_Model const* b)
{
    int const v = a->vertex_count;
    int const f = a->face_count;
    int const t = a->textured_face_count;

#define SAME(array, count)                                                                         \
    if( !same(a->array, b->array, count, sizeof(*a->array)) )                                      \
    return #array
    if( v != b->vertex_count || f != b->face_count || t != b->textured_face_count )
        return "counts";
    if( v == 0 && f == 0 )
        return NULL;
    if( a->flags != b->flags || a->model_priority != b->model_priority )
        return "flags";
    for( int i = 0; i < f; i++ )
        if( a->face_infos.words && b->face_infos.words &&
            (a->face_infos.words[i >> 4] ^ b->face_infos.words[i >> 4]) >> ((i & 15) * 2) & 3u )
            return "face_infos";
    if( !a->face_infos.words != !b->face_infos.words )
        return "face_infos";
    SAME(vertices_x, v);
    SAME(vertices_y, v);
    SAME(vertices_z, v);
    SAME(face_colors_a, f);
    SAME(face_colors_b, f);
    SAME(face_colors_c, f);
    SAME(face_indices_a, f);
    SAME(face_indices_b, f);
    SAME(face_indices_c, f);
    SAME(face_textures, f);
    SAME(face_alphas, f);
    SAME(face_colors, f);
    SAME(face_z_offsets, f);
    SAME(face_priorities, (f + 1) / 2);
    SAME(textured_p_coordinate, t);
    SAME(textured_m_coordinate, t);
    SAME(textured_n_coordinate, t);
    SAME(texture_render_types, t);
    SAME(face_texture_coords, f);
    if( memcmp(&a->bounds_cylinder, &b->bounds_cylinder, sizeof(a->bounds_cylinder)) != 0 )
        return "bounds";
    return NULL;
#undef SAME
}

static struct ToriDraw_Model const*
body_of(SceneId body)
{
    union SceneData const* const data = Scene_GetAsset(R.scene, body);

    return data ? ToriDraw_ModelRead(data->model) : NULL;
}

static void
is_as_v3(
    char const* what,
    int id,
    SceneId body,
    struct ToriDraw_Model const* v3)
{
    struct ToriDraw_Model const* const ours = body_of(body);
    char const* differs;

    if( !v3 && !ours )
        return;
    differs = !v3 || !ours ? "one is missing" : model_differs(ours, v3);
    if( differs )
    {
        printf("FAIL %s %d is not as v3 has it: %s\n", what, id, differs);
        exit(1);
    }
}

/* ---- as v3 ---- */

struct AppModelRecolorSpec
{
    int const* recolors_from;
    int const* recolors_to;
    int recolor_count;
    int const* retextures_from;
    int const* retextures_to;
    int retexture_count;
    bool has_tint;
    int tint;
};

/* src/app/app_world_spawn.c */
static struct ToriDraw_Model*
app_world_build_model(
    int const* model_ids,
    int count,
    struct AppModelRecolorSpec const* recolors,
    int scale_xz,
    int scale_y,
    int light_actor,
    int light_contrast,
    int light_ambient)
{
    struct ToriDraw_Model* parts[256];
    struct ToriDraw_Model* model = NULL;
    int part_count = 0;

    for( int i = 0; i < count; i++ )
    {
        struct ToriRS_Model* rs = CacheProvider_ModelGet(R.provider, model_ids[i]);
        struct ToriDraw_Model* part = rs ? ToriDraw_ModelFromToriRS(rs) : NULL;
        if( part )
            parts[part_count++] = part;
    }
    if( part_count > 1 )
    {
        model = ToriDraw_ModelMerge(parts, part_count);
        for( int i = 0; i < part_count; i++ )
            ToriDraw_ModelFree(parts[i]);
    }
    else if( part_count == 1 )
        model = parts[0];
    if( !model )
        return NULL;
    if( recolors )
    {
        if( recolors->has_tint )
            ToriDraw_ModelSetAllFaceColors(model, (hsl16_t)recolors->tint);
        for( int i = 0; i < recolors->recolor_count; i++ )
            ToriDraw_ModelRecolor(model, recolors->recolors_from[i], recolors->recolors_to[i]);
        for( int i = 0; i < recolors->retexture_count; i++ )
            ToriDraw_ModelRetexture(
                model, recolors->retextures_from[i], recolors->retextures_to[i]);
        if( recolors->retexture_count > 0 )
            ToriDraw_ModelNoteTextureWants(model);
    }
    ToriDraw_ModelSetPostResize(model, scale_xz, scale_xz, scale_y);
    ToriDraw_ModelDropNonSdTextures(R.provider, model);
    ToriDraw_ModelNoteTextureWants(model);
    {
        struct ToriDraw_ModelHandle hnd;
        memset(&hnd, 0, sizeof(hnd));
        hnd.kind = TORIDRAWMK_MODEL;
        hnd.u.model.model = model;
        if( light_actor )
            ToriDraw_LightModelActor(hnd, light_contrast, light_ambient);
        else
            ToriDraw_LightModelScene(hnd, light_contrast, light_ambient);
    }
    ToriDraw_ModelCaptureOriginalVertices(model);
    ToriDraw_ModelApplyPostTransforms(model);
    ToriDraw_ModelSetBoundsCylinder(model);
    return model;
}

/* src/app/app_world_spawn.c: app_world_build_npc_model, app_world_build_npc_override_model; the
 * flags as app_entity_sync.c gives them. `o` NULL: none. */
static struct ToriDraw_Model*
v3_npc(
    struct ToriRS_Npctype const* npctype,
    struct WorldNpcOverride const* o)
{
    static int recolors_to[256];
    static int retextures_to[256];
    struct AppModelRecolorSpec recolors = {
        .recolors_from = npctype->recolors_from,
        .recolors_to = recolors_to,
        .recolor_count = npctype->recolor_count,
        .retextures_from = npctype->retextures_from,
        .retextures_to = retextures_to,
        .retexture_count = npctype->retexture_count,
    };
    int all = npctype->has_recolor_all ? npctype->recolor_all : -1;
    int const* const models = o && o->models_sent ? o->models : npctype->models;
    int const count = o && o->models_sent ? o->model_count : npctype->models_count;
    struct ToriDraw_Model* model;

    if( count <= 0 )
    {
        model = ToriDraw_ModelNew(0, 0, 0);
        ToriDraw_ModelSetBoundsCylinder(model);
        return model;
    }
    for( int i = 0; i < count; i++ )
        if( models[i] >= 0 && !CacheProvider_ModelHas(R.provider, models[i]) )
            return NULL;
    for( int i = 0; i < npctype->recolor_count; i++ )
        recolors_to[i] =
            o ? World_NpcOverrideRecolour(o, i, npctype->recolors_to[i]) : npctype->recolors_to[i];
    for( int i = 0; i < npctype->retexture_count; i++ )
        retextures_to[i] = o ? World_NpcOverrideRetexture(o, i, npctype->retextures_to[i])
                             : npctype->retextures_to[i];
    if( o )
        all = World_NpcRecolourAll(o, all);
    if( all >= 0 )
    {
        recolors.has_tint = true;
        recolors.tint = all;
        recolors.recolor_count = 0;
    }
    model = app_world_build_model(
        models,
        count,
        &recolors,
        npctype->width_scale,
        npctype->height_scale,
        1,
        R.features->npc_light_uses_type_ambient_contrast ? npctype->contrast : 0,
        R.features->npc_light_uses_type_ambient_contrast ? npctype->ambient : 0);
    if( npctype->zbuffer_model )
        model->flags |= TORIDRAW_MODEL_FLAG_NO_FACE_PRIORITY | TORIDRAW_MODEL_FLAG_ZBUFFER;
    if( npctype->zbuf_off )
        model->flags |= TORIDRAW_MODEL_FLAG_ZBUF_OSRS_TWO_PASS;
    return model;
}

/* src/app/app_world_spawn.c */
static struct ToriDraw_Model*
app_world_build_spotanim_model(struct ToriRS_Spotanimtype const* spot)
{
    struct ToriDraw_Model* model;
    struct ToriRS_Model* rs = CacheProvider_ModelGet(R.provider, spot->model);
    int retextured = 0;

    model = rs ? ToriDraw_ModelFromToriRS(rs) : NULL;
    if( !model )
        return NULL;
    for( int i = 0; i < spot->recol_count; i++ )
        ToriDraw_ModelRecolor(model, spot->recol_s[i], spot->recol_d[i]);
    for( int i = 0; i < spot->retex_count; i++ )
    {
        ToriDraw_ModelRetexture(model, spot->retex_s[i], spot->retex_d[i]);
        retextured = 1;
    }
    if( retextured )
        ToriDraw_ModelNoteTextureWants(model);
    ToriDraw_ModelSetPostResize(model, spot->resizeh, spot->resizeh, spot->resizev);
    if( spot->angle != 0 )
        ToriDraw_ModelSetPostOrient(model, spot->angle / 90);
    ToriDraw_ModelDropNonSdTextures(R.provider, model);
    ToriDraw_ModelNoteTextureWants(model);
    {
        struct ToriDraw_ModelHandle hnd;
        memset(&hnd, 0, sizeof(hnd));
        hnd.kind = TORIDRAWMK_MODEL;
        hnd.u.model.model = model;
        ToriDraw_LightModelActor(hnd, spot->contrast, spot->ambient);
    }
    ToriDraw_ModelCaptureOriginalVertices(model);
    ToriDraw_ModelApplyPostTransforms(model);
    ToriDraw_ModelSetBoundsCylinder(model);
    return model;
}

/* src/app/app_world_rebuild.c: app_obj_stack_build_model, app_obj_stack_build_custom_model */
static struct ToriDraw_Model*
v3_ground_obj(
    struct ToriRS_Objtype const* obj,
    struct ToriRS_Objtype const* shape,
    struct WorldEntity_ObjStack const* stack)
{
    int model_ids[1] = { shape->inventory_model_id };
    int recol_to[256];
    int retex_to[256];
    struct AppModelRecolorSpec recolors = {
        .recolors_from = shape->recolors_from,
        .recolors_to = shape->recolors_to,
        .recolor_count = shape->recolor_count,
    };

    if( stack )
    {
        model_ids[0] = stack->custom_model > -1 ? stack->custom_model : shape->inventory_model_id;
        for( int i = 0; i < shape->recolor_count; i++ )
        {
            recol_to[i] = shape->recolors_to[i];
            if( i < WORLD_OBJSTACK_CUSTOM_SLOTS && (stack->custom_recol_mask & (1u << i)) )
                recol_to[i] = stack->custom_recol[i];
        }
        for( int i = 0; i < shape->retexture_count; i++ )
        {
            retex_to[i] = shape->retextures_to[i];
            if( i < WORLD_OBJSTACK_CUSTOM_SLOTS && (stack->custom_retex_mask & (1u << i)) )
                retex_to[i] = stack->custom_retex[i];
        }
        recolors.recolors_to = recol_to;
        recolors.retextures_from = shape->retextures_from;
        recolors.retextures_to = retex_to;
        recolors.retexture_count = shape->retexture_count;
        recolors.has_tint = stack->custom_tint != -1;
        recolors.tint = stack->custom_tint;
    }
    if( model_ids[0] <= 0 )
        return NULL;
    return app_world_build_model(model_ids, 1, &recolors, 128, 128, 0, obj->contrast, obj->ambient);
}

/* src/app/app_entity_sync.c, less its trace and the loads that it asks for */
static void
app_world_apply_entity_anim_tracks(
    struct ToriDraw_SceneElement* el,
    int primary,
    int primary_frame,
    int secondary,
    int secondary_frame,
    bool walks)
{
    bool const secondary_active = secondary != -1 && secondary != 0;

    if( primary != -1 && primary != 0 )
    {
        struct ToriDraw_Animation* pa = ToriDraw_SceneAnimationGet(R.v3, primary);
        if( pa && ToriDraw_ElementAnimPlayable(pa) )
        {
            ToriDraw_ElementSetAnim(el, pa);
            el->anim_seq_id = primary;
            el->anim_frame = primary_frame < pa->frame_count ? primary_frame : 0;
            if( secondary_active && walks && (!pa->skeletal || pa->maya_masks) )
            {
                struct ToriDraw_Animation* sa = ToriDraw_SceneAnimationGet(R.v3, secondary);
                int merges = 0;
                if( sa && sa->frame_count > 0 )
                    merges = pa->skeletal
                                 ? ToriDraw_ElementAnimPlayable(sa) && sa->skeletal &&
                                       ToriDraw_SkeletalAnimSharesRig(pa->skeletal, sa->skeletal)
                                 : sa->frames != NULL;
                if( merges )
                {
                    el->secondary_animation = sa;
                    el->anim2_seq_id = secondary;
                    el->anim2_frame = secondary_frame < sa->frame_count ? secondary_frame : 0;
                    return;
                }
            }
            el->secondary_animation = NULL;
            el->anim2_seq_id = -1;
            return;
        }
    }
    el->secondary_animation = NULL;
    el->anim2_seq_id = -1;
    if( secondary_active )
    {
        struct ToriDraw_Animation* sa = ToriDraw_SceneAnimationGet(R.v3, secondary);
        if( sa && ToriDraw_ElementAnimPlayable(sa) )
        {
            ToriDraw_ElementSetAnim(el, sa);
            el->anim_seq_id = secondary;
            el->anim_frame = secondary_frame < sa->frame_count ? secondary_frame : 0;
            return;
        }
    }
    ToriDraw_ElementSetAnim(el, NULL);
    el->anim_seq_id = -1;
    el->anim_frame = 0;
}

/* ---- poses ---- */

static void
v3_sequence(int id)
{
    struct ToriDraw_Animation* a;

    if( id <= 0 || ToriDraw_SceneAnimationGet(R.v3, id) )
        return;
    run(CreateTask_SequenceLoad(R.provider, R.v3, id));
    a = ToriDraw_SceneAnimationGet(R.v3, id);
    if( a && a->is_skeletal && !a->skeletal )
        run(CreateTask_SkeletalLoad(R.provider, R.v3, id));
}

static SceneId g_moving;
static SceneId g_thing;
static struct ToriDraw_Position const k_place = { .x = 3232 * 128, .z = 3232 * 128 };

/* As it is once its sequences are here. */
static struct ToriDraw_Model const*
show(
    SceneId group,
    SceneId* thing,
    SceneId body,
    struct ScenePose const* pose)
{
    (void)Scene_ShowPosedModel(R.scene, group, thing, body, pose, &k_place);
    settle();
    return Scene_ShowPosedModel(R.scene, group, thing, body, pose, &k_place);
}

static struct
{
    int all;
    int skeletal;
    int blended;
    int blended_skeletal;
} g_poses;

/* `v3` (taken) and the body stand and move the same. */
static void
poses_are_as_v3(
    char const* what,
    int id,
    SceneId body,
    struct ToriDraw_Model* v3,
    struct ScenePose const* poses,
    int count)
{
    int const element_id = ToriDraw_SceneElementAdd(R.v3);
    struct ToriDraw_SceneElement* const el = ToriDraw_SceneElementGet(R.v3, element_id);

    ToriDraw_SceneElementSetModel(R.v3, element_id, ToriDraw_ModelHandleOwned(v3));
    for( int i = 0; i < count; i++ )
    {
        struct ScenePose const* const p = &poses[i];
        struct ToriDraw_Model const* const ours = show(g_moving, &g_thing, body, p);
        char const* differs;

        v3_sequence(p->action_sequence);
        v3_sequence(p->base_sequence);
        app_world_apply_entity_anim_tracks(
            el,
            p->action_sequence,
            p->action_frame,
            p->base_sequence,
            p->base_frame,
            p->base_is_walk);
        /* The pose before is not what this one starts from: v3 mounts a sequence so. */
        ToriDraw_ModelAnimateReset(v3);
        ToriDraw_ModelApplyPostTransforms(v3);
        ToriDraw_ModelSetBoundsCylinder(v3);
        if( el->animation )
            ToriDraw_SceneElementApplyAnimationResolved(
                el, element_id, true, el->anim_frame, false);
        CHECK(ours);
        differs = model_differs(ours, v3);
        if( differs )
        {
            printf(
                "FAIL %s %d: action %d.%d, move %d.%d is not as v3 has it: %s\n",
                what,
                id,
                p->action_sequence,
                p->action_frame,
                p->base_sequence,
                p->base_frame,
                differs);
            exit(1);
        }
        g_poses.all += el->animation != NULL;
        g_poses.skeletal += el->animation && el->is_skeletal;
        g_poses.blended += el->animation && !el->is_skeletal && el->animation->walkmerge &&
                           el->secondary_animation;
        g_poses.blended_skeletal += el->animation && el->is_skeletal && el->secondary_animation;
    }
    ToriDraw_SceneElementRemove(R.v3, element_id);
}

/* ---- npcs ---- */

enum
{
    NPCS = 17000,
    LOCS = 62000,
    OBJS = 34000,
    SPOTANIMS = 4000,
    SEQUENCES = 15500
};

static void
test_npcs(void)
{
    static struct SceneRecipe recipe;
    int const pose_step = g_step ? 7 : 40;
    struct Longest longest = { 0 };
    int with_model = 0;
    int heads = 0;
    int most = 0;

    for( int id = g_first, at = 0; id < NPCS; id += step_of(4), at++ )
    {
        struct ToriRS_Npctype const* const type = Configs_Npc(R.configs, id);
        struct ToriDraw_Model* v3;
        SceneId body;

        Recipe_Npc(&recipe, type, NULL, R.features, false);
        body = timed(&recipe, id, &longest);
        v3 = v3_npc(type, NULL);
        is_as_v3("npc", id, body, v3);
        with_model += v3 && v3->vertex_count > 0;
        most = v3 && v3->vertex_count > most ? v3->vertex_count : most;
        if( v3 && v3->vertex_count > 0 && at % pose_step == 0 )
        {
            struct ScenePose const poses[] = {
                { .action_sequence = -1, .base_sequence = type->readyanim },
                { .action_sequence = -1, .base_sequence = type->readyanim, .base_frame = 3 },
                { .action_sequence = -1,
                 .base_sequence = type->walkanim,
                 .base_frame = 2,
                 .base_is_walk = true },
                { .action_sequence = type->readyanim,
                 .action_frame = 1,
                 .base_sequence = type->walkanim,
                 .base_frame = 1,
                 .base_is_walk = true },
                { .action_sequence = -1, .base_sequence = -1 },
            };

            poses_are_as_v3("npc", id, body, v3, poses, 5);
        }
        else
            ToriDraw_ModelFree(v3);
        Scene_UnlockAsset(R.scene, body);

        if( type->heads_count == 0 )
            continue;
        Recipe_NpcHead(&recipe, type, NULL);
        body = Scene_LockRecipe(R.scene, &recipe);
        settle();
        {
            int const v3_id = UITreeSceneBridge_EnsureNpcHead(&R.bridge, id);

            is_as_v3(
                "head of npc",
                id,
                body,
                v3_id > 0 ? ToriDraw_ModelRead(ToriDraw_SceneModelGet(R.v3, v3_id)) : NULL);
            heads += v3_id > 0;
        }
        Scene_UnlockAsset(R.scene, body);
    }
    CHECK(with_model > 0);
    CHECK(heads > 0);
    say_longest("npcs", with_model, &longest);
    printf(
        "bodies: %d heads of npcs as v3 has them; the largest npc has %d vertices\n", heads, most);
}

/* Tinted and faded (v3's own sums), stirring or not; and then as it was. No recording here has a
 * tint. */
static void
test_colours(void)
{
    static struct SceneRecipe recipe;
    struct SceneTint const tint = { .hue = 3, .saturation = 6, .lightness = 60, .weight = 90 };
    int tinted = 0;
    int spared = 0;

    for( int id = g_first; id < NPCS; id += step_of(150) )
    {
        struct ToriRS_Npctype const* const type = Configs_Npc(R.configs, id);
        struct ScenePose const poses[] = {
            { .action_sequence = -1, .base_sequence = type->readyanim, .tint = tint, .fade = 100 },
            { .action_sequence = -1, .base_sequence = -1, .tint = tint },
            { .action_sequence = -1, .base_sequence = -1, .fade = 100 },
            { .action_sequence = -1, .base_sequence = type->readyanim },
        };
        struct ToriDraw_Model const* body;
        SceneId at;

        Recipe_Npc(&recipe, type, NULL, R.features, false);
        at = Scene_LockRecipe(R.scene, &recipe);
        settle();
        body = Scene_GetAsset(R.scene, at) ? ToriDraw_ModelRead(Scene_GetAsset(R.scene, at)->model)
                                           : NULL;
        for( int i = 0; body && body->face_count > 0 && i < 4; i++ )
        {
            struct ToriDraw_Model const* const m = show(g_moving, &g_thing, at, &poses[i]);
            bool const dyed = poses[i].tint.weight > 0;

            for( int f = 0; f < body->face_count; f++ )
            {
                int const flat = body->face_colors_c[f] == TORIDRAWHSL16_FLAT;
                int const skip = !dyed || body->face_colors_c[f] == TORIDRAWHSL16_HIDDEN ||
                                 (body->face_textures && body->face_textures[f] != -1);
                int const a = WorldEntityTint_Hsl16(body->face_colors_a[f], 3, 6, 60, 90);
                int const b = WorldEntityTint_Hsl16(body->face_colors_b[f], 3, 6, 60, 90);

                CHECK(m->face_colors_a[f] == (skip ? body->face_colors_a[f] : a));
                CHECK(m->face_colors_b[f] == (skip || flat ? body->face_colors_b[f] : b));
                CHECK((m->face_colors_c[f] == TORIDRAWHSL16_FLAT) == flat);
                if( poses[i].fade && poses[i].base_sequence < 0 )
                    CHECK(
                        m->face_alphas[f] ==
                        (alphaint_t)WorldEntityTransparency_Face(
                            body->face_alphas ? body->face_alphas[f] : 0, 100));
                tinted += !skip;
                spared += dyed && skip;
            }
        }
        Scene_UnlockAsset(R.scene, at);
    }
    CHECK(tinted > 1000);
    CHECK(spared > 0);
    printf(
        "bodies: %d faces tinted and faded as v3 does it, %d have their own colour\n",
        tinted,
        spared);
}

/* What a server may change of an npc: made up, for the recordings here have none. */
static void
test_changed_npcs(void)
{
    static struct SceneRecipe recipe;
    static struct SceneRecipe plain;
    int models[] = { 1000, 2500, 3003 };
    int colours[] = { 926, 0, 5012, 12 };
    int textures[] = { 3 };
    struct WorldNpcOverride const changes[] = {
        { .active = true, .models_sent = true, .models = models, .model_count = 3 },
        { .active = true,
         .recolours = colours,
         .recolour_count = 4,
         .retextures = textures,
         .retexture_count = 1 },
        { .active = true, .has_recolour_all = true, .recolour_all = 926 },
        { .active = true,
         .has_recolour_all = true,
         .recolour_all = 65535,
         .recolours = colours,
         .recolour_count = 1 },
        { .active = true, .models_sent = true },
    };
    int compared = 0;

    for( int id = 1; id < 3000; id += 97 )
        for( size_t i = 0; i < sizeof(changes) / sizeof(changes[0]); i++ )
        {
            struct ToriRS_Npctype const* const type = Configs_Npc(R.configs, id);
            struct ToriDraw_Model* v3;
            SceneId body;

            Recipe_Npc(&recipe, type, &changes[i], R.features, false);
            body = Scene_LockRecipe(R.scene, &recipe);
            settle();
            v3 = v3_npc(type, &changes[i]);
            is_as_v3("changed npc", id, body, v3);
            ToriDraw_ModelFree(v3);
            Scene_UnlockAsset(R.scene, body);
            compared++;
        }
    /* One that changes nothing has the type's own body. */
    {
        SceneId ids[2];

        Recipe_Npc(
            &recipe,
            Configs_Npc(R.configs, 1),
            &(struct WorldNpcOverride){ .active = true },
            R.features,
            false);
        Recipe_Npc(&plain, Configs_Npc(R.configs, 1), NULL, R.features, false);
        ids[0] = Scene_LockRecipe(R.scene, &recipe);
        ids[1] = Scene_LockRecipe(R.scene, &plain);
        CHECK(ids[0] == ids[1]);
        Scene_UnlockAsset(R.scene, ids[0]);
        Scene_UnlockAsset(R.scene, ids[1]);
    }
    /* A player's body on an npc: kits are id + 256, objs id + 2048. */
    {
        int look[] = { 2048 + 1155, 0, 256 + 9, 100 };
        int const kits[7] = { 0, 10, 18, 26, 33, 36, 42 };
        struct WorldNpcOverride as = {
            .active = true,
            .player = true,
            .models_sent = true,
            .models = look,
            .model_count = 4,
        };
        int slots[12];
        int worn_colours[5];

        Recipe_ResolveNpcAppearance(&as, kits, slots, worn_colours);
        CHECK(slots[0] == Appearance_PackObj(1155));
        CHECK(slots[1] == 0);
        CHECK(slots[2] == Appearance_PackKit(9));
        CHECK(slots[3] == 0);
        as.models_sent = false;
        Recipe_ResolveNpcAppearance(&as, kits, slots, worn_colours);
        CHECK(slots[8] == Appearance_PackKit(0));
        CHECK(slots[11] == Appearance_PackKit(10));
        CHECK(slots[10] == Appearance_PackKit(42));
    }
    printf("bodies: %d npcs changed by the server as v3 has them\n", compared);
}

/* ---- items ---- */

static void
test_objs(void)
{
    static struct SceneRecipe recipe;
    struct Longest longest = { 0 };
    int with_model = 0;
    int notes = 0;
    int textured = 0;

    for( int id = g_first; id < OBJS; id += step_of(9) )
    {
        int const counted = Recipe_GetStackedObj(Configs_Obj(R.configs, id), id % 3 ? 1 : 100000);
        struct ToriRS_Objtype const* const obj = Configs_Obj(R.configs, counted);
        bool const note = obj->inventory_model_id <= 0 && obj->cert_template > 0;
        struct ToriRS_Objtype const* const paper =
            note ? Configs_Obj(R.configs, obj->cert_template) : NULL;
        struct ToriRS_Objtype const* const shape = note ? paper : obj;

        for( int custom = 0; custom < (id % 5 == 0 ? 2 : 1); custom++ )
        {
            struct WorldEntity_ObjStack const stack = {
                .customised = true,
                .custom_model = id % 2 ? 2500 : -1,
                .custom_tint = id % 4 ? -1 : 926,
                .custom_recol_mask = 5,
                .custom_recol = { 12, 13, 14 },
                .custom_retex_mask = 1,
                .custom_retex = { 3 },
            };
            struct ToriDraw_Model* v3;
            SceneId body;

            Recipe_GroundObj(&recipe, obj, paper, custom ? &stack : NULL);
            body = timed(&recipe, id, &longest);
            v3 = v3_ground_obj(obj, shape, custom ? &stack : NULL);
            if( v3 )
                is_as_v3("obj on the ground", id, body, v3);
            else
                CHECK(!body_of(body) || body_of(body)->vertex_count == 0);
            with_model += v3 != NULL;
            notes += v3 && note;
            textured += v3 && obj->retexture_count > 0 && !custom;
            ToriDraw_ModelFree(v3);
            Scene_UnlockAsset(R.scene, body);
        }
    }
    CHECK(with_model > 0);
    CHECK(notes > 0);
    say_longest("objs on the ground", with_model, &longest);
    printf(
        "bodies: %d of them are notes; %d name other textures, which v3 leaves as they are\n",
        notes,
        textured);
}

/* On a component. */
static void
test_shown_objs(void)
{
    static struct SceneRecipe recipe;
    struct Longest longest = { 0 };
    int with_model = 0;
    int resized = 0;

    for( int id = g_first; id < OBJS; id += step_of(9) )
    {
        struct ToriRS_Objtype const* const obj = Configs_Obj(R.configs, id);
        SceneId body;
        int v3;

        if( obj->inventory_model_id <= 0 )
            continue;
        Recipe_ObjModel(&recipe, obj);
        body = timed(&recipe, id, &longest);
        v3 = UITreeSceneBridge_EnsureObjModel(&R.bridge, id);
        is_as_v3(
            "obj on a component",
            id,
            body,
            v3 < 0 ? NULL : ToriDraw_SceneModelGet(R.v3, v3).u.model.model);
        with_model += v3 >= 0;
        resized +=
            v3 >= 0 && (obj->resize_x != 128 || obj->resize_y != 128 || obj->resize_z != 128);
        Scene_UnlockAsset(R.scene, body);
    }
    CHECK(with_model > 0);
    CHECK(resized > 0);
    say_longest("objs on components", with_model, &longest);
    printf("bodies: %d of them have a size of their own\n", resized);
}

static struct ToriDraw_Sprite const*
v3_icon(
    int id,
    int count,
    enum SceneIconBorder border)
{
    int const at =
        border == SCENE_ICON_PLAIN    ? UITreeSceneBridge_EnsureObjIconPlain(&R.bridge, id, count)
        : border == SCENE_ICON_SHADOW ? UITreeSceneBridge_EnsureObjIcon(&R.bridge, id, count)
        : border == SCENE_ICON_WHITE
            ? UITreeSceneBridge_EnsureObjIconSelected(&R.bridge, id, count)
            : UITreeSceneBridge_EnsureObjIconBordered(&R.bridge, id, count);
    int frames;

    return at > 0 ? ToriDraw_SceneSpriteGet(R.v3, at, &frames)[0] : NULL;
}

/* v3's software renderer draws such a one with what the model before left behind: it works out
 * where a texture lies only if ToriDraw_ModelHasTextures, which asks for texture coordinates of the
 * model's own. These have textures and none: so the same icon is another one each time, in v3
 * too. */
static bool
is_drawn_by_chance(struct ToriRS_Objtype const* obj)
{
    struct ToriRS_Model const* const model =
        CacheProvider_ModelGet(R.provider, obj->inventory_model_id);

    for( int i = 0;
         model->textured_face_count == 0 && model->face_textures && i < model->face_count;
         i++ )
        if( model->face_textures[i] >= 0 )
            return true;
    return false;
}

static void
test_icons(void)
{
    static struct SceneRecipe recipe;
    struct Longest longest = { 0 };
    int drawn = 0;
    int notes = 0;
    int textured = 0;
    int by_chance = 0;

    for( int id = g_first, at = 0; id < OBJS; id += step_of(17), at++ )
    {
        enum SceneIconBorder const border = (enum SceneIconBorder)(at % 4);
        int const count = id % 3 ? 1 : 100000;
        struct ToriRS_Objtype const* obj =
            Configs_Obj(R.configs, Recipe_GetStackedObj(Configs_Obj(R.configs, id), count));
        struct ToriRS_Objtype const* paper = NULL;
        struct ToriDraw_Sprite const* ours = NULL;
        struct ToriDraw_Sprite const* v3;
        SceneId body = 0;

        if( obj->inventory_model_id <= 0 && obj->placeholder_template >= 0 &&
            obj->placeholder_link >= 0 )
            obj = Configs_Obj(R.configs, obj->placeholder_link);
        if( obj->inventory_model_id <= 0 && obj->cert_template > 0 )
        {
            paper = Configs_Obj(R.configs, obj->cert_template);
            obj = Configs_Obj(
                R.configs, Recipe_GetStackedObj(Configs_Obj(R.configs, obj->cert_link), 10));
        }
        if( Recipe_ObjIcon(&recipe, obj, paper, border) )
        {
            body = timed(&recipe, id, &longest);
            CHECK(
                !Scene_GetAsset(R.scene, body) || Scene_GetAsset(R.scene, body)->sprite.count == 1);
            ours = Scene_GetAsset(R.scene, body) ? Scene_GetAsset(R.scene, body)->sprite.frames[0]
                                                 : NULL;
        }
        v3 = v3_icon(id, count, border);
        CHECK(!v3 == !ours);
        if( v3 && is_drawn_by_chance(obj) )
        {
            by_chance++;
            Scene_UnlockAsset(R.scene, body);
            continue;
        }
        if( v3 && (ours->width != v3->width || ours->height != v3->height ||
                   memcmp(
                       ours->pixels_argb,
                       v3->pixels_argb,
                       (size_t)ours->width * (size_t)ours->height * 4) != 0) )
        {
            printf(
                "FAIL the icon of obj %d (count %d, border %d) is not as v3 has it\n",
                id,
                count,
                (int)border);
            exit(1);
        }
        drawn += v3 != NULL;
        notes += v3 && paper;
        textured +=
            v3 &&
            CacheProvider_ModelGet(R.provider, obj->inventory_model_id)->face_textures != NULL;
        if( body )
            Scene_UnlockAsset(R.scene, body);
    }
    CHECK(drawn > 0);
    CHECK(notes > 0);
    say_longest("icons", drawn, &longest);
    printf(
        "bodies: %d of them are of notes, %d have textures; %d more v3 draws by chance\n",
        notes,
        textured,
        by_chance);
}

/* ---- graphics ---- */

static void
test_spotanims(void)
{
    static struct SceneRecipe recipe;
    struct Longest longest = { 0 };
    int with_model = 0;

    for( int id = g_first, at = 0; id < SPOTANIMS; id += step_of(3), at++ )
    {
        struct ToriRS_Spotanimtype const* const type = Configs_Spotanim(R.configs, id);
        struct ToriDraw_Model* v3;
        SceneId body;

        Recipe_Spotanim(&recipe, type);
        body = timed(&recipe, id, &longest);
        v3 = app_world_build_spotanim_model(type);
        if( v3 )
        {
            struct ScenePose const poses[] = {
                { .action_sequence = -1, .base_sequence = type->seq },
                { .action_sequence = -1, .base_sequence = type->seq, .base_frame = 4 },
                { .action_sequence = -1, .base_sequence = type->seq, .base_frame = 9 },
            };

            is_as_v3("graphic", id, body, v3);
            poses_are_as_v3("graphic", id, body, v3, poses, g_step || at % 5 == 0 ? 3 : 0);
            with_model++;
        }
        Scene_UnlockAsset(R.scene, body);
    }
    CHECK(with_model > 0);
    say_longest("graphics", with_model, &longest);
}

/* ---- players ---- */

static char const* const k_recordings[] = { "idx4683.bin", "idx4708.bin", "idx4732.bin",
                                            "idx4684.bin", "idx4752.bin", "idx4696.bin",
                                            "idx4737.bin", "idx4694.bin" };
enum
{
    RECORDINGS = sizeof(k_recordings) / sizeof(k_recordings[0]),
    DRESSED = 4096
};

static struct PktPlayerAppearance g_dressed[DRESSED];
static int g_dressed_count;
static int g_recordings;

static void
dress(struct PktPlayerAppearance const* a)
{
    for( int i = 0; i < g_dressed_count; i++ )
        if( memcmp(g_dressed[i].slots, a->slots, sizeof(a->slots)) == 0 &&
            g_dressed[i].gender == a->gender &&
            memcmp(g_dressed[i].colors, a->colors, sizeof(a->colors)) == 0 &&
            g_dressed[i].npc_id == a->npc_id )
            return;
    CHECK(g_dressed_count < DRESSED);
    g_dressed[g_dressed_count++] = *a;
}

static void
dress_all(
    struct GameProtoRevTable const* rev,
    struct EntityInfoScratch* scratch,
    uint8_t const* data,
    int length)
{
    struct EntityInfoReader const reader = { .read = rev->player_info_read,
                                             .state_size = rev->player_info_state_size,
                                             .state_save = rev->player_info_state_save,
                                             .state_load = rev->player_info_state_load };
    struct RsprotInfoList list = { 0 };
    int count;

    EntityInfoScratch_Borrow(&scratch->player, &list);
    count = EntityInfoScratch_Read(&scratch->player, &list, &reader, data, length);
    for( int i = 0; i < count; i++ )
    {
        struct PktPlayerAppearance a;

        CHECK(list.ops[i].kind != RSPROT_OP_STOP);
        if( list.ops[i].kind != RSPROT_OP_APPEARANCE )
            continue;
        PktPlayerAppearance_Init(&a);
        CHECK(rev->appearance_decode(
            list.ops[i].appearance.appearance, (int)list.ops[i].appearance.len, &a));
        dress(&a);
    }
    EntityInfoScratch_Release(&scratch->player, &list);
}

/* Every appearance that the recording has. False: there is no such file here. */
static bool
read_recording(char const* file)
{
    static struct RevPacket packet;
    struct EntityInfoScratch scratch = { 0 };
    struct RsproxRecording rec;
    struct GameProtoRevTable const* rev;
    char err[256];
    char path[512];

    snprintf(path, sizeof(path), "%s/.rsprox-index-cache/bin/%s", getenv("HOME"), file);
    if( RsproxRecording_OpenFile(&rec, path, err, sizeof(err)) != 0 )
        return false;
    rev = RsproxRecording_Rev(&rec);
    CHECK(RsproxRecording_Index(&rec, rev, err, sizeof(err)) == 0);
    rev->player_info_set_local(rec.local_player_index);
    for( int f = 0; f < rec.frame_count; f++ )
    {
        struct RsproxRecordingFrame const* const at = &rec.frames[f];
        int name;

        CHECK(at->opcode != RSPROX_RECORDING_RECONNECT);
        if( at->opcode == RSPROX_RECORDING_PACKET_GROUP_END )
            continue;
        name = rev->packetin_code(at->opcode);
        if( name == PKT_NAME_REBUILD_NORMAL )
        {
            /* The first says where everybody is; to parse it is to note it. */
            memset(&packet, 0, sizeof(packet));
            (void)rev->parse_wire(rev, at->opcode, rec.data + at->offset, (int)at->length, &packet);
            gameproto_free(&packet);
        }
        if( name == PKT_NAME_PLAYER_INFO )
            dress_all(rev, &scratch, rec.data + at->offset, (int)at->length);
    }
    EntityInfoScratch_Free(&scratch);
    RsproxRecording_Free(&rec);
    return true;
}

static void
read_recordings(void)
{
    if( g_dressed_count )
        return;
    for( int i = 0; i < RECORDINGS; i++ )
        if( read_recording(k_recordings[i]) )
            g_recordings++;
        else
            printf("bodies: SKIPPED %s, it is not here\n", k_recordings[i]);
}

/* Sequences that leave room for the walk: classic ones by a list, skeletal ones by a mask. */
static int
blending(
    bool skeletal,
    int out[],
    int most)
{
    int count = 0;

    for( int id = 1; id < SEQUENCES && count < most; id++ )
    {
        struct RSCache_Dat2ConfigSequence const* const record = Configs_Seq(R.configs, id)->record;

        if( skeletal ? record->anim_maya_masks != NULL && record->anim_maya_id > 0
                     : record->interleave_leave != NULL && record->frame_count > 0 )
            out[count++] = id;
    }
    return count;
}

/* A skeletal sequence, not masked, on the bones of `action`; -1: none was found. Few rigs have such
 * an action. */
static int
walk_on_the_bones_of(int action)
{
    struct ToriDraw_Animation const* a;

    v3_sequence(action);
    a = ToriDraw_SceneAnimationGet(R.v3, action);
    for( int id = action - 40 > 0 ? action - 40 : 1; a->skeletal && id < action + 40; id++ )
    {
        struct RSCache_Dat2ConfigSequence const* const record = Configs_Seq(R.configs, id)->record;
        struct ToriDraw_Animation const* walk;

        if( id == action || record->anim_maya_id <= 0 || record->anim_maya_masks )
            continue;
        v3_sequence(id);
        walk = ToriDraw_SceneAnimationGet(R.v3, id);
        if( walk && walk->skeletal && ToriDraw_SkeletalAnimSharesRig(a->skeletal, walk->skeletal) )
            return id;
    }
    return -1;
}

/* One skeletal sequence under another, on the first npc here whose model has a skin: bones are
 * numbers. */
static void
test_masks(void)
{
    static struct SceneRecipe recipe;
    static int actions[SEQUENCES];
    int const count = blending(true, actions, SEQUENCES);
    struct ToriRS_Npctype const* type;
    SceneId body = 0;
    int tried = 0;

    for( int id = 13000; !body || ToriDraw_ModelColdRead(body_of(body))->animaya_vertex_count == 0;
         id++ )
    {
        if( body )
            Scene_UnlockAsset(R.scene, body);
        type = Configs_Npc(R.configs, id);
        Recipe_Npc(&recipe, type, NULL, R.features, false);
        body = Scene_LockRecipe(R.scene, &recipe);
        settle();
        CHECK(id < NPCS);
    }
    for( int i = g_first; i < count; i += step_of(count / 60 + 1) )
    {
        int const walk = walk_on_the_bones_of(actions[i]);
        struct ScenePose const poses[] = {
            { .action_sequence = actions[i],
             .action_frame = 3,
             .base_sequence = walk,
             .base_frame = 5,
             .base_is_walk = true },
            { .action_sequence = actions[i],
             .action_frame = 9,
             .base_sequence = walk,
             .base_frame = 2,
             .base_is_walk = true },
            { .action_sequence = actions[i],
             .action_frame = 9,
             .base_sequence = walk,
             .base_frame = 2 },
        };
        struct ToriDraw_Model* v3;

        if( walk < 0 )
            continue;
        v3 = v3_npc(type, NULL);
        poses_are_as_v3("masked", i, body, v3, poses, 3);
        tried++;
    }
    printf(
        "bodies: %d of the %d masked sequences played over another on their bones\n", tried, count);
    CHECK(tried > 0);
    Scene_UnlockAsset(R.scene, body);
}

static void
player_as_npc(int npc_id)
{
    static struct SceneRecipe recipe;
    struct ToriRS_Npctype const* const type = Configs_Npc(R.configs, npc_id);
    struct ToriDraw_Model* v3;
    SceneId body;

    Recipe_Npc(&recipe, type, NULL, R.features, true);
    body = Scene_LockRecipe(R.scene, &recipe);
    settle();
    v3 = v3_npc(type, NULL);
    v3->flags |= TORIDRAW_MODEL_FLAG_ZBUF_OSRS_TWO_PASS;
    is_as_v3("player as npc", npc_id, body, v3);
    ToriDraw_ModelFree(v3);
    Scene_UnlockAsset(R.scene, body);
}

/* UITreeSceneBridge_EnsurePlayerHead */
static void
player_head(
    struct PktPlayerAppearance const* a,
    int i)
{
    static struct SceneRecipe recipe;
    struct ToriDraw_Model* v3;
    SceneId body;

    Recipe_PlayerHead(
        &recipe, R.configs, R.colour_counts, a->slots, a->colors, a->gender, R.features);
    body = Scene_LockRecipe(R.scene, &recipe);
    settle();
    v3 = PlayerHeadModel_BuildFromAppearance(R.provider, a->slots, a->colors, a->gender);
    if( v3 )
    {
        CHECK(R.features->player_head_light_ambient == 0); /* the other arm is xrsps's */
        ToriDraw_LightModelScene(ToriDraw_ModelHandleOwned(v3), 0, 0);
        is_as_v3("head of player", i, body, v3);
        ToriDraw_ModelFree(v3);
    }
    Scene_UnlockAsset(R.scene, body);
}

/* Every colour of each part, and one below and one above: those change nothing. v3's builder has
 * its tables for itself. */
static void
test_design_colours(void)
{
    static struct SceneRecipe recipe;
    /* Hair, jaw, torso, arms, hands, legs and feet of a man and of a woman. */
    static int const kits[2][7] = {
        { 0,  10, 18, 26, 33, 36, 42 },
        { 45, -1, 56, 61, 67, 70, 79 }
    };
    int compared = 0;

    for( int gender = 0; gender < 2; gender++ )
        for( int part = 0; part < 5; part++ )
            for( int colour = -1; colour <= PlayerModel_DesignColourCount(R.provider, part);
                 colour++ )
            {
                struct PktPlayerAppearance a = { .gender = gender };
                struct ToriDraw_Model* v3;
                SceneId body;

                for( int i = 0; i < 7; i++ )
                    if( kits[gender][i] >= 0 )
                    {
                        (void)Configs_Idk(R.configs, kits[gender][i]);
                        a.slots[PlayerModel_DesignPartWearpos(i)] =
                            Appearance_PackKit(kits[gender][i]);
                    }
                a.colors[part] = colour;
                Recipe_Player(&recipe, R.configs, R.colour_counts, a.slots, a.colors, gender);
                body = Scene_LockRecipe(R.scene, &recipe);
                settle();
                v3 = PlayerModel_BuildFromAppearance(R.provider, a.slots, a.colors, gender);
                CHECK(v3);
                v3->flags |= TORIDRAW_MODEL_FLAG_ZBUF_OSRS_TWO_PASS;
                is_as_v3("colour of a player", part * 100 + colour, body, v3);
                ToriDraw_ModelFree(v3);
                Scene_UnlockAsset(R.scene, body);
                player_head(&a, part * 100 + colour);
                compared++;
            }
    printf("bodies: %d colours of players as v3 has them\n", compared);
}

/* The most that a player can wear fits into a recipe; and one who wears nothing has an empty
 * model. */
static void
test_recipe_limits(void)
{
    int most = 0;
    static struct SceneRecipe recipe;
    int const nothing[12] = { 0 };
    int const colours[5] = { 0 };
    SceneId body;

    for( int id = 0; id < OBJS; id++ )
        if( Configs_Obj(R.configs, id)->manwear >= 0 &&
            Configs_Obj(R.configs, id)->recolor_count > most )
            most = Configs_Obj(R.configs, id)->recolor_count;
    CHECK(16 * (2 + 3 * most) + 40 <= SCENE_RECIPE_WORDS);
    printf("bodies: a worn obj changes at most %d colours\n", most);
    Recipe_PlayerHead(&recipe, R.configs, R.colour_counts, nothing, colours, 0, R.features);
    CHECK(recipe.count == 0);
    Recipe_Player(&recipe, R.configs, R.colour_counts, nothing, colours, 0);
    CHECK(recipe.count == 0);
    body = Scene_LockRecipe(R.scene, &recipe);
    settle();
    CHECK(body_of(body));
    CHECK(body_of(body)->vertex_count == 0);
    Scene_UnlockAsset(R.scene, body);
}

static void
test_players(void)
{
    static struct SceneRecipe recipe;
    static int classic[SEQUENCES];
    static int skeletal[SEQUENCES];
    struct Longest longest = { 0 };
    int const classics = blending(false, classic, SEQUENCES);
    int const skeletals = blending(true, skeletal, SEQUENCES);
    int bodies = 0;
    int as_npcs = 0;

    CHECK(classics > 0);
    CHECK(skeletals > 0);
    read_recordings();
    for( int i = g_first; i < g_dressed_count; i += step_of(1) )
    {
        struct PktPlayerAppearance const* const a = &g_dressed[i];
        struct ToriDraw_Model* v3;
        SceneId body;

        if( a->npc_id >= 0 )
        {
            player_as_npc(a->npc_id);
            as_npcs++;
            continue;
        }
        Recipe_Player(&recipe, R.configs, R.colour_counts, a->slots, a->colors, a->gender);
        body = timed(&recipe, i, &longest);
        v3 = PlayerModel_BuildFromAppearance(R.provider, a->slots, a->colors, a->gender);
        if( v3 )
        {
            struct ScenePose poses[8] = {
                { .action_sequence = -1, .base_sequence = a->readyanim, .base_frame = 2 },
                { .action_sequence = -1,
                 .base_sequence = a->walkanim,
                 .base_frame = 5,
                 .base_is_walk = true },
                { .action_sequence = -1,
                 .base_sequence = a->runanim,
                 .base_frame = 1,
                 .base_is_walk = true },
            };

            for( int k = 0; k < 5; k++ )
                poses[3 + k] = (struct ScenePose){
                    .action_sequence = k < 3 ? classic[(i * 3 + k) * 7 % classics]
                                             : skeletal[(i * 2 + k) * 11 % skeletals],
                    .action_frame = 1 + k * 2,
                    .base_sequence = a->walkanim,
                    .base_frame = 1 + i % 5,
                    .base_is_walk = true,
                };
            v3->flags |= TORIDRAW_MODEL_FLAG_ZBUF_OSRS_TWO_PASS;
            is_as_v3("player", i, body, v3);
            poses_are_as_v3("player", i, body, v3, poses, i % (g_step ? 1 : 4) == 0 ? 8 : 0);
            bodies++;
        }
        Scene_UnlockAsset(R.scene, body);
        player_head(a, i);
    }
    if( g_dressed_count == 0 )
        return;
    CHECK(bodies > 0);
    say_longest("players and their heads", bodies, &longest);
    printf(
        "bodies: they are all that %d recordings have; %d more are drawn as an npc\n",
        g_recordings,
        as_npcs);
}

/* ---- locs ---- */

/* The map round Lumbridge, for its slopes: v3's builder makes it, and puts the locs on it. */
enum
{
    MAP_SQUARE = 50,
    MAP_ZONE = 404,
    MAP_TILES = 104
};

struct MapLoad
{
    struct ToriRS_Task task;
    struct pt pt;
    struct StoreRead read;
    int at;
};

static enum ToriRS_TaskStep
map_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct MapLoad* const self = (struct MapLoad*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_STORE_LISTING(self, R.provider, &self->read, RSCACHE_DAT2_TABLE_MAPS);
    dat2_buildcache_reference_table_add(
        (struct Dat2BuildCache*)R.provider,
        RSCACHE_DAT2_TABLE_MAPS,
        StoreRead_TakeListing(&self->read));
    StoreRead_End(&self->read);
    for( ; self->at < 9; self->at++ )
        TASK_AWAIT_TASK_IF(
            self,
            AssetCache_LoadTask(
                R.provider,
                AssetKey_Make(
                    ASSET_KIND_MAP_TERRAIN,
                    CacheProvider_MapId(
                        MAP_SQUARE - 1 + self->at / 3, MAP_SQUARE - 1 + self->at % 3),
                    0),
                NULL));
    PT_END(&self->pt);
}

static void
plain_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Process(), task);
}

static struct ToriRS_TaskVTable const k_map = { .step = map_step, .free = plain_free };

static struct ToriRS_Location*
read_loc(
    void* user,
    int id)
{
    return CacheProvider_LocationGet(R.provider, id);
}
static struct ToriRS_MapTerrain*
read_terrain(
    void* user,
    int id)
{
    return CacheProvider_MapTerrainGet(R.provider, id);
}
static struct ToriRS_MapLocs*
read_no_locs(
    void* user,
    int id)
{
    return NULL;
}
static struct ToriRS_Flotype*
read_overlay(
    void* user,
    int id)
{
    return CacheProvider_FlotypeGet(R.provider, id);
}
static struct ToriRS_Flotype*
read_underlay(
    void* user,
    int id)
{
    return CacheProvider_UnderlayGet(R.provider, id);
}
static struct ToriRS_Texture*
read_texture(
    void* user,
    int id)
{
    return CacheProvider_TextureGet(R.provider, id);
}
static bool
read_texture_is_sd(
    void* user,
    int id)
{
    return CacheProvider_TextureIsSd(R.provider, id);
}
static struct ToriRS_Model*
read_model(
    void* user,
    int id)
{
    return CacheProvider_ModelGet(R.provider, id);
}
static struct ModelFacts**
read_facts(void* user)
{
    return &R.facts;
}
static struct RSCache const*
read_profile(void* user)
{
    return CacheProvider_Profile(R.provider);
}

static struct WorldAssetSourceOps const k_reads = {
    .location = read_loc,
    .map_terrain = read_terrain,
    .map_scenery = read_no_locs,
    .flotype = read_overlay,
    .underlay = read_underlay,
    .texture = read_texture,
    .texture_is_sd = read_texture_is_sd,
    .model = read_model,
    .model_facts = read_facts,
    .profile = read_profile,
};

static int
one_unit(void* user)
{
    return 1;
}

static void
map_open(void)
{
    struct WorldAssetSource const source = { &k_reads, NULL };
    struct MapLoad* const task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));

    task->task.vtable = &k_map;
    strcpy(task->task.name, "MapLoad");
    PT_INIT(&task->pt);
    run(&task->task);
    R.world = World_New();
    R.builder = WorldBuilder_NewWithSource(R.world, &source, R.v3, &R.varps);
    WorldBuilder_BuildBeginCenterzone(R.builder, MAP_ZONE, MAP_ZONE, MAP_TILES);
    while( !WorldBuilder_BuildStep(R.builder, one_unit, NULL) )
        ;
    WorldBuilder_BuildEnd(R.builder);
    World_SetLoadComplete(R.world, true);
}

static void
map_close(void)
{
    WorldBuilder_Free(R.builder);
    World_Free(R.world);
    ModelFacts_Free(R.facts);
}

/* Of some tiles, chosen by `by`, the one where the ground changes the most. */
static void
steepest(
    int by,
    int* out_x,
    int* out_z)
{
    struct Heightmap* const h = R.world->heightmap;
    int most = -1;

    for( int i = 0; i < 40; i++ )
    {
        int const x = 12 + (by * 37 + i * 11) % 80;
        int const z = 12 + (by * 53 + i * 29) % 80;
        int const at = heightmap_get_interpolated(h, x * 128, z * 128, 0);
        int const rise = abs(at - heightmap_get_interpolated(h, x * 128 + 256, z * 128, 0)) +
                         abs(at - heightmap_get_interpolated(h, x * 128, z * 128 + 256, 0));

        if( rise > most )
        {
            most = rise;
            *out_x = x;
            *out_z = z;
        }
    }
}

struct LocCounts
{
    int placed;
    int by_shape[23];
    int on_ground;
    int moving;
};

/* What stands there now, a half of it, against v3's element. */
static void
half_is_as_v3(
    struct WorldEntity_Scenery const* loc,
    struct ToriRS_Location const* type,
    SceneId body,
    int yaw,
    bool posed,
    struct LocCounts* n)
{
    struct ToriDraw_SceneElement* const el = ToriDraw_SceneElementGet(R.v3, loc->element_id);
    bool const plays = el->animation != NULL;
    struct SceneGround const ground = {
        .heights = R.world->heightmap->heights,
        .above =
            R.world->heightmap->heights + R.world->heightmap->size_x * R.world->heightmap->size_z,
        .size_x = R.world->heightmap->size_x,
        .size_z = R.world->heightmap->size_z,
        .type = type->contour_ground_type,
        .param = type->contour_ground_param,
        .x = el->world_position.x,
        .y = el->world_position.y,
        .z = el->world_position.z,
    };
    /* v3 poses one that follows the ground as if there were none. */
    struct ScenePose pose = { .action_sequence = -1,
                              .base_sequence = -1,
                              .ground = ground.type && !plays ? &ground : NULL };
    SceneId thing = 0;

    CHECK(el->world_position.yaw == yaw);
    for( int at = ground.type && plays ? 1 : 0; at < (plays && posed ? 4 : 1); at++ )
    {
        char const* differs;

        if( at > 0 )
        {
            pose.base_sequence = type->seq_id;
            pose.base_frame = (at * 2 - 1) % el->animation->frame_count;
            ToriDraw_SceneElementApplyAnimation(R.v3, loc->element_id, true, pose.base_frame);
            g_poses.all++;
            g_poses.skeletal += el->is_skeletal;
        }
        differs = model_differs(show(g_moving, &thing, body, &pose), ToriDraw_ModelRead(el->model));
        if( differs )
        {
            printf(
                "FAIL loc %d, shape %d, angle %d, frame %d is not as v3 has it: %s\n",
                type->id,
                loc->shape,
                loc->angle,
                pose.base_frame,
                differs);
            exit(1);
        }
    }
    if( thing )
        Scene_RemoveInstance(R.scene, thing);
    n->placed++;
    n->by_shape[loc->shape]++;
    n->on_ground += pose.ground != NULL;
    n->moving += plays;
}

/* One loc at one shape and angle, as WorldBuilder_ApplyLocChange puts it down. */
static void
one_loc(
    struct ToriRS_Location const* type,
    int shape,
    int angle,
    bool posed,
    struct Longest* longest,
    struct LocCounts* n)
{
    static struct SceneRecipe recipe;
    struct World_EntityPool* const pool = &R.world->entities.scenery;
    int const halves = shape == 2 || shape == 8 ? 2 : 1;
    SceneId bodies[2] = { 0 };
    int yaws[2];
    int half = 0;
    int x;
    int z;

    for( int i = 0; i < halves; i++ )
        if( Recipe_Loc(&recipe, type, shape, angle, i, type->seq_id != -1, &yaws[i]) )
            bodies[i] = timed(&recipe, type->id, longest);
    v3_sequence(type->seq_id);
    steepest(type->id + angle, &x, &z);
    WorldBuilder_ApplyLocChange(R.builder, x, z, 0, type->id, shape, angle);
    for( int slot = 0; slot < pool->count; slot++ )
        if( World_EntityPoolIsActive(pool, slot) )
        {
            CHECK(half < halves);
            CHECK(bodies[half]);
            half_is_as_v3(World_EntityPoolAt(pool, slot), type, bodies[half], yaws[half], posed, n);
            half++;
        }
    /* Where v3 puts nothing there is nothing to be seen. */
    for( ; half < halves; half++ )
        CHECK(!bodies[half] || !body_of(bodies[half]) || body_of(bodies[half])->face_count == 0);
    for( int i = 0; i < halves; i++ )
        if( bodies[i] )
            Scene_UnlockAsset(R.scene, bodies[i]);
    WorldBuilder_ApplyLocChange(R.builder, x, z, 0, -1, shape, angle);
    World_EventsClear(R.world);
}

/* The shapes that a loc may stand in with the models that are listed under `shape`. */
static int
stands_as(
    int shape,
    int out[5])
{
    for( int i = 0; shape == 4 && i < 5; i++ )
        out[i] = 4 + i;
    if( shape == 4 )
        return 5;
    out[0] = shape;
    out[1] = 11;
    return shape == 10 ? 2 : 1;
}

static void
test_locs(void)
{
    struct Longest longest = { 0 };
    struct LocCounts n = { 0 };
    int types = 0;

    map_open();
    for( int id = g_first, at = 0; id < LOCS; id += step_of(31), at++ )
    {
        struct ToriRS_Location const* const type = Configs_Loc(R.configs, id);

        if( type->transform_count > 0 || !type->models )
            continue;
        types++;
        for( int i = 0; i < (type->shapes ? type->shapes_and_model_count : 1); i++ )
        {
            int as[5];
            int const count = stands_as(type->shapes ? type->shapes[i] : 10, as);

            for( int k = 0; k < count; k++ )
                for( int angle = 0; angle < 4; angle++ )
                    if( k == 0 || angle == (at + k) % 4 )
                        one_loc(type, as[k], angle, angle == at % 4, &longest, &n);
        }
    }
    say_longest("locs", n.placed, &longest);
    printf(
        "bodies: of %d types; %d follow the ground, %d move; by shape:",
        types,
        n.on_ground,
        n.moving);
    for( int i = 0; i < 23; i++ )
    {
        printf(" %d", n.by_shape[i]);
        CHECK(g_step || (i > 11 && i < 22) || n.by_shape[i] > 0);
    }
    printf("\n");
    CHECK(n.on_ground > 0);
    CHECK(n.moving > 0);
    map_close();
}

/* ---- how one lives ---- */

static void
test_life(void)
{
    enum
    {
        GOBLIN = 3029,
        GUARD = 3010
    };
    static struct SceneRecipe goblin;
    static struct SceneRecipe other;
    static struct SceneRecipe none;
    static struct SceneRecipe missing = {
        .count = 2, .words = { STEP_ADD_MODEL, 999999 }
    };
    struct ToriRS_Npctype const* const type = Configs_Npc(R.configs, GOBLIN);
    struct ScenePose const stands = { .action_sequence = -1, .base_sequence = type->readyanim };
    struct ScenePose const walks = { .action_sequence = -1,
                                     .base_sequence = type->walkanim,
                                     .base_is_walk = true };
    struct ScenePose const still = { .action_sequence = -1, .base_sequence = -1 };
    SceneId const moving = moving_group();
    SceneId ids[20];
    SceneId more;
    SceneId thing = 0;
    struct ToriDraw_Model const* model;

    Recipe_Npc(&goblin, type, NULL, R.features, false);
    Recipe_Npc(&other, Configs_Npc(R.configs, GUARD), NULL, R.features, false);
    CHECK(goblin.count > 0);
    CHECK(other.count > 0);

    /* Twenty of one kind are one, and are there before their models are. */
    for( int i = 0; i < 20; i++ )
    {
        ids[i] = Scene_LockRecipe(R.scene, &goblin);
        CHECK(ids[i] == ids[0]);
    }
    more = Scene_LockRecipe(R.scene, &other);
    CHECK(more != ids[0]);
    CHECK(!Scene_GetAsset(R.scene, ids[0]));
    settle();
    CHECK(body_of(ids[0]));
    CHECK(Scene_GetAsset(R.scene, ids[0])->posable_model.height > 0);
    CHECK(Scene_GetAsset(R.scene, ids[0])->posable_model.reach > 0);

    /* Nothing until its first sequence is here; then it stands. Its vertices are its own, its faces
     * are not. */
    CHECK(!Scene_ShowPosedModel(R.scene, moving, &thing, ids[0], &stands, &k_place));
    CHECK(thing);
    settle();
    model = Scene_ShowPosedModel(R.scene, moving, &thing, ids[0], &stands, &k_place);
    CHECK(model);
    CHECK(model->vertices_x != body_of(ids[0])->vertices_x);
    CHECK(model->face_indices_a == body_of(ids[0])->face_indices_a);
    /* The next one is on its way: it stays as it is. */
    CHECK(Scene_ShowPosedModel(R.scene, moving, &thing, ids[0], &walks, &k_place) == model);
    settle();

    /* All let it go: it stays as long as something shows it. One that does not move is shown as it
     * is. */
    for( int i = 0; i < 20; i++ )
        Scene_UnlockAsset(R.scene, ids[i]);
    CHECK(body_of(ids[0]));
    CHECK(Scene_ShowPosedModel(R.scene, moving, &thing, more, &still, &k_place) == body_of(more));

    /* An npc of which nothing is to be seen; and one that the cache has not. */
    ids[0] = Scene_LockRecipe(R.scene, &none);
    ids[1] = Scene_LockRecipe(R.scene, &missing);
    settle();
    CHECK(body_of(ids[0]));
    CHECK(body_of(ids[0])->face_count == 0);
    CHECK(!body_of(ids[1]));
    CHECK(Scene_ShowPosedModel(R.scene, moving, &thing, ids[0], &walks, &k_place)->face_count == 0);

    Scene_RemoveInstance(R.scene, thing);
    Scene_RemoveGroup(R.scene, moving);
    Scene_UnlockAsset(R.scene, ids[0]);
    Scene_UnlockAsset(R.scene, ids[1]);
    Scene_UnlockAsset(R.scene, more);
    printf("bodies: one lives as long as it is locked or shown\n");
}

/* ---- a crowd: a town with 30 kinds of npc ---- */

enum
{
    NPC_KINDS = 30,
    NPC_COUNT = 100,
    PLAYERS = 50,
    CROWD = NPC_COUNT + PLAYERS
};

struct Crowd
{
    SceneId bodies[CROWD];
    SceneId things[CROWD];
    struct ScenePose poses[CROWD];
};

static void
gather(struct Crowd* c)
{
    static struct SceneRecipe recipe;
    int npc = 0;
    int player = 0;

    for( int i = 0; i < NPC_KINDS; i++ )
    {
        struct ToriRS_Npctype const* type;

        do
            type = Configs_Npc(R.configs, npc += 101);
        while( type->models_count == 0 || type->readyanim <= 0 || type->walkanim <= 0 );
        Recipe_Npc(&recipe, type, NULL, R.features, false);
        c->bodies[i] = Scene_LockRecipe(R.scene, &recipe);
        c->poses[i] =
            (struct ScenePose){ .action_sequence = -1,
                                .base_sequence = i % 2 ? type->walkanim : type->readyanim };
    }
    for( int i = NPC_KINDS; i < NPC_COUNT; i++ )
    {
        c->bodies[i] = c->bodies[i % NPC_KINDS];
        c->poses[i] = c->poses[i % NPC_KINDS];
    }
    for( int i = NPC_COUNT; i < CROWD; i++ )
    {
        struct PktPlayerAppearance const* a;

        do
            a = &g_dressed[player++];
        while( a->npc_id >= 0 );
        Recipe_Player(&recipe, R.configs, R.colour_counts, a->slots, a->colors, a->gender);
        c->bodies[i] = Scene_LockRecipe(R.scene, &recipe);
        c->poses[i] = (struct ScenePose){ .action_sequence = -1,
                                          .base_sequence = i % 2 ? a->walkanim : a->readyanim };
    }
    settle();
}

static void
test_crowd(void)
{
    enum
    {
        FRAMES = 200
    };
    static struct Crowd c;
    size_t bodies = 0;
    size_t v3_copies = 0;
    size_t v3_kept = 0;
    intptr_t before;
    intptr_t poses;
    uint64_t took = 0;
    int vertices = 0;

    read_recordings();
    if( g_dressed_count < PLAYERS * 2 )
    {
        printf("bodies: SKIPPED the crowd: too few players in the recordings that are here\n");
        return;
    }
    memset(&c, 0, sizeof(c));
    gather(&c);
    for( int i = 0; i < CROWD; i++ ) /* the sequences come */
        (void)show(g_moving, &c.things[i], c.bodies[i], &c.poses[i]);
    for( int i = 0; i < CROWD; i++ )
        Scene_RemoveInstance(R.scene, c.things[i]);
    memset(c.things, 0, sizeof(c.things));
    before = ToriMem_LiveTotal();
    for( int i = 0; i < CROWD; i++ )
        CHECK(Scene_ShowPosedModel(
            R.scene, g_moving, &c.things[i], c.bodies[i], &c.poses[i], &k_place));
    poses = ToriMem_LiveTotal() - before;
    for( int i = 0; i < CROWD; i++ )
    {
        size_t const bytes = ToriDraw_ModelHeapBytes(body_of(c.bodies[i]));

        bodies += i < NPC_KINDS || i >= NPC_COUNT ? bytes : 0;
        v3_copies += bytes;
        v3_kept += i < NPC_KINDS ? bytes : 0;
        vertices += body_of(c.bodies[i])->vertex_count;
    }
    /* Each in another frame than in the picture before. */
    for( int f = 0; f < FRAMES; f++ )
    {
        uint64_t const start = clock_gettime_nsec_np(CLOCK_MONOTONIC);

        for( int i = 0; i < CROWD; i++ )
        {
            c.poses[i].base_frame = (f + i) % 8;
            (void)Scene_ShowPosedModel(
                R.scene, g_moving, &c.things[i], c.bodies[i], &c.poses[i], &k_place);
        }
        took += clock_gettime_nsec_np(CLOCK_MONOTONIC) - start;
    }
    printf(
        "bodies: %d npcs of %d kinds and %d players, %d vertices: bodies %.2f MB, poses %.2f MB "
        "(v3: a copy each %.2f MB,"
        " and %.2f MB kept)\n",
        NPC_COUNT,
        NPC_KINDS,
        PLAYERS,
        vertices,
        bodies / 1e6,
        poses / 1e6,
        v3_copies / 1e6,
        v3_kept / 1e6);
    printf(
        "bodies: to pose one %.1f us, all %d of them %.2f ms\n",
        took / 1e3 / FRAMES / CROWD,
        CROWD,
        took / 1e6 / FRAMES);
    for( int i = 0; i < CROWD; i++ )
    {
        Scene_RemoveInstance(R.scene, c.things[i]);
        if( i < NPC_KINDS || i >= NPC_COUNT )
            Scene_UnlockAsset(R.scene, c.bodies[i]);
    }
}

/* ---- */

struct Startup
{
    struct ToriRS_Task task;
    struct pt pt;
    struct StoreRead read;
};

static enum ToriRS_TaskStep
startup_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Startup* const self = (struct Startup*)task;

    PT_BEGIN(&self->pt);
    TASK_AWAIT_TASK(self, CreateTask_ReadConfigs(R.cache_reader, R.configs));
    TASK_AWAIT_TASK(self, CreateTask_Dat2VarpLoad(Configs_Provider(R.configs), &R.varps));
    TASK_AWAIT_TASK(self, CreateTask_Dat2VarbitLoad(Configs_Provider(R.configs), &R.varps));
    /* v3's loader of a skeletal sequence takes it from its App's table of loads. */
    TASK_AWAIT_STORE_LISTING(
        self, Configs_Provider(R.configs), &self->read, RSCACHE_DAT2_TABLE_ANIMAYAS);
    dat2_buildcache_reference_table_add(
        (struct Dat2BuildCache*)Configs_Provider(R.configs),
        RSCACHE_DAT2_TABLE_ANIMAYAS,
        StoreRead_TakeListing(&self->read));
    StoreRead_End(&self->read);
    PT_END(&self->pt);
}

static struct ToriRS_TaskVTable const k_startup = { .step = startup_step, .free = plain_free };

/* v3's icons need the textures in its own scene. */
static void
v3_textures(void)
{
    for( int id = 0; id < 400; id++ )
    {
        run(CreateTask_TextureLoad(R.provider, id));
        if( CacheProvider_TextureGet(R.provider, id) )
            (void)UITreeSceneBridge_PublishTextures(&R.bridge, &id, 1);
    }
}

static void
rig_open(void)
{
    struct Startup* const task = ToriMem_Calloc(ToriMem_Process(), 1, sizeof(*task));

    VarPManager_Init(&R.varps);
    R.scheduler = GameCoreScheduler_New(GameHost_ForScheduler(&k_host), false);
    R.background = Background_New(R.scheduler, NULL, false);
    R.revision = load_revision(MANIFEST);
    R.cache_reader = CacheReader_New(
        &R.revision->cache,
        RevisionRules_CacheLimits(&R.revision->profile),
        GameCoreScheduler_GetTaskQueue(R.scheduler),
        Background_Workers(R.background));
    R.configs = Configs_New(R.cache_reader->provider);
    task->task.vtable = &k_startup;
    strcpy(task->task.name, "Startup");
    PT_INIT(&task->pt);
    run(&task->task);
    R.provider = Configs_Provider(R.configs);
    for( int part = 0; part < 5; part++ )
        R.colour_counts[part] = PlayerModel_DesignColourCount(R.provider, part);
    R.features = &R.revision->features;
    R.v3 = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_DEPTH_16K | TORIDRAW_SCENE_MODEL_ZBUFFER,
        TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    UITreeSceneBridge_Init(&R.bridge, R.v3, R.provider);
    v3_textures();
    R.scene = Scene_New(NULL, (struct SceneRendererNeeds){ 0 }, NULL, 8192, 32 * MB);
    g_moving = moving_group();
}

static struct
{
    char const* name;
    void (*test)(void);
} const k_parts[] = {
    { "life",     test_life           },
    { "npcs",     test_npcs           },
    { "changed",  test_changed_npcs   },
    { "colours",  test_colours        },
    { "objs",     test_objs           },
    { "shown",    test_shown_objs     },
    { "icons",    test_icons          },
    { "graphics", test_spotanims      },
    { "colours",  test_design_colours },
    { "limits",   test_recipe_limits  },
    { "players",  test_players        },
    { "masks",    test_masks          },
    { "locs",     test_locs           },
    { "crowd",    test_crowd          },
};

int
main(
    int argc,
    char** argv)
{
    struct RSCache_Dat2Disk* disk;
    struct RSCache profile;
    intptr_t before;

    setvbuf(stdout, NULL, _IOLBF, 0);
    ToriMem_Init();
    ToriMem_InstallAll();
    ToriDraw_Init();
    disk = RSCache_Dat2DiskNewFromDirectory("cache.osrs243");
    if( !disk )
    {
        printf("bodies: SKIPPED, there is no cache.osrs243\n");
        return 0;
    }
    CHECK(RSCache_ProfileByName("osrs243", &profile));
    RSCache_Dat2DiskSetProfile(disk, &profile);
    g_px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(g_px, disk);
    if( argc > 2 )
        CHECK(sscanf(argv[2], "%d/%d", &g_first, &g_step) == 2);

    before = ToriMem_LiveTotal();
    rig_open();
    for( size_t i = 0; i < sizeof(k_parts) / sizeof(k_parts[0]); i++ )
        if( argc < 2 || strcmp(argv[1], k_parts[i].name) == 0 )
            k_parts[i].test();
    if( g_poses.all )
        printf(
            "bodies: %d poses as v3 has them, %d of them skeletal; a walk under an action in %d, "
            "and in %d skeletal\n",
            g_poses.all,
            g_poses.skeletal,
            g_poses.blended,
            g_poses.blended_skeletal);
    GameCoreScheduler_FreeTasks(R.scheduler);
    Background_Free(R.background);
    R.background = NULL;
    SceneLoads_FreeScene(R.scene);
    UITreeSceneBridge_Free(&R.bridge);
    ToriDraw_SceneFree(R.v3);
    Configs_Free(R.configs);
    CacheReader_Free(R.cache_reader);
    Revision_Free(R.revision);
    VarPManager_Free(&R.varps);
    GameCoreScheduler_Free(R.scheduler);
    free_queue();
    ToriDraw_NormalsPoolDrain();
    ToriMem_PagePoolRelease();
    if( ToriMem_LiveTotal() != before )
    {
        ToriMem_DumpTree(stdout);
        printf("FAIL %ld bytes are left\n", (long)(ToriMem_LiveTotal() - before));
        return 1;
    }
    PlatformX_IO_Free(g_px);
    RSCache_Dat2DiskFree(disk);
    printf("bodies: PASS\n");
    return 0;
}
