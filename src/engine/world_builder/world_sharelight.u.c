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
             * has been lit (world_lit_zone_finish gathers everything that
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

/*
 * THE LIGHT PASS, ZONE BY ZONE. The scene's 8 x 8-tile zones, nearest its
 * centre first (the order and the zone of an element are the renderer's:
 * toridraw_scene.c td_zone_plan_new, td_zone_of_position). When a zone's unit
 * has run, every element whose position is in it is FINAL: nothing later in
 * the build writes its model.
 *
 * A placement's light depends on the placements beside it, in its own zone or
 * the next. So before a zone is lit, everything that REACHES it is gathered:
 * every sharelight placement whose adjacency (gather_adjacent_tiles) covers a
 * tile one of the zone's placements is anchored on. A gather is made once,
 * whichever zone asks for it first, and leaves the placements of zones still
 * to come with part of their sum. The gathers are listed by the zone of the
 * tiles they cover ("reach"), so that a wide loc is found from every zone it
 * touches.
 *
 * A placement anchored in one zone and positioned in the next (a wide loc:
 * the position is the footprint's middle) is lit with the zone it is
 * positioned in, after the gathers that reach its anchor.
 */

static int
world_lit_zone_clamp(
    int zone,
    int size)
{
    return zone < 0 ? 0 : zone >= size ? size - 1 : zone;
}

/* The zone of a window `size` zones a side that a position is in, clamped into
 * the window (td_zone_of_position). */
static int
world_lit_zone_of_position(
    struct ToriDraw_Position const* position,
    int size)
{
    return world_lit_zone_clamp(position->x >> 10, size) +
           world_lit_zone_clamp(position->z >> 10, size) * size;
}

static void
world_lit_zones_release(struct WorldBuildLitZones* z)
{
    assert(z);
    ToriMem_Free(ToriMem_Scene(), z->order);
    ToriMem_Free(ToriMem_Scene(), z->placements);
    ToriMem_Free(ToriMem_Scene(), z->members);
    ToriMem_Free(ToriMem_Scene(), z->member_first);
    ToriMem_Free(ToriMem_Scene(), z->reach);
    ToriMem_Free(ToriMem_Scene(), z->reach_first);
    ToriMem_Free(ToriMem_Scene(), z->gathered);
    memset(z, 0, sizeof(*z));
}

/* Nearest the centre first: Chebyshev rings, then distance, then row and
 * column (td_zone_plan_new's order). */
static void
world_lit_zones_order(struct WorldBuildLitZones* z)
{
    int const zones = z->size * z->size;
    int const centre = z->size / 2;
    int count = 0;

    for( int ring = 0; count < zones; ring++ )
    {
        int const first = count;

        for( int k = 0; k < zones; k++ )
        {
            int const dx = abs(k % z->size - centre);
            int const dz = abs(k / z->size - centre);
            int const dist = dx * dx + dz * dz;
            int at;

            if( (dx > dz ? dx : dz) != ring )
                continue;
            for( at = count; at > first; at-- )
            {
                int const other = z->order[at - 1];
                int const ox = abs(other % z->size - centre);
                int const oz = abs(other / z->size - centre);

                if( ox * ox + oz * oz <= dist )
                    break;
                z->order[at] = other;
            }
            z->order[at] = k;
            count++;
        }
    }
}

/* The zones a gather of `p` covers tiles of, as gather_adjacent_tiles lists
 * them: from one tile before its anchor to its footprint's far edge. */
static void
world_lit_placement_reach(
    struct WorldBuilder const* builder,
    struct WorldBuildLitPlacement const* p,
    int* x0,
    int* z0,
    int* x1,
    int* z1)
{
    struct SharelightMapElement const* e = &builder->sharelight_map->pool[p->pool_index].element;
    int const size = builder->lit_zones.size;

    *x0 = world_lit_zone_clamp((p->x - 1) >> 3, size);
    *z0 = world_lit_zone_clamp((p->z - 1) >> 3, size);
    *x1 = world_lit_zone_clamp((p->x + e->size_x) >> 3, size);
    *z1 = world_lit_zone_clamp((p->z + e->size_z) >> 3, size);
}

/* A bucket list's index array: counts are added at [k + 2]; this makes
 * [k + 1] the start of bucket k; filling through [k + 1]++ then leaves [k] its
 * start and [k + 1] its end. Returns the number of entries. */
static int
world_lit_starts(
    int* first,
    int buckets)
{
    for( int k = 2; k < buckets + 2; k++ )
        first[k] += first[k - 1];
    return first[buckets + 1];
}

/* Lists every placement by the zone it is finished with, and every sharelight
 * one by the zones it reaches. */
static void
world_lit_zones_build(struct WorldBuilder* builder)
{
    struct WorldBuildLitZones* z = &builder->lit_zones;
    struct SharelightMap* map = builder->sharelight_map;
    int zones;
    int n = 0;

    assert(!z->order);
    assert(map->width == map->height);
    z->size = (map->width + TORIDRAW_ZONE_TILES - 1) / TORIDRAW_ZONE_TILES;
    zones = z->size * z->size;
    z->order = ToriMem_Alloc(ToriMem_Scene(), (size_t)zones * sizeof(*z->order));
    assert(z->order);
    world_lit_zones_order(z);
    z->placements =
        ToriMem_Alloc(ToriMem_Scene(), (size_t)(map->pool_count + 1) * sizeof(*z->placements));
    assert(z->placements);
    z->members =
        ToriMem_Alloc(ToriMem_Scene(), (size_t)(map->pool_count + 1) * sizeof(*z->members));
    assert(z->members);
    z->member_first = ToriMem_Calloc(ToriMem_Scene(), (size_t)zones + 2, sizeof(*z->member_first));
    assert(z->member_first);
    z->reach_first = ToriMem_Calloc(ToriMem_Scene(), (size_t)zones + 2, sizeof(*z->reach_first));
    assert(z->reach_first);
    z->gathered = ToriMem_Calloc(ToriMem_Scene(), (size_t)zones, sizeof(*z->gathered));
    assert(z->gathered);

    for( int sx = 0; sx < map->width; sx++ )
        for( int sz = 0; sz < map->height; sz++ )
            for( int slevel = 0; slevel < map->levels; slevel++ )
            {
                struct SharelightMapTile const* tile = sharelight_map_tile_at(map, sx, sz, slevel);

                for( int shared = 1; shared >= 0; shared-- )
                    for( int32_t pi = shared ? tile->sharelight_head : tile->defaultlight_head;
                         pi != -1;
                         pi = map->pool[pi].next )
                    {
                        struct WorldBuildLitPlacement* p = &z->placements[n++];
                        struct ToriDraw_SceneElement const* el = NULL;

                        if( map->pool[pi].element.element_idx >= 0 )
                            el = ToriDraw_SceneElementGet(
                                builder->scene, map->pool[pi].element.element_idx);
                        p->pool_index = pi;
                        p->x = (int16_t)sx;
                        p->z = (int16_t)sz;
                        p->level = (uint8_t)slevel;
                        p->shared = (uint8_t)shared;
                        p->gathered = 0;
                        p->zone = el ? world_lit_zone_of_position(&el->world_position, z->size)
                                     : (sx >> 3) + (sz >> 3) * z->size;
                        z->member_first[p->zone + 2]++;
                        if( shared )
                        {
                            int x0, z0, x1, z1;

                            world_lit_placement_reach(builder, p, &x0, &z0, &x1, &z1);
                            for( int rz = z0; rz <= z1; rz++ )
                                for( int rx = x0; rx <= x1; rx++ )
                                    z->reach_first[rx + rz * z->size + 2]++;
                        }
                    }
            }
    assert(n == map->pool_count);
    z->placement_count = n;
    (void)world_lit_starts(z->member_first, zones);
    z->reach = ToriMem_Alloc(
        ToriMem_Scene(), (size_t)(world_lit_starts(z->reach_first, zones) + 1) * sizeof(*z->reach));
    assert(z->reach);
    for( int i = 0; i < n; i++ )
    {
        struct WorldBuildLitPlacement const* p = &z->placements[i];

        z->members[z->member_first[p->zone + 1]++] = i;
        if( p->shared )
        {
            int x0, z0, x1, z1;

            world_lit_placement_reach(builder, p, &x0, &z0, &x1, &z1);
            for( int rz = z0; rz <= z1; rz++ )
                for( int rx = x0; rx <= x1; rx++ )
                    z->reach[z->reach_first[rx + rz * z->size + 1]++] = i;
        }
    }
}

/* Every gather that covers a tile of zone `zone`, made if it has not been. */
static void
world_lit_zone_gather(
    struct WorldBuilder* builder,
    int zone)
{
    struct WorldBuildLitZones* z = &builder->lit_zones;

    if( z->gathered[zone] )
        return;
    z->gathered[zone] = 1;
    for( int r = z->reach_first[zone]; r < z->reach_first[zone + 1]; r++ )
    {
        struct WorldBuildLitPlacement* p = &z->placements[z->reach[r]];

        if( p->gathered )
            continue;
        p->gathered = 1;
        sharelight_gather_element(
            builder, &builder->sharelight_map->pool[p->pool_index].element, p->x, p->z, p->level);
    }
}

/* Light every placement of `zone`: its elements are final after this. */
static void
world_lit_zone_finish(
    struct WorldBuilder* builder,
    struct WorldBuildLighting* cur,
    int zone)
{
    struct WorldBuildLitZones* z = &builder->lit_zones;
    int const end = z->member_first[zone + 1];
    double t0 = wb_timing_on() ? wb_now_ms() : 0.0;

    for( int m = z->member_first[zone]; m < end; m++ )
    {
        struct WorldBuildLitPlacement const* p = &z->placements[z->members[m]];

        if( p->shared )
            world_lit_zone_gather(builder, (p->x >> 3) + (p->z >> 3) * z->size);
    }
    if( wb_timing_on() )
    {
        double const t = wb_now_ms();

        cur->t_merge += t - t0;
        t0 = t;
    }
    for( int m = z->member_first[zone]; m < end; m++ )
    {
        struct WorldBuildLitPlacement const* p = &z->placements[z->members[m]];
        struct SharelightMapElement* e = &builder->sharelight_map->pool[p->pool_index].element;

        assert(!e->lit);
        if( p->shared )
            sharelight_apply_element(builder, e);
        else
            defaultlight_element(builder, e);
        e->lit = true;
    }
    if( wb_timing_on() )
        cur->t_apply += wb_now_ms() - t0;
}

#include "world_zone_final.u.c"

enum WorldLightStage
{
    WORLD_LIGHT_ZONES_BUILD = 0,
    WORLD_LIGHT_ZONES,
    WORLD_LIGHT_DONE,
};

static void
world_build_lighting_init(
    struct WorldBuilder* builder,
    struct WorldBuildLighting* cur)
{
    assert(builder);
    assert(builder->sharelight_map);
    assert(cur);
    memset(cur, 0, sizeof(*cur));
    cur->stage = WORLD_LIGHT_ZONES_BUILD;
    world_lit_zones_release(&builder->lit_zones);
    world_zone_final_release(&builder->zone_final);
}

/* One unit of the pass: the zone lists, then one zone with something to light
 * a unit. Returns 1 once the pass is complete (and has printed its
 * TORIRS_REBUILD_TIMING line). */
static int
world_build_lighting_step(
    struct WorldBuilder* builder,
    struct WorldBuildLighting* cur)
{
    struct WorldBuildLitZones* z;

    assert(builder);
    assert(builder->sharelight_map);
    assert(cur);
    z = &builder->lit_zones;

    if( cur->stage == WORLD_LIGHT_ZONES_BUILD )
    {
        double const t0 = wb_timing_on() ? wb_now_ms() : 0.0;

        world_lit_zones_build(builder);
        if( wb_timing_on() )
            cur->t_lists += wb_now_ms() - t0;
        cur->stage = WORLD_LIGHT_ZONES;
        return 0;
    }
    assert(cur->stage == WORLD_LIGHT_ZONES);
    while( cur->at < z->size * z->size )
    {
        int const zone = z->order[cur->at++];

        int const empty = z->member_first[zone] == z->member_first[zone + 1];

        if( !empty )
            world_lit_zone_finish(builder, cur, zone);
        world_zone_final_note(builder, zone, z->size);
        if( !empty )
            break;
    }
    if( cur->at < z->size * z->size )
        return 0;
    cur->stage = WORLD_LIGHT_DONE;
    world_lit_zones_release(z);
    if( wb_timing_on() )
        TORI_TELEM_LINE(
            REBUILD_TIMING,
            "rebuild_timing: lighting lists=%.1fms merge=%.1fms apply=%.1fms\n",
            cur->t_lists,
            cur->t_merge,
            cur->t_apply);
    return 1;
}

/* The whole pass at once: the blocking build's End. */
static void
world_build_lighting(struct WorldBuilder* builder)
{
    struct WorldBuildLighting cur;

    world_build_lighting_init(builder, &cur);
    while( !world_build_lighting_step(builder, &cur) )
    {
    }
}

#endif
