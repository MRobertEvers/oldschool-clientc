#ifndef WORLD_SHARELIGHT_U_C
#define WORLD_SHARELIGHT_U_C

#include "telemetry/telemetry.h"
#include "mem/torirs_mem.h"
#include "mem/torimem_toridraw.h"
#include "world/map/heightmap.h"
#include "sharelight_map.h"
#include "toridraw_light_model.h"
#include "toridraw_lighting.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "toridraw_shared_model.h"
#include "world_builder.h"

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct TileCoord
{
    int x;
    int z;
    int level;
};

static int
gather_adjacent_tiles(
    int world_width,
    int world_height,
    struct TileCoord* out,
    int out_size,
    int tile_x,
    int tile_z,
    int tile_level,
    int element_size_x,
    int element_size_z)
{
    int min_tile_x = tile_x;
    int max_tile_x = tile_x + (element_size_x);
    int min_tile_z = tile_z - 1;
    int max_tile_z = tile_z + (element_size_z);

    bool huh = false;

    int count = 0;

    /* State the capacity requirement up front rather than only catching the
     * write that runs off the end: this names the element footprint that is
     * too large, which is the thing that has to change. */
    assert(
        (element_size_x + 2) * (element_size_z + 2) + element_size_x + element_size_z + 2 <=
            out_size &&
        "map element footprint exceeds the share-light adjacency buffer");

    /* #region agent log */
    {
        static _Thread_local int reported = 0;
        if( !reported && (element_size_x > 6 || element_size_z > 6) )
        {
            reported = 1;
            fprintf(
                stderr,
                "sharelight: map element footprint %dx%d needs %d adjacency slots "
                "(buffer %d)\n",
                element_size_x,
                element_size_z,
                (element_size_x + 2) * (element_size_z + 2) + element_size_x +
                    element_size_z + 2,
                out_size);
        }
    }
    /* #endregion */

    for( int level = tile_level; level <= tile_level + 1; level++ )
    {
        for( int x = min_tile_x; x <= max_tile_x; x++ )
        {
            for( int z = min_tile_z; z <= max_tile_z; z++ )
            {
                if( x < 0 || z < 0 || x >= world_width || z >= world_height || level < 0 ||
                    level >= WORLD_MAP_TERRAIN_LEVELS )
                    continue;
                if( (!huh && x < max_tile_x && z < max_tile_z && (z >= tile_z || x >= tile_x)) )
                    continue;

                assert(count < out_size);
                out[count++] = (struct TileCoord){ .x = x, .z = z, .level = level };
            }
        }

        min_tile_x -= 1;
        huh = true;
    }

    return count;
}

/* Per thread: a world rebuild's worker half merges normals on its thread while
 * the game thread may light a loc change on its own. */
static _Thread_local int g_merge_index = 0;
static _Thread_local int g_vertex_a_merge_index[10000] = { 0 };
static _Thread_local int g_vertex_b_merge_index[10000] = { 0 };

/*
 * Scratch hash for the editor's merges (we_merge_normals_sided): buckets the
 * OTHER model's vertex positions so each of this model's vertices probes a
 * chain instead of scanning every other vertex. Grow-only: a malloc a call
 * would dominate.
 *
 * head[] entries are stamped with the build serial rather than cleared, so a
 * new pair costs O(vertices inserted), not O(table).
 *
 * It lives on the builder (struct WorldBuilderSlh), not in file statics: a
 * stepped build lights a few columns per step, and another builder's begin
 * released the statics in between.
 */

/* Back to empty: the next slh_reserve grows it again. Called with the
 * builder's transient maps, so the table lives one build, not the process. */
static void
slh_release(struct WorldBuilderSlh* slh)
{
    assert(slh);
    ToriMem_Free(ToriMem_Scene(), slh->head);
    ToriMem_Free(ToriMem_Scene(), slh->serial);
    ToriMem_Free(ToriMem_Scene(), slh->next);
    ToriMem_Free(ToriMem_Scene(), slh->colours);
    slh->head = NULL;
    slh->serial = NULL;
    slh->next = NULL;
    slh->colours = NULL;
    slh->bucket_cap = 0;
    slh->next_cap = 0;
    slh->colour_faces = 0;
    slh->build = 0;
}

static inline uint32_t
slh_hash(
    int x,
    int y,
    int z)
{
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;
    h ^= h >> 15;
    return h;
}

static void
slh_reserve(
    struct WorldBuilderSlh* slh,
    int vertex_count)
{
    int want_buckets = 16;
    assert(slh);
    while( want_buckets < vertex_count * 2 )
        want_buckets <<= 1;
    if( want_buckets > slh->bucket_cap )
    {
        ToriMem_Free(ToriMem_Scene(), slh->head);
        ToriMem_Free(ToriMem_Scene(), slh->serial);
        slh->head = ToriMem_Alloc(ToriMem_Scene(), (size_t)want_buckets * sizeof(*slh->head));
        assert(slh->head);
        slh->serial = ToriMem_Calloc(ToriMem_Scene(), (size_t)want_buckets, sizeof(*slh->serial));
        assert(slh->serial);
        slh->bucket_cap = want_buckets;
        slh->build = 0;
    }
    if( vertex_count > slh->next_cap )
    {
        ToriMem_Free(ToriMem_Scene(), slh->next);
        slh->next_cap = vertex_count * 2;
        slh->next = ToriMem_Alloc(ToriMem_Scene(), (size_t)slh->next_cap * sizeof(*slh->next));
        assert(slh->next);
    }
}

/**
 * Hide the seam: every face whose three corners all landed on the neighbour
 * stops being drawn, because the neighbour's own face is there instead.
 *
 * This is the write the topology loan is shaped around. face_infos is the one
 * face array a sharelight placement does NOT borrow, and the only reason it
 * does not is this loop -- lend it and one segment's seam disappears at every
 * placement of the same wall in the scene. The assert is what says so at the
 * write rather than three rooms away.
 */
static void
hide_merged_faces(
    struct ToriDraw_Model* model,
    const int* vertex_merge_index)
{
    int face_count;
    faceint_t const* fa;
    faceint_t const* fb;
    faceint_t const* fc;
    bool own;
    int face;

    assert(model);
    assert(vertex_merge_index);

    face_count = model->face_count;
    fa = model->face_indices_a;
    fb = model->face_indices_b;
    fc = model->face_indices_c;
    own = false;

    for( face = 0; face < face_count; face++ )
    {
        if( vertex_merge_index[fa[face]] != g_merge_index ||
            vertex_merge_index[fb[face]] != g_merge_index ||
            vertex_merge_index[fc[face]] != g_merge_index )
            continue;

        /* A clone shares its template's words until here: the first seam
         * face makes them this placement's own (the scope is the world's
         * arena), and every later write lands in them. */
        if( !own )
        {
            ToriDraw_ModelFaceInfosMakeOwn(model);
            own = true;
        }
        ToriDraw_FaceInfosSet(&model->face_infos, face, 2);
    }
}

/*
 * Largest map-element footprint, in tiles, that share-lighting supports.
 *
 * gather_adjacent_tiles emits the element's own far edge on its own level, then
 * its whole footprint plus a one-tile skirt on the level above, so it can write
 *
 *     (size + 2) * (size + 2) + 2 * size + 2
 *
 * entries. The old fixed 96 was only good up to a 6x6 element — a 7x7 already
 * needs 97 — and the buffer it fills is a stack array in we_merge_gatherer, so
 * overrunning it corrupts that frame rather than anything a sanitizer watches.
 * The 2012 QBD arena has larger platform locs, and the assert below caught one.
 */
#define SHARELIGHT_MAX_ELEMENT_TILES 32
#define ADJACENT_TILES_COUNT                                                  \
    ((SHARELIGHT_MAX_ELEMENT_TILES + 2) * (SHARELIGHT_MAX_ELEMENT_TILES + 2) + \
     2 * SHARELIGHT_MAX_ELEMENT_TILES + 2)

/*
 * Before a lent placement's lighting: it writes the builder's scratch, not
 * the block it shares with its template (ToriDraw_LitColoursBeginWrite).
 */
static void
sharelight_colours_begin(
    struct WorldBuilder* builder,
    struct ToriDraw_SceneElement* scene_element)
{
    struct WorldBuilderSlh* slh;
    int fc;

    assert(builder);
    assert(scene_element);
    if( scene_element->model.kind != TORIDRAWMK_MODEL_LENT_FACES )
        return;
    slh = &builder->slh;
    fc = scene_element->model.u.lent->base.face_count;
    if( fc > slh->colour_faces )
    {
        ToriMem_Free(ToriMem_Scene(), slh->colours);
        slh->colour_faces = fc * 2;
        slh->colours =
            ToriMem_Alloc(ToriMem_Scene(), (size_t)slh->colour_faces * 3u * sizeof(*slh->colours));
        assert(slh->colours);
    }
    ToriDraw_LitColoursBeginWrite(scene_element->model, slh->colours, slh->colour_faces);
}

/*
 * A lent placement is lit once, here or in the default pass, and nothing
 * writes its colours after: share them with every identical placement of the
 * same world (ToriDraw_LitColoursIntern). A lender's own arrays move into a
 * block in the world's arena, where the placement's memory is.
 */
static void
sharelight_intern_colours(
    struct WorldBuilder* builder,
    struct ToriDraw_SceneElement* scene_element)
{
    struct ToriDraw_LitColoursStore* store;
    struct WorldMemScope scope;

    assert(builder);
    assert(scene_element);
    if( scene_element->model.kind != TORIDRAWMK_MODEL_LENT_FACES )
        return;
    /* The store is the scene's: made outside the scope. */
    store = ToriDraw_SceneLitColours(builder->scene);
    scope = world_shared_scope(builder);
    ToriDraw_LitColoursIntern(store, scene_element->model, world_shared_key(0));
    world_mem_scope_leave(scope);
}

/* Alloc order matters: CalculateVertexNormals seeds merged_normals from the
 * base normals only if merged is already allocated. */
static void
sharelight_ensure_normals(struct ToriDraw_Model* dm)
{
    assert(dm);
    if( ToriDraw_ModelColdRead(dm)->normals )
        return;
    ToriDraw_ModelAllocNormals(dm);
    ToriDraw_ModelAllocMergedNormals(dm);
    ToriDraw_ModelCalculateVertexNormals(dm);
}

static bool
sharelight_should_hide_faces_for_merge(
    int primary_slevel,
    int adjacent_slevel)
{
    (void)primary_slevel;
    (void)adjacent_slevel;
    return primary_slevel == adjacent_slevel;
}

#endif
