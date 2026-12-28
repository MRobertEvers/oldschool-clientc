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

static void
put_scene(
    struct ToriDraw_WireOut* out,
    struct WorldBuilder* builder)
{
    struct ToriDraw_Scene* scene = builder->scene;
    int count = 0;

    memset(g_keys, 0, sizeof(g_keys));
    g_key_count = 0;
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
        count += ToriDraw_SceneElementPool(scene, id) == builder->static_pool;
    ToriDraw_WirePutI32(out, 1);
    ToriDraw_WirePutI32(out, count);
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement const* el = ToriDraw_SceneElementGet(scene, id);
        struct SceneBytesElement rec;

        if( ToriDraw_SceneElementPool(scene, id) != builder->static_pool )
            continue;
        rec = (struct SceneBytesElement){
            .place = ToriDraw_SceneElementPlace(scene, el),
            .scene_id = el->scene_id,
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
                ToriDraw_ModelLentFacesKey(el->model.u.lent) ^ (int64_t)0x4c454e5400000000ll,
                &name);

            ToriDraw_WirePutI32(out, first ? 5 : 4);
            ToriDraw_WirePutI64(out, name);
            if( first )
                ToriDraw_WireSharedFacesPut(out, el->model.u.lent);
            ToriDraw_WireModelPutPrivate(out, &el->model.u.lent->base);
        }
        else
            ToriDraw_WirePutI32(out, 0);
    }
    ToriDraw_WirePutI32(out, 2);
    World_WireScenePut(out, builder->world);
    painter_wire_put(out, builder->paint->painter);
    WorldBuilder_WireHiddenPut(out, builder);
}

static struct Bytes
scene_bytes(struct WorldBuilder* builder)
{
    struct ToriDraw_WireOut out;
    struct Bytes b;

    ToriDraw_WireOutCount(&out);
    put_scene(&out, builder);
    b.size = out.at;
    b.at = malloc(b.size);
    assert(b.at);
    ToriDraw_WireOutInto(&out, b.at, b.size);
    put_scene(&out, builder);
    assert(out.at == b.size);
    return b;
}

#endif
