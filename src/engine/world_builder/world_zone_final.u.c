#ifndef WORLD_ZONE_FINAL_U_C
#define WORLD_ZONE_FINAL_U_C

/*
 * TORIRS_ZONE_FINAL_CHECK=1: what the build has finished is FINAL.
 *
 * THE REGION -- everything of the World and the painter that a scene part
 * carries (World_WireScenePut, painter_wire_put, the hidden locs) -- is summed
 * when it is complete, before any zone's models, and again when the build is
 * over. And every ZONE: every
 * element of it -- its record and its model's bytes, as they would be written
 * to a scene part -- is summed when the zone is finished and again when the
 * build is over; a zone that moved in between aborts the process and is
 * named. In any build, asserts or not: tools/world_build_hash.py runs with it
 * on. It costs about as much as writing the scene twice.
 */

#include "painters/painters.h"
#include "toridraw_wire.h"
#include "world/world_wire.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_wb_env_zone_final_check = -1;
#define WB_ENV_ZONE_FINAL_CHECK() wb_env_on("TORIRS_ZONE_FINAL_CHECK", &g_wb_env_zone_final_check)

static void
world_zone_final_release(struct WorldBuildZoneFinal* f)
{
    assert(f);
    ToriMem_Free(ToriMem_Scene(), f->sums);
    ToriMem_Free(ToriMem_Scene(), f->finished);
    memset(f, 0, sizeof(*f));
}

static uint64_t
world_zone_final_mix(
    uint64_t h,
    void const* bytes,
    size_t size)
{
    uint8_t const* p = bytes;

    for( size_t i = 0; i < size; i++ )
        h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

/* The sum of zone `zone`'s elements: this build's static elements whose
 * position is in it, in the order they were made. */
static uint64_t
world_zone_final_sum(
    struct WorldBuilder* builder,
    int zone,
    int* out_elements)
{
    struct ToriDraw_Scene* scene = builder->scene;
    uint64_t h = 1469598103934665603ull;

    *out_elements = 0;
    for( int id = scene->elements.head; id != TORIDRAW_INTRUSIVE_NIL;
         id = scene->elements.nodes[id].next )
    {
        struct ToriDraw_SceneElement const* el = ToriDraw_SceneElementGet(scene, id);
        struct ToriDraw_SceneElement rec;

        if( !el || ToriDraw_SceneElementPool(scene, id) != builder->static_pool ||
            world_zone_of_position(&el->world_position, builder->zone_final.size) != zone )
            continue;
        /* The record with no address in it (as wr_put_element). */
        memcpy(&rec, el, sizeof(rec));
        memset(&rec.model, 0, sizeof(rec.model));
        rec.animation = NULL;
        rec.secondary_animation = NULL;
        rec.skeletal_animation = NULL;
        rec.posed_track = NULL;
        rec.posed_track2 = NULL;
        h = world_zone_final_mix(h, &rec, sizeof(rec));
        (*out_elements)++;
        if( ToriDraw_ModelKindIsFull(el->model.kind) && el->model.kind != TORIDRAWMK_MODEL_HD )
        {
            struct ToriDraw_Model const* model = ToriDraw_ModelRead(el->model);
            struct ToriDraw_WireOut out;
            uint8_t* bytes;

            ToriDraw_WireOutCount(&out);
            ToriDraw_WireModelPut(&out, model);
            bytes = ToriMem_Alloc(ToriMem_Scene(), out.at);
            assert(bytes);
            ToriDraw_WireOutInto(&out, bytes, out.at);
            ToriDraw_WireModelPut(&out, model);
            h = world_zone_final_mix(h, bytes, out.at);
            ToriMem_Free(ToriMem_Scene(), bytes);
        }
    }
    return h;
}

/* Zone `zone` of `size` a side has just been finished. */
static void
world_zone_final_note(
    struct WorldBuilder* builder,
    int zone,
    int size)
{
    struct WorldBuildZoneFinal* f = &builder->zone_final;
    int elements;

    if( !WB_ENV_ZONE_FINAL_CHECK() )
        return;
    if( !f->sums )
    {
        f->size = size;
        f->sums = ToriMem_Calloc(ToriMem_Scene(), (size_t)(size * size), sizeof(*f->sums));
        f->finished = ToriMem_Calloc(ToriMem_Scene(), (size_t)(size * size), sizeof(*f->finished));
        assert(f->sums);
        assert(f->finished);
    }
    assert(f->size == size);
    assert(!f->finished[zone]);
    f->finished[zone] = 1;
    f->sums[zone] = world_zone_final_sum(builder, zone, &elements);
}

/* The region as a scene part would carry it. */
static uint64_t
world_region_final_sum(struct WorldBuilder* builder)
{
    struct World* world = builder->world;
    bool const was_complete = world->load_complete;
    struct ToriDraw_WireOut out;
    uint8_t* bytes;
    uint64_t h;

    /* The writer takes a finished World; what it writes is, all but this. */
    world->load_complete = true;
    ToriDraw_WireOutCount(&out);
    World_WireScenePut(&out, world);
    painter_wire_put(&out, builder->paint->painter);
    bytes = ToriMem_Alloc(ToriMem_Scene(), out.at);
    assert(bytes);
    ToriDraw_WireOutInto(&out, bytes, out.at);
    World_WireScenePut(&out, world);
    painter_wire_put(&out, builder->paint->painter);
    world->load_complete = was_complete;
    h = world_zone_final_mix(1469598103934665603ull, bytes, out.at);
    h = world_zone_final_mix(
        h, builder->hidden_locs, (size_t)builder->hidden_loc_count * sizeof(*builder->hidden_locs));
    ToriMem_Free(ToriMem_Scene(), bytes);
    return h;
}

static void
world_region_final_note(struct WorldBuilder* builder)
{
    if( !WB_ENV_ZONE_FINAL_CHECK() )
        return;
    world_zone_final_release(&builder->zone_final);
    builder->zone_final.region = world_region_final_sum(builder);
    builder->zone_final.region_noted = 1;
}

/* The build is over: every zone was finished, and is what it was then. */
static void
world_zone_final_check(struct WorldBuilder* builder)
{
    struct WorldBuildZoneFinal* f = &builder->zone_final;
    int elements_all = 0;

    if( !f->sums )
        return;
    if( !f->region_noted || f->region != world_region_final_sum(builder) )
    {
        fprintf(stderr, "world_zone_final: the region was changed after it was complete\n");
        abort();
    }
    for( int zone = 0; zone < f->size * f->size; zone++ )
    {
        int elements;
        uint64_t const sum = world_zone_final_sum(builder, zone, &elements);

        elements_all += elements;
        if( !f->finished[zone] || f->sums[zone] != sum )
        {
            fprintf(
                stderr,
                "world_zone_final: zone %d,%d of %d a side (%d elements) %s\n",
                zone % f->size,
                zone / f->size,
                f->size,
                elements,
                f->finished[zone] ? "was changed after it was finished" : "was never finished");
            abort();
        }
    }
    fprintf(
        stderr,
        "world_zone_final: the region and %d zones, %d elements, none changed after its zone was "
        "finished\n",
        f->size * f->size,
        elements_all);
    world_zone_final_release(f);
}

#endif
