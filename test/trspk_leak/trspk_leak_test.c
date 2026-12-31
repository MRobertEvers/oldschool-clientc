/**
 * CPU-only retained-renderer leak/regrowth regression.
 *
 * This links the real fixed-function D3D9 command dispatcher and drives
 * MODEL_LOAD, ANIM_LOAD, WORLD_CLEAR and the static world's zone commands
 * (ZONE_BEGIN / BATCH3D_MODEL_ADD / ZONE_END / ZONE_DROP / WORLD_PRESENT)
 * without creating a window or D3D device.  A forced-in allocator shim checks actual C-heap ownership while
 * renderer diagnostics check arena high-water marks and pose relocation.
 */

#include "retained_alloc_tracker.h"

#include "platform/platform_win32_renderer_d3d9.h"

#include "core/trspk_ibo.h"

#include "toridraw.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VBO_PAGE_VERTICES 65536u
#define LARGE_FACE_COUNT 12000
#define LARGE_VERTEX_COUNT ((uint32_t)LARGE_FACE_COUNT * 3u)
#define ANCHOR_FACE_COUNT 4
#define ANCHOR_VERTEX_COUNT ((uint32_t)ANCHOR_FACE_COUNT * 3u)
#define MAIN_ELEMENT_ID 7
#define ANCHOR_ELEMENT_ID 1
#define LONG_FRAME_COUNT 8
#define SHORT_FRAME_COUNT 2
#define WARMUP_CYCLES 3
#define STEADY_CYCLES 24
#define CLEAR_CYCLES 32

struct TestAnimation
{
    struct ToriDraw_Animation animation;
    struct ToriDraw_AnimBase base;
};

static int
report_failure(const char* message)
{
    fprintf(stderr, "trspk_leak_test: %s\n", message);
    return 1;
}

static struct ToriDraw_Model*
make_untextured_model(int face_count)
{
    struct ToriDraw_Model* model = ToriDraw_ModelNew(3, face_count, 0u);
    int face;
    if( !model )
        return NULL;

    model->vertices_x = (vertexint_t*)calloc(3u, sizeof(*model->vertices_x));
    model->vertices_y = (vertexint_t*)calloc(3u, sizeof(*model->vertices_y));
    model->vertices_z = (vertexint_t*)calloc(3u, sizeof(*model->vertices_z));
    model->face_indices_a =
        (faceint_t*)calloc((size_t)face_count, sizeof(*model->face_indices_a));
    model->face_indices_b =
        (faceint_t*)calloc((size_t)face_count, sizeof(*model->face_indices_b));
    model->face_indices_c =
        (faceint_t*)calloc((size_t)face_count, sizeof(*model->face_indices_c));
    model->face_colors_a =
        (hsl16_t*)calloc((size_t)face_count, sizeof(*model->face_colors_a));
    model->face_colors_b =
        (hsl16_t*)calloc((size_t)face_count, sizeof(*model->face_colors_b));
    model->face_colors_c =
        (hsl16_t*)calloc((size_t)face_count, sizeof(*model->face_colors_c));
    if( !model->vertices_x || !model->vertices_y || !model->vertices_z ||
        !model->face_indices_a || !model->face_indices_b || !model->face_indices_c ||
        !model->face_colors_a || !model->face_colors_b || !model->face_colors_c )
    {
        ToriDraw_ModelFree(model);
        return NULL;
    }

    model->vertices_x[0] = 0;
    model->vertices_y[0] = 0;
    model->vertices_z[0] = 0;
    model->vertices_x[1] = 128;
    model->vertices_y[1] = 0;
    model->vertices_z[1] = 0;
    model->vertices_x[2] = 0;
    model->vertices_y[2] = 0;
    model->vertices_z[2] = 128;
    for( face = 0; face < face_count; face++ )
    {
        model->face_indices_a[face] = 0;
        model->face_indices_b[face] = 1;
        model->face_indices_c[face] = 2;
        model->face_colors_a[face] = (hsl16_t)0x4b40u;
        model->face_colors_b[face] = (hsl16_t)0x4b40u;
        model->face_colors_c[face] = (hsl16_t)0x4b40u;
    }
    return model;
}

static int
init_test_animation(struct TestAnimation* out, int frame_count)
{
    memset(out, 0, sizeof(*out));
    out->animation.base = &out->base;
    out->animation.frames = (struct ToriDraw_AnimFrame*)calloc(
        (size_t)frame_count, sizeof(*out->animation.frames));
    out->animation.frame_count = frame_count;
    /* Empty classic frames intentionally mean "hold the captured rest pose".
     * The retained renderer still copies and prebakes each frame. */
    return out->animation.frames != NULL;
}

static void
free_test_animation(struct TestAnimation* animation)
{
    free(animation->animation.frames);
    animation->animation.frames = NULL;
}

static struct ToriDraw_ModelHandle
model_handle(struct ToriDraw_Model* model)
{
    struct ToriDraw_ModelHandle handle;
    memset(&handle, 0, sizeof(handle));
    handle.kind = TORIDRAWMK_MODEL;
    handle.u.model.model = model;
    return handle;
}

static void
execute_model_load(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    struct ToriDraw_Model* model)
{
    struct ToriRS_RenderCommand command;
    memset(&command, 0, sizeof(command));
    command.kind = TORIRSRC_MODEL_LOAD;
    command.u.model_load.element_id = element_id;
    command.u.model_load.model = model_handle(model);
    ToriPlatformWin32_Renderer_D3D9_Execute(renderer, &command);
}

static void
execute_animation_load(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int track,
    struct ToriDraw_Model* model,
    struct TestAnimation* animation)
{
    struct ToriRS_RenderCommand command;
    memset(&command, 0, sizeof(command));
    command.kind = TORIRSRC_ANIM_LOAD;
    command.u.anim_load.element_id = element_id;
    command.u.anim_load.anim_index = track;
    command.u.anim_load.animation = &animation->animation;
    command.u.anim_load.model = model_handle(model);
    ToriPlatformWin32_Renderer_D3D9_Execute(renderer, &command);
}

static void
execute_model_unload(struct ToriPlatformWin32_Renderer_D3D9* renderer, int element_id)
{
    struct ToriRS_RenderCommand command;
    memset(&command, 0, sizeof(command));
    command.kind = TORIRSRC_MODEL_UNLOAD;
    command.u.model_load.element_id = element_id;
    ToriPlatformWin32_Renderer_D3D9_Execute(renderer, &command);
}

static void
execute_animation_unload(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int element_id,
    int anim_index)
{
    struct ToriRS_RenderCommand command;
    memset(&command, 0, sizeof(command));
    command.kind = TORIRSRC_ANIM_UNLOAD;
    command.u.anim_load.element_id = element_id;
    command.u.anim_load.anim_index = anim_index;
    ToriPlatformWin32_Renderer_D3D9_Execute(renderer, &command);
}

/* WORLD_CLEAR: view 0's static pool cleared -- the retained models go; with
 * scene_reset every zone too. */
static void
execute_world_clear(struct ToriPlatformWin32_Renderer_D3D9* renderer, bool scene_reset)
{
    struct ToriRS_RenderCommand command;
    memset(&command, 0, sizeof(command));
    command.kind = TORIRSRC_WORLD_CLEAR;
    command.u.world_clear.scene_reset = scene_reset;
    ToriPlatformWin32_Renderer_D3D9_Execute(renderer, &command);
}

/* ZONE_BEGIN / ZONE_END / ZONE_DROP (zone_x, zone_z, key) or WORLD_PRESENT
 * (the window's south-west zone and its side). */
static void
execute_zone_command(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    enum ToriRS_RenderCommandKind kind,
    int zone_x,
    int zone_z,
    uint64_t key,
    int size_zones)
{
    struct ToriRS_RenderCommand command;
    memset(&command, 0, sizeof(command));
    command.kind = kind;
    command.u.zone.zone_x = zone_x;
    command.u.zone.zone_z = zone_z;
    command.u.zone.key = key;
    command.u.zone.size_zones = size_zones;
    ToriPlatformWin32_Renderer_D3D9_Execute(renderer, &command);
}

/* One zone of the static world with one record of `element_id`, presented
 * alone. */
static void
execute_static_zone(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    int zone_x,
    int zone_z,
    uint64_t key,
    int element_id,
    struct ToriDraw_Model* model)
{
    struct ToriRS_RenderCommand command;
    execute_zone_command(renderer, TORIRSRC_ZONE_BEGIN, zone_x, zone_z, key, 0);
    memset(&command, 0, sizeof(command));
    command.kind = TORIRSRC_BATCH3D_MODEL_ADD;
    command.u.batch.element_id = element_id;
    command.u.batch.model = model_handle(model);
    command.u.batch.zone_x = zone_x;
    command.u.batch.zone_z = zone_z;
    ToriPlatformWin32_Renderer_D3D9_Execute(renderer, &command);
    execute_zone_command(renderer, TORIRSRC_ZONE_END, zone_x, zone_z, key, 0);
}

/* Alternating the two tracks is intentional.  Each replacement leaves the
 * other track alive across several 64K VBO pages.  A page-local-only compactor
 * makes the two tracks leapfrog forever; a retained renderer must repack the
 * arena and remap every surviving pose before appending the replacement. */
static void
execute_replacement_cycle(
    struct ToriPlatformWin32_Renderer_D3D9* renderer,
    struct ToriDraw_Model* model,
    struct ToriDraw_Model* anchor_model,
    struct TestAnimation* long_animation,
    struct TestAnimation* short_animation)
{
    execute_model_load(renderer, ANCHOR_ELEMENT_ID, anchor_model);
    execute_animation_load(renderer, MAIN_ELEMENT_ID, 0, model, short_animation);
    execute_animation_load(renderer, MAIN_ELEMENT_ID, 1, model, long_animation);
    execute_animation_load(renderer, MAIN_ELEMENT_ID, 0, model, long_animation);
    execute_animation_load(renderer, MAIN_ELEMENT_ID, 1, model, short_animation);
}

static int
same_group_stats(
    const struct ToriPlatformWin32_Renderer_D3D9_RetainedGroupStats* expected,
    const struct ToriPlatformWin32_Renderer_D3D9_RetainedGroupStats* actual)
{
    return expected->write_cursor == actual->write_cursor &&
           expected->vertex_count == actual->vertex_count &&
           expected->vertex_capacity == actual->vertex_capacity &&
           expected->slot_count == actual->slot_count &&
           expected->slot_capacity == actual->slot_capacity &&
           expected->alive_slot_count == actual->alive_slot_count;
}

static int
same_retained_stats(
    const struct ToriPlatformWin32_Renderer_D3D9_RetainedStats* expected,
    const struct ToriPlatformWin32_Renderer_D3D9_RetainedStats* actual)
{
    uint32_t group;
    for( group = 0u; group < TORIRS_D3D9_RETAINED_GROUP_COUNT; group++ )
        if( !same_group_stats(&expected->groups[group], &actual->groups[group]) )
            return 0;
    return expected->pose_element_count == actual->pose_element_count &&
           expected->pose_element_capacity == actual->pose_element_capacity;
}

static int
verify_pose_layout(
    struct ToriPlatformWin32_Renderer_D3D9 const* renderer,
    const struct ToriPlatformWin32_Renderer_D3D9_RetainedStats* stats)
{
    uint32_t bases[1u + LONG_FRAME_COUNT + SHORT_FRAME_COUNT];
    uint32_t counts[1u + LONG_FRAME_COUNT + SHORT_FRAME_COUNT];
    uint32_t base_count = 0u;
    uint32_t base;
    uint32_t i;
    uint32_t j;
    int pose;

    if( stats->groups[TRSPK_VBO_GROUP_STATIC].alive_slot_count !=
        1u + LONG_FRAME_COUNT + SHORT_FRAME_COUNT )
        return report_failure("unexpected number of live retained slots");
    if( stats->groups[TRSPK_VBO_GROUP_STATIC].write_cursor !=
        stats->groups[TRSPK_VBO_GROUP_STATIC].vertex_count )
        return report_failure("arena cursor and VBO vertex count diverged");

    if( !ToriPlatformWin32_Renderer_D3D9_GetPoseBase(
            renderer, ANCHOR_ELEMENT_ID, 0, 0, &base) )
        return report_failure("anchor pose mapping was lost");
    bases[base_count] = base;
    counts[base_count++] = ANCHOR_VERTEX_COUNT;

    for( pose = 0; pose < LONG_FRAME_COUNT; pose++ )
    {
        if( !ToriPlatformWin32_Renderer_D3D9_GetPoseBase(renderer, MAIN_ELEMENT_ID, 0, pose, &base) )
            return report_failure("long animation pose mapping was lost");
        bases[base_count] = base;
        counts[base_count++] = LARGE_VERTEX_COUNT;
    }
    for( pose = 0; pose < SHORT_FRAME_COUNT; pose++ )
    {
        if( !ToriPlatformWin32_Renderer_D3D9_GetPoseBase(renderer, MAIN_ELEMENT_ID, 1, pose, &base) )
            return report_failure("short animation pose mapping was lost");
        bases[base_count] = base;
        counts[base_count++] = LARGE_VERTEX_COUNT;
    }
    for( pose = SHORT_FRAME_COUNT; pose < LONG_FRAME_COUNT; pose++ )
        if( ToriPlatformWin32_Renderer_D3D9_GetPoseBase(renderer, MAIN_ELEMENT_ID, 1, pose, &base) )
            return report_failure("short animation retained a stale tail pose");

    for( i = 0u; i < base_count; i++ )
    {
        if( bases[i] + counts[i] >
            stats->groups[TRSPK_VBO_GROUP_STATIC].write_cursor )
            return report_failure("pose mapping points beyond the retained VBO");
        if( bases[i] % VBO_PAGE_VERTICES + counts[i] > VBO_PAGE_VERTICES )
            return report_failure("retained pose crosses a 16-bit VBO page");
        for( j = i + 1u; j < base_count; j++ )
            if( bases[i] < bases[j] + counts[j] && bases[j] < bases[i] + counts[i] )
                return report_failure("two live pose mappings overlap");
    }
    return 0;
}

static int
test_d3d9_retained_execute_steady_state(void)
{
    struct RetainedAllocSnapshot entry_alloc = retained_alloc_snapshot();
    struct RetainedAllocSnapshot plateau_alloc;
    struct RetainedAllocSnapshot current_alloc;
    struct ToriPlatformWin32_Renderer_D3D9_RetainedStats plateau_stats;
    struct ToriPlatformWin32_Renderer_D3D9_RetainedStats current_stats;
    struct ToriDraw_Scene* scene = NULL;
    struct ToriDraw_Model* large_model = NULL;
    struct ToriDraw_Model* anchor_model = NULL;
    struct ToriPlatformWin32_Renderer_D3D9* renderer = NULL;
    struct TestAnimation long_animation;
    struct TestAnimation short_animation;
    uint32_t probe_base;
    int long_animation_ready = 0;
    int short_animation_ready = 0;
    int failed = 0;
    int cycle;

    memset(&long_animation, 0, sizeof(long_animation));
    memset(&short_animation, 0, sizeof(short_animation));
    ToriDraw_Init();
    scene = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_LAZY_TEXTURES,
        TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    large_model = make_untextured_model(LARGE_FACE_COUNT);
    anchor_model = make_untextured_model(ANCHOR_FACE_COUNT);
    long_animation_ready = init_test_animation(&long_animation, LONG_FRAME_COUNT);
    short_animation_ready = init_test_animation(&short_animation, SHORT_FRAME_COUNT);
    renderer = ToriPlatformWin32_Renderer_D3D9_New(320, 240);
    if( !scene || !large_model || !anchor_model || !long_animation_ready ||
        !short_animation_ready || !renderer )
    {
        failed = report_failure("fixture allocation failed");
        goto cleanup;
    }
    if( !ToriPlatformWin32_Renderer_D3D9_AttachSceneHeadlessForTest(renderer, scene) )
    {
        failed = report_failure("headless scene attach failed");
        goto cleanup;
    }

    execute_model_load(renderer, ANCHOR_ELEMENT_ID, anchor_model);
    execute_model_load(renderer, MAIN_ELEMENT_ID, large_model);
    execute_animation_load(
        renderer, MAIN_ELEMENT_ID, 0, large_model, &long_animation);
    execute_animation_load(
        renderer, MAIN_ELEMENT_ID, 1, large_model, &short_animation);
    for( cycle = 0; cycle < WARMUP_CYCLES; cycle++ )
        execute_replacement_cycle(
            renderer,
            large_model,
            anchor_model,
            &long_animation,
            &short_animation);

    if( !ToriPlatformWin32_Renderer_D3D9_GetRetainedStats(renderer, &plateau_stats) )
    {
        failed = report_failure("could not read retained stats after warmup");
        goto cleanup;
    }
    if( verify_pose_layout(renderer, &plateau_stats) != 0 )
    {
        failed = 1;
        goto cleanup;
    }
    plateau_alloc = retained_alloc_snapshot();

    for( cycle = 0; cycle < STEADY_CYCLES; cycle++ )
    {
        execute_replacement_cycle(
            renderer,
            large_model,
            anchor_model,
            &long_animation,
            &short_animation);
        if( !ToriPlatformWin32_Renderer_D3D9_GetRetainedStats(renderer, &current_stats) )
        {
            failed = report_failure("could not read retained stats during replacement");
            goto cleanup;
        }
        if( !same_retained_stats(&plateau_stats, &current_stats) )
        {
            fprintf(
                stderr,
                "trspk_leak_test: retained state grew in cycle %d "
                "(cursor %lu -> %lu, vertices %lu -> %lu, capacity %lu -> %lu, "
                "slots %lu/%lu -> %lu/%lu)\n",
                cycle,
                (unsigned long)plateau_stats.groups[TRSPK_VBO_GROUP_STATIC].write_cursor,
                (unsigned long)current_stats.groups[TRSPK_VBO_GROUP_STATIC].write_cursor,
                (unsigned long)plateau_stats.groups[TRSPK_VBO_GROUP_STATIC].vertex_count,
                (unsigned long)current_stats.groups[TRSPK_VBO_GROUP_STATIC].vertex_count,
                (unsigned long)plateau_stats.groups[TRSPK_VBO_GROUP_STATIC].vertex_capacity,
                (unsigned long)current_stats.groups[TRSPK_VBO_GROUP_STATIC].vertex_capacity,
                (unsigned long)plateau_stats.groups[TRSPK_VBO_GROUP_STATIC].alive_slot_count,
                (unsigned long)plateau_stats.groups[TRSPK_VBO_GROUP_STATIC].slot_count,
                (unsigned long)current_stats.groups[TRSPK_VBO_GROUP_STATIC].alive_slot_count,
                (unsigned long)current_stats.groups[TRSPK_VBO_GROUP_STATIC].slot_count);
            failed = 1;
            goto cleanup;
        }
        if( verify_pose_layout(renderer, &current_stats) != 0 )
        {
            failed = 1;
            goto cleanup;
        }
        current_alloc = retained_alloc_snapshot();
        if( current_alloc.live_blocks != plateau_alloc.live_blocks ||
            current_alloc.live_bytes != plateau_alloc.live_bytes )
        {
            fprintf(
                stderr,
                "trspk_leak_test: live heap grew in cycle %d "
                "(%lu blocks/%lu bytes -> %lu blocks/%lu bytes)\n",
                cycle,
                (unsigned long)plateau_alloc.live_blocks,
                (unsigned long)plateau_alloc.live_bytes,
                (unsigned long)current_alloc.live_blocks,
                (unsigned long)current_alloc.live_bytes);
            failed = 1;
            goto cleanup;
        }
    }

    execute_world_clear(renderer, false);
    if( !ToriPlatformWin32_Renderer_D3D9_GetRetainedStats(renderer, &current_stats) )
    {
        failed = report_failure("could not read retained stats after clear");
        goto cleanup;
    }
    if( current_stats.groups[TRSPK_VBO_GROUP_STATIC].write_cursor != 0u ||
        current_stats.groups[TRSPK_VBO_GROUP_STATIC].vertex_count != 0u ||
        current_stats.groups[TRSPK_VBO_GROUP_STATIC].slot_count != 0u ||
        current_stats.groups[TRSPK_VBO_GROUP_STATIC].alive_slot_count != 0u )
    {
        failed = report_failure("WORLD_CLEAR did not release retained occupancy");
        goto cleanup;
    }
    if( current_stats.groups[TRSPK_VBO_GROUP_STATIC].vertex_capacity !=
            plateau_stats.groups[TRSPK_VBO_GROUP_STATIC].vertex_capacity ||
        current_stats.groups[TRSPK_VBO_GROUP_STATIC].slot_capacity !=
            plateau_stats.groups[TRSPK_VBO_GROUP_STATIC].slot_capacity )
    {
        failed = report_failure("WORLD_CLEAR unexpectedly reallocated retained capacity");
        goto cleanup;
    }
    if( ToriPlatformWin32_Renderer_D3D9_GetPoseBase(renderer, MAIN_ELEMENT_ID, 0, 0, &probe_base) ||
        ToriPlatformWin32_Renderer_D3D9_GetPoseBase(renderer, MAIN_ELEMENT_ID, 1, 0, &probe_base) ||
        ToriPlatformWin32_Renderer_D3D9_GetPoseBase(renderer, ANCHOR_ELEMENT_ID, 0, 0, &probe_base) )
    {
        failed = report_failure("WORLD_CLEAR left a live pose mapping");
        goto cleanup;
    }
    current_alloc = retained_alloc_snapshot();
    if( current_alloc.live_blocks != plateau_alloc.live_blocks ||
        current_alloc.live_bytes != plateau_alloc.live_bytes )
    {
        failed = report_failure("WORLD_CLEAR changed retained heap ownership");
        goto cleanup;
    }

    for( cycle = 0; cycle < CLEAR_CYCLES; cycle++ )
    {
        execute_model_load(renderer, ANCHOR_ELEMENT_ID, anchor_model);
        execute_world_clear(renderer, false);
        if( !ToriPlatformWin32_Renderer_D3D9_GetRetainedStats(renderer, &current_stats) ||
            current_stats.groups[TRSPK_VBO_GROUP_STATIC].write_cursor != 0u ||
            current_stats.groups[TRSPK_VBO_GROUP_STATIC].vertex_count != 0u ||
            current_stats.groups[TRSPK_VBO_GROUP_STATIC].slot_count != 0u ||
            current_stats.groups[TRSPK_VBO_GROUP_STATIC].vertex_capacity !=
                plateau_stats.groups[TRSPK_VBO_GROUP_STATIC].vertex_capacity ||
            current_stats.groups[TRSPK_VBO_GROUP_STATIC].slot_capacity !=
                plateau_stats.groups[TRSPK_VBO_GROUP_STATIC].slot_capacity )
        {
            failed = report_failure("clear/reload cycle changed retained high-water state");
            goto cleanup;
        }
        current_alloc = retained_alloc_snapshot();
        if( current_alloc.live_blocks != plateau_alloc.live_blocks ||
            current_alloc.live_bytes != plateau_alloc.live_bytes )
        {
            failed = report_failure("clear/reload cycle leaked heap ownership");
            goto cleanup;
        }
    }

cleanup:
    ToriPlatformWin32_Renderer_D3D9_Free(renderer);
    if( long_animation_ready )
        free_test_animation(&long_animation);
    if( short_animation_ready )
        free_test_animation(&short_animation);
    ToriDraw_ModelFree(large_model);
    ToriDraw_ModelFree(anchor_model);
    ToriDraw_SceneFree(scene);

    current_alloc = retained_alloc_snapshot();
    if( current_alloc.live_blocks != entry_alloc.live_blocks ||
        current_alloc.live_bytes != entry_alloc.live_bytes )
    {
        fprintf(
            stderr,
            "trspk_leak_test: teardown leaked %ld blocks / %ld bytes\n",
            (long)(current_alloc.live_blocks - entry_alloc.live_blocks),
            (long)(current_alloc.live_bytes - entry_alloc.live_bytes));
        failed = 1;
    }
    return failed;
}

/*
 * The static world is zones: a zone's records are not retained per-element
 * poses, a runtime unload of a zone's element leaves the retained models
 * alone, a rebuild (the next window's zone, the old one dropped, the new one
 * presented) reuses the zone table's storage, and WORLD_CLEAR with
 * scene_reset drops the zones and the retained models alike. No device: no
 * zone is baked or uploaded (the after-frame bake is never run).
 */
static int
test_d3d9_zone_lifecycle(void)
{
    enum
    {
        RETAINED_ELEMENT = 9,
        ZONE_ELEMENT = 10,
        ZONE_X = 400,
        ZONE_Z = 410,
        REBUILD_CYCLES = 16
    };
    struct RetainedAllocSnapshot entry_alloc = retained_alloc_snapshot();
    struct RetainedAllocSnapshot plateau_alloc;
    struct RetainedAllocSnapshot current_alloc;
    struct ToriPlatformWin32_Renderer_D3D9_RetainedStats stats;
    struct ToriDraw_Scene* scene = NULL;
    struct ToriDraw_Model* model = NULL;
    struct ToriPlatformWin32_Renderer_D3D9* renderer = NULL;
    uint64_t key = 1u;
    uint32_t probe;
    int failed = 0;
    int cycle;

    ToriDraw_Init();
    scene = ToriDraw_SceneNew(
        TORIDRAW_SCENE_SMALL | TORIDRAW_SCENE_LAZY_TEXTURES,
        TORIDRAW_SCRATCH_BUFFER_LOW_2K);
    model = make_untextured_model(ANCHOR_FACE_COUNT);
    renderer = ToriPlatformWin32_Renderer_D3D9_New(320, 240);
    if( !scene || !model || !renderer ||
        !ToriPlatformWin32_Renderer_D3D9_AttachSceneHeadlessForTest(renderer, scene) )
    {
        failed = report_failure("zone fixture allocation failed");
        goto cleanup;
    }

    execute_model_load(renderer, RETAINED_ELEMENT, model);
    execute_static_zone(renderer, ZONE_X, ZONE_Z, key, ZONE_ELEMENT, model);
    execute_zone_command(renderer, TORIRSRC_WORLD_PRESENT, ZONE_X, ZONE_Z, 0u, 1);
    if( !ToriPlatformWin32_Renderer_D3D9_GetPoseBase(renderer, RETAINED_ELEMENT, 0, 0, &probe) )
    {
        failed = report_failure("a zone lost the retained pose mapping");
        goto cleanup;
    }
    if( ToriPlatformWin32_Renderer_D3D9_GetPoseBase(renderer, ZONE_ELEMENT, 0, 0, &probe) )
    {
        failed = report_failure("a zone's record became a retained pose");
        goto cleanup;
    }

    execute_model_unload(renderer, ZONE_ELEMENT);
    execute_animation_unload(renderer, ZONE_ELEMENT, 1);
    if( !ToriPlatformWin32_Renderer_D3D9_GetPoseBase(renderer, RETAINED_ELEMENT, 0, 0, &probe) )
    {
        failed = report_failure("unloading a zone's element mutated a retained model");
        goto cleanup;
    }

    /* One identical rebuild warms all reusable record and table storage. */
    execute_static_zone(renderer, ZONE_X, ZONE_Z, key + 1u, ZONE_ELEMENT, model);
    execute_zone_command(renderer, TORIRSRC_ZONE_DROP, ZONE_X, ZONE_Z, key, 0);
    execute_zone_command(renderer, TORIRSRC_WORLD_PRESENT, ZONE_X, ZONE_Z, 0u, 1);
    key++;
    plateau_alloc = retained_alloc_snapshot();
    for( cycle = 0; cycle < REBUILD_CYCLES; cycle++ )
    {
        execute_static_zone(renderer, ZONE_X, ZONE_Z, key + 1u, ZONE_ELEMENT, model);
        execute_zone_command(renderer, TORIRSRC_ZONE_DROP, ZONE_X, ZONE_Z, key, 0);
        execute_zone_command(renderer, TORIRSRC_WORLD_PRESENT, ZONE_X, ZONE_Z, 0u, 1);
        key++;
        if( !ToriPlatformWin32_Renderer_D3D9_GetPoseBase(renderer, RETAINED_ELEMENT, 0, 0, &probe) )
        {
            failed = report_failure("a zone rebuild lost the retained pose mapping");
            goto cleanup;
        }
        current_alloc = retained_alloc_snapshot();
        if( current_alloc.live_blocks != plateau_alloc.live_blocks ||
            current_alloc.live_bytes != plateau_alloc.live_bytes )
        {
            failed = report_failure("a zone rebuild did not reuse its allocations");
            goto cleanup;
        }
    }

    execute_world_clear(renderer, true);
    if( ToriPlatformWin32_Renderer_D3D9_GetPoseBase(renderer, RETAINED_ELEMENT, 0, 0, &probe) ||
        !ToriPlatformWin32_Renderer_D3D9_GetRetainedStats(renderer, &stats) ||
        stats.groups[TRSPK_VBO_GROUP_STATIC].write_cursor != 0u ||
        stats.groups[TRSPK_VBO_GROUP_STATIC].vertex_count != 0u )
    {
        failed = report_failure("a scene reset left retained occupancy");
        goto cleanup;
    }

cleanup:
    ToriPlatformWin32_Renderer_D3D9_Free(renderer);
    ToriDraw_ModelFree(model);
    ToriDraw_SceneFree(scene);
    current_alloc = retained_alloc_snapshot();
    if( current_alloc.live_blocks != entry_alloc.live_blocks ||
        current_alloc.live_bytes != entry_alloc.live_bytes )
    {
        failed = report_failure("zone teardown leaked heap ownership");
    }
    return failed;
}

int
main(void)
{
    if( test_d3d9_retained_execute_steady_state() != 0 )
        return 1;
    if( test_d3d9_zone_lifecycle() != 0 )
        return 1;
    printf("trspk_leak_test ok\n");
    return 0;
}
