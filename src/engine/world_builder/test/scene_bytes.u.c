#ifndef SCENE_BYTES_U_C
#define SCENE_BYTES_U_C

/*
 * A drawn scene as bytes, for a test to compare or hash (scene_canon.c): every
 * element of a builder's static pool, its record and its model, in the order of
 * the scene's list, then the world's half, the painter's and the hidden locs.
 * Two scenes with the same bytes draw, pick and collide the same.
 */
#include "engine/world_builder/test/scene_bytes_element.h"
#include "engine/world_builder/world_builder.h"
#include "engine/world_builder/world_paint.h"
#include "engine/world_builder/world_wire_parts.h"
#include "painters/painters.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_shared_model.h"
#include "toridraw_wire.h"
#include "world/world_wire.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

struct Bytes
{
    uint8_t* at;
    size_t size;
};

/* A key names its world too: written as the order it is first met in. */
static int64_t g_keys[1 << 16];
static int64_t g_key_names[1 << 16];
static int64_t g_key_count;

static int
key_new(
    int64_t key,
    int64_t* name)
{
    size_t at = (size_t)(((uint64_t)key * 0x9e3779b97f4a7c15ull) >> 48);
    int fresh;

    while( g_keys[at] && g_keys[at] != key )
        at = (at + 1) & ((1u << 16) - 1u);
    fresh = g_keys[at] == 0;
    if( fresh )
    {
        g_keys[at] = key;
        g_key_names[at] = ++g_key_count;
    }
    *name = g_key_names[at];
    return fresh;
}

/* Its model, a shared one or a lent set of faces where it is first named and by its
 * name after. */
static void
put_model(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_SceneElement const* el)
{
    if( el->model.kind == TORIDRAWMK_MODEL )
    {
        ToriDraw_WirePutI32(out, 1);
        ToriDraw_WireModelPut(out, el->model.u.model.model);
    }
    else if( el->model.kind == TORIDRAWMK_MODEL_SHARED )
    {
        int64_t name;
        int const first = key_new(el->model.u.shared->key, &name);

        ToriDraw_WirePutI32(out, first ? 3 : 2);
        ToriDraw_WirePutI64(out, name);
        if( first )
            ToriDraw_WireModelPut(out, &el->model.u.shared->base);
    }
    else if( el->model.kind == TORIDRAWMK_MODEL_LENT_FACES )
    {
        int64_t name;
        int const first = key_new(
            ToriDraw_ModelLentFacesKey(el->model.u.lent) ^ (int64_t)0x4c454e5400000000ll, &name);

        ToriDraw_WirePutI32(out, first ? 5 : 4);
        ToriDraw_WirePutI64(out, name);
        if( first )
            ToriDraw_WireSharedFacesPut(out, el->model.u.lent);
        ToriDraw_WireModelPutPrivate(out, &el->model.u.lent->base);
    }
    else
        ToriDraw_WirePutI32(out, 0);
}

/* Its record, as element `as` of the scene. */
static void
put_element(
    struct ToriDraw_WireOut* out,
    struct ToriDraw_Scene* scene,
    int id,
    int as)
{
    struct ToriDraw_SceneElement const* const el = ToriDraw_SceneElementGet(scene, id);
    struct SceneBytesElement const rec = {
        .place = ToriDraw_SceneElementPlace(scene, el),
        .scene_id = as,
        .skeletal_play_frames = el->skeletal_play_frames,
        .anim_seq_id = el->anim_seq_id,
        .anim_frame = el->anim_frame,
        .anim_cycle = el->anim_cycle,
        .anim2_seq_id = el->anim2_seq_id,
        .anim2_frame = el->anim2_frame,
        .dynamic = el->dynamic,
        .is_skeletal = el->is_skeletal,
        .anim_external = el->anim_external,
        .anim_loop = el->anim_loop,
        .pick_aabb = el->pick_aabb,
    };

    ToriDraw_WirePut(out, &rec, sizeof(rec));
    ToriDraw_WirePutI32(out, el->animation ? 1 : 0);
    put_model(out, el);
}

/* The elements of a scene in the order they were made in, and what each is called;
 * `world` and `painter` call them so. */
struct SceneOrder
{
    int const* ids;
    int const* called;
    int count;
    struct World* world;
    struct Painter* painter;
};

static void
put_scene(
    struct ToriDraw_WireOut* out,
    struct WorldBuilder* builder,
    struct SceneOrder const* order)
{
    memset(g_keys, 0, sizeof(g_keys));
    g_key_count = 0;
    ToriDraw_WirePutI32(out, 1);
    ToriDraw_WirePutI32(out, order->count);
    for( int i = 0; i < order->count; i++ )
        put_element(out, builder->scene, order->ids[i], order->called[i]);
    ToriDraw_WirePutI32(out, 2);
    World_WireScenePut(out, order->world);
    painter_wire_put(out, order->painter);
    WorldBuilder_WireHiddenPut(out, builder);
}

static struct Bytes
scene_bytes_ordered(
    struct WorldBuilder* builder,
    struct SceneOrder const* order)
{
    struct ToriDraw_WireOut out;
    struct Bytes b;

    ToriDraw_WireOutCount(&out);
    put_scene(&out, builder, order);
    b.size = out.at;
    b.at = malloc(b.size);
    assert(b.at);
    ToriDraw_WireOutInto(&out, b.at, b.size);
    put_scene(&out, builder, order);
    assert(out.at == b.size);
    return b;
}

static struct Bytes
scene_bytes(struct WorldBuilder* builder)
{
    struct ToriDraw_Scene* const scene = builder->scene;
    struct SceneOrder order = { .world = builder->world, .painter = builder->paint->painter };
    int* const ids = malloc(sizeof(int) * (size_t)(scene->elements.count + 1));
    struct Bytes b;

    assert(ids);
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
        if( ToriDraw_SceneElementPool(scene, id) == builder->static_pool )
            ids[order.count++] = id;
    order.ids = ids;
    order.called = ids;
    b = scene_bytes_ordered(builder, &order);
    free(ids);
    return b;
}

/* A World's scene half and its painter read once more, every element called what
 * `map` says. */
static void
scene_called(
    struct WorldBuilder* from,
    struct WorldBuilder* to,
    struct ToriDraw_WireMap const* map)
{
    struct World_WireReader world;
    struct PainterWireReader painter;
    struct ToriDraw_WireOut out;
    struct ToriDraw_WireIn in;

    ToriDraw_WireOutGrow(&out, (size_t)1 << 20);
    World_WireScenePut(&out, from->world);
    World_WireProvenancePut(&out, from->world);
    painter_wire_put(&out, from->paint->painter);
    ToriDraw_WireIn(&in, out.base, out.at);
    World_WireReader_Begin(&world, &in);
    PainterWireReader_Begin(&painter, &in);
    assert(in.at == in.size);
    World_WireReader_Read(&world, to->world, map, UINT32_MAX);
    World_WireReader_End(&world, to->world);
    PainterWireReader_Read(&painter, to->paint->painter, map, UINT32_MAX);
    PainterWireReader_End(&painter, to->paint->painter);
    ToriDraw_WireOutFree(&out);
}

/*
 * The bytes of a scene that was read from a region: its elements are called, and
 * come, in the order they were made in where it was made, which the region's reader
 * knows, so that they are the same as of a scene built here. `zone_x`, `zone_z`: the
 * window's.
 */
static struct Bytes
scene_bytes_of_region(
    struct WorldBuilder* live,
    struct WorldRegionReader const* region,
    int zone_x,
    int zone_z)
{
    int const slots = live->scene->elements.count;
    int* const ids = malloc(sizeof(int) * (size_t)(slots + 1));
    int* const called = malloc(sizeof(int) * (size_t)(slots + 1));
    int* const by_id = malloc(sizeof(int) * (size_t)(slots + 1));
    struct World* const world = World_New();
    struct WorldBuilder* const other =
        WorldBuilder_NewWithSource(world, &live->assets, live->scene, live->varp);
    struct SceneOrder order = { .ids = ids, .called = called, .world = world };
    struct Bytes b;

    assert(ids);
    assert(called);
    assert(by_id);
    for( int i = 0; i < slots; i++ )
        by_id[i] = -1;
    for( int w = 0; w < region->limit; w++ )
        if( region->map[w] >= 0 )
        {
            by_id[region->map[w]] = order.count;
            called[order.count] = order.count;
            ids[order.count++] = region->map[w];
        }
    World_ResetScene(world, zone_x, zone_z, live->world->_scene_size);
    WorldPaint_Reset(other->paint);
    scene_called(
        live,
        other,
        &(struct ToriDraw_WireMap){ by_id, slots, order.count, TORIDRAW_ELEMENT_INDEX_MASK });
    order.painter = other->paint->painter;
    b = scene_bytes_ordered(live, &order);
    WorldBuilder_Free(other);
    World_Free(world);
    free(ids);
    free(called);
    free(by_id);
    return b;
}

#endif
