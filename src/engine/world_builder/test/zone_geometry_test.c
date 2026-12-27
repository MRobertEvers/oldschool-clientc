/*
 * A finished zone as bytes (engine/world_builder/zone_geometry.h), against the
 * scene it was written from.
 *
 * Twelve scenes (world_rebuild_worker_test's), each stepped a unit at a time:
 * every zone is written the moment the build says it is finished
 * (WorldBuilder_TakeFinishedZone), its templates once a scene. Then, with the
 * build over, every element is read back out of the blocks -- through nothing
 * but the blocks and the template table -- and each array compared with the
 * scene's: a zone written early must be what the whole build ends with. Every
 * static element must be in exactly one zone, and the blocks are moved to
 * other addresses first (copied and the originals overwritten), so an address
 * left in one would show.
 *
 * Prints what the blocks weigh against what the scene holds for the same
 * elements, counted by distinct allocation, and what writing them takes.
 *
 *   zone_geometry_test <directory holding cache.osrs242> [zone_x,zone_z ...]
 */
#include "coop/bridge/coop_bridge.h"
#include "asyncio.h"
#include "engine/asset_cache_loaders.h"
#include "engine/asset_requests.h"
#include "engine/cache_provider.h"
#include "engine/dat2/dat2_buildcache.h"
#include "engine/dat2/dat2_tasks.h"
#include "engine/world_builder/task_world_load.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/zone_geometry.h"
#include "mem/torirs_mem.h"
#include "platform/platform_x_io.h"
#include "task_runner.h"
#include "toridraw.h"
#include "toridraw_element_id.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_shared_model.h"
#include "varp/varp_manager.h"
#include "world/world.h"

#include <assert.h>
#include <rscache.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define ZONES 169
#define TEMPLATES_MAX 16384

static int g_failures;

#define CHECK(cond, ...)                                                                           \
    do                                                                                             \
    {                                                                                              \
        if( !(cond) )                                                                              \
        {                                                                                          \
            if( g_failures++ < 20 )                                                                \
            {                                                                                      \
                printf("  FAIL: " __VA_ARGS__);                                                    \
                printf("\n");                                                                      \
            }                                                                                      \
        }                                                                                          \
    } while( 0 )

static double
now_ms(void)
{
    struct timespec ts;

    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void
run_task(
    struct ToriRS_TaskQueue* queue,
    struct ToriRS_IOBatch* io,
    struct PlatformX_IO* px,
    struct ToriRS_Task* task)
{
    struct TaskRunner runner = { .queue = queue, .io = io, .px = px, .parallel = 1 };
    enum TaskRunnerStat stat;

    ToriRS_TaskQueue_Add(queue, task);
    do
        stat = TaskRunner_Step(&runner);
    while( stat != TASK_RUNNER_IDLE );
}

static int
spent_always(void* ud)
{
    (void)ud;
    return 1;
}

/* ---- what the scene holds: each distinct array once ------------------------- */

static void const* g_seen[1 << 21];

static size_t
held(
    void const* p,
    size_t bytes)
{
    size_t at;

    if( !p || bytes == 0 )
        return 0;
    at = (size_t)(((uint64_t)(uintptr_t)p * 0x9e3779b97f4a7c15ull) >> 43);
    while( g_seen[at] && g_seen[at] != p )
        at = (at + 1) & ((1u << 21) - 1u);
    if( g_seen[at] )
        return 0;
    g_seen[at] = p;
    return bytes;
}

static size_t
scene_bytes(struct ToriDraw_SceneElement const* el)
{
    struct ToriDraw_Model const* m = ToriDraw_ModelRead(el->model);
    size_t const v = (size_t)m->vertex_count * sizeof(vertexint_t);
    size_t const f = (size_t)m->face_count;
    size_t const t = (size_t)m->textured_face_count;
    size_t n = sizeof(*el);

    n += held(
        m,
        el->model.kind == TORIDRAWMK_MODEL_LENT_FACES ? sizeof(struct ToriDraw_ModelLentFaces)
                                                      : sizeof(struct ToriDraw_Model));
    n += held(m->vertices_x, v) + held(m->vertices_y, v) + held(m->vertices_z, v);
    n += held(m->face_colors_a, f * 2) + held(m->face_colors_b, f * 2) +
         held(m->face_colors_c, f * 2);
    n +=
        held(m->face_infos.words, (size_t)ToriDraw_FaceInfosWordCount((uint32_t)m->face_count) * 4);
    n += held(m->face_indices_a, f * 2) + held(m->face_indices_b, f * 2) +
         held(m->face_indices_c, f * 2);
    n += held(m->face_colors, f * 2) + held(m->face_textures, f * 2) +
         held(m->face_texture_coords, f * 2);
    n += held(m->face_alphas, f) + held(m->face_z_offsets, f);
    n += held(m->face_priorities, ZoneGeometry_PriorityBytes(m->face_count));
    n += held(m->textured_p_coordinate, t * 2) + held(m->textured_m_coordinate, t * 2);
    n += held(m->textured_n_coordinate, t * 2) + held(m->texture_render_types, t);
    return n;
}

/* ---- templates, by key ------------------------------------------------------- */

static struct
{
    int64_t key;
    struct ZoneGeometry_Blocks blocks;
} g_templates[TEMPLATES_MAX];
static int g_template_count;

static struct ZoneGeometry_Blocks*
template_at(int64_t key)
{
    size_t at = (size_t)(((uint64_t)key * 0x9e3779b97f4a7c15ull) >> 50);

    while( g_templates[at].key && g_templates[at].key != key )
        at = (at + 1) & (TEMPLATES_MAX - 1);
    g_templates[at].key = key;
    return &g_templates[at].blocks;
}

/* The same bytes somewhere else, the first place overwritten. */
static void
move_blocks(struct ZoneGeometry_Blocks* b)
{
    void* shape = ToriMem_Alloc(ToriMem_Scene(), b->shape_bytes);
    void* look = ToriMem_Alloc(ToriMem_Scene(), b->look_bytes);

    assert(shape);
    assert(look);
    memcpy(shape, b->shape, b->shape_bytes);
    memcpy(look, b->look, b->look_bytes);
    memset(b->shape, 0xDB, b->shape_bytes);
    memset(b->look, 0xDB, b->look_bytes);
    ToriMem_Free(ToriMem_Scene(), b->shape);
    ToriMem_Free(ToriMem_Scene(), b->look);
    b->shape = shape;
    b->look = look;
}

/* ---- the comparison ---------------------------------------------------------- */

static void
same(
    char const* what,
    int element,
    void const* block,
    uint32_t offset,
    void const* want,
    size_t bytes)
{
    void const* got = ZoneGeometry_At(block, offset);

    if( !want || bytes == 0 )
    {
        CHECK(!got, "element %d: %s written, the scene has none", element, what);
        return;
    }
    CHECK(got, "element %d: %s not written", element, what);
    if( got )
        CHECK(memcmp(got, want, bytes) == 0, "element %d: %s differs", element, what);
}

static void
compare_element(
    struct ToriDraw_Scene* scene,
    struct ZoneGeometry_Blocks const* zone,
    struct ZoneGeometry_Head const* head,
    struct ZoneGeometry_Element const* rec)
{
    struct ToriDraw_SceneElement const* el = ToriDraw_SceneElementGet(scene, rec->element_id);
    struct ToriDraw_Model const* m = ToriDraw_ModelRead(el->model);
    size_t const v = (size_t)m->vertex_count * sizeof(vertexint_t);
    size_t const f = (size_t)m->face_count;
    size_t const t = (size_t)m->textured_face_count;
    int const id = rec->element_id;
    struct ZoneGeometry_Blocks const* tmpl = NULL;
    struct ZoneGeometry_Shape const* shape;
    struct ZoneGeometry_Look const* look;
    struct ZoneGeometry_Shape const* face_shape;
    struct ZoneGeometry_Look const* face_look;
    void const* shape_block = zone->shape;
    void const* look_block = zone->look;
    void const* face_shape_block;
    void const* face_look_block;

    CHECK(
        rec->x + head->zone_x * TORIDRAW_ZONE_UNITS == el->world_position.x &&
            rec->z + head->zone_z * TORIDRAW_ZONE_UNITS == el->world_position.z &&
            rec->y == el->world_position.y && rec->yaw == el->world_position.yaw,
        "element %d: position",
        id);
    if( rec->ref >= 0 )
    {
        int64_t const* refs = ZoneGeometry_At(zone->shape, head->refs);

        assert(rec->ref < head->ref_count);
        tmpl = template_at(refs[rec->ref]);
        CHECK(tmpl->shape, "element %d: its template was not written", id);
        if( !tmpl->shape )
            return;
    }
    if( !rec->model )
    {
        assert(tmpl);
        shape_block = tmpl->shape;
        look_block = tmpl->look;
        shape = ZoneGeometry_At(shape_block, ((struct ZoneGeometry_Head const*)shape_block)->model);
        look = ZoneGeometry_At(look_block, ((struct ZoneGeometry_Head const*)look_block)->model);
    }
    else
    {
        shape = ZoneGeometry_At(shape_block, rec->model);
        look = ZoneGeometry_At(look_block, rec->look);
    }
    face_shape_block = tmpl ? tmpl->shape : shape_block;
    face_look_block = tmpl ? tmpl->look : look_block;
    face_shape =
        tmpl ? ZoneGeometry_At(tmpl->shape, ((struct ZoneGeometry_Head const*)tmpl->shape)->model)
             : shape;
    face_look =
        tmpl ? ZoneGeometry_At(tmpl->look, ((struct ZoneGeometry_Head const*)tmpl->look)->model)
             : look;

    CHECK(
        shape->vertex_count == m->vertex_count && shape->face_count == m->face_count &&
            shape->textured_face_count == m->textured_face_count && shape->flags == m->flags &&
            shape->tile_sort_kernel == m->tile_sort_kernel &&
            shape->model_priority == m->model_priority &&
            shape->has_bounds == m->has_bounds_cylinder,
        "element %d: head",
        id);
    CHECK(
        memcmp(&shape->bounds, &m->bounds_cylinder, sizeof(shape->bounds)) == 0,
        "element %d: bounds",
        id);
    {
        int const from = shape->from_template & ZONE_GEOMETRY_VERTICES_FROM_TEMPLATE;
        void const* b = from ? face_shape_block : shape_block;
        struct ZoneGeometry_Shape const* s = from ? face_shape : shape;

        same("vertices_x", id, b, s->vertices_x, m->vertices_x, v);
        same("vertices_y", id, b, s->vertices_y, m->vertices_y, v);
        same("vertices_z", id, b, s->vertices_z, m->vertices_z, v);
    }
    {
        int const from = shape->from_template & ZONE_GEOMETRY_INFOS_FROM_TEMPLATE;

        same(
            "face_infos",
            id,
            from ? face_shape_block : shape_block,
            from ? face_shape->face_infos : shape->face_infos,
            m->face_infos.words,
            (size_t)ToriDraw_FaceInfosWordCount((uint32_t)m->face_count) * 4);
        CHECK(
            shape->info_flags == (m->face_infos.flags & TORIDRAW_FACEINFOS_ANY_MASK),
            "element %d: info flags",
            id);
    }
    same("colours a", id, look_block, look->face_colors_a, m->face_colors_a, f * 2);
    same("colours b", id, look_block, look->face_colors_b, m->face_colors_b, f * 2);
    same("colours c", id, look_block, look->face_colors_c, m->face_colors_c, f * 2);
    same("indices a", id, face_shape_block, face_shape->face_indices_a, m->face_indices_a, f * 2);
    same("indices b", id, face_shape_block, face_shape->face_indices_b, m->face_indices_b, f * 2);
    same("indices c", id, face_shape_block, face_shape->face_indices_c, m->face_indices_c, f * 2);
    same(
        "priorities",
        id,
        face_shape_block,
        face_shape->face_priorities,
        m->face_priorities,
        ZoneGeometry_PriorityBytes(m->face_count));
    same("alphas", id, face_shape_block, face_shape->face_alphas, m->face_alphas, f);
    same("z offsets", id, face_shape_block, face_shape->face_z_offsets, m->face_z_offsets, f);
    same("face colours", id, face_look_block, face_look->face_colors, m->face_colors, f * 2);
    same("textures", id, face_look_block, face_look->face_textures, m->face_textures, f * 2);
    same(
        "P",
        id,
        face_look_block,
        face_look->textured_p_coordinate,
        m->textured_p_coordinate,
        t * 2);
    same(
        "M",
        id,
        face_look_block,
        face_look->textured_m_coordinate,
        m->textured_m_coordinate,
        t * 2);
    same(
        "N",
        id,
        face_look_block,
        face_look->textured_n_coordinate,
        m->textured_n_coordinate,
        t * 2);
    same(
        "render types",
        id,
        face_look_block,
        face_look->texture_render_types,
        m->texture_render_types,
        t);
    same(
        "texture coords",
        id,
        face_look_block,
        face_look->face_texture_coords,
        m->face_texture_coords,
        f * 2);
}

static void
scene_check(
    struct WorldBuilder* builder,
    struct ToriDraw_Scene* scene,
    int zone_x,
    int zone_z)
{
    static struct ZoneGeometry_Blocks zones[ZONES];
    static int ids[1 << 17];
    static uint8_t in_zone[1 << 20];
    size_t shape_bytes = 0;
    size_t look_bytes = 0;
    size_t tmpl_shape = 0;
    size_t tmpl_look = 0;
    size_t held_bytes = 0;
    size_t largest = 0;
    double write_ms = 0.0;
    double tmpl_ms = 0.0;
    double worst_ms = 0.0;
    double t_first = 0.0;
    double t_nine = 0.0;
    double step_ms = 0.0;
    int zones_n = 0;
    int written = 0;
    int animated_n = 0;
    int statics = 0;
    int done = 0;

    memset(zones, 0, sizeof(zones));
    memset(in_zone, 0, sizeof(in_zone));
    memset(g_seen, 0, sizeof(g_seen));
    memset(g_templates, 0, sizeof(g_templates));
    g_template_count = 0;
    WorldBuilder_BuildBeginCenterzone(builder, zone_x, zone_z, 104);
    while( !done )
    {
        double t = now_ms();
        int zone;

        done = WorldBuilder_BuildStep(builder, spent_always, NULL);
        step_ms += now_ms() - t;
        while( !done && (zone = WorldBuilder_TakeFinishedZone(builder)) >= 0 )
        {
            int animated;
            int const n = WorldBuilder_ZoneElements(
                builder, zone, ids, (int)(sizeof(ids) / sizeof(ids[0])), &animated);

            CHECK(!zones[zone].shape, "zone %d given twice", zone);
            zones_n++;
            t_first = zones_n == 1 ? step_ms : t_first;
            t_nine = zones_n == 9 ? step_ms : t_nine;
            animated_n += animated;
            t = now_ms();
            for( int i = 0; i < n; i++ )
            {
                int64_t key;
                struct ZoneGeometry_Blocks* tmpl;

                if( !ZoneGeometry_WriteTemplate(scene, ids[i], &key, NULL) )
                    continue;
                tmpl = template_at(key);
                if( tmpl->shape )
                    continue;
                ZoneGeometry_WriteTemplate(scene, ids[i], &key, tmpl);
                tmpl_shape += tmpl->shape_bytes;
                tmpl_look += tmpl->look_bytes;
                g_template_count++;
            }
            tmpl_ms += now_ms() - t;
            t = now_ms();
            zones[zone] = ZoneGeometry_WriteZone(scene, zone % 13, zone / 13, ids, n);
            t = now_ms() - t;
            write_ms += t;
            worst_ms = t > worst_ms ? t : worst_ms;
            CHECK(
                zones[zone].skipped == 0,
                "zone %d: %d elements left out",
                zone,
                zones[zone].skipped);
            shape_bytes += zones[zone].shape_bytes;
            look_bytes += zones[zone].look_bytes;
            if( zones[zone].shape_bytes + zones[zone].look_bytes > largest )
                largest = zones[zone].shape_bytes + zones[zone].look_bytes;
        }
    }
    CHECK(zones_n == ZONES, "%d zones finished, not %d", zones_n, ZONES);
    for( int i = 0; i < TEMPLATES_MAX; i++ )
        if( g_templates[i].blocks.shape )
            move_blocks(&g_templates[i].blocks);
    for( int zone = 0; zone < ZONES; zone++ )
    {
        struct ZoneGeometry_Head const* head;
        struct ZoneGeometry_Element const* recs;

        if( !zones[zone].shape )
            continue;
        move_blocks(&zones[zone]);
        head = zones[zone].shape;
        assert(head->magic == ZONE_GEOMETRY_SHAPE_MAGIC);
        assert(head->bytes == zones[zone].shape_bytes);
        recs = ZoneGeometry_At(zones[zone].shape, head->elements);
        for( int i = 0; i < head->element_count; i++ )
        {
            int const index = ElementId_Index(ElementId_FromRaw(recs[i].element_id));

            CHECK(!in_zone[index], "element %d is in two zones", recs[i].element_id);
            in_zone[index] = 1;
            compare_element(scene, &zones[zone], head, &recs[i]);
            written++;
        }
    }
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement const* el = ToriDraw_SceneElementGet(scene, id);

        if( !el || !ToriDraw_ModelKindIsFull(el->model.kind) )
            continue;
        statics++;
        if( in_zone[ElementId_Index(ElementId_FromRaw(id))] )
            held_bytes += scene_bytes(el);
    }
    CHECK(
        written + animated_n == statics,
        "%d written + %d animated, the scene has %d",
        written,
        animated_n,
        statics);
    printf(
        "scene %d,%d: %d elements (+%d animated), %d templates | MB: zones shape %.1f look %.1f, "
        "templates %.1f + "
        "%.1f, total %.1f, scene %.1f | largest zone %.2f | write ms: zones %.1f (worst %.2f) "
        "templates %.1f | build "
        "%.1f ms, zone 1 after %.1f, 9 after %.1f\n",
        zone_x,
        zone_z,
        written,
        animated_n,
        g_template_count,
        shape_bytes / 1048576.0,
        look_bytes / 1048576.0,
        tmpl_shape / 1048576.0,
        tmpl_look / 1048576.0,
        (shape_bytes + look_bytes + tmpl_shape + tmpl_look) / 1048576.0,
        held_bytes / 1048576.0,
        largest / 1048576.0,
        write_ms,
        worst_ms,
        tmpl_ms,
        step_ms,
        t_first,
        t_nine);
    for( int zone = 0; zone < ZONES; zone++ )
        ZoneGeometry_Free(&zones[zone]);
    for( int i = 0; i < TEMPLATES_MAX; i++ )
        ZoneGeometry_Free(&g_templates[i].blocks);
}

int
main(
    int argc,
    char** argv)
{
    int scenes[24] = { 210, 391, 401, 428, 396, 432, 332, 412, 173, 362, 402, 400,
                       386, 431, 445, 320, 355, 379, 323, 410, 400, 450, 380, 330 };
    int scene_count = 12;
    char dir[1024];
    struct RSCache profile;
    struct RSCache_Dat2Disk* disk;
    struct ToriRS_IOBatch* io;
    struct ToriRS_TaskQueue* queue;
    struct Dat2BuildCache* bc;
    struct CacheProvider* provider;
    struct Assets* assets;
    struct PlatformX_IO* px;
    struct ToriDraw_Scene* scene;
    struct World* world;
    struct VarPManager varp;
    struct WorldBuilder* builder;

    if( argc < 2 )
    {
        fprintf(
            stderr, "usage: %s <directory holding cache.osrs242> [zone_x,zone_z ...]\n", argv[0]);
        return 2;
    }
    if( argc > 2 )
        for( scene_count = 0; scene_count + 2 < argc && scene_count < 12; scene_count++ )
            if( sscanf(
                    argv[scene_count + 2],
                    "%d,%d",
                    &scenes[scene_count * 2],
                    &scenes[scene_count * 2 + 1]) != 2 )
                return 2;
    ToriMem_Init();
    snprintf(dir, sizeof(dir), "%s/cache.osrs242", argv[1]);
    if( !RSCache_ProfileByName("osrs242", &profile) )
        abort();
    disk = RSCache_Dat2DiskNewFromDirectory(dir);
    if( !disk )
    {
        printf("zone_geometry_test: no cache at %s\n", dir);
        return 2;
    }
    RSCache_Dat2DiskSetProfile(disk, &profile);
    io = ToriRS_IOBatch_New();
    queue = ToriRS_TaskQueue_New();
    bc = dat2_buildcache_new();
    provider = dat2_buildcache_as_provider(bc);
    CacheProvider_SetAssetQueue(provider, queue);
    struct CoopBridge* const coop = CoopBridge_New(queue, queue, NULL);
    CacheProvider_SetCoop(provider, coop);
    assets = Assets_New(ToriRS_TaskQueue_Triggers(queue));
    Dat2BuildCache_AttachAssets(bc, assets);
    AssetCache_RegisterLoaders(assets, provider);
    CacheProvider_SetProfile(provider, &profile);
    px = PlatformX_IO_New();
    PlatformX_IO_InitDat2Disk(px, disk);
    ToriDraw_Init();
    scene = ToriDraw_SceneNew(0, TORIDRAW_SCRATCH_BUFFER_HIGH_8K);
    world = World_New();
    VarPManager_Init(&varp);
    builder = WorldBuilder_New(world, provider, scene, &varp);
    for( int s = 0; s < scene_count; s++ )
    {
        int const zx = scenes[s * 2];
        int const zz = scenes[s * 2 + 1];
        int chunks[32];
        int count = 0;

        for( int x = (zx - 6) / 8; x <= (zx + 6) / 8; x++ )
            for( int z = (zz - 6) / 8; z <= (zz + 6) / 8; z++ )
            {
                chunks[count * 2] = x;
                chunks[count * 2 + 1] = z;
                count++;
            }
        run_task(
            queue,
            io,
            px,
            CreateTask_WorldLoad(
                provider, builder, queue, chunks, count, zx, zz, 104, NULL, NULL, NULL));
        scene_check(builder, scene, zx, zz);
    }
    WorldBuilder_Free(builder);
    World_Free(world);
    printf("zone_geometry_test: %s\n", g_failures ? "FAILED" : "OK");
    return g_failures ? 1 : 0;
}
