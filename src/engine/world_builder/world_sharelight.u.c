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
 * Scratch hash for merge_normals: buckets the OTHER model's vertex positions so
 * each of this model's vertices probes a chain instead of scanning every other
 * vertex. Grow-only, reused across the whole build (a rebuild calls
 * merge_normals tens of thousands of times; per-call malloc would dominate).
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

static void
merge_normals(
    struct WorldBuilderSlh* slh,
    struct ToriDraw_Model* model,
    struct ToriDraw_Normal* vertex_normals,
    struct ToriDraw_Normal* lighting_vertex_normals,
    struct ToriDraw_Model* other_model,
    struct ToriDraw_Normal* other_vertex_normals,
    struct ToriDraw_Normal* other_lighting_vertex_normals,
    int check_offset_x,
    int check_offset_y,
    int check_offset_z,
    bool hide_faces)
{
    g_merge_index++;

    struct ToriDraw_Normal* model_a_normal = NULL;
    struct ToriDraw_Normal* model_b_normal = NULL;
    struct ToriDraw_Normal* model_a_lighting_normal = NULL;
    struct ToriDraw_Normal* model_b_lighting_normal = NULL;
    int x, y, z;

    int merged_vertex_count = 0;

    int model_vc = model->vertex_count;
    vertexint_t* model_vx = model->vertices_x;
    vertexint_t* model_vy = model->vertices_y;
    vertexint_t* model_vz = model->vertices_z;

    int other_vc = other_model->vertex_count;
    vertexint_t* other_vx = other_model->vertices_x;
    vertexint_t* other_vy = other_model->vertices_y;
    vertexint_t* other_vz = other_model->vertices_z;

    /* Bucket the other model's shareable vertices (face_count > 0) by position,
     * then probe once per own vertex. Yields exactly the (vertex, other_vertex)
     * pairs the old full cross scan found — duplicates included, since bucket
     * chains keep every vertex at a position — at O(m + n) instead of O(m * n).
     * Serial-stamped buckets make the table reusable without clearing. */
    slh_reserve(slh, other_vc);
    slh->build++;
    uint32_t const bucket_mask = (uint32_t)slh->bucket_cap - 1;
    for( int other_vertex = 0; other_vertex < other_vc; other_vertex++ )
    {
        if( other_vertex_normals[other_vertex].face_count == 0 )
            continue;
        uint32_t b =
            slh_hash(other_vx[other_vertex], other_vy[other_vertex], other_vz[other_vertex]) &
            bucket_mask;
        if( slh->serial[b] != slh->build )
        {
            slh->serial[b] = slh->build;
            slh->next[other_vertex] = -1;
        }
        else
            slh->next[other_vertex] = (int32_t)slh->head[b];
        slh->head[b] = (uint32_t)other_vertex;
    }

    for( int vertex = 0; vertex < model_vc; vertex++ )
    {
        model_a_normal = &vertex_normals[vertex];
        if( model_a_normal->face_count == 0 )
            continue;

        x = model_vx[vertex] - check_offset_x;
        y = model_vy[vertex] - check_offset_y;
        z = model_vz[vertex] - check_offset_z;

        uint32_t b = slh_hash(x, y, z) & bucket_mask;
        if( slh->serial[b] != slh->build )
            continue;

        model_a_lighting_normal = &lighting_vertex_normals[vertex];

        for( int32_t other_vertex = (int32_t)slh->head[b]; other_vertex != -1;
             other_vertex = slh->next[other_vertex] )
        {
            if( x != other_vx[other_vertex] || y != other_vy[other_vertex] ||
                z != other_vz[other_vertex] )
                continue;

            model_b_normal = &other_vertex_normals[other_vertex];
            model_b_lighting_normal = &other_lighting_vertex_normals[other_vertex];

            model_a_lighting_normal->x += model_b_normal->x;
            model_a_lighting_normal->y += model_b_normal->y;
            model_a_lighting_normal->z += model_b_normal->z;
            model_a_lighting_normal->face_count += model_b_normal->face_count;
            model_a_lighting_normal->merged++;

            model_b_lighting_normal->x += model_a_normal->x;
            model_b_lighting_normal->y += model_a_normal->y;
            model_b_lighting_normal->z += model_a_normal->z;
            model_b_lighting_normal->face_count += model_a_normal->face_count;
            model_b_lighting_normal->merged++;

            merged_vertex_count++;

            g_vertex_a_merge_index[vertex] = g_merge_index;
            g_vertex_b_merge_index[other_vertex] = g_merge_index;
        }
    }

    if( merged_vertex_count < 3 || !hide_faces )
        return;

    hide_merged_faces(model, g_vertex_a_merge_index);
    hide_merged_faces(other_model, g_vertex_b_merge_index);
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
 * needs 97 — and the buffer it fills is a stack array in sharelight_gather_element, so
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
    struct ToriMem_Scope scope = { 0 };

    assert(builder);
    assert(scene_element);
    if( scene_element->model.kind != TORIDRAWMK_MODEL_LENT_FACES )
        return;
    /* The store is the scene's: made outside the world's scope. */
    store = ToriDraw_SceneLitColours(builder->scene);
    if( builder->world->arena )
        scope = ToriMem_ScopeEnter(builder->world->arena);
    ToriDraw_LitColoursIntern(store, scene_element->model, World_ArenaKey(builder->world, 0));
    if( builder->world->arena )
        ToriMem_ScopeLeave(scope);
}

/* One default-lit (non-sharelight) placement: lit on its own, from nothing but
 * its own geometry and the loc's ambient and contrast. */
static void
defaultlight_element(
    struct WorldBuilder* builder,
    struct SharelightMapElement* map_element)
{
    struct ToriDraw_SceneElement* scene_element;
    struct ToriDraw_Model* dm;
    struct ToriDraw_ModelHandle hnd = { 0 };

    if( map_element->element_idx == -1 )
        return;
    scene_element = ToriDraw_SceneElementGet(builder->scene, map_element->element_idx);
    if( !scene_element || !ToriDraw_ModelKindIsFull(scene_element->model.kind) ||
        !scene_element->model.u.model.model )
        return;
    dm = scene_element->model.u.model.model;
    if( !ToriDraw_ModelIsLightable(dm) )
        return;
    hnd.kind = TORIDRAWMK_MODEL;
    hnd.u.model.model = dm;
    /* Lit once: interned colours are other placements' too. */
    assert(!ToriDraw_LitColoursIsInterned(scene_element->model));
    sharelight_colours_begin(builder, scene_element);
    ToriDraw_LightModelScene(hnd, map_element->light_attenuation, map_element->light_ambient);
    ToriDraw_ModelFreeNormals(dm);
    sharelight_intern_colours(builder, scene_element);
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

static void
world_placement_make_model(
    struct WorldBuilder* builder,
    struct WorldBuildPlacement* p);

/* Every merge placement `map_element`, anchored at (sx, sz, slevel), makes: with
 * each sharelight placement anchored on the tiles beside it
 * (gather_adjacent_tiles). A merge adds each side's own normals to the other's
 * sum and hides both sides' seam faces, so it is made once and its order
 * against the other merges is nothing: sums, and faces only ever hidden. */
static void
sharelight_gather_element(
    struct WorldBuilder* builder,
    struct SharelightMapElement* map_element,
    int sx,
    int sz,
    int slevel)
{
    struct World* world = builder->world;
    struct TileCoord adjacent_tiles[ADJACENT_TILES_COUNT];
    struct ToriDraw_SceneElement* scene_element;
    struct ToriDraw_Model* dm;
    int adjacent_tiles_count;
    int height_center;

    scene_element = ToriDraw_SceneElementGet(builder->scene, map_element->element_idx);
    if( !scene_element || !ToriDraw_ModelKindIsFull(scene_element->model.kind) ||
        !scene_element->model.u.model.model )
        return;
    dm = scene_element->model.u.model.model;
    sharelight_ensure_normals(dm);
    if( !ToriDraw_ModelIsLightable(dm) )
        return;
    height_center = heightmap_get_center(world->heightmap, sx, sz, slevel);
    adjacent_tiles_count = gather_adjacent_tiles(
        builder->sharelight_map->width,
        builder->sharelight_map->height,
        adjacent_tiles,
        ADJACENT_TILES_COUNT,
        sx,
        sz,
        slevel,
        map_element->size_x,
        map_element->size_z);

    for( int j = 0; j < adjacent_tiles_count; j++ )
    {
        struct TileCoord const at = adjacent_tiles[j];
        struct SharelightMapTile* adjacent_map_tile =
            sharelight_map_tile_at(builder->sharelight_map, at.x, at.z, at.level);

        for( int32_t kidx = adjacent_map_tile->sharelight_head; kidx != -1;
             kidx = builder->sharelight_map->pool[kidx].next )
        {
            struct SharelightMapElement* adjacent_map_element =
                &builder->sharelight_map->pool[kidx].element;
            struct ToriDraw_SceneElement* adjacent_scene_element;
            struct ToriDraw_Model* adjacent_dm;
            struct ToriMem_Scope seam_scope = { 0 };
            int check_offset_x;
            int check_offset_z;
            int check_offset_height;

            if( adjacent_map_element->element_idx == map_element->element_idx )
                continue;
            world_placement_make_model(
                builder, &builder->zones.placements[adjacent_map_element->placement]);
            adjacent_scene_element =
                ToriDraw_SceneElementGet(builder->scene, adjacent_map_element->element_idx);
            if( !adjacent_scene_element ||
                !ToriDraw_ModelKindIsFull(adjacent_scene_element->model.kind) ||
                !adjacent_scene_element->model.u.model.model )
                continue;
            adjacent_dm = adjacent_scene_element->model.u.model.model;
            if( !ToriDraw_ModelIsLightable(adjacent_dm) )
                continue;

            /* A finished zone is final: nothing merges with a placement that
             * has been lit (world_zone_finish gathers everything that
             * reaches a zone before it lights it). */
            assert(!map_element->lit);
            assert(!adjacent_map_element->lit);

            check_offset_x =
                (at.x - sx) * 128 + (adjacent_map_element->size_x - map_element->size_x) * 64;
            check_offset_z =
                (at.z - sz) * 128 + (adjacent_map_element->size_z - map_element->size_z) * 64;
            check_offset_height =
                heightmap_get_center(world->heightmap, at.x, at.z, at.level) - height_center;

            sharelight_ensure_normals(adjacent_dm);
            assert(ToriDraw_ModelColdRead(dm)->normals);
            assert(ToriDraw_ModelColdRead(dm)->merged_normals);
            assert(ToriDraw_ModelColdRead(adjacent_dm)->merged_normals);

            /* A seam's face_infos (hide_merged_faces) is the placed model's
             * own array: the world's arena. */
            if( builder->world->arena )
                seam_scope = ToriMem_ScopeEnter(builder->world->arena);
            merge_normals(
                &builder->slh,
                dm,
                ToriDraw_ModelColdRead(dm)->normals->vertex_normals,
                ToriDraw_ModelColdRead(dm)->merged_normals->vertex_normals,
                adjacent_dm,
                ToriDraw_ModelColdRead(adjacent_dm)->normals->vertex_normals,
                ToriDraw_ModelColdRead(adjacent_dm)->merged_normals->vertex_normals,
                check_offset_x,
                check_offset_height,
                check_offset_z,
                sharelight_should_hide_faces_for_merge(slevel, at.level));
            if( builder->world->arena )
                ToriMem_ScopeLeave(seam_scope);
        }
    }
}

/* Light one sharelight placement from its merged normals, all merges with it
 * made. */
static void
sharelight_apply_element(
    struct WorldBuilder* builder,
    struct SharelightMapElement* map_element)
{
    /* Scene regime base + per-loc offsets. Contrast arrives pre-scaled from
     * the loc decoder -- see LightModelScene. */
    struct ToriDraw_LightProfile const* p = ToriDraw_LightSceneProfile();
    int const light_ambient = p->ambient + map_element->light_ambient;
    int const light_attenuation = p->attenuation + map_element->light_attenuation;
    int const lightsrc_x = p->src_x;
    int const lightsrc_y = p->src_y;
    int const lightsrc_z = p->src_z;
    int const light_magnitude = (int)sqrt(
        (double)(lightsrc_x * lightsrc_x + lightsrc_y * lightsrc_y + lightsrc_z * lightsrc_z));
    int const attenuation = (light_attenuation * light_magnitude) >> 8;
    struct ToriDraw_SceneElement* scene_element;
    struct ToriDraw_Model* dm;

    scene_element = ToriDraw_SceneElementGet(builder->scene, map_element->element_idx);
    if( !scene_element || !ToriDraw_ModelKindIsFull(scene_element->model.kind) ||
        !scene_element->model.u.model.model )
        return;
    dm = scene_element->model.u.model.model;
    if( !ToriDraw_ModelIsLightable(dm) )
        return;
    /* Its own gather made them; NULL here means a placement was lit before
     * everything that reaches it was gathered, not a legitimate unlit model. */
    assert(ToriDraw_ModelColdRead(dm)->normals);
    assert(ToriDraw_ModelColdRead(dm)->merged_normals);
    /* Lit once: interned colours are other placements' too. */
    assert(!ToriDraw_LitColoursIsInterned(scene_element->model));
    sharelight_colours_begin(builder, scene_element);
    ToriDraw_ApplyLighting(
        dm->face_colors_a,
        dm->face_colors_b,
        dm->face_colors_c,
        ToriDraw_ModelColdRead(dm)->merged_normals->vertex_normals,
        ToriDraw_ModelColdRead(dm)->normals->face_normals,
        dm->face_indices_a,
        dm->face_indices_b,
        dm->face_indices_c,
        dm->face_count,
        dm->face_colors,
        dm->face_alphas,
        dm->face_textures,
        dm->face_infos,
        light_ambient,
        attenuation,
        lightsrc_x,
        lightsrc_y,
        lightsrc_z,
        dm->vertices_x,
        dm->vertices_y,
        dm->vertices_z);

    ToriDraw_ModelFreeNormals(dm);
    sharelight_intern_colours(builder, scene_element);
}

#endif
