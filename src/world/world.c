#include "world.h"
#include "torirs_env.h"
#include "mem/torirs_mem.h"

#include "features/features.h"

#include "entity_pathing.h"
#include "world_set.h"
#include "mover_text.u.c"
/* The scenery pool is keyed by scene element index for now; see
 * World_SceneryRegister. */

#include <assert.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include "log/torirs_log.h"

static void
world_freeze_free(struct WorldEntityFreeze* f);

/* THE SCENERY BY TILE (world.h), below World_SceneryFindAt. */
static bool
world_scenery_tiles_exact(struct World const* world);
static void
world_scenery_tiles_append(
    struct World* world,
    int idx);
static void
world_scenery_tiles_unlink(
    struct World_SceneryTileIndex* index,
    int idx);
static void
world_scenery_tiles_free(struct World_SceneryTileIndex* index);

#define WORLD_PROJECTILE_ANGLE_TO_RAD 0.02454369
#define WORLD_PROJECTILE_ANGLE_TO_RPI2048 325.949

struct World*
World_New(void)
{
    struct World* world = ToriMem_Calloc(ToriMem_Scene(), 1, sizeof(struct World));
    assert(world && "Failed to allocate world");
    world->local_pid = -1;
    World_EntityListInit(&world->entities);
    return world;
}

static void
world_spotanims_free(struct WorldEntityFacet_EntitySpotanims* spotanims);
static void
world_spotanims_emit_removed(
    struct World* world,
    struct WorldEntityFacet_EntitySpotanims const* spotanims);
static void
world_npc_slot_forget(
    struct World* world,
    int idx,
    int slot);
static void
world_player_pid_forget(
    struct World* world,
    int idx,
    int pid);
static void
world_player_text_drop(
    struct World* world,
    struct WorldEntity_Player* player);

void
World_Free(struct World* world)
{
    if( !world )
        return;
    World_EventsClear(world);
    MoverText_Free(&world->mover_text);
    ToriMem_Free(ToriMem_Scene(), world->npc_by_slot);
    ToriMem_Free(ToriMem_Scene(), world->player_by_pid);
    if( world->heightmap )
        heightmap_free(world->heightmap);
    if( world->minimap )
        minimap_free(world->minimap);
    for( int i = 0; i < COLLISION_LEVELS; i++ )
    {
        if( world->collision_maps[i] )
            collision_map_free(world->collision_maps[i]);
    }
    ToriMem_Free(ToriMem_Scene(), world->events);
    ToriMem_Free(ToriMem_Scene(), world->loc_changes);
    ToriMem_Free(ToriMem_Scene(), world->seq_table.rows);
    ToriMem_Free(ToriMem_Scene(), world->seq_table.delays);
    ToriMem_Free(ToriMem_Scene(), world->seq_table.sound_frames);
    ToriMem_Free(ToriMem_Scene(), world->seq_table.spot_seq);
    ToriMem_Free(ToriMem_Scene(), world->seq_table.spot_pending);
    ToriMem_Free(ToriMem_Scene(), world->tile_flags);
    ToriMem_Free(ToriMem_Scene(), world->terrain_element);
    ToriMem_Free(ToriMem_Scene(), world->obj_raise);
    ToriMem_Free(ToriMem_Scene(), world->tile_last_occupied_cycle);
    ToriMem_Free(ToriMem_Scene(), world->mapscenes);
    ToriMem_Free(ToriMem_Scene(), world->area_sounds);
    world_scenery_tiles_free(&world->scenery_tiles);
    /* What a live npc row owns goes before its pool (the removals' snapshots
     * went with World_EventsClear above). */
    for( int ni = World_EntityPoolHead(&world->entities.npc); ni != WORLD_ENTITY_NIL;
         ni = World_EntityPoolNext(&world->entities.npc, ni) )
    {
        struct WorldEntity_NPC* npc = World_EntityPoolAt(&world->entities.npc, ni);
        World_NpcOverridesFree(world, npc);
        world_spotanims_free(&npc->spotanims);
    }
    for( int pi = World_EntityPoolHead(&world->entities.player); pi != WORLD_ENTITY_NIL;
         pi = World_EntityPoolNext(&world->entities.player, pi) )
    {
        struct WorldEntity_Player* player = World_EntityPoolAt(&world->entities.player, pi);
        world_spotanims_free(&player->spotanims);
        world_freeze_free(&player->freeze);
    }
    /* Every override was given back by its row or its snapshot above. */
    ToriMem_Free(ToriMem_Scene(), world->npc_overrides);
    World_EntityListFree(&world->entities);
    for( int i = 0; i < world->scenery_info.count; i++ )
        ToriMem_Free(ToriMem_Scene(), world->scenery_info.entries[i]);
    ToriMem_Free(ToriMem_Scene(), world->scenery_info.entries);
    ToriMem_Free(ToriMem_Scene(), world->scenery_info.hashes);
    ToriMem_Free(ToriMem_Scene(), world->scenery_info.buckets);
    ToriMem_Free(ToriMem_Scene(), world->scenery_info.chain);
    ToriMem_Free(ToriMem_Scene(), world->scenery_info.memo_loc_ids);
    ToriMem_Free(ToriMem_Scene(), world->scenery_info.memo_infos);
    ToriMem_Free(ToriMem_Scene(), world);
}

void
World_AddMapSceneIcon(
    struct World* world,
    int x,
    int z,
    int level,
    int mapscene,
    int width,
    int length)
{
    struct World_MapSceneIcon* icon;

    if( world->mapscene_count >= world->mapscene_capacity )
    {
        int new_cap = world->mapscene_capacity ? world->mapscene_capacity * 2 : 256;
        struct World_MapSceneIcon* grown = (struct World_MapSceneIcon*)ToriMem_Realloc(
            ToriMem_Scene(), world->mapscenes, (size_t)new_cap * sizeof(*grown));
        world->mapscenes = grown;
        world->mapscene_capacity = new_cap;
    }

    icon = &world->mapscenes[world->mapscene_count++];
    icon->x = x;
    icon->z = z;
    icon->level = level;
    icon->mapscene = mapscene;
    icon->width = width;
    icon->length = length;
}

void
World_AddAreaSound(
    struct World* world,
    const struct World_AreaSound* source)
{
    assert(world);
    assert(source);
    if( world->area_sound_count >= world->area_sound_capacity )
    {
        int new_cap = world->area_sound_capacity ? world->area_sound_capacity * 2 : 64;
        struct World_AreaSound* grown = (struct World_AreaSound*)ToriMem_Realloc(
            ToriMem_Scene(), world->area_sounds, (size_t)new_cap * sizeof(*grown));
        world->area_sounds = grown;
        world->area_sound_capacity = new_cap;
    }

    world->area_sounds[world->area_sound_count++] = *source;
    /* A new emitter is a change the audio layer has to notice, the same as a
     * removal: without the bump it stays bound to the generation it last
     * synchronised with and never acquires this one. */
    world->area_sound_generation++;
}

int
World_RemoveAreaSoundAt(
    struct World* world,
    int x,
    int z,
    int level)
{
    int removed = 0;

    assert(world);
    for( int i = 0; i < world->area_sound_count; )
    {
        struct World_AreaSound* entry = &world->area_sounds[i];
        if( entry->x != x || entry->z != z || entry->level != level )
        {
            i++;
            continue;
        }
        /* Order is not meaningful here -- voices are bound by (loc_id, level,
         * x, z), not by index -- so a swap-with-last beats a memmove. */
        *entry = world->area_sounds[--world->area_sound_count];
        removed++;
    }
    if( removed > 0 )
        world->area_sound_generation++;
    return removed;
}

int
World_TileFlagGet(
    struct World const* world,
    int x,
    int z,
    int level)
{
    assert(world);
    if( !world->tile_flags ||
        x < 0 ||
        z < 0 ||
        level < 0 ||
        x >= world->_scene_size ||
        z >= world->_scene_size ||
        level >= WORLD_MAP_TERRAIN_LEVELS )
        return 0;
    return world->tile_flags[x + z * world->_scene_size + level * world->_scene_size * world->_scene_size];
}

/* Same values RSCACHE_FLOFLAG_LINK_BELOW / _VIS_BELOW carry, redeclared so this
 * stays leaf — minimap.h does the same for the two flags its bake reads. */
#define WORLD_TILE_FLAG_LINK_BELOW 0x02

/* Terrain height under a fine-unit position. Line port of Client-TS getAvH
 * (Client.ts:5288), bridge clause included: the scene push-down moves a bridge
 * column's *geometry* from cache level 1 into paint level 0
 * (world_builder_end_passes, reference World.pushDown), but the
 * heightmap keeps raw cache levels. So a mover standing on a LinkBelow column
 * has to sample level+1 or it sinks to the underpass floor -- the "player walks
 * under the bridge" symptom.
 *
 * A world with no heightmap is a world that has not loaded one yet, which is a
 * legitimate state and answers flat 0. A NULL world is not: every caller knows
 * which world it is asking about. */
#define WORLD_TILE_FLAG_ROOF 0x04

int
World_RoofLevelAlongLine(
    struct World const* world,
    int level,
    int from_tile_x,
    int from_tile_z,
    int to_tile_x,
    int to_tile_z)
{
    int top = WORLD_ROOF_LEVEL_SHOW_ALL;
    int tile_x = from_tile_x;
    int tile_z = from_tile_z;
    int delta_x = to_tile_x > tile_x ? to_tile_x - tile_x : tile_x - to_tile_x;
    int delta_z = to_tile_z > tile_z ? to_tile_z - tile_z : tile_z - to_tile_z;

    assert(world);

    if( World_TileFlagGet(world, tile_x, tile_z, level) & WORLD_TILE_FLAG_ROOF )
        top = level;

    if( delta_x > delta_z )
    {
        int step = delta_x ? (delta_z * 65536) / delta_x : 0;
        /* Half a step, so the line runs through the middle of the tiles rather
         * than hugging one side of them. */
        int accumulator = 32768;

        while( tile_x != to_tile_x )
        {
            tile_x += tile_x < to_tile_x ? 1 : -1;
            if( World_TileFlagGet(world, tile_x, tile_z, level) & WORLD_TILE_FLAG_ROOF )
                top = level;
            accumulator += step;
            if( accumulator >= 65536 )
            {
                accumulator -= 65536;
                if( tile_z != to_tile_z )
                    tile_z += tile_z < to_tile_z ? 1 : -1;
                if( World_TileFlagGet(world, tile_x, tile_z, level) & WORLD_TILE_FLAG_ROOF )
                    top = level;
            }
        }
    }
    else if( delta_z > 0 )
    {
        int step = (delta_x * 65536) / delta_z;
        int accumulator = 32768;

        while( tile_z != to_tile_z )
        {
            tile_z += tile_z < to_tile_z ? 1 : -1;
            if( World_TileFlagGet(world, tile_x, tile_z, level) & WORLD_TILE_FLAG_ROOF )
                top = level;
            accumulator += step;
            if( accumulator >= 65536 )
            {
                accumulator -= 65536;
                if( tile_x != to_tile_x )
                    tile_x += tile_x < to_tile_x ? 1 : -1;
                if( World_TileFlagGet(world, tile_x, tile_z, level) & WORLD_TILE_FLAG_ROOF )
                    top = level;
            }
        }
    }

    if( World_TileFlagGet(world, to_tile_x, to_tile_z, level) & WORLD_TILE_FLAG_ROOF )
        top = level;
    return top;
}

bool
World_CoordToSceneTile(
    struct World const* world,
    int coord,
    int* out_x,
    int* out_z,
    int* out_level)
{
    int level;
    int absolute_x;
    int absolute_z;
    int tile_x;
    int tile_z;

    assert(world);
    assert(out_x);
    assert(out_z);
    assert(out_level);

    if( coord < 0 )
        return false;

    level = (coord >> 28) & 0x3;
    absolute_x = (coord >> 14) & 0x3fff;
    absolute_z = coord & 0x3fff;
    tile_x = absolute_x - world->_base_tile_x;
    tile_z = absolute_z - world->_base_tile_z;

    if( tile_x < 0 || tile_z < 0 || tile_x >= world->_scene_size || tile_z >= world->_scene_size )
        return false;
    *out_x = tile_x;
    *out_z = tile_z;
    *out_level = level;
    return true;
}

int
World_HeightAt(
    struct World const* world,
    int world_x,
    int world_z,
    int level)
{
    int real_level = level;

    assert(world);
    if( !world->heightmap )
        return 0;

    /* getAvH out-of-scene guard (Client.ts:5296): a tile outside [0,scene_size)
     * has no heightmap column, so the reference returns a flat 0 rather than
     * sampling. Without this an entity spawned/projected past the scene edge
     * (e.g. a border NPC at tile 105 in a 104-wide scene) drives an unguarded
     * base-corner read in heightmap_get_interpolated straight off the array. */
    {
        int tile_x = world_x >> 7;
        int tile_z = world_z >> 7;
        int scene_size = world->_scene_size;
        if( tile_x < 0 || tile_z < 0 || tile_x >= scene_size || tile_z >= scene_size )
            return 0;
    }

    if( level < WORLD_MAP_TERRAIN_LEVELS - 1 &&
        (World_TileFlagGet(world, world_x >> 7, world_z >> 7, 1) & WORLD_TILE_FLAG_LINK_BELOW) != 0 )
        real_level = level + 1;
    return heightmap_get_interpolated(world->heightmap, world_x, world_z, real_level);
}


#define WORLD_TILE_FLAG_VIS_BELOW 0x08

/* LINK_BELOW is a property of the whole column and is read at cache level 1,
 * which is why both helpers below ask level 1 whatever level they were given. */
static int
world_column_link_below(
    struct World const* world,
    int x,
    int z)
{
    return (World_TileFlagGet(world, x, z, 1) & WORLD_TILE_FLAG_LINK_BELOW) != 0;
}

int
World_LocPaintLevel(
    struct World const* world,
    int x,
    int z,
    int cache_level)
{
    if( cache_level < 0 || cache_level >= WORLD_MAP_TERRAIN_LEVELS )
        return cache_level;
    if( !world_column_link_below(world, x, z) )
        return cache_level;
    /* The same shuffle painter_tile_push_down_column performs: 1->0, 2->1, 3->2, 0->3. */
    return cache_level == 0 ? WORLD_MAP_TERRAIN_LEVELS - 1 : cache_level - 1;
}

/*
 * The level a terrain mesh DRAWS at, which is not the level it was authored on.
 *
 * Two flags move a floor off its own plane and this is where they are answered
 * together (reference class112.method4161 / Client-TS getVisBelowLevel):
 * VIS_BELOW drops a tile to level 0 outright, and on a LinkBelow column every
 * plane above 0 is pushed down one by the bridge shuffle. Both leave the mesh
 * on its own plane and change only the level it is culled and picked against —
 * which is why callers that want "where is this geometry" still read the mesh
 * level, and callers asking "can the player standing on level N see or click
 * this" read this.
 *
 * Shared rather than open-coded because the pick guard and the debug readout
 * have to agree with the value the world builder baked into the painter tile
 * (painter_tile_set_draw_level, RSCache_MapFloorVisBelowDrawLevel) — three
 * copies of one rule is how they drift.
 */
int
World_TerrainDrawLevel(
    struct World const* world,
    int x,
    int z,
    int mesh_level)
{
    if( mesh_level < 0 || mesh_level >= WORLD_MAP_TERRAIN_LEVELS )
        return mesh_level;
    if( (World_TileFlagGet(world, x, z, mesh_level) & WORLD_TILE_FLAG_VIS_BELOW) != 0 )
        return 0;
    if( mesh_level > 0 && world_column_link_below(world, x, z) )
        return mesh_level - 1;
    return mesh_level;
}

/*
 * Mesh level -> the level that mesh is walked from.
 *
 * A terrain pick hands back the plane the floor was AUTHORED on, and on a
 * LinkBelow column that is one above the plane the player standing on it walks:
 * the deck is cache level 1, the player is level 0. Anything that takes that
 * hit and speaks the wire — an entity position, a height sample, the tile a
 * plugin draws a marker on — has to come back down first, or it lands a storey
 * out. Feeding a raw mesh level to app_world_height is the loud case: that
 * function adds the bridge's +1 itself, so the double shift samples level 2 and
 * the marker floats 240 units over the deck.
 *
 * VIS_BELOW is not part of this and must not be: it lowers the level a mesh is
 * culled and picked against (World_TerrainDrawLevel) and leaves the geometry —
 * and the player — on their own plane.
 */
int
World_TerrainWalkLevel(
    struct World const* world,
    int x,
    int z,
    int mesh_level)
{
    if( mesh_level <= 0 || mesh_level >= WORLD_MAP_TERRAIN_LEVELS )
        return mesh_level;
    if( !world_column_link_below(world, x, z) )
        return mesh_level;
    return mesh_level - 1;
}

/*
 * Debug readouts of a column, shared so the minimenu row and the loc editor
 * panel cannot describe the same tile differently.
 *
 * Settings: one group per cache level, `[L0|L1|L2|L3]`, letters in bit order —
 * B block, L link-below, R remove-roof, V vis-below, H force-high-detail, `-`
 * for a level whose byte is zero. Spelled rather than hex because the two that
 * move a floor off its own plane are L and V, and "0x0a" does not say that at a
 * glance. The whole column, not one level: LINK_BELOW is read at cache level 1
 * and speaks for every plane, so a readout of the hovered level alone cannot
 * explain the level the tile draws at.
 */
void
World_TileSettingsText(
    struct World* world,
    int x,
    int z,
    char* out,
    int cap)
{
    static char const letters[5] = { 'B', 'L', 'R', 'V', 'H' };
    int used = 0;

    assert(out);
    assert(cap > 0);
    out[0] = '\0';
    for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS && used < cap - 1; level++ )
    {
        unsigned flags = (unsigned)World_TileFlagGet(world, x, z, level);
        int any = 0;

        if( level > 0 && used < cap - 1 )
            out[used++] = '|';
        for( int bit = 0; bit < 5 && used < cap - 1; bit++ )
            if( flags & (1u << bit) )
            {
                out[used++] = letters[bit];
                any = 1;
            }
        if( !any && used < cap - 1 )
            out[used++] = '-';
    }
    out[used] = '\0';
}

/*
 * Which cache levels of a column actually carry a terrain mesh, as digits, or
 * `-` for none.
 *
 * "There is no floor here" and "the floor is on a plane you did not expect" are
 * the two states an unclickable or blank patch of ground is in, and they look
 * identical in the viewport. A Theatre of Blood corridor answers `1` while the
 * player stands on level 0; a genuinely floorless tile answers `-`.
 */
void
World_TerrainMeshLevelsText(
    struct World* world,
    int x,
    int z,
    char* out,
    int cap)
{
    int used = 0;

    assert(out);
    assert(cap > 0);
    out[0] = '\0';
    for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS && used < cap - 1; level++ )
        if( World_TerrainElementAt(world, x, z, level) >= 0 )
            out[used++] = (char)('0' + level);
    if( used == 0 && used < cap - 1 )
        out[used++] = '-';
    out[used] = '\0';
}

int
World_LocCacheLevel(
    struct World const* world,
    int x,
    int z,
    int wire_level)
{
    if( wire_level < 0 || wire_level >= WORLD_MAP_TERRAIN_LEVELS - 1 )
        return wire_level;
    if( !world_column_link_below(world, x, z) )
        return wire_level;
    return wire_level + 1;
}

static int
world_obj_raise_idx(
    struct World const* world,
    int x,
    int z,
    int level)
{
    return x + z * world->_scene_size + level * world->_scene_size * world->_scene_size;
}

int
World_ObjRaiseGet(
    struct World const* world,
    int x,
    int z,
    int level)
{
    assert(world);
    if( !world->obj_raise ||
        x < 0 ||
        z < 0 ||
        level < 0 ||
        x >= world->_scene_size ||
        z >= world->_scene_size ||
        level >= WORLD_MAP_TERRAIN_LEVELS )
        return 0;
    return world->obj_raise[world_obj_raise_idx(world, x, z, level)];
}

void
World_ObjRaiseSetMax(
    struct World* world,
    int x,
    int z,
    int level,
    int raise)
{
    int idx;
    int16_t cur;

    assert(world);
    assert(world->obj_raise);
    /* Footprints of edge locs can spill past the scene — same skip as Get. */
    if( x < 0 || z < 0 || level < 0 || raise <= 0 ||
        x >= world->_scene_size || z >= world->_scene_size ||
        level >= WORLD_MAP_TERRAIN_LEVELS )
        return;
    idx = world_obj_raise_idx(world, x, z, level);
    cur = world->obj_raise[idx];
    if( raise > cur )
        world->obj_raise[idx] = (int16_t)raise;
}

void
World_SetProjectileTerrainHeights(
    struct World* world,
    bool on)
{
    assert(world);
    world->projectile_terrain_heights = on;
}


void
World_SetWorldSet(
    struct World* world,
    struct WorldSet const* set)
{
    assert(world);
    world->set = set;
}

void
World_SetLoadComplete(
    struct World* world,
    bool complete)
{
    assert(world);
    world->load_complete = complete;
    if( complete )
        world->load_seq++;
}

/* Exchange two equal-sized fields in place; for World_SwapScene, whose fields
 * range from an int to the 16 KB mapfunction array. */
static void
world_swap_bytes(
    void* a,
    void* b,
    size_t n)
{
    unsigned char tmp[256];
    unsigned char* pa = (unsigned char*)a;
    unsigned char* pb = (unsigned char*)b;

    while( n > 0 )
    {
        size_t const k = n < sizeof(tmp) ? n : sizeof(tmp);
        memcpy(tmp, pa, k);
        memcpy(pa, pb, k);
        memcpy(pb, tmp, k);
        pa += k;
        pb += k;
        n -= k;
    }
}

static void
world_scenery_journal_push(
    struct World* world,
    enum World_SceneryEvent event,
    int idx)
{
    struct World_SceneryJournalEntry* e =
        &world->scenery_journal[world->scenery_journal_head % WORLD_SCENERY_JOURNAL_MAX];

    e->idx = idx;
    e->event = (uint8_t)event;
    world->scenery_journal_head++;
}

#define WORLD_SWAP_FIELD(a, b, field) world_swap_bytes(&(a)->field, &(b)->field, sizeof((a)->field))

/* What a build makes: all but the window it is of. */
static void
world_swap_built(
    struct World* live,
    struct World* staged)
{
    unsigned epoch;

    /* What World_ResetSceneAlloc allocates. (The painter is the builder's:
     * WorldPaint_SwapScene.) */
    WORLD_SWAP_FIELD(live, staged, heightmap);
    WORLD_SWAP_FIELD(live, staged, collision_maps);
    WORLD_SWAP_FIELD(live, staged, minimap);
    WORLD_SWAP_FIELD(live, staged, tile_flags);
    WORLD_SWAP_FIELD(live, staged, terrain_element);
    WORLD_SWAP_FIELD(live, staged, obj_raise);
    WORLD_SWAP_FIELD(live, staged, tile_last_occupied_cycle);
    WORLD_SWAP_FIELD(live, staged, scene_cycle);

    /* What the build fills. The scenery records point into the info table, so
     * the table travels with them. */
    epoch = live->entities.scenery.epoch > staged->entities.scenery.epoch
                ? live->entities.scenery.epoch
                : staged->entities.scenery.epoch;
    WORLD_SWAP_FIELD(live, staged, entities.scenery);
    /* The tile index goes with the pool it describes (exact for the staged
     * pool when World_SceneryTilesPrepare made it so before the swap). */
    WORLD_SWAP_FIELD(live, staged, scenery_tiles);
    {
        bool const tiles_exact = live->scenery_tiles.valid && live->scenery_tiles.epoch == live->entities.scenery.epoch;
        /* A pass cached against the old pool's epoch must not match the new
         * one by coincidence: a pool reset in place bumps it, and so does
         * this. */
        live->entities.scenery.epoch = epoch + 1;
        if( tiles_exact )
            live->scenery_tiles.epoch = live->entities.scenery.epoch;
    }
    WORLD_SWAP_FIELD(live, staged, scenery_info);
    WORLD_SWAP_FIELD(live, staged, runtime_spawn_count);
    WORLD_SWAP_FIELD(live, staged, mapfuncs);
    WORLD_SWAP_FIELD(live, staged, mapfunc_count);
    WORLD_SWAP_FIELD(live, staged, mapscenes);
    WORLD_SWAP_FIELD(live, staged, mapscene_count);
    WORLD_SWAP_FIELD(live, staged, mapscene_capacity);
    WORLD_SWAP_FIELD(live, staged, area_sounds);
    WORLD_SWAP_FIELD(live, staged, area_sound_count);
    WORLD_SWAP_FIELD(live, staged, area_sound_capacity);

    /* What World_ResetSceneAlloc resets, on the world that keeps its readers. */
    live->scenery_pick_count = 0;
    live->scenery_changed_count = 0;
    live->scenery_changed_overflow = true;
    live->geometry_serial++;
    live->area_sound_generation++;
    /* Every record is another: a reader of the journal is as far behind as one that
     * lost records, and reads the pool (World_SceneryJournalAt). */
    live->scenery_journal_head += WORLD_SCENERY_JOURNAL_MAX + 1u;
}

/* `world` is a scene and nothing else: no entity, event or listener of its own is
 * lost in an exchange. */
static void
world_assert_scene_only(struct World const* world)
{
    assert(world->event_count == 0);
    assert(world->entities.player.active_count == 0);
    assert(world->entities.npc.active_count == 0);
    assert(world->entities.obj_stack.active_count == 0);
    assert(world->entities.projectile.active_count == 0);
    assert(world->entities.spotanim.active_count == 0);
    assert(world->entities.plugin_object.active_count == 0);
}

void
World_SwapScene(
    struct World* live,
    struct World* staged)
{
    assert(live);
    assert(staged);
    assert(live != staged);
    /* Only a finished build is swapped in. */
    assert(staged->load_complete);
    world_assert_scene_only(staged);
    /* The live world's removals are drained first (App_WorldDrainEntityRemoved). */
    assert(live->event_count == 0);

    WORLD_SWAP_FIELD(live, staged, _base_tile_x);
    WORLD_SWAP_FIELD(live, staged, _base_tile_z);
    WORLD_SWAP_FIELD(live, staged, _chunk_sw_x);
    WORLD_SWAP_FIELD(live, staged, _chunk_sw_z);
    WORLD_SWAP_FIELD(live, staged, _chunk_ne_x);
    WORLD_SWAP_FIELD(live, staged, _chunk_ne_z);
    WORLD_SWAP_FIELD(live, staged, _offset_x);
    WORLD_SWAP_FIELD(live, staged, _offset_z);
    WORLD_SWAP_FIELD(live, staged, _scene_size);
    world_swap_built(live, staged);
    /* And what the build's end sets (World_SetLoadComplete(true)). */
    live->load_complete = true;
    live->load_seq++;
    staged->load_complete = false;
}

void
World_DropForGame(struct World* world)
{
    assert(world);
    if( world->minimap )
        minimap_free(world->minimap);
    world->minimap = NULL;
    for( int i = 0; i < COLLISION_LEVELS; i++ )
    {
        if( world->collision_maps[i] )
            collision_map_free(world->collision_maps[i]);
        world->collision_maps[i] = NULL;
    }
    ToriMem_Free(ToriMem_Scene(), world->obj_raise);
    ToriMem_Free(ToriMem_Scene(), world->tile_last_occupied_cycle);
    ToriMem_Free(ToriMem_Scene(), world->mapscenes);
    ToriMem_Free(ToriMem_Scene(), world->area_sounds);
    world->obj_raise = NULL;
    world->tile_last_occupied_cycle = NULL;
    world->mapscenes = NULL;
    world->mapscene_count = 0;
    world->mapscene_capacity = 0;
    world->area_sounds = NULL;
    world->area_sound_count = 0;
    world->area_sound_capacity = 0;
    World_EntityPoolFree(&world->entities.scenery);
}

void
World_LeaveScene(
    struct World* live,
    struct World* empty)
{
    assert(live);
    assert(empty);
    assert(live != empty);
    assert(!empty->heightmap);
    world_assert_scene_only(empty);
    assert(live->event_count == 0);
    world_swap_built(live, empty);
    live->load_complete = false;
}

#undef WORLD_SWAP_FIELD

static void
World_ResetSceneAlloc(
    struct World* world,
    int scene_size)
{
    if( world->heightmap )
        heightmap_free(world->heightmap);
    if( world->minimap )
        minimap_free(world->minimap);
    for( int i = 0; i < COLLISION_LEVELS; i++ )
    {
        if( world->collision_maps[i] )
            collision_map_free(world->collision_maps[i]);
        world->collision_maps[i] = NULL;
    }

    /* Scenery records mirror the builder's static scene elements, which the
     * rebuild frees and recreates — stale records would alias the new
     * elements' reused ids. Movers/objstacks stay: the rebuild shift
     * relocates them (Client-TS keeps entity slots across a rebuild). */
    World_EntityPoolReset(&world->entities.scenery);
    world->runtime_spawn_count = 0;
    world->scenery_pick_count = 0;
    /* "What changed" is "all of it"; no list can say that usefully. */
    world->scenery_changed_count = 0;
    world->scenery_changed_overflow = true;
    world->geometry_serial++;
    world_scenery_journal_push(world, WORLD_SCENERY_RESET, -1);
    /* Pending EntityRemoved must be drained (SceneElementRemove) before a
     * scene reset — wiping the queue here would orphan DYNAMIC elements. Every
     * caller drains first: the root rebuild and each boat view's deck rebuild
     * in task_gameproto_exec.c, the offline load in app.c, App_WevDespawn.
     * A failure here names the rebuild path that forgot to. */
    assert(world->event_count == 0 && "drain EntityRemoved before World_ResetSceneAlloc");
    world->mapfunc_count = 0;
    world->mapscene_count = 0;
    world->area_sound_count = 0;
    world->area_sound_generation++;
    /* Loc-change records survive the scene reset and are shifted by
     * World_ShiftEntities (Client-TS locChanges / deob field1353). The server
     * re-sends zone state for anything that must reappear visually. */
    world->_scene_size = scene_size;

    world->heightmap = heightmap_new(scene_size + 1, scene_size + 1, WORLD_MAP_TERRAIN_LEVELS);
    for( int i = 0; i < COLLISION_LEVELS; i++ )
        world->collision_maps[i] = collision_map_new(ToriMem_Scene(), scene_size, scene_size);
    world->minimap = minimap_new(scene_size, scene_size);

    ToriMem_Free(ToriMem_Scene(), world->tile_flags);
    world->tile_flags = (uint8_t*)ToriMem_Calloc(
        ToriMem_Scene(), (size_t)(scene_size * scene_size * WORLD_MAP_TERRAIN_LEVELS), 1);
    assert(world->tile_flags);

    ToriMem_Free(ToriMem_Scene(), world->terrain_element);
    world->terrain_element = (int32_t*)ToriMem_Alloc(
        ToriMem_Scene(), (size_t)(scene_size * scene_size * WORLD_MAP_TERRAIN_LEVELS) * sizeof(int32_t));
    assert(world->terrain_element);
    World_TerrainReset(world);

    ToriMem_Free(ToriMem_Scene(), world->obj_raise);
    world->obj_raise = (int16_t*)ToriMem_Calloc(
        ToriMem_Scene(),
        (size_t)(scene_size * scene_size * WORLD_MAP_TERRAIN_LEVELS),
        sizeof(int16_t));

    /* Per-tile occupancy stamp (reference tileLastOccupiedCycle). calloc's 0
     * can never equal scene_cycle once it starts at 1, so a fresh scene reads
     * as unoccupied without an explicit clear. */
    ToriMem_Free(ToriMem_Scene(), world->tile_last_occupied_cycle);
    world->tile_last_occupied_cycle = (uint16_t*)ToriMem_Calloc(
        ToriMem_Scene(), (size_t)(scene_size * scene_size), sizeof(uint16_t));
    assert(world->tile_last_occupied_cycle);
    world->scene_cycle = 0;
}

void
World_ResetScene(
    struct World* world,
    int zone_center_x,
    int zone_center_z,
    int scene_size)
{
    assert(world);

    int zone_padding = scene_size / (2 * 8);
    int zone_sw_x = zone_center_x - zone_padding;
    int zone_sw_z = zone_center_z - zone_padding;
    int zone_ne_x = zone_center_x + zone_padding;
    int zone_ne_z = zone_center_z + zone_padding;
    int world_sw_x = zone_sw_x * 8;
    int world_sw_z = zone_sw_z * 8;

    world->load_complete = false;

    world->_offset_x = world_sw_x % 64;
    world->_offset_z = world_sw_z % 64;
    world->_base_tile_x = zone_sw_x * 8;
    world->_base_tile_z = zone_sw_z * 8;
    world->_chunk_sw_x = zone_sw_x / 8;
    world->_chunk_sw_z = zone_sw_z / 8;
    world->_chunk_ne_x = zone_ne_x / 8;
    world->_chunk_ne_z = zone_ne_z / 8;

    World_ResetSceneAlloc(world, scene_size);
}

void
World_ResetSceneChunkList(
    struct World* world,
    const int* chunks_xz,
    int count)
{
    assert(world);
    assert(chunks_xz);
    assert(count > 0);

    int min_x = chunks_xz[0];
    int min_z = chunks_xz[1];
    int max_x = min_x;
    int max_z = min_z;

    for( int i = 1; i < count; i++ )
    {
        int mapx = chunks_xz[i * 2];
        int mapz = chunks_xz[i * 2 + 1];
        if( mapx < min_x )
            min_x = mapx;
        if( mapx > max_x )
            max_x = mapx;
        if( mapz < min_z )
            min_z = mapz;
        if( mapz > max_z )
            max_z = mapz;
    }

    int span_x = max_x - min_x + 1;
    int span_z = max_z - min_z + 1;
    int span = span_x > span_z ? span_x : span_z;
    int scene_size = span * WORLD_MAP_TERRAIN_X;

    world->load_complete = false;

    world->_offset_x = 0;
    world->_offset_z = 0;
    world->_base_tile_x = min_x * WORLD_MAP_TERRAIN_X;
    world->_base_tile_z = min_z * WORLD_MAP_TERRAIN_Z;
    world->_chunk_sw_x = min_x;
    world->_chunk_sw_z = min_z;
    world->_chunk_ne_x = max_x;
    world->_chunk_ne_z = max_z;

    World_ResetSceneAlloc(world, scene_size);
}

void
World_TerrainReset(struct World* world)
{
    int count;

    assert(world);
    assert(world->terrain_element);
    count = world->_scene_size * world->_scene_size * WORLD_MAP_TERRAIN_LEVELS;
    for( int i = 0; i < count; i++ )
        world->terrain_element[i] = -1;
    world->geometry_serial++;
}

void
World_TerrainSet(
    struct World* world,
    int element_id,
    int x,
    int z,
    int level)
{
    assert(world);
    assert(world->terrain_element);
    assert(x >= 0 && x < world->_scene_size);
    assert(z >= 0 && z < world->_scene_size);
    assert(level >= 0 && level < WORLD_MAP_TERRAIN_LEVELS);

    world->terrain_element[World_TerrainTileIdx(world, x, z, level)] = element_id;
    world->geometry_serial++;
}

int
World_TerrainElementAt(
    struct World* world,
    int x,
    int z,
    int level)
{
    assert(world);
    if( x < 0 || z < 0 || level < 0 )
        return -1;
    if( x >= world->_scene_size || z >= world->_scene_size || level >= WORLD_MAP_TERRAIN_LEVELS )
        return -1;
    /* In bounds of a scene: the scene's plane exists. */
    assert(world->terrain_element);
    return world->terrain_element[World_TerrainTileIdx(world, x, z, level)];
}

int
World_TerrainCount(struct World const* world)
{
    int count;
    int meshes = 0;

    assert(world);
    count = world->_scene_size * world->_scene_size * WORLD_MAP_TERRAIN_LEVELS;
    if( count == 0 )
        return 0;
    assert(world->terrain_element);
    for( int i = 0; i < count; i++ )
        if( world->terrain_element[i] >= 0 )
            meshes++;
    return meshes;
}

static struct World_Event*
world_event_add(struct World* world)
{
    assert(world->event_count < WORLD_MAX_EVENTS && "world event queue full — raise WORLD_MAX_EVENTS");
    if( !world->events )
        world->events =
            ToriMem_Calloc(ToriMem_Scene(), WORLD_MAX_EVENTS, sizeof(*world->events));
    assert(world->events);
    return &world->events[world->event_count++];
}

void
World_EventPush(
    struct World* world,
    struct World_Event event)
{
    *world_event_add(world) = event;
}

void
World_EmitEvent(
    struct World* world,
    enum WorldEventKind kind,
    int element_id)
{
    if( element_id < 0 )
        return;
    World_EventPush(world, (struct World_Event){ .kind = kind, .element_id = element_id });
}

static void
World_EmitEntityRemoved(
    struct World* world,
    int element_id)
{
    World_EmitEvent(world, WorldEventKind_EntityRemoved, element_id);
}

/**
 * Queue the render-side removal together with the NPC as it exists now.
 *
 * World_NpcDespawn releases the entity-pool slot immediately. The App drains
 * World_Event later, so looking the element id up at that point normally finds
 * nothing (and can find an unrelated replacement after slot reuse). Keeping a
 * queue-owned copy makes the despawn event a real snapshot rather than an id
 * whose subject has already vanished.
 *
 * True when a snapshot was queued: it then owns what the row owned (its body
 * models), freed by World_EventsClear, and the caller must not free them.
 */
static bool
World_EmitNpcRemoved(
    struct World* world,
    struct WorldEntity_NPC const* npc)
{
    struct World_Event* event;

    assert(world);
    assert(npc);
    if( npc->element_id < 0 )
        return false;
    event = world_event_add(world);
    *event = (struct World_Event){
        .kind = WorldEventKind_EntityRemoved,
        .element_id = npc->element_id,
    };
    event->removed_npc = ToriMem_Alloc(ToriMem_Scene(), sizeof(*event->removed_npc));
    assert(event->removed_npc);
    *event->removed_npc = *npc;
    return true;
}

/*
 * The ground under an end: under the place itself, and for one aboard the root
 * ground at the hull (deob Statics.method11489). That method first adds the deck
 * view's own height at the ROOT coordinates, a point no deck's small map holds,
 * so nothing (class100.method3308's bounds); the planking is never asked.
 */
int
World_ProjectileTargetY(
    struct World const* world,
    struct WorldEntity_Projectile const* p)
{
    assert(world);
    assert(p);
    if( !world->projectile_terrain_heights )
        return p->h1 - p->end_height;
    if( p->dst_over_hull )
        return World_HeightAt(world, p->dst_hull_x, p->dst_hull_z, p->dst_hull_level) - p->end_height;
    return World_HeightAt(world, p->dst_x, p->dst_z, p->dst_level) - p->end_height;
}

bool
World_ProjectileDeckEnd(
    struct World const* world,
    struct WorldEntity_ProjectileDeckTile const* tile,
    struct World_ProjectileEnd* out)
{
    struct WorldEntityFacet_ViewPlacement place = { 0 };
    int local_x;
    int local_z;
    int yaw;

    assert(world);
    assert(world->set);
    assert(tile);
    assert(tile->aboard);
    assert(out);
    place.view_id = (int16_t)WorldviewRegistry_HomeViewForAbsTile(
        world->set->views, tile->tile_x, tile->tile_z, &local_x, &local_z);
    if( place.view_id == WORLDVIEW_ROOT )
        return false;
    place.x = local_x * 128 + 64;
    place.z = local_z * 128 + 64;
    if( !WorldSet_ActorRootFrame(world->set, &place, &out->x, &out->z, &yaw) )
        return false;
    out->over_hull = WorldSet_HullPlace(
                         world->set, place.view_id, &out->hull_x, &out->hull_z, &out->hull_level) != 0;
    return true;
}

void
World_ProjectileTakeTarget(
    struct WorldEntity_Projectile* p,
    struct World_ProjectileEnd const* end)
{
    assert(p);
    assert(end);
    p->dst_x = end->x;
    p->dst_z = end->z;
    p->dst_over_hull = end->over_hull;
    if( !end->over_hull )
        return;
    p->dst_hull_x = end->hull_x;
    p->dst_hull_z = end->hull_z;
    p->dst_hull_level = end->hull_level;
}

void
World_ProjectileTakeSource(
    struct World const* world,
    struct WorldEntity_Projectile* p,
    struct World_ProjectileEnd const* end)
{
    assert(world);
    assert(p);
    assert(end);
    p->src_x = end->x;
    p->src_z = end->z;
    if( !world->projectile_terrain_heights )
        return;
    p->h1 = (end->over_hull ? World_HeightAt(world, end->hull_x, end->hull_z, end->hull_level)
                            : World_HeightAt(world, end->x, end->z, p->level)) -
            p->start_height;
}

void
World_ProjectileSetTarget(
    struct World* world,
    struct WorldEntity_Projectile* p,
    int cycle)
{
    int const dst_y = World_ProjectileTargetY(world, p);
    double const dst_x = (double)p->dst_x;
    double const dst_z = (double)p->dst_z;
    double const dst_y_d = (double)dst_y;

    double dx = dst_x - (double)p->src_x;
    double dz = dst_z - (double)p->src_z;
    double d = sqrt(dx * dx + dz * dz);
    if( d < 1.0 )
        d = 1.0;

    if( !p->launched )
    {
        p->x = (double)p->src_x + (dx * (double)p->startpos) / d;
        p->z = (double)p->src_z + (dz * (double)p->startpos) / d;
        p->y = (double)p->h1;
    }

    double const dt = (double)(p->t2 + 1 - cycle);
    if( dt <= 0.0 )
        return;

    p->vx = (dst_x - p->x) / dt;
    p->vz = (dst_z - p->z) / dt;
    p->velocity = sqrt(p->vx * p->vx + p->vz * p->vz);
    if( !p->launched )
        p->vy = -p->velocity * tan((double)p->angle * WORLD_PROJECTILE_ANGLE_TO_RAD);
    p->ay = ((dst_y_d - p->y - p->vy * dt) * 2.0) / (dt * dt);
}

void
World_ProjectileMove(
    struct WorldEntity_Projectile* p,
    int delta)
{
    if( delta <= 0 )
        return;

    p->launched = true;

    double const delta_d = (double)delta;
    p->x += p->vx * delta_d;
    p->z += p->vz * delta_d;
    p->y += p->vy * delta_d + p->ay * 0.5 * delta_d * delta_d;
    p->vy += p->ay * delta_d;

    /* Truncate, THEN add the quarter turn: `(int)(atan2 * 325.949) + 1024`
     * in both class50.method940 and ClientProj.update. Adding first rounds a
     * negative angle the other way, one yaw unit off. */
    p->orientation.yaw =
        ((int)(atan2(p->vx, p->vz) * WORLD_PROJECTILE_ANGLE_TO_RPI2048) + 1024) & 0x7ff;
    p->orientation.pitch =
        ((int)(atan2(p->vy, p->velocity) * WORLD_PROJECTILE_ANGLE_TO_RPI2048)) & 0x7ff;
}

int
World_PlayerSpawn(
    struct World* world,
    int element_id,
    int level,
    int scene_x,
    int scene_z,
    struct WorldEntityFacet_IdleAnimations idle_animations)
{
    assert(world);
    assert(element_id >= 0);

    struct World_EntityPool* pool = &world->entities.player;
    int idx = World_EntityPoolAlloc(pool);
    assert(idx >= 0);

    struct WorldEntity_Player* player = World_EntityPoolGet(pool, idx);
    *player = (struct WorldEntity_Player){
        .element_id = element_id,
        .drawn_scene_cycle = -1,
        .grid_position = { .x = scene_x, .z = scene_z, .level = level },
        .draw_position = { .x = (uint32_t)(scene_x * 128 + 64),
                           .z = (uint32_t)(scene_z * 128 + 64),
                           .fx = (float)(scene_x * 128 + 64),
                           .fz = (float)(scene_z * 128 + 64) },
        .orientation = { .yaw = 0, .dst_yaw = 0 },
        .pathing = { .route_length = 0,
                     .unplaced = 1,
                     .route_x = { (uint8_t)scene_x },
                     .route_z = { (uint8_t)scene_z } },
        .idle_animations = idle_animations,
        /* Reference ClientEntity defaults: faceEntity -1, turnspeed 32
         * (players always have the constant; NPCs take NpcType.turnspeed,
         * applied by App_WorldApplyNpcType). */
        .facing = { .entity_id = WORLD_FACING_ENTITY_NONE,
                    .fallback_angle = -1,
                    .direct_angle = -1,
                    .turn_speed = 32 },
        .server_pid = -1,
        .spawn_serial = ++world->entity_spawn_serial,
        /* npc id 0 is a real npc type, so "no transmog" is spelled. */
        .transmog_npc_id = -1,
        /* Skull 0 is a real frame, so "no skull" is spelled too. */
        .skull_icon = -1,
        .transmog_size = 1,
        .body = { .npc_id = WORLD_PLAYER_BODY_FROM_SLOTS },
        .loc_merge_id = -1,
        /* 0 is a real healthbar id (the standard bar), so "no bar" has to be
         * spelled rather than left to the pool's zeroing. */
        .combat = { .healthbar_type = -1 },
        .seq_sent_id = -1,
    };
    /* Reference ClientEntity default: no attached graphic in any slot (the
     * row's list is empty: the compound literal zeroed it). */
    assert(!player->spotanims.items);
    return idx;
}

void
World_PlayerDespawn(
    struct World* world,
    int idx)
{
    assert(world);

    struct World_EntityPool* pool = &world->entities.player;
    if( !World_EntityPoolIsActive(pool, idx) )
        return;

    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    world_player_pid_forget(world, idx, player->server_pid);
    world_player_text_drop(world, player);
    world_spotanims_emit_removed(world, &player->spotanims);
    world_spotanims_free(&player->spotanims);
    World_EmitEntityRemoved(world, player->element_id);
    world_freeze_free(&player->freeze);
    World_EntityPoolRelease(pool, idx);
}

int
World_NpcSpawn(
    struct World* world,
    int element_id,
    int npc_id,
    int level,
    int scene_x,
    int scene_z,
    int size,
    struct WorldEntityFacet_IdleAnimations idle_animations)
{
    assert(world);
    assert(element_id >= 0);

    struct World_EntityPool* pool = &world->entities.npc;
    int idx = World_EntityPoolAlloc(pool);
    assert(idx >= 0);

    struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, idx);
    *npc = (struct WorldEntity_NPC){
        .element_id = element_id,
        .grid_position = { .x = scene_x, .z = scene_z, .level = level },
        .draw_position = { .x = (uint32_t)(scene_x * 128 + size * 64),
                           .z = (uint32_t)(scene_z * 128 + size * 64),
                           .fx = (float)(scene_x * 128 + size * 64),
                           .fz = (float)(scene_z * 128 + size * 64) },
        .orientation = { .yaw = 0, .dst_yaw = 0 },
        .pathing = { .route_length = 0,
                     .unplaced = 1,
                     .route_x = { (uint8_t)scene_x },
                     .route_z = { (uint8_t)scene_z } },
        .base_npc_id = npc_id,
        .npc_id = npc_id,
        .size = size,
        /* Default-on: both config flags only ever clear, and a spawn whose
         * npc type has not resolved yet must still draw its dot. */
        .minimap_visible = true,
        .interactable = true,
        .idle_animations = idle_animations,
        .facing = { .entity_id = WORLD_FACING_ENTITY_NONE,
                    .fallback_angle = -1,
                    .direct_angle = -1,
                    .turn_speed = 32 },
        .visible_ops = 0x1f,
        .labels = MoverText_Labels(&world->mover_text, MOVER_TEXT_NONE),
        .labels_handle = MOVER_TEXT_NONE,
        .server_slot = -1,
        .spawn_serial = ++world->entity_spawn_serial,
        /* 0 is a real healthbar id (the standard bar), so "no bar" has to be
         * spelled rather than left to the pool's zeroing. */
        .combat = { .healthbar_type = -1 },
        .seq_sent_id = -1,
        .spotanim_sent_id = -1,
        .spotanim_packet_id = -1,
    };
    /* Reference ClientEntity default: no attached graphic in any slot (the
     * row's list is empty: the compound literal zeroed it). */
    assert(!((struct WorldEntity_NPC*)World_EntityPoolAt(pool, idx))->spotanims.items);
    return idx;
}

void
World_NpcDespawn(
    struct World* world,
    int idx)
{
    assert(world);

    struct World_EntityPool* pool = &world->entities.npc;
    if( !World_EntityPoolIsActive(pool, idx) )
        return;

    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    world_npc_slot_forget(world, idx, npc->server_slot);
    /* Its line goes with the row. */
    World_ChatClear(world, &npc->chat);
    /* Its graphics go with the row: no reader of the removal's snapshot
     * reads them. */
    world_spotanims_emit_removed(world, &npc->spotanims);
    world_spotanims_free(&npc->spotanims);
    /* The customisations and its labels' reference go with the snapshot when
     * one is queued (World_EventsClear gives them back); otherwise nothing
     * else holds them. */
    if( !World_EmitNpcRemoved(world, npc) )
    {
        World_NpcOverridesFree(world, npc);
        MoverText_ReleaseLabels(&world->mover_text, npc->labels_handle);
    }
    npc->labels_handle = MOVER_TEXT_NONE;
    npc->labels = MoverText_Labels(&world->mover_text, MOVER_TEXT_NONE);
    npc->body_custom = 0;
    npc->head_custom = 0;
    npc->freeze = (struct WorldEntityFreeze){ 0 };
    World_EntityPoolRelease(pool, idx);
}

void
World_ProjectileMakeScripted(
    struct World* world,
    int idx,
    int curve_h,
    int curve_a,
    int curve_t,
    int src_offset_x,
    int src_offset_z,
    int dst_offset_x,
    int dst_offset_z,
    int slot)
{
    struct WorldEntity_Projectile* p;

    assert(world);
    p = World_EntityPoolGet(&world->entities.projectile, idx);
    assert(p);
    p->scripted = true;
    p->curve_progress = -1;
    p->curve[0] = curve_h;
    p->curve[1] = curve_a;
    p->curve[2] = curve_t;
    p->src_offset_x = src_offset_x;
    p->src_offset_z = src_offset_z;
    p->dst_offset_x = dst_offset_x;
    p->dst_offset_z = dst_offset_z;
    p->scripted_slot = slot;
    p->freeze_until = -1;
}

int
World_ProjectileFindScriptedSlot(
    struct World* world,
    int slot)
{
    struct World_EntityPool* pool;

    assert(world);
    pool = &world->entities.projectile;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Projectile const* p = World_EntityPoolGet(pool, i);
        if( p && p->scripted && p->scripted_slot == slot )
            return i;
    }
    return -1;
}

void
World_ProjectileScriptedRetarget(
    struct World* world,
    int idx,
    int dst_x,
    int dst_z,
    int dst_level,
    int offset_x,
    int offset_z,
    int height,
    int target)
{
    struct WorldEntity_Projectile* p;

    assert(world);
    p = World_EntityPoolGet(&world->entities.projectile, idx);
    assert(p);
    assert(p->scripted);
    p->retarget_pending = true;
    p->retarget_dst_x = dst_x;
    p->retarget_dst_z = dst_z;
    p->retarget_dst_level = dst_level;
    p->retarget_offset_x = offset_x;
    p->retarget_offset_z = offset_z;
    p->retarget_height = height;
    p->retarget_target = target;
    p->retarget_deck.aboard = false;
}

void
World_ProjectileSourceAboard(
    struct World* world,
    int idx,
    int abs_tile_x,
    int abs_tile_z)
{
    struct WorldEntity_Projectile* p;
    struct World_ProjectileEnd end;

    assert(world);
    p = World_EntityPoolGet(&world->entities.projectile, idx);
    assert(p);
    assert(!p->launched);
    p->src_deck = (struct WorldEntity_ProjectileDeckTile){ true, abs_tile_x, abs_tile_z };
    if( World_ProjectileDeckEnd(world, &p->src_deck, &end) )
        World_ProjectileTakeSource(world, p, &end);
    World_ProjectileSetTarget(world, p, p->t1);
}

void
World_ProjectileTargetAboard(
    struct World* world,
    int idx,
    int abs_tile_x,
    int abs_tile_z)
{
    struct WorldEntity_Projectile* p;
    struct World_ProjectileEnd end;

    assert(world);
    p = World_EntityPoolGet(&world->entities.projectile, idx);
    assert(p);
    assert(!p->launched);
    p->dst_deck = (struct WorldEntity_ProjectileDeckTile){ true, abs_tile_x, abs_tile_z };
    if( World_ProjectileDeckEnd(world, &p->dst_deck, &end) )
        World_ProjectileTakeTarget(p, &end);
    World_ProjectileSetTarget(world, p, p->t1);
}

void
World_ProjectileRetargetAboard(
    struct World* world,
    int idx,
    int abs_tile_x,
    int abs_tile_z)
{
    struct WorldEntity_Projectile* p;
    struct World_ProjectileEnd end;

    assert(world);
    p = World_EntityPoolGet(&world->entities.projectile, idx);
    assert(p);
    assert(p->retarget_pending);
    p->retarget_deck = (struct WorldEntity_ProjectileDeckTile){ true, abs_tile_x, abs_tile_z };
    if( World_ProjectileDeckEnd(world, &p->retarget_deck, &end) )
    {
        p->retarget_dst_x = end.x;
        p->retarget_dst_z = end.z;
    }
}

void
World_ProjectileScriptedFreeze(
    struct World* world,
    int idx,
    int cycles,
    bool delete_on_end)
{
    struct WorldEntity_Projectile* p;

    assert(world);
    assert(cycles >= 0);
    p = World_EntityPoolGet(&world->entities.projectile, idx);
    assert(p);
    assert(p->scripted);
    p->freeze_until = p->cycle + cycles;
    p->delete_on_freeze_end = delete_on_end;
}

/* The next projectile or spotanim spawn serial: never 0, so a zeroed key
 * names nothing. */
static uint32_t
world_next_effect_serial(struct World* world)
{
    world->effect_serial++;
    if( world->effect_serial == 0 )
        world->effect_serial = 1;
    return world->effect_serial;
}

int
World_ProjectileSpawn(
    struct World* world,
    int element_id,
    int src_level,
    int dst_level,
    int src_x,
    int src_z,
    int dst_x,
    int dst_z,
    int h1,
    int start_height,
    int end_height,
    int t1,
    int t2,
    int angle,
    int startpos,
    int target,
    int source)
{
    assert(world);
    assert(element_id >= -1);

    struct World_EntityPool* pool = &world->entities.projectile;
    int idx = World_EntityPoolAlloc(pool);
    assert(idx >= 0);

    struct WorldEntity_Projectile* p = World_EntityPoolGet(pool, idx);
    *p = (struct WorldEntity_Projectile){
        .element_id = element_id,
        .serial = world_next_effect_serial(world),
        .level = src_level,
        .dst_level = dst_level,
        .src_x = src_x,
        .src_z = src_z,
        .h1 = h1,
        .start_height = start_height,
        .end_height = end_height,
        .t1 = t1,
        .t2 = t2,
        .angle = angle,
        .startpos = startpos,
        .target = target,
        .source = source,
        .wire_dst_x = dst_x,
        .wire_dst_z = dst_z,
        .spotanim_id = -1,
        .unbound_seq = -1,
        .dst_x = dst_x,
        .dst_z = dst_z,
        .cycle = 0,
        .launched = false,
    };

    /* Reference MAP_PROJANIM aims at the destination tile once at spawn
     * (before addProjectiles ever sees the projectile), even when a target
     * entity is named — the wire destination is the target's cast-time tile. */
    World_ProjectileSetTarget(world, p, t1);
    return idx;
}

void
World_ProjectileDespawn(
    struct World* world,
    int idx)
{
    assert(world);

    struct World_EntityPool* pool = &world->entities.projectile;
    if( !World_EntityPoolIsActive(pool, idx) )
        return;

    struct WorldEntity_Projectile* p = World_EntityPoolAt(pool, idx);
    World_EmitEntityRemoved(world, p->element_id);
    World_EntityPoolRelease(pool, idx);
}

struct WorldEntity_Projectile*
World_ProjectileFind(
    struct World* world,
    int idx,
    uint32_t serial)
{
    struct WorldEntity_Projectile* p;

    assert(world);
    assert(serial != 0);
    if( idx < 0 || idx >= world->entities.projectile.count ||
        !World_EntityPoolIsActive(&world->entities.projectile, idx) )
        return NULL;
    p = World_EntityPoolGet(&world->entities.projectile, idx);
    return p && p->serial == serial ? p : NULL;
}

int
World_SpotanimSpawn(
    struct World* world,
    int element_id,
    int level,
    int scene_x,
    int scene_z,
    int y,
    int orientation,
    int idle_delay,
    int lifetime)
{
    assert(world);
    assert(element_id >= -1);
    assert(lifetime >= 0);

    struct World_EntityPool* pool = &world->entities.spotanim;
    int idx = World_EntityPoolAlloc(pool);
    assert(idx >= 0);

    struct WorldEntity_Spotanim* s = World_EntityPoolGet(pool, idx);
    *s = (struct WorldEntity_Spotanim){
        .element_id = element_id,
        .serial = world_next_effect_serial(world),
        .level = level,
        .draw_position = { .x = (uint32_t)scene_x,
                           .z = (uint32_t)scene_z,
                           .y = (uint32_t)y,
                           .fx = (float)scene_x,
                           .fz = (float)scene_z },
        .orientation = { .yaw = (uint16_t)orientation, .dst_yaw = (uint16_t)orientation },
        .idle_cycles = idle_delay,
        .active_cycle = 0,
        .lifetime = lifetime,
        .active = false,
        .spotanim_id = -1,
    };

    /*
     * `idle_delay <= 0` (spotanim_map's common case, e.g. Inferno's
     * tzhaar_rock_smash) means "visible this cycle" — and the app layer
     * (the map anim body, app/app_tasks_effects.c) already treats it that way: it skips the
     * anim_external park-and-wait entirely and binds the model's sequence when
     * the body lands, aged by the cycles the graphic has been active, because
     * a zero-delay graphic has no flight/park window to hide the unplayed
     * first frame behind.
     *
     * World's bookkeeping must agree with the screen: left to the *next*
     * `World_CycleUpdateSpotanims` pass, `active` and `active_cycle` flip one
     * whole cycle after the graphic has started playing. The event is not
     * where that shows: the one consumer of WorldEventKind_SpotanimStarted
     * (App_WorldDrainEntityRemoved) is itself gated on `anim_external`, which
     * this path never sets — so the event this emits below is a no-op for it.
     * What a stale flag breaks is quieter: `active_cycle` is this spotanim's
     * own lifetime clock (World_CycleUpdateSpotanims, `active_cycle >=
     * lifetime` -> despawn), so starting it a cycle late in World's model
     * means the entity — and the scene element it owns — lives one cycle
     * longer than the graphic it was timed against. Flipping `active` here, at
     * the same instant the app layer starts drawing frame 0, is what makes
     * "when World considers this graphic to have started" and "when the player
     * can see it" the same question for BOTH delay classes, matching how a
     * fresh NPC's primary animation is scored from the cycle it is *set*, not
     * the cycle after.
     */
    if( idle_delay <= 0 )
    {
        s->idle_cycles = 0;
        s->active = true;
        World_EmitEvent(world, WorldEventKind_SpotanimStarted, element_id);
    }
    return idx;
}

void
World_SpotanimDespawn(
    struct World* world,
    int idx)
{
    assert(world);

    struct World_EntityPool* pool = &world->entities.spotanim;
    if( !World_EntityPoolIsActive(pool, idx) )
        return;

    struct WorldEntity_Spotanim* s = World_EntityPoolAt(pool, idx);
    World_EmitEntityRemoved(world, s->element_id);
    World_EntityPoolRelease(pool, idx);
}

struct WorldEntity_Spotanim*
World_SpotanimFind(
    struct World* world,
    int idx,
    uint32_t serial)
{
    struct WorldEntity_Spotanim* s;

    assert(world);
    assert(serial != 0);
    if( idx < 0 || idx >= world->entities.spotanim.count ||
        !World_EntityPoolIsActive(&world->entities.spotanim, idx) )
        return NULL;
    s = World_EntityPoolGet(&world->entities.spotanim, idx);
    return s && s->serial == serial ? s : NULL;
}

/* ---------------------------------------------- plugin-owned world objects */

int
World_PluginObjectSpawn(
    struct World* world,
    int element_id,
    int level,
    int scene_x,
    int scene_z,
    int y,
    int orientation,
    int size_x,
    int size_z)
{
    assert(world);
    assert(element_id >= 0);
    assert(size_x > 0);
    assert(size_z > 0);

    struct World_EntityPool* pool = &world->entities.plugin_object;
    int idx = World_EntityPoolAlloc(pool);
    assert(idx >= 0);

    struct WorldEntity_PluginObject* obj = World_EntityPoolAt(pool, idx);
    *obj = (struct WorldEntity_PluginObject){
        .element_id = element_id,
        .level = level,
        .draw_position = { .x = (uint32_t)scene_x,
                           .z = (uint32_t)scene_z,
                           .y = (uint32_t)y,
                           .fx = (float)scene_x,
                           .fz = (float)scene_z },
        .orientation = { .yaw = (uint16_t)orientation, .dst_yaw = (uint16_t)orientation },
        .size_x = size_x,
        .size_z = size_z,
        .active = true,
    };
    return idx;
}

void
World_PluginObjectDespawn(
    struct World* world,
    int idx)
{
    assert(world);

    struct World_EntityPool* pool = &world->entities.plugin_object;
    if( !World_EntityPoolIsActive(pool, idx) )
        return;

    struct WorldEntity_PluginObject* obj = World_EntityPoolAt(pool, idx);
    World_EmitEntityRemoved(world, obj->element_id);
    World_EntityPoolRelease(pool, idx);
}

void
World_PluginObjectSetActive(
    struct World* world,
    int idx,
    bool active)
{
    assert(world);

    struct World_EntityPool* pool = &world->entities.plugin_object;
    if( !World_EntityPoolIsActive(pool, idx) )
        return;

    struct WorldEntity_PluginObject* obj = World_EntityPoolAt(pool, idx);
    obj->active = active;
}

void
World_PluginObjectClear(struct World* world)
{
    struct World_EntityPool* pool;
    int next;

    assert(world);

    pool = &world->entities.plugin_object;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = next )
    {
        next = World_EntityPoolNext(pool, i);
        World_PluginObjectDespawn(world, i);
    }
}

/* --- REBUILD_NORMAL scene-base relocation (Client-TS rebuild handler) ---
 *
 * The new scene origin moved by (dx, dz) tiles, so every kept entity's
 * scene-local coordinates move by the negation (routeX -= dx, x -= dx*128).
 * Entities that land outside the scene must stay tracked — the server
 * addresses its PLAYER/NPC_INFO lists by position, so the client cannot drop
 * them — but are parked on tile 255, outside any scene we build, which the
 * painter registration and position-sync bounds checks already skip. The
 * server's next info packet removes them properly. */

static uint8_t
world_shift_route_coord(
    int coord,
    int delta)
{
    int shifted = coord - delta;
    if( shifted < 0 || shifted > 255 )
        return 255;
    return (uint8_t)shifted;
}

static void
world_shift_mover(
    struct WorldEntityFacet_GridPosition* grid,
    struct WorldEntityFacet_DrawPosition* draw,
    struct WorldEntityFacet_Pathing* pathing,
    struct WorldEntityFacet_ExactMove* exact,
    int dx,
    int dz)
{
    for( int j = 0; j < 10; j++ )
    {
        pathing->route_x[j] = world_shift_route_coord(pathing->route_x[j], dx);
        pathing->route_z[j] = world_shift_route_coord(pathing->route_z[j], dz);
    }
    grid->x = pathing->route_x[0];
    grid->z = pathing->route_z[0];

    if( pathing->route_x[0] == 255 || pathing->route_z[0] == 255 )
    {
        /* Parked out-of-scene: pin the draw position to the parked tile so
         * nothing interpolates across the scene if the entity comes back. */
        pathing->route_length = 0;
        World_DrawPositionSet(
            draw, pathing->route_x[0] * 128 + 64, pathing->route_z[0] * 128 + 64);
    }
    else
    {
        int fine_x = (int)draw->x - dx * 128;
        int fine_z = (int)draw->z - dz * 128;
        if( fine_x < 0 )
            fine_x = pathing->route_x[0] * 128 + 64;
        if( fine_z < 0 )
            fine_z = pathing->route_z[0] * 128 + 64;
        /* Both halves (entity_facets.h invariant). Writing only the integer
         * half left fx/fz at the OLD base, and the frame mover integrates from
         * those: every kept entity's first step after a rebuild then measured
         * as a whole-zone jump and snapped instead of walking. */
        World_DrawPositionSet(draw, fine_x, fine_z);
    }

    if( exact && (exact->move_start != 0 || exact->move_end != 0) )
    {
        exact->start_x = world_shift_route_coord(exact->start_x, dx);
        exact->start_z = world_shift_route_coord(exact->start_z, dz);
        exact->end_x = world_shift_route_coord(exact->end_x, dx);
        exact->end_z = world_shift_route_coord(exact->end_z, dz);
    }
}

void
World_ShiftEntities(
    struct World* world,
    int dx,
    int dz)
{
    struct World_EntityPool* pool;

    assert(world);
    if( dx == 0 && dz == 0 )
        return;

    pool = &world->entities.player;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player* player = World_EntityPoolGet(pool, i);
        /* An actor homed to a world-entity view carries VIEW-LOCAL
         * coordinates (entity_facets.h home_view) — its base did not move
         * when the root scene re-based, so shifting it would drag it across
         * the deck by the rebuild delta. */
        if( player && player->view_placement.home_view == 0 )
            world_shift_mover(
                &player->grid_position,
                &player->draw_position,
                &player->pathing,
                &player->exact_move,
                dx,
                dz);
    }

    pool = &world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, i);
        if( npc && npc->view_placement.home_view == 0 )
            world_shift_mover(
                &npc->grid_position,
                &npc->draw_position,
                &npc->pathing,
                &npc->exact_move,
                dx,
                dz);
    }

    pool = &world->entities.obj_stack;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack* stack = World_EntityPoolGet(pool, i);
        int sx, sz;
        if( !stack )
            continue;
        sx = stack->grid_position.x - dx;
        sz = stack->grid_position.z - dz;
        /* Out-of-scene stacks are deleted by the caller (App layer, which
         * also owns the element reposition); park them at 255 like movers. */
        stack->grid_position.x = (sx < 0 || sx > 255) ? 255 : sx;
        stack->grid_position.z = (sz < 0 || sz > 255) ? 255 : sz;
        World_DrawPositionSet(
            &stack->draw_position, stack->grid_position.x * 128 + 64,
            stack->grid_position.z * 128 + 64);
    }

    /* Loc-change list (Client-TS locChanges / deob field1353): shift and
     * unlink entries that leave the scene. */
    {
        int write = 0;
        int scene = world->_scene_size > 0 ? world->_scene_size : 104;
        for( int i = 0; i < world->loc_change_count; i++ )
        {
            struct World_LocChange* loc = &world->loc_changes[i];
            loc->x -= dx;
            loc->z -= dz;
            if( loc->x < 0 || loc->z < 0 || loc->x >= scene || loc->z >= scene )
                continue;
            if( write != i )
                world->loc_changes[write] = *loc;
            write++;
        }
        world->loc_change_count = write;
    }
}

int
World_ShiftEffectsSince(
    struct World* world,
    int dx,
    int dz,
    uint32_t mark)
{
    struct World_EntityPool* pool;
    int next;
    int kept = 0;
    int const fx = dx * 128;
    int const fz = dz * 128;

    assert(world);
    pool = &world->entities.projectile;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = next )
    {
        struct WorldEntity_Projectile* p = World_EntityPoolGet(pool, i);

        next = World_EntityPoolNext(pool, i);
        if( !p )
            continue;
        if( (int32_t)(p->serial - mark) <= 0 )
        {
            World_ProjectileDespawn(world, i);
            continue;
        }
        p->src_x -= fx;
        p->src_z -= fz;
        p->dst_x -= fx;
        p->dst_z -= fz;
        p->wire_dst_x -= fx;
        p->wire_dst_z -= fz;
        p->dst_hull_x -= fx;
        p->dst_hull_z -= fz;
        p->x -= fx;
        p->z -= fz;
        p->origin_x -= (float)fx;
        p->origin_z -= (float)fz;
        p->retarget_dst_x -= fx;
        p->retarget_dst_z -= fz;
        kept++;
    }
    pool = &world->entities.spotanim;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = next )
    {
        struct WorldEntity_Spotanim* s = World_EntityPoolGet(pool, i);

        next = World_EntityPoolNext(pool, i);
        if( !s )
            continue;
        if( (int32_t)(s->serial - mark) <= 0 )
        {
            World_SpotanimDespawn(world, i);
            continue;
        }
        s->draw_position.x = (uint32_t)((int)s->draw_position.x - fx);
        s->draw_position.z = (uint32_t)((int)s->draw_position.z - fz);
        s->draw_position.fx -= (float)fx;
        s->draw_position.fz -= (float)fz;
        kept++;
    }
    return kept;
}

void
World_ClearProjectilesAndSpotanims(struct World* world)
{
    struct World_EntityPool* pool;
    int next;

    assert(world);

    pool = &world->entities.projectile;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = next )
    {
        next = World_EntityPoolNext(pool, i);
        World_ProjectileDespawn(world, i);
    }

    pool = &world->entities.spotanim;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = next )
    {
        next = World_EntityPoolNext(pool, i);
        World_SpotanimDespawn(world, i);
    }
}

/* FNV-1a over the whole block. The block has no interior padding (a 64-byte
 * name then five 34-byte actions, all of alignment 2) and callers zero their
 * scratch, so hashing it as bytes is sound. */
/* TORIRS_NO_SCENERY_MEMO=1 interns per placement again -- the A/B the memo
 * was measured with. Read once, before a worker thread builds
 * (World_PrepareStatics). */
static int g_world_scenery_memo_off = -1;

static int
world_scenery_memo_off(void)
{
    if( g_world_scenery_memo_off < 0 )
        g_world_scenery_memo_off = getenv("TORIRS_NO_SCENERY_MEMO") != NULL;
    return g_world_scenery_memo_off;
}

void
World_PrepareStatics(void)
{
    (void)world_scenery_memo_off();
}

static uint32_t
world_scenery_info_hash(struct WorldEntity_SceneryInfo const* info)
{
    unsigned char const* bytes = (unsigned char const*)info;
    uint32_t hash = 2166136261u;

    assert(info);
    for( size_t i = 0; i < sizeof(*info); i++ )
    {
        hash ^= bytes[i];
        hash *= 16777619u;
    }
    return hash;
}

static void
World_CopyMenuActions(
    struct WorldEntityFacet_Action dest[5],
    char const src[5][32]);

void
World_SceneryInfoMemoClear(struct World* world)
{
    assert(world);
    for( int i = 0; i < world->scenery_info.memo_capacity; i++ )
        world->scenery_info.memo_loc_ids[i] = -1;
}

/*
 * The interned info for `loc_id`, assembling and hashing the probe only on the
 * first placement of that loc in this build.
 *
 * A direct-mapped memo, not a hash: loc ids are dense enough that the id is
 * its own index, and a collision (two locs sharing a slot) simply re-interns,
 * which is what every placement used to do.
 */
void
World_SceneryInfoMemoInvalidate(struct World* world, int loc_id)
{
    assert(world);
    struct World_SceneryInfoTable* table = &world->scenery_info;
    if( loc_id < 0 || table->memo_capacity == 0 ) return;
    int slot = loc_id % table->memo_capacity;
    if( table->memo_loc_ids[slot] == loc_id ) table->memo_loc_ids[slot] = -1;
}

static struct WorldEntity_SceneryInfo const*
world_scenery_info_for_loc(
    struct World* world,
    int loc_id,
    char const* name,
    char const actions[5][32])
{
    struct World_SceneryInfoTable* table = &world->scenery_info;
    struct WorldEntity_SceneryInfo probe;
    int slot;

    int const memo_off = world_scenery_memo_off();

    if( loc_id >= 0 && !memo_off )
    {
        if( table->memo_capacity == 0 )
        {
            table->memo_capacity = 4096;
            table->memo_loc_ids = ToriMem_Alloc(
                ToriMem_Scene(), (size_t)table->memo_capacity * sizeof(*table->memo_loc_ids));
            table->memo_infos = ToriMem_Alloc(
                ToriMem_Scene(), (size_t)table->memo_capacity * sizeof(*table->memo_infos));
            assert(table->memo_loc_ids);
            assert(table->memo_infos);
            for( int i = 0; i < table->memo_capacity; i++ )
                table->memo_loc_ids[i] = -1;
        }
        slot = loc_id % table->memo_capacity;
        if( table->memo_loc_ids[slot] == loc_id )
            return table->memo_infos[slot];
    }
    else
        slot = -1;

    memset(&probe, 0, sizeof(probe));
    if( name )
    {
        strncpy(probe.name, name, sizeof(probe.name) - 1);
        probe.name[sizeof(probe.name) - 1] = '\0';
    }
    World_CopyMenuActions(probe.actions, actions);

    {
        struct WorldEntity_SceneryInfo const* info = World_SceneryInfoIntern(world, &probe);
        if( slot >= 0 )
        {
            table->memo_loc_ids[slot] = loc_id;
            table->memo_infos[slot] = info;
        }
        return info;
    }
}

struct WorldEntity_SceneryInfo const*
World_SceneryInfoIntern(
    struct World* world,
    struct WorldEntity_SceneryInfo const* probe)
{
    struct World_SceneryInfoTable* table;
    struct WorldEntity_SceneryInfo* entry;
    uint32_t hash;
    int bucket;

    assert(world);
    assert(probe);

    table = &world->scenery_info;
    hash = world_scenery_info_hash(probe);
    bucket = (int)(hash % WORLD_SCENERY_INFO_BUCKETS);

    if( !table->buckets )
    {
        table->buckets =
            ToriMem_Alloc(ToriMem_Scene(), sizeof(*table->buckets) * WORLD_SCENERY_INFO_BUCKETS);
        assert(table->buckets);
        for( int i = 0; i < WORLD_SCENERY_INFO_BUCKETS; i++ )
            table->buckets[i] = -1;
    }

    for( int i = table->buckets[bucket]; i >= 0; i = table->chain[i] )
    {
        if( table->hashes[i] != hash )
            continue;
        if( memcmp(table->entries[i], probe, sizeof(*probe)) == 0 )
            return table->entries[i];
    }

    if( table->count == table->capacity )
    {
        int capacity = table->capacity ? table->capacity * 2 : 64;
        struct WorldEntity_SceneryInfo** entries =
            ToriMem_Realloc(ToriMem_Scene(), table->entries, (size_t)capacity * sizeof(*entries));
        uint32_t* hashes =
            ToriMem_Realloc(ToriMem_Scene(), table->hashes, (size_t)capacity * sizeof(*hashes));
        int* chain =
            ToriMem_Realloc(ToriMem_Scene(), table->chain, (size_t)capacity * sizeof(*chain));
        assert(entries);
        assert(hashes);
        assert(chain);
        table->entries = entries;
        table->hashes = hashes;
        table->chain = chain;
        table->capacity = capacity;
    }

    entry = ToriMem_Alloc(ToriMem_Scene(), sizeof(*entry));
    assert(entry);
    memcpy(entry, probe, sizeof(*entry));
    table->hashes[table->count] = hash;
    table->entries[table->count] = entry;
    table->chain[table->count] = table->buckets[bucket];
    table->buckets[bucket] = table->count;
    table->count++;
    return entry;
}

static void
World_CopyMenuActions(
    struct WorldEntityFacet_Action dest[5],
    char const src[5][32])
{
    for( int i = 0; i < 5; i++ )
    {
        dest[i].code = (uint16_t)i;
        dest[i].name[0] = '\0';
        if( src && src[i][0] != '\0' )
        {
            strncpy(dest[i].name, src[i], sizeof(dest[i].name) - 1);
            dest[i].name[sizeof(dest[i].name) - 1] = '\0';
        }
    }
}

/*
 * Record that one scenery element changed.
 *
 * Appends rather than de-duplicates: a repeat costs the consumer one
 * redundant re-test of a single entity, and scanning the list to avoid it
 * would cost more than that. Overflow is not an error -- it downgrades the
 * consumer to the full pass it used to do unconditionally.
 */
void
World_SceneryNoteChanged(
    struct World* world,
    int element_id)
{
    assert(world);

    if( element_id < 0 )
        return;
    world->geometry_serial++;
    if( world->scenery_changed_count >= WORLD_SCENERY_CHANGED_MAX )
    {
        world->scenery_changed_overflow = true;
        return;
    }
    world->scenery_changed[world->scenery_changed_count++] = element_id;
}

int
World_SceneryRegister(
    struct World* world,
    int slot,
    int element_id,
    int loc_id,
    int scene_x,
    int scene_z,
    int level,
    int size_x,
    int size_z,
    int shape,
    int angle,
    int force_approach,
    char const* name,
    char const actions[5][32],
    int interactive)
{
    assert(world);
    assert(element_id >= 0);
    assert(loc_id >= 0);

    /* The caller's slot (the builder's: the element index, so its lookup by
     * element is an identity check -- scenery_element.h). */
    assert(slot >= 0);
    struct World_EntityPool* pool = &world->entities.scenery;
    int idx = slot;
    /* The tile index follows the change when it is exact before it
     * (THE SCENERY BY TILE, world.h). */
    bool const tiles_exact = world_scenery_tiles_exact(world);
    bool const was_live = idx < pool->count && pool->nodes[idx].active;
    struct WorldEntityFacet_GridPosition old_tile = { 0 };
    if( was_live )
        old_tile = ((struct WorldEntity_Scenery const*)World_EntityPoolAt(pool, idx))->grid_position;
    (void)World_EntityPoolEnsureSlot(pool, idx);

    struct WorldEntity_Scenery* scenery = World_EntityPoolAt(pool, idx);
    /* EnsureSlot only bumps the pool epoch when it ACTIVATES a slot, and
     * re-registering an already-live element (a loc that morphs, or a
     * region reload writing over the same index) changes what the entity
     * IS without changing the live set. Anything caching a pass over this
     * pool has to see that, so say so here. */
    pool->epoch++;
    World_SceneryNoteChanged(world, element_id);
    memset(scenery, 0, sizeof(*scenery));
    scenery->element_id = element_id;
    scenery->loc_id = loc_id;
    scenery->shown_loc_id = -1;
    scenery->grid_position.x = scene_x;
    scenery->grid_position.z = scene_z;
    scenery->grid_position.level = level;
    scenery->size_x = size_x;
    scenery->size_z = size_z;
    scenery->shape = shape;
    scenery->angle = angle;
    scenery->force_approach = force_approach & 0xf;
    scenery->info = world_scenery_info_for_loc(world, loc_id, name, actions);
    scenery->interactive = interactive ? 1 : 0;
    scenery->painter_wall_ab = -1;
    scenery->painter_ground_decor = 0;
    scenery->painter_wall_side = 0;
    if( tiles_exact )
    {
        /* Activated: the pool's newest, last in its chain. Re-registered: in
         * place in the pool, so in its chain if its tile is the same; a live
         * loc moved to another tile (none does) has the index made again. */
        if( !was_live )
            world_scenery_tiles_append(world, idx);
        else if( old_tile.x != scene_x || old_tile.z != scene_z || old_tile.level != level )
            world->scenery_tiles.valid = false;
        world->scenery_tiles.epoch = pool->epoch;
    }
    world_scenery_journal_push(world, WORLD_SCENERY_PLACED, idx);
    return idx;
}

/* The table cell for `slot`, growing the table to hold it. */
static uint16_t*
world_slot_cell_grow(
    uint16_t** table,
    int* cap,
    int slot)
{
    assert(slot >= 0);
    if( slot >= *cap )
    {
        int new_cap = *cap ? *cap : 256;
        uint16_t* grown;

        while( new_cap <= slot )
            new_cap *= 2;
        grown = ToriMem_Realloc(ToriMem_Scene(), *table, (size_t)new_cap * sizeof(*grown));
        assert(grown);
        memset(grown + *cap, 0, (size_t)(new_cap - *cap) * sizeof(*grown));
        *table = grown;
        *cap = new_cap;
    }
    return &(*table)[slot];
}

/* Npc row `idx` no longer answers for `slot`: when the table named it, name
 * whichever other live row still carries the slot (a world-entity view's npc
 * can share a root slot number), or none. Runs at a despawn or a renaming,
 * never per frame. */
static void
world_npc_slot_forget(
    struct World* world,
    int idx,
    int slot)
{
    struct World_EntityPool* pool = &world->entities.npc;

    if( slot < 0 || slot >= world->npc_by_slot_cap || world->npc_by_slot[slot] != idx + 1 )
        return;
    world->npc_by_slot[slot] = 0;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* npc = World_EntityPoolAt(pool, i);
        if( i != idx && npc->server_slot == slot )
        {
            world->npc_by_slot[slot] = (uint16_t)(i + 1);
            return;
        }
    }
}

static void
world_player_pid_forget(
    struct World* world,
    int idx,
    int pid)
{
    struct World_EntityPool* pool = &world->entities.player;

    if( pid < 0 || pid >= world->player_by_pid_cap || world->player_by_pid[pid] != idx + 1 )
        return;
    world->player_by_pid[pid] = 0;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player const* player = World_EntityPoolAt(pool, i);
        if( i != idx && player->server_pid == pid )
        {
            world->player_by_pid[pid] = (uint16_t)(i + 1);
            return;
        }
    }
}

/* A player's strings go back to the store: its line, its name and its name
 * decorations. */
static void
world_player_text_drop(
    struct World* world,
    struct WorldEntity_Player* player)
{
    World_ChatClear(world, &player->chat);
    MoverText_Drop(&world->mover_text, player->name_text);
    player->name_text = MOVER_TEXT_NONE;
    for( int i = 0; i < 3; i++ )
    {
        MoverText_Drop(&world->mover_text, player->name_extras_text[i]);
        player->name_extras_text[i] = MOVER_TEXT_NONE;
    }
}

void
World_NpcSetServerSlot(
    struct World* world,
    int idx,
    int server_slot)
{
    struct WorldEntity_NPC* npc;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.npc, idx));
    assert(idx < 0xFFFF);
    npc = World_EntityPoolAt(&world->entities.npc, idx);
    if( npc->server_slot != server_slot )
        world_npc_slot_forget(world, idx, npc->server_slot);
    npc->server_slot = server_slot;
    if( server_slot >= 0 )
        *world_slot_cell_grow(&world->npc_by_slot, &world->npc_by_slot_cap, server_slot) =
            (uint16_t)(idx + 1);
}

void
World_PlayerSetServerPid(
    struct World* world,
    int idx,
    int server_pid)
{
    struct WorldEntity_Player* player;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.player, idx));
    assert(idx < 0xFFFF);
    player = World_EntityPoolAt(&world->entities.player, idx);
    if( player->server_pid != server_pid )
        world_player_pid_forget(world, idx, player->server_pid);
    player->server_pid = server_pid;
    if( server_pid >= 0 )
        *world_slot_cell_grow(&world->player_by_pid, &world->player_by_pid_cap, server_pid) =
            (uint16_t)(idx + 1);
}

struct WorldEntity_NPC*
World_NpcGetByServerSlot(
    struct World* world,
    int server_slot)
{
    struct World_EntityPool* pool;
    struct WorldEntity_NPC* npc;
    int idx;

    assert(world);
    if( server_slot < 0 || server_slot >= world->npc_by_slot_cap )
        return NULL;
    idx = world->npc_by_slot[server_slot] - 1;
    if( idx < 0 )
        return NULL;
    pool = &world->entities.npc;
    /* A table entry outlives a pool reset (World_EntityPoolReset). */
    if( idx >= pool->count || !World_EntityPoolIsActive(pool, idx) )
        return NULL;
    npc = World_EntityPoolAt(pool, idx);
    return npc->server_slot == server_slot ? npc : NULL;
}

struct WorldEntity_Player*
World_PlayerGetByServerPid(
    struct World* world,
    int server_pid)
{
    struct World_EntityPool* pool;
    struct WorldEntity_Player* player;
    int idx;

    assert(world);
    if( server_pid < 0 || server_pid >= world->player_by_pid_cap )
        return NULL;
    idx = world->player_by_pid[server_pid] - 1;
    if( idx < 0 )
        return NULL;
    pool = &world->entities.player;
    /* A table entry outlives a pool reset (World_EntityPoolReset). */
    if( idx >= pool->count || !World_EntityPoolIsActive(pool, idx) )
        return NULL;
    player = World_EntityPoolAt(pool, idx);
    return player->server_pid == server_pid ? player : NULL;
}

/* Usernames compare with case folded and a space equal to an underscore. */
static bool
world_usernames_equal(char const* a, char const* b)
{
    for( ;; a++, b++ )
    {
        char ca = *a == '_' ? ' ' : (char)tolower((unsigned char)*a);
        char cb = *b == '_' ? ' ' : (char)tolower((unsigned char)*b);
        if( ca != cb )
            return false;
        if( !ca )
            return true;
    }
}

struct WorldEntity_Player*
World_PlayerFindByName(
    struct World* world,
    char const* name,
    int skip_pid)
{
    assert(world);
    assert(name);
    if( !name[0] )
        return NULL;
    struct World_EntityPool* pool = &world->entities.player;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player* player = World_EntityPoolGet(pool, i);
        if( player && player->server_pid != skip_pid && world_usernames_equal(World_PlayerName(world, player), name) )
            return player;
    }
    return NULL;
}

struct WorldEntity_Player*
World_PlayerGetByElementId(
    struct World* world,
    int element_id)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player* player = World_EntityPoolGet(pool, i);
        if( player && player->element_id == element_id )
            return player;
    }
    return NULL;
}

struct WorldEntity_NPC*
World_NpcGetByElementId(
    struct World* world,
    int element_id,
    int* out_index)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, i);
        if( npc && npc->element_id == element_id )
        {
            if( out_index )
                *out_index = i;
            return npc;
        }
    }
    return NULL;
}

void
World_ClearSceneryPicks(struct World* world)
{
    if( world )
        world->scenery_pick_count = 0;
}

void
World_RegisterSceneryPick(
    struct World* world,
    int element_id,
    int loc_id)
{
    assert(world);
    if( world->scenery_pick_count >= WORLD_SCENERY_PICK_MAX )
        return;

    int scenery_index = -1;
    struct World_EntityPool* pool = &world->entities.scenery;
    /* tree-walk-exempt: test-only registration, never on a frame */
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Scenery* s = World_EntityPoolGet(pool, i);
        if( s->element_id == element_id )
        {
            scenery_index = i;
            break;
        }
    }

    world->scenery_picks[world->scenery_pick_count++] = (struct World_SceneryPick){
        .element_id = element_id,
        .loc_id = loc_id,
        .scenery_index = scenery_index,
    };
}

/*
 * A step was queued for an actor, or it was put down somewhere: a primary seq
 * whose postanim_move is ABORTANIM (1) ends on the spot. DELAYMOVE (0) and
 * MERGE (2) keep playing -- what those do to the route is the mover's
 * business (World_MoverHeldByAnim).
 *
 * rev-239 does this on every queued step (Statics.method1338 for a player,
 * class86.method2896 for an npc) and on an npc's placement
 * (class86.method2949). The one placement that keeps the seq is a player's
 * explicit teleport, which goes straight to method3529 -- see
 * World_PlayerPathJumpCollisionAware. Rev-239 lane only.
 */
static void
World_ActorRouteAbortAnim(
    struct World* world,
    struct WorldEntityFacet_Animation* animation)
{
    int seq = animation->primary.anim_id;

    if( World_MoverModel(world) != TORIRS_MOVER_FRAME_DELTA )
        return;
    if( animation->primary.anim_id == (int32_t)-1 )
        return;
    if( World_SeqPostanimMove(world, seq) != 1 )
        return;
    animation->primary.anim_id = (int32_t)-1;
    animation->primary.frame = 0;
    animation->primary.cycle = 0;
    animation->primary.delay = 0;
    animation->primary.loop = 0;
    animation->pending_set = 0;
}

/*
 * The actor was put down on a tile rather than walked there. On rev-239 the
 * route's two counters go with the route (class105.method3529 zeroes field1462
 * and field1531): a stale anim_delay_move would spend its speed-8 catch-up on
 * the first walk after the placement, and a stale preanim_route_length would
 * judge a DELAYMOVE seq by the preanim rule instead of the postanim one.
 */
static void
World_ActorPlaced(
    struct World const* world,
    struct WorldEntityFacet_Animation* animation,
    struct WorldEntityFacet_DrawPosition* draw,
    struct WorldEntityFacet_GridPosition* grid,
    int size,
    int x,
    int z)
{
    if( World_MoverModel(world) == TORIRS_MOVER_FRAME_DELTA )
    {
        animation->anim_delay_move = 0;
        animation->preanim_route_length = 0;
    }
    World_EntityDrawPositionSetToTile(draw, x, z, size, size);
    grid->x = x;
    grid->z = z;
}

/*
 * rev-239 Statics.method1338's opening: a player whose facing mode is 0 (face
 * the route) drops a FACE_ANGLE it was still holding for the end of the walk
 * (method3511 clears field298 and the instant flag), so a step that arrives
 * after the angle cancels it. Players only -- the npc steps (method2896) leave
 * it pending. Rev-239 lane only.
 */
static void
World_PlayerStepDropsFaceAngle(
    struct World* world,
    struct WorldEntity_Player* player)
{
    if( World_MoverModel(world) != TORIRS_MOVER_FRAME_DELTA )
        return;
    if( player->facing.face_during_movement )
        return;
    player->facing.direct_angle = -1;
    player->facing.instant = false;
}

void
World_PlayerPathPushStep(
    struct World* world,
    int idx,
    int step_type,
    int direction)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    World_ActorRouteAbortAnim(world, &player->animation);
    World_PlayerStepDropsFaceAngle(world, player);
    World_EntityPathingPushStep(&player->pathing, step_type, direction);
}

void
World_NpcPathPushStep(
    struct World* world,
    int idx,
    int step_type,
    int direction)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    World_ActorRouteAbortAnim(world, &npc->animation);
    World_EntityPathingPushStep(&npc->pathing, step_type, direction);
}

/* rev-239's npc placement, class86.method2949, and the relative-position
 * player op: abort an ABORTANIM seq, walk when within 8 tiles of the newest
 * queued tile, put the actor down otherwise. */
void
World_PlayerPathJump(
    struct World* world,
    int idx,
    bool force_teleport,
    int x,
    int z)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    /* Player.resetPath: `x = pathX * 128 + transformedSize() * 64`. */
    assert(player->transmog_size >= 1);
    World_ActorRouteAbortAnim(world, &player->animation);
    if( World_EntityPathingJump(&player->pathing, force_teleport, x, z) ==
        WORLD_PATHING_JUMP_TELEPORT )
        World_ActorPlaced(
            world,
            &player->animation,
            &player->draw_position,
            &player->grid_position,
            player->transmog_size,
            x,
            z);
}

void
World_PlayerPathSetHead(
    struct World* world,
    int idx,
    int x,
    int z)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);

    player->pathing.route_x[0] = (uint8_t)x;
    player->pathing.route_z[0] = (uint8_t)z;
    player->pathing.route_length = 0;
    /* With the route empty there is no step left to retire into the grid
     * tile, and rev-239's tile IS pathX[0]: left alone, a player climbed over
     * a wall by teleport + exact move read as still standing on the near side
     * for good (App_LocalPlayerTiles, the plugin bridge), and the next click
     * routed from there (Misthalin Mystery's broken wall, 2026-10-23). */
    player->grid_position.x = x;
    player->grid_position.z = z;
}

/*
 * rev-239 class95.method3189 -> Statics.method1338, the GPI move. A teleport
 * (traversal 127, or opcode 3 with no traversal of its own) goes straight to
 * method3529 and keeps the primary seq; every other traversal runs
 * method1338: abort an ABORTANIM seq, drop a held face angle in mode 0, then
 * queue the step -- with no 8-tile window -- unless it leaves the scene.
 */
void
World_PlayerPathJumpCollisionAware(
    struct World* world,
    int idx,
    struct CollisionMap* collision,
    bool force_teleport,
    int x,
    int z,
    int step_type)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    enum World_PathingJump jump;

    /* class95.method3189: the camera's target player, in the root view, standing
     * within 12 tiles of the scene edge (outside 1536..11776 on either axis) is
     * placed rather than walked -- its scene is about to be rebuilt round it.
     * The target is client.field774 under camera-target type 0, which login
     * sets to the local player; this client has no CAM_TARGET, so the target
     * is always the local player. */
    if( !force_teleport && player->view_placement.home_view == 0 && world->local_pid >= 0 &&
        player->server_pid == world->local_pid )
    {
        /* Judged in the scene the server addresses (World::window_dx). */
        int const fx = (int)player->draw_position.x - world->window_dx * 128;
        int const fz = (int)player->draw_position.z - world->window_dz * 128;

        if( fx < 1536 || fx >= 11776 || fz < 1536 || fz >= 11776 )
            force_teleport = true;
    }

    if( !force_teleport )
    {
        World_ActorRouteAbortAnim(world, &player->animation);
        World_PlayerStepDropsFaceAngle(world, player);
    }
    jump = World_EntityPathingJumpCollisionAware(
        &player->pathing, collision, force_teleport, x, z, step_type, world->_scene_size);
    if( jump == WORLD_PATHING_JUMP_TELEPORT )
    {
        /* Player.resetPath centres a placement on transformedSize(). */
        assert(player->transmog_size >= 1);
        World_ActorPlaced(
            world,
            &player->animation,
            &player->draw_position,
            &player->grid_position,
            player->transmog_size,
            x,
            z);
    }
}

void
World_NpcPathJump(
    struct World* world,
    int idx,
    bool force_teleport,
    int x,
    int z)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    int size = npc->size > 0 ? npc->size : 1;
    World_ActorRouteAbortAnim(world, &npc->animation);
    if( World_EntityPathingJump(&npc->pathing, force_teleport, x, z) ==
        WORLD_PATHING_JUMP_TELEPORT )
        World_ActorPlaced(
            world, &npc->animation, &npc->draw_position, &npc->grid_position, size, x, z);
}

/* Park a mover off the drawn scene (World_PlayerPark). An exact move in
 * flight keeps its cycles; its tiles, the drawn scene's, are kept absolute
 * (against the drawn base) for the swap, and the drawn ones go to 255 so
 * nothing interpolates across the scene meanwhile. */
static void
world_mover_park(
    struct World const* world,
    struct WorldEntityFacet_GridPosition* grid,
    struct WorldEntityFacet_DrawPosition* draw,
    struct WorldEntityFacet_Pathing* pathing,
    struct WorldEntityFacet_ExactMove* exact,
    struct WorldEntityFacet_ViewPlacement* placement)
{
    if( (exact->move_start != 0 || exact->move_end != 0) && exact->start_x != 255 && exact->end_x != 255 )
    {
        placement->has_exact_abs = 1;
        placement->exact_abs_start_x = world->_base_tile_x + exact->start_x;
        placement->exact_abs_start_z = world->_base_tile_z + exact->start_z;
        placement->exact_abs_end_x = world->_base_tile_x + exact->end_x;
        placement->exact_abs_end_z = world->_base_tile_z + exact->end_z;
    }
    exact->start_x = 255;
    exact->start_z = 255;
    exact->end_x = 255;
    exact->end_z = 255;
    pathing->route_x[0] = 255;
    pathing->route_z[0] = 255;
    pathing->route_length = 0;
    grid->x = 255;
    grid->z = 255;
    World_DrawPositionSet(draw, 255 * 128 + 64, 255 * 128 + 64);
    placement->parked = 1;
    placement->parked_by_step = 0;
    placement->has_park_walk = 0;
}

/* A walking park's snapshot (WorldEntityFacet_ViewPlacement::has_park_walk):
 * the route and draw position as they are, WORLD_PARK_WALK_PAD tiles in from
 * the drawn base. Left unset when a queued tile is off that range. */
static void
world_park_walk_snapshot(
    struct World const* world,
    struct WorldEntityFacet_Pathing const* pathing,
    struct WorldEntityFacet_DrawPosition const* draw,
    struct WorldEntityFacet_GridPosition const* grid,
    struct WorldEntityFacet_Pathing* out_pathing,
    int* out_draw_x,
    int* out_draw_z,
    int* out_grid_x,
    int* out_grid_z,
    int* out_ok)
{
    *out_pathing = *pathing;
    *out_ok = 0;
    for( int j = 0; j <= pathing->route_length && j < 10; j++ )
    {
        if( pathing->route_x[j] == 255 || pathing->route_z[j] == 255 ||
            pathing->route_x[j] + WORLD_PARK_WALK_PAD > 254 || pathing->route_z[j] + WORLD_PARK_WALK_PAD > 254 )
            return;
        out_pathing->route_x[j] = (uint8_t)(pathing->route_x[j] + WORLD_PARK_WALK_PAD);
        out_pathing->route_z[j] = (uint8_t)(pathing->route_z[j] + WORLD_PARK_WALK_PAD);
    }
    (void)world;
    *out_draw_x = (int)draw->x + WORLD_PARK_WALK_PAD * 128;
    *out_draw_z = (int)draw->z + WORLD_PARK_WALK_PAD * 128;
    *out_grid_x = grid->x + WORLD_PARK_WALK_PAD;
    *out_grid_z = grid->z + WORLD_PARK_WALK_PAD;
    *out_ok = 1;
}

/* After World_*Park: keep the snapshot taken before it. */
static void
world_park_walk_keep(
    struct World const* world,
    struct WorldEntityFacet_ViewPlacement* placement,
    struct WorldEntityFacet_Pathing const* snap,
    int draw_x,
    int draw_z,
    int grid_x,
    int grid_z,
    int ok)
{
    placement->parked_by_step = 1;
    if( !ok )
        return;
    placement->has_park_walk = 1;
    placement->park_walk_pathing = *snap;
    placement->park_walk_base_x = world->_base_tile_x - WORLD_PARK_WALK_PAD;
    placement->park_walk_base_z = world->_base_tile_z - WORLD_PARK_WALK_PAD;
    placement->park_walk_draw_x = draw_x;
    placement->park_walk_draw_z = draw_z;
    placement->park_walk_grid_x = grid_x;
    placement->park_walk_grid_z = grid_z;
}

/* A parked walker's next step, on its snapshot. One that would leave the
 * snapshot's range drops it (the swap then puts the mover down). */
static void
world_park_walk_step(
    struct WorldEntityFacet_ViewPlacement* placement,
    int step_type,
    int direction)
{
    int dx;
    int dz;

    if( !placement->has_park_walk )
        return;
    World_DirectionDelta(direction, &dx, &dz);
    if( placement->park_walk_pathing.route_x[0] + dx < 0 || placement->park_walk_pathing.route_x[0] + dx > 254 ||
        placement->park_walk_pathing.route_z[0] + dz < 0 || placement->park_walk_pathing.route_z[0] + dz > 254 )
    {
        placement->has_park_walk = 0;
        return;
    }
    World_EntityPathingPushStep(&placement->park_walk_pathing, step_type, direction);
}

/* The swap: a parked walker back on its walk, in this scene's tiles. 0 when
 * it has no snapshot or a tile of it is off this scene. */
static int
world_park_walk_restore(
    struct World const* world,
    struct WorldEntityFacet_Pathing* pathing,
    struct WorldEntityFacet_DrawPosition* draw,
    struct WorldEntityFacet_GridPosition* grid,
    struct WorldEntityFacet_ViewPlacement* placement)
{
    struct WorldEntityFacet_Pathing restored;
    int const size = world->_scene_size > 0 ? world->_scene_size : 104;
    int const dx = placement->park_walk_base_x - world->_base_tile_x;
    int const dz = placement->park_walk_base_z - world->_base_tile_z;
    int draw_x;
    int draw_z;

    if( !placement->has_park_walk )
        return 0;
    placement->has_park_walk = 0;
    restored = placement->park_walk_pathing;
    for( int j = 0; j <= restored.route_length && j < 10; j++ )
    {
        int const x = restored.route_x[j] + dx;
        int const z = restored.route_z[j] + dz;

        if( x < 0 || z < 0 || x >= size || z >= size )
            return 0;
        restored.route_x[j] = (uint8_t)x;
        restored.route_z[j] = (uint8_t)z;
    }
    draw_x = placement->park_walk_draw_x + dx * 128;
    draw_z = placement->park_walk_draw_z + dz * 128;
    if( draw_x < 0 || draw_z < 0 || draw_x >= size * 128 || draw_z >= size * 128 )
        return 0;
    if( placement->park_walk_grid_x + dx < 0 || placement->park_walk_grid_z + dz < 0 ||
        placement->park_walk_grid_x + dx >= size || placement->park_walk_grid_z + dz >= size )
        return 0;
    *pathing = restored;
    grid->x = (uint8_t)(placement->park_walk_grid_x + dx);
    grid->z = (uint8_t)(placement->park_walk_grid_z + dz);
    World_DrawPositionSet(draw, draw_x, draw_z);
    return 1;
}

void
World_PlayerParkWalking(
    struct World* world,
    int idx,
    int step_type,
    int direction)
{
    struct WorldEntity_Player* player;
    struct WorldEntityFacet_Pathing snap;
    int draw_x;
    int draw_z;
    int grid_x;
    int grid_z;
    int ok;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.player, idx));
    player = World_EntityPoolAt(&world->entities.player, idx);
    world_park_walk_snapshot(
        world, &player->pathing, &player->draw_position, &player->grid_position, &snap, &draw_x, &draw_z, &grid_x,
        &grid_z, &ok);
    World_PlayerPark(world, idx);
    world_park_walk_keep(world, &player->view_placement, &snap, draw_x, draw_z, grid_x, grid_z, ok);
    if( direction >= 0 )
        world_park_walk_step(&player->view_placement, step_type, direction);
}

void
World_NpcParkWalking(
    struct World* world,
    int idx,
    int step_type,
    int direction)
{
    struct WorldEntity_NPC* npc;
    struct WorldEntityFacet_Pathing snap;
    int draw_x;
    int draw_z;
    int grid_x;
    int grid_z;
    int ok;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.npc, idx));
    npc = World_EntityPoolAt(&world->entities.npc, idx);
    world_park_walk_snapshot(
        world, &npc->pathing, &npc->draw_position, &npc->grid_position, &snap, &draw_x, &draw_z, &grid_x, &grid_z,
        &ok);
    World_NpcPark(world, idx);
    world_park_walk_keep(world, &npc->view_placement, &snap, draw_x, draw_z, grid_x, grid_z, ok);
    if( direction >= 0 )
        world_park_walk_step(&npc->view_placement, step_type, direction);
}

void
World_PlayerParkedWalkTo(
    struct World* world,
    int idx,
    int x,
    int z,
    int step_type,
    struct CollisionMap* logical_collision)
{
    struct WorldEntity_Player* player;
    struct WorldEntityFacet_ViewPlacement* placement;
    struct WorldEntityFacet_Pathing tmp;
    /* Snapshot tiles less this are the scene the server addresses (the one
     * being built, World::window_dx): s = drawn + PAD, logical = drawn - D. */
    int const ox = WORLD_PARK_WALK_PAD + world->window_dx;
    int const oz = WORLD_PARK_WALK_PAD + world->window_dz;
    int const size = world->_scene_size > 0 ? world->_scene_size : 104;
    bool teleport;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.player, idx));
    player = World_EntityPoolAt(&world->entities.player, idx);
    placement = &player->view_placement;
    assert(placement->parked);
    if( !placement->has_park_walk )
        return;
    /* The walk as World_PlayerPathJumpCollisionAware takes it on the scene
     * the server addresses: in its tiles, with its collision when the job
     * has built it, the camera target's edge band judged there. */
    tmp = placement->park_walk_pathing;
    for( int j = 0; j <= tmp.route_length && j < 10; j++ )
    {
        int const lx = tmp.route_x[j] - ox;
        int const lz = tmp.route_z[j] - oz;

        if( lx < 0 || lz < 0 || lx > 254 || lz > 254 )
        {
            placement->has_park_walk = 0;
            return;
        }
        tmp.route_x[j] = (uint8_t)lx;
        tmp.route_z[j] = (uint8_t)lz;
    }
    teleport = false;
    if( world->local_pid >= 0 && player->server_pid == world->local_pid )
    {
        int const fx = placement->park_walk_draw_x - ox * 128;
        int const fz = placement->park_walk_draw_z - oz * 128;

        if( fx < 1536 || fx >= 11776 || fz < 1536 || fz >= 11776 )
            teleport = true;
    }
    if( teleport || World_EntityPathingJumpCollisionAware(
                        &tmp, logical_collision, false, x - world->window_dx, z - world->window_dz, step_type, size) ==
                        WORLD_PATHING_JUMP_TELEPORT )
    {
        placement->has_park_walk = 0;
        return;
    }
    World_ActorRouteAbortAnim(world, &player->animation);
    World_PlayerStepDropsFaceAngle(world, player);
    for( int j = 0; j <= tmp.route_length && j < 10; j++ )
    {
        int const sx = tmp.route_x[j] + ox;
        int const sz = tmp.route_z[j] + oz;

        if( sx < 0 || sz < 0 || sx > 254 || sz > 254 )
        {
            placement->has_park_walk = 0;
            return;
        }
        tmp.route_x[j] = (uint8_t)sx;
        tmp.route_z[j] = (uint8_t)sz;
    }
    placement->park_walk_pathing = tmp;
}

void
World_PlayerParkedStep(
    struct World* world,
    int idx,
    int step_type,
    int direction)
{
    struct WorldEntity_Player* player;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.player, idx));
    player = World_EntityPoolAt(&world->entities.player, idx);
    assert(player->view_placement.parked);
    world_park_walk_step(&player->view_placement, step_type, direction);
}

void
World_NpcParkedStep(
    struct World* world,
    int idx,
    int step_type,
    int direction)
{
    struct WorldEntity_NPC* npc;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.npc, idx));
    npc = World_EntityPoolAt(&world->entities.npc, idx);
    assert(npc->view_placement.parked);
    world_park_walk_step(&npc->view_placement, step_type, direction);
}

/* The swap placed a parked mover: an exact move it kept, in this scene's
 * tiles (255 for one off it, as the shift does). */
static void
world_mover_unpark_exact(
    struct World const* world,
    struct WorldEntityFacet_ExactMove* exact,
    struct WorldEntityFacet_ViewPlacement* placement)
{
    if( !placement->has_exact_abs )
        return;
    placement->has_exact_abs = 0;
    exact->start_x = world_shift_route_coord(placement->exact_abs_start_x, world->_base_tile_x);
    exact->start_z = world_shift_route_coord(placement->exact_abs_start_z, world->_base_tile_z);
    exact->end_x = world_shift_route_coord(placement->exact_abs_end_x, world->_base_tile_x);
    exact->end_z = world_shift_route_coord(placement->exact_abs_end_z, world->_base_tile_z);
}

void
World_PlayerUnpark(
    struct World* world,
    int idx)
{
    struct WorldEntity_Player* player;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.player, idx));
    player = World_EntityPoolAt(&world->entities.player, idx);
    player->view_placement.parked = 0;
    player->view_placement.parked_by_step = 0;
    player->view_placement.has_park_walk = 0;
    world_mover_unpark_exact(world, &player->exact_move, &player->view_placement);
}

void
World_NpcUnpark(
    struct World* world,
    int idx)
{
    struct WorldEntity_NPC* npc;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.npc, idx));
    npc = World_EntityPoolAt(&world->entities.npc, idx);
    npc->view_placement.parked = 0;
    npc->view_placement.parked_by_step = 0;
    npc->view_placement.has_park_walk = 0;
    world_mover_unpark_exact(world, &npc->exact_move, &npc->view_placement);
}

void
World_PlayerParkExactMove(
    struct World* world,
    int idx,
    int abs_start_x,
    int abs_start_z,
    int abs_end_x,
    int abs_end_z)
{
    struct WorldEntity_Player* player;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.player, idx));
    player = World_EntityPoolAt(&world->entities.player, idx);
    assert(player->view_placement.parked);
    player->view_placement.has_exact_abs = 1;
    player->view_placement.exact_abs_start_x = abs_start_x;
    player->view_placement.exact_abs_start_z = abs_start_z;
    player->view_placement.exact_abs_end_x = abs_end_x;
    player->view_placement.exact_abs_end_z = abs_end_z;
}

void
World_NpcParkExactMove(
    struct World* world,
    int idx,
    int abs_start_x,
    int abs_start_z,
    int abs_end_x,
    int abs_end_z)
{
    struct WorldEntity_NPC* npc;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.npc, idx));
    npc = World_EntityPoolAt(&world->entities.npc, idx);
    assert(npc->view_placement.parked);
    npc->view_placement.has_exact_abs = 1;
    npc->view_placement.exact_abs_start_x = abs_start_x;
    npc->view_placement.exact_abs_start_z = abs_start_z;
    npc->view_placement.exact_abs_end_x = abs_end_x;
    npc->view_placement.exact_abs_end_z = abs_end_z;
}

void
World_PlayerPark(
    struct World* world,
    int idx)
{
    struct WorldEntity_Player* player;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.player, idx));
    player = World_EntityPoolAt(&world->entities.player, idx);
    world_mover_park(
        world,
        &player->grid_position,
        &player->draw_position,
        &player->pathing,
        &player->exact_move,
        &player->view_placement);
}

void
World_NpcPark(
    struct World* world,
    int idx)
{
    struct WorldEntity_NPC* npc;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.npc, idx));
    npc = World_EntityPoolAt(&world->entities.npc, idx);
    world_mover_park(
        world, &npc->grid_position, &npc->draw_position, &npc->pathing, &npc->exact_move, &npc->view_placement);
}

/* Is this root mover, unparked and off this scene by its route tile, on it by
 * its absolute one? Outside a rebuild window a mover the server still tracks
 * may walk off the drawn scene (at sea the server's view reaches past it): its
 * uint8 route tile wraps (-5 is 251), and the shift moves the wrapped tile or clamps it to 255. The
 * absolute tile, moved by the same steps, is where it stands; the deob's int
 * route tiles hold it as they are. Returns 1 with the tile in this scene in
 * *out_x / *out_z. A mover that is off this scene too is left to the shift,
 * and one an exact move holds is left to that. */
static int
world_mover_lost_tile(
    struct WorldEntityFacet_ViewPlacement const* placement,
    struct WorldEntityFacet_Pathing const* pathing,
    struct WorldEntityFacet_ExactMove const* exact,
    int base_x,
    int base_z,
    int size,
    int* out_x,
    int* out_z)
{
    int const x = placement->abs_x - base_x;
    int const z = placement->abs_z - base_z;

    if( placement->parked || placement->home_view != 0 || !placement->has_abs || exact->move_end != 0 )
        return 0;
    if( x < 0 || z < 0 || x >= size || z >= size )
        return 0;
    if( pathing->route_x[0] < size && pathing->route_z[0] < size )
        return 0;
    *out_x = x;
    *out_z = z;
    return 1;
}

int
World_PlaceParked(
    struct World* world,
    int base_x,
    int base_z)
{
    struct World_EntityPool* pool;
    int const size = world->_scene_size > 0 ? world->_scene_size : 104;
    int placed = 0;

    assert(world);
    pool = &world->entities.player;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player* player = World_EntityPoolGet(pool, i);
        int x;
        int z;

        if( player && world_mover_lost_tile(
                          &player->view_placement, &player->pathing, &player->exact_move, base_x, base_z, size, &x, &z) )
        {
            World_PlayerPathJump(world, i, true, x, z);
            placed++;
            continue;
        }
        if( !player || !player->view_placement.parked || player->view_placement.home_view != 0 )
            continue;
        x = player->view_placement.abs_x - base_x;
        z = player->view_placement.abs_z - base_z;
        if( !player->view_placement.has_abs || x < 0 || z < 0 || x >= size || z >= size )
        {
            /* The shift moved its 255; it is off this scene too. */
            World_PlayerPark(world, i);
            continue;
        }
        if( world_park_walk_restore(
                world, &player->pathing, &player->draw_position, &player->grid_position, &player->view_placement) )
            World_PlayerUnpark(world, i);
        else
        {
            World_PlayerUnpark(world, i);
            World_PlayerPathJump(world, i, true, x, z);
        }
        placed++;
    }
    pool = &world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC* npc = World_EntityPoolGet(pool, i);
        int x;
        int z;

        if( npc && world_mover_lost_tile(
                       &npc->view_placement, &npc->pathing, &npc->exact_move, base_x, base_z, size, &x, &z) )
        {
            World_NpcPathJump(world, i, true, x, z);
            placed++;
            continue;
        }
        if( !npc || !npc->view_placement.parked || npc->view_placement.home_view != 0 )
            continue;
        x = npc->view_placement.abs_x - base_x;
        z = npc->view_placement.abs_z - base_z;
        if( !npc->view_placement.has_abs || x < 0 || z < 0 || x >= size || z >= size )
        {
            World_NpcPark(world, i);
            continue;
        }
        if( world_park_walk_restore(world, &npc->pathing, &npc->draw_position, &npc->grid_position, &npc->view_placement) )
            World_NpcUnpark(world, i);
        else
        {
            World_NpcUnpark(world, i);
            World_NpcPathJump(world, i, true, x, z);
        }
        placed++;
    }
    return placed;
}

void
World_PlayerFaceEntity(
    struct World* world,
    int idx,
    int entity_id)
{
    World_PlayerFaceEntityDetailed(world, idx, entity_id, -1, false);
}

void
World_PlayerFaceEntityDetailed(
    struct World* world,
    int idx,
    int entity_id,
    int fallback_angle,
    bool instant)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    player->facing.entity_id = entity_id;
    player->facing.fallback_angle = fallback_angle;
    player->facing.instant = instant;
}

void
World_NpcFaceEntity(
    struct World* world,
    int idx,
    int entity_id)
{
    World_NpcFaceEntityDetailed(world, idx, entity_id, -1, false);
}

void
World_NpcFaceEntityDetailed(
    struct World* world,
    int idx,
    int entity_id,
    int fallback_angle,
    bool instant)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    npc->facing.entity_id = entity_id;
    npc->facing.fallback_angle = fallback_angle;
    npc->facing.instant = instant;
}

static void
World_BeginModernFacing(
    struct WorldEntityFacet_Facing* facing,
    int movement_mode)
{
    facing->entity_id = WORLD_FACING_ENTITY_NONE;
    facing->square_x = 0;
    facing->square_z = 0;
    facing->fallback_angle = -1;
    facing->direct_angle = -1;
    facing->instant = false;
    facing->face_during_movement = movement_mode == 1;
}

void
World_PlayerBeginModernFacing(
    struct World* world,
    int idx,
    int movement_mode)
{
    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.player, idx));
    struct WorldEntity_Player* player =
        World_EntityPoolAt(&world->entities.player, idx);
    World_BeginModernFacing(&player->facing, movement_mode);
}

void
World_NpcBeginModernFacing(
    struct World* world,
    int idx,
    int movement_mode)
{
    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.npc, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(&world->entities.npc, idx);
    World_BeginModernFacing(&npc->facing, movement_mode);
    npc->facing.hold_square = true;
}

void
World_PlayerFaceCoord(
    struct World* world,
    int idx,
    int square_x,
    int square_z)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    player->facing.square_x = square_x;
    player->facing.square_z = square_z;
}

void
World_NpcFaceCoord(
    struct World* world,
    int idx,
    int square_x,
    int square_z)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    npc->facing.square_x = square_x;
    npc->facing.square_z = square_z;
}

void
World_PlayerFaceAngle(
    struct World* world,
    int idx,
    int angle,
    bool instant)
{
    struct WorldEntity_Player* player;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.player, idx));
    player = World_EntityPoolAt(&world->entities.player, idx);
    player->facing.direct_angle = angle & 0x7ff;
    player->facing.instant = instant;
}

void
World_NpcFaceAngle(
    struct World* world,
    int idx,
    int angle,
    bool instant)
{
    struct WorldEntity_NPC* npc;

    assert(world);
    assert(World_EntityPoolIsActive(&world->entities.npc, idx));
    npc = World_EntityPoolAt(&world->entities.npc, idx);
    npc->facing.direct_angle = angle & 0x7ff;
    npc->facing.instant = instant;
}

static void
World_SetAnimationTrack(
    struct World* world,
    struct WorldEntityFacet_Animation* animation,
    int animation_id,
    int animation_type)
{
    struct WorldEntityFacet_AnimationStep* step =
        animation_type == WORLD_ANIMATION_TYPE_SECONDARY ? &animation->secondary
                                                         : &animation->primary;
    if( animation_id < 0 )
    {
        step->anim_id = (int32_t)-1;
        step->frame = 0;
        step->cycle = 0;
        return;
    }
    if( step->anim_id != (int32_t)animation_id )
    {
        step->anim_id = (int32_t)animation_id;
        step->frame = 0;
        step->cycle = 0;
        World_SeqWant(world, animation_id);
    }
}

void
World_PlayerSetAnimation(
    struct World* world,
    int idx,
    int animation_id,
    int animation_type)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    World_SetAnimationTrack(world, &player->animation, animation_id, animation_type);
}

void
World_NpcSetAnimation(
    struct World* world,
    int idx,
    int animation_id,
    int animation_type)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    World_SetAnimationTrack(world, &npc->animation, animation_id, animation_type);
}

int
World_EventsCount(struct World* world)
{
    assert(world);
    return world->event_count;
}

const struct World_Event*
World_EventsPeek(
    struct World* world,
    int i)
{
    assert(world);
    if( i < 0 || i >= world->event_count )
        return NULL;
    return &world->events[i];
}

void
World_EventsClear(struct World* world)
{
    assert(world);
    for( int i = 0; i < world->event_count; i++ )
    {
        if( world->events[i].removed_npc )
        {
            World_NpcOverridesFree(world, world->events[i].removed_npc);
            MoverText_ReleaseLabels(&world->mover_text, world->events[i].removed_npc->labels_handle);
        }
        ToriMem_Free(ToriMem_Scene(), world->events[i].removed_npc);
        world->events[i].removed_npc = NULL;
        if( world->events[i].kind == WorldEventKind_SeqWanted )
        {
            int const id = world->events[i].seq_id;
            world->seq_wanted_queued[id >> 3] &= (uint8_t)~(1u << (id & 7));
        }
    }
    world->event_count = 0;
}

void
World_SetFeatures(
    struct World* world,
    struct ToriRS_FeatureTable const* features)
{
    assert(world);
    world->features = features;
}

int
World_MoverModel(struct World const* world)
{
    assert(world);
    return world->features ? world->features->mover_model : TORIRS_MOVER_CYCLE_INTEGER;
}

int
World_ProjectileModel(struct World const* world)
{
    assert(world);
    return world->features ? world->features->projectile_model
                           : TORIRS_PROJECTILE_MODEL_CLASSIC;
}

static struct World_SeqRow const*
world_seq_row(
    struct World const* world,
    int seq_id);

void
World_SeqWant(
    struct World* world,
    int seq_id)
{
    assert(world);
    if( seq_id < 0 || seq_id == 0xFFFF || !world->seq_want_events )
        return;
    if( world->seq_wanted_queued[seq_id >> 3] & (1u << (seq_id & 7)) )
        return;
    /* Its row is here: it is loaded, and the App has nothing to do. */
    if( world_seq_row(world, seq_id) )
        return;
    world->seq_wanted_queued[seq_id >> 3] |= (uint8_t)(1u << (seq_id & 7));
    World_EventPush(world, (struct World_Event){ .kind = WorldEventKind_SeqWanted, .element_id = -1, .seq_id = seq_id });
}

/* Every sequence an entity's tracks hold now: what a newly bound source is
 * asked for once (the tracks were set before it could hear of them). */
static void
world_seq_want_tracks(
    struct World* world,
    struct WorldEntityFacet_Animation const* animation)
{
    if( animation->primary.anim_id != (int32_t)-1 && animation->primary.anim_id != 0 )
        World_SeqWant(world, animation->primary.anim_id);
    if( animation->pending_set )
        World_SeqWant(world, animation->pending_anim_id);
    if( animation->secondary.anim_id != (int32_t)-1 && animation->secondary.anim_id != 0 )
        World_SeqWant(world, animation->secondary.anim_id);
}

/* ---- the seq table (world_seq_table.h) ------------------------------------ */

/* spot_seq states besides a seq id and WORLD_SPOTANIM_SEQ_NONE. */
#define WORLD_SPOT_UNASKED (-3)
#define WORLD_SPOT_WAITING (-1)

void
World_SeqTableAttach(struct World* world)
{
    assert(world);
    world->seq_table.attached = true;
}

static struct World_SeqRow const*
world_seq_row(
    struct World const* world,
    int seq_id)
{
    struct World_SeqTable const* t = &world->seq_table;

    if( seq_id < 0 || seq_id >= t->row_cap || !t->rows[seq_id].resident )
        return NULL;
    return &t->rows[seq_id];
}

void
World_SeqTableSet(
    struct World* world,
    int seq_id,
    struct World_SeqInfo const* info)
{
    struct World_SeqTable* t;
    struct World_SeqRow* row;

    assert(world);
    assert(info);
    assert(seq_id >= 0);
    assert(info->frame_count >= 0);
    assert(info->max_loops > 0);
    t = &world->seq_table;
    if( seq_id >= t->row_cap )
    {
        int cap = t->row_cap ? t->row_cap : 1024;

        while( cap <= seq_id )
            cap *= 2;
        t->rows = ToriMem_Realloc(ToriMem_Scene(), t->rows, (size_t)cap * sizeof(*t->rows));
        assert(t->rows);
        memset(&t->rows[t->row_cap], 0, (size_t)(cap - t->row_cap) * sizeof(*t->rows));
        t->row_cap = cap;
    }
    row = &t->rows[seq_id];
    /* The first registration wins, as in the registry the rows come from. */
    if( row->resident )
        return;
    row->delays = -1;
    if( info->frame_delays && info->frame_count > 0 )
    {
        if( t->delay_count + info->frame_count > t->delay_cap )
        {
            int cap = t->delay_cap ? t->delay_cap : 4096;

            while( cap < t->delay_count + info->frame_count )
                cap *= 2;
            t->delays = ToriMem_Realloc(ToriMem_Scene(), t->delays, (size_t)cap * sizeof(*t->delays));
            assert(t->delays);
            t->delay_cap = cap;
        }
        row->delays = t->delay_count;
        for( int f = 0; f < info->frame_count; f++ )
        {
            assert(info->frame_delays[f] >= 1);
            t->delays[t->delay_count++] = info->frame_delays[f];
        }
    }
    row->frame_count = info->frame_count;
    row->frame_step = info->frame_step;
    row->max_loops = info->max_loops;
    row->priority = info->priority;
    row->duplicate_behavior = info->duplicate_behavior;
    row->preanim_move = info->preanim_move;
    row->postanim_move = info->postanim_move;
    row->stretches = info->stretches;
    row->sound_frames = 0;
    row->sound_frame_count = 0;
    if( info->sound_frame_count > 0 )
    {
        assert(info->sound_frames);
        if( t->sound_frame_total + info->sound_frame_count > t->sound_frame_cap )
        {
            int cap = t->sound_frame_cap ? t->sound_frame_cap : 1024;

            while( cap < t->sound_frame_total + info->sound_frame_count )
                cap *= 2;
            t->sound_frames =
                ToriMem_Realloc(ToriMem_Scene(), t->sound_frames, (size_t)cap * sizeof(*t->sound_frames));
            assert(t->sound_frames);
            t->sound_frame_cap = cap;
        }
        row->sound_frames = t->sound_frame_total;
        row->sound_frame_count = info->sound_frame_count;
        memcpy(&t->sound_frames[t->sound_frame_total], info->sound_frames,
               (size_t)info->sound_frame_count * sizeof(*t->sound_frames));
        t->sound_frame_total += info->sound_frame_count;
    }
    row->resident = true;
}

int
World_SeqFrameCount(struct World const* world, int seq_id)
{
    struct World_SeqRow const* row = world_seq_row(world, seq_id);
    return row ? row->frame_count : 0;
}

int
World_SeqFrameDuration(struct World const* world, int seq_id, int frame)
{
    struct World_SeqRow const* row = world_seq_row(world, seq_id);
    if( !row || row->delays < 0 || frame < 0 || frame >= row->frame_count )
        return 1;
    return world->seq_table.delays[row->delays + frame];
}

int
World_SeqFrameStep(struct World const* world, int seq_id)
{
    struct World_SeqRow const* row = world_seq_row(world, seq_id);
    return row ? row->frame_step : 0;
}

int
World_SeqMaxLoops(struct World const* world, int seq_id)
{
    struct World_SeqRow const* row = world_seq_row(world, seq_id);
    return row ? row->max_loops : 99;
}

int
World_SeqPriority(struct World const* world, int seq_id)
{
    struct World_SeqRow const* row = world_seq_row(world, seq_id);
    if( row )
        return row->priority;
    /* -1 parks the request until the row lands (World_ResolvePending-
     * PrimaryAnimation); a table nobody fills would park it forever. */
    return world->seq_table.attached ? -1 : 5;
}

int
World_SeqDuplicateBehavior(struct World const* world, int seq_id)
{
    struct World_SeqRow const* row = world_seq_row(world, seq_id);
    return row ? row->duplicate_behavior : -1;
}

int
World_SeqPreanimMove(struct World const* world, int seq_id)
{
    struct World_SeqRow const* row = world_seq_row(world, seq_id);
    return row ? row->preanim_move : -1;
}

int
World_SeqPostanimMove(struct World const* world, int seq_id)
{
    struct World_SeqRow const* row = world_seq_row(world, seq_id);
    return row ? row->postanim_move : -1;
}

int
World_SeqStretches(struct World const* world, int seq_id)
{
    struct World_SeqRow const* row = world_seq_row(world, seq_id);
    return row ? row->stretches : 0;
}

bool
World_SeqFrameSounds(struct World const* world, int seq_id, int frame)
{
    struct World_SeqRow const* row = world_seq_row(world, seq_id);
    int const* frames;
    int lo = 0;
    int hi;

    if( !row || row->sound_frame_count == 0 )
        return false;
    /* Ascending, so a binary search; the list is a handful long. */
    frames = &world->seq_table.sound_frames[row->sound_frames];
    hi = row->sound_frame_count - 1;
    while( lo <= hi )
    {
        int mid = (lo + hi) / 2;

        if( frames[mid] == frame )
            return true;
        if( frames[mid] < frame )
            lo = mid + 1;
        else
            hi = mid - 1;
    }
    return false;
}

int
World_SeqSpotanim(
    struct World* world,
    int spotanim_id)
{
    struct World_SeqTable* t;
    int seq;

    assert(world);
    assert(spotanim_id >= 0);
    t = &world->seq_table;
    if( !t->attached )
        return WORLD_SPOT_WAITING;
    if( spotanim_id >= t->spot_cap )
    {
        int cap = t->spot_cap ? t->spot_cap : 1024;

        while( cap <= spotanim_id )
            cap *= 2;
        t->spot_seq = ToriMem_Realloc(ToriMem_Scene(), t->spot_seq, (size_t)cap * sizeof(*t->spot_seq));
        assert(t->spot_seq);
        for( int i = t->spot_cap; i < cap; i++ )
            t->spot_seq[i] = WORLD_SPOT_UNASKED;
        t->spot_cap = cap;
    }
    seq = t->spot_seq[spotanim_id];
    if( seq == WORLD_SPOT_UNASKED )
    {
        if( t->spot_pending_count == t->spot_pending_cap )
        {
            int cap = t->spot_pending_cap ? t->spot_pending_cap * 2 : 64;

            t->spot_pending =
                ToriMem_Realloc(ToriMem_Scene(), t->spot_pending, (size_t)cap * sizeof(*t->spot_pending));
            assert(t->spot_pending);
            t->spot_pending_cap = cap;
        }
        t->spot_pending[t->spot_pending_count++] = spotanim_id;
        t->spot_seq[spotanim_id] = WORLD_SPOT_WAITING;
        return WORLD_SPOT_WAITING;
    }
    /* A seq whose load failed lands as a row with no frames: nothing to play. */
    if( seq >= 0 )
    {
        struct World_SeqRow const* row = world_seq_row(world, seq);
        if( row && row->frame_count <= 0 )
            return WORLD_SPOTANIM_SEQ_NONE;
    }
    return seq;
}

int
World_SeqTableSpotanimPending(
    struct World const* world,
    int const** out_ids)
{
    assert(world);
    assert(out_ids);
    *out_ids = world->seq_table.spot_pending;
    return world->seq_table.spot_pending_count;
}

void
World_SeqTableSetSpotanim(
    struct World* world,
    int spotanim_id,
    int seq_id)
{
    struct World_SeqTable* t;

    assert(world);
    assert(seq_id >= 0 || seq_id == WORLD_SPOTANIM_SEQ_NONE);
    assert(spotanim_id >= 0);
    t = &world->seq_table;
    assert(spotanim_id < t->spot_cap);
    assert(t->spot_seq[spotanim_id] == WORLD_SPOT_WAITING);
    t->spot_seq[spotanim_id] = seq_id;
    for( int i = 0; i < t->spot_pending_count; i++ )
    {
        if( t->spot_pending[i] != spotanim_id )
            continue;
        memmove(&t->spot_pending[i], &t->spot_pending[i + 1],
                (size_t)(t->spot_pending_count - i - 1) * sizeof(*t->spot_pending));
        t->spot_pending_count--;
        return;
    }
    assert(!"a waiting spotanim is on the pending list");
}

void
World_SetFrameSoundEvents(
    struct World* world,
    bool on)
{
    assert(world);
    world->frame_sound_events = on;
}

void
World_SetSeqWantEvents(
    struct World* world,
    bool on)
{
    struct World_EntityPool* pool;

    assert(world);
    world->seq_want_events = on;
    if( !on )
        return;
    /* Once per switch-on (a world load), not per frame. */
    pool = &world->entities.player;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
        world_seq_want_tracks(world, &((struct WorldEntity_Player*)World_EntityPoolAt(pool, i))->animation);
    pool = &world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
        world_seq_want_tracks(world, &((struct WorldEntity_NPC*)World_EntityPoolAt(pool, i))->animation);
}


/*
 * The readyanim's loop point is where an action animation is authored to start.
 *
 * A creature's attack clip is not drawn in isolation: the animator builds it as
 * a departure from the ready loop and brings it back, so its first frame is the
 * ready loop's first frame and its last is the frame before that. Xarpus is the
 * case that proves it — seq 8059 frame 0 poses model 35383 IDENTICALLY to seq
 * 8058 frame 0 (bit-identical render), and 8058 is 120 cycles long, which is
 * exactly his four-tick attack cadence. The clip only reads as one motion if
 * the ready loop is at its start when the clip takes over.
 *
 * Nothing kept it there. The ready track free-runs underneath the action (it
 * has to — its frame sounds keep playing, and the reference steps it every
 * cycle regardless), so whatever phase it happened to be in when the fight
 * started is the phase every attack cut in at, forever. Measured on Xarpus
 * before this: the spit began with the ready loop at frame 39 of 52, cycle 87
 * of 120, on every spit of the fight.
 *
 * Restarting it here is invisible at the moment it happens, which is the whole
 * reason it is safe: while an un-delayed action animation is playing over the
 * readyanim, the readyanim is not drawn at all — `getModel` passes null for the
 * movement sequence (reference NPC.getModel; ours is
 * app_world_apply_entity_anim_tracks, which binds a secondary only when it is
 * NOT the readyanim). The reset chooses where the ready loop RESUMES, nothing
 * more, and it resumes at a fixed offset into the loop rather than a drifting
 * one.
 *
 * Three conditions, and each earns its place:
 *
 *   - the secondary has to BE the readyanim. A walk animation is drawn while
 *     an action plays (that is the walkmerge blend), and restarting it would
 *     stutter the gait mid-stride.
 *   - the action has to start driving THIS cycle (`delay == 0`). A delayed
 *     action leaves the readyanim on screen until the delay expires, so a reset
 *     now would be a visible jump.
 *   - it is a fresh action, not a re-application of one already playing — that
 *     branch returns above.
 *
 * This is the same rule the reference states at the far end: NpcType opcode 130
 * restarts the readyanim when an action animation FINISHES (33 npcs in the
 * rev-239 cache carry it; Xarpus is not one of them). Jagex put the restart on
 * the exit and left the entry to chance. The entry is the seam the animation
 * data is authored around, so this client locks that one.
 */
static void
world_restart_readyanim_under_action(
    struct WorldEntityFacet_Animation* animation,
    int readyanim,
    int delay)
{
    if( delay != 0 || readyanim < 0 )
        return;
    if( animation->secondary.anim_id != (int32_t)readyanim )
        return;
    animation->secondary.frame = 0;
    animation->secondary.cycle = 0;
    animation->secondary.loop = 0;
}

/* Reference readExtendedInfo ANIM application (Client.ts 8401-8430):
 * same-anim RestartMode RESET restarts frame/cycle/loop; RESETLOOP resets
 * only the loop counter; mode 0 leaves it playing (deob Statics.method7179
 * and the npc-info SEQUENCE block); a different anim applies when no primary is playing
 * or its priority is >= the current one's. */
static void
world_apply_primary_animation(
    struct World* world,
    struct WorldEntityFacet_Animation* animation,
    struct WorldEntityFacet_Pathing const* pathing,
    int readyanim,
    int seq_id,
    int delay)
{
    if( seq_id < 0 )
    {
        animation->primary.anim_id = (int32_t)-1;
        animation->primary.frame = 0;
        animation->primary.cycle = 0;
        animation->primary.delay = 0;
        animation->primary.loop = 0;
        animation->pending_set = 0;
        return;
    }
    /* Sent: played now, parked until its priority is known, or refused --
     * any of the three needs (or needed) its config, and asking is one entry
     * in the client's assets table however often it is sent. */
    World_SeqWant(world, seq_id);

    if( animation->primary.anim_id == (int32_t)seq_id )
    {
        int restart = World_SeqDuplicateBehavior(world, seq_id);
        /*
         * Worth a line because of what it looks like from outside. A seq
         * re-sent while the entity is already on it does NOT restart unless
         * the seq's own replyMode says so (mode 1), which is the reference's
         * rule and is right — but a one-shot death seq parked on its last
         * frame that receives itself again therefore stays parked, and the
         * corpse is reaped showing a pose that never moved. That reads as "it
         * just disappeared". The sender is at fault when that happens, not
         * this branch: see the ToB Matomenos, whose scripted arrival death and
         * engine kill could both play 8097 on one npc.
         */
        if( torirs_env_anim_debug() )
            TORIRS_LOG("anim: seq %d re-applied while already playing (frame %d, restart mode %d)\n",
                    seq_id, (int)animation->primary.frame, restart);
        if( restart == 1 ) /* RestartMode.RESET */
        {
            animation->primary.frame = 0;
            animation->primary.cycle = 0;
            animation->primary.delay = (uint8_t)delay;
            animation->primary.loop = 0;
            animation->preanim_route_length = pathing->route_length;
            return;
        }
        if( restart == 2 ) /* RestartMode.RESETLOOP */
        {
            animation->primary.loop = 0;
            return;
        }
        /* Mode 0: the seq plays on untouched (the deob's SEQUENCE block
         * returns for every mode once the id matches). Falling through
         * restarted it at frame 0 as if new: Ocellus' phase-1 charge
         * (replyMode 0, re-sent every 2 ticks) replayed its opening 60
         * frames seven times instead of looping 60..120 (frameStep 60).
         * -1 is a seq not yet loaded; the pending path below re-applies it
         * with its real mode. */
        if( restart >= 0 )
            return;
    }

    /*
     * The packet is applied before its seq has loaded (task_exec_entity_info:
     * the pipeline no longer waits out the load), and a seq's priority is only
     * readable once it has. Judging an unloaded seq by a default 5 refused
     * TzKal-Zuk's zuk_attack (forcedpriority 10) under his zuk_defend (6) on
     * the first swing of the fight. The decision waits for the load instead.
     */
    if( animation->primary.anim_id != (int32_t)-1 && animation->primary.anim_id != 0 &&
        (World_SeqPriority(world, seq_id) < 0 ||
         World_SeqPriority(world, animation->primary.anim_id) < 0) )
    {
        animation->pending_set = 1;
        animation->pending_anim_id = (int32_t)seq_id;
        animation->pending_delay = (uint8_t)delay;
        animation->pending_cycle = world->cycle;
        return;
    }
    if( animation->primary.anim_id != (int32_t)-1 && animation->primary.anim_id != 0 &&
        World_SeqPriority(world, seq_id) <
            World_SeqPriority(world, animation->primary.anim_id) )
    {
        if( torirs_env_anim_debug() )
            TORIRS_ERR("anim: seq %d (prio %d) refused by incumbent %d (prio %d)\n",
                seq_id,
                World_SeqPriority(world, seq_id),
                (int)animation->primary.anim_id,
                World_SeqPriority(world, animation->primary.anim_id));
        return;
    }
    if( torirs_env_anim_debug() )
        TORIRS_LOG("anim: seq %d (prio %d) applied over %d [idle seq %d frame %d cycle %d]\n",
            seq_id,
            World_SeqPriority(world, seq_id),
            (int)animation->primary.anim_id,
            (int)animation->secondary.anim_id,
            (int)animation->secondary.frame,
            (int)animation->secondary.cycle);

    animation->primary.anim_id = (int32_t)seq_id;
    animation->primary.frame = 0;
    animation->primary.cycle = 0;
    animation->primary.delay = (uint8_t)delay;
    animation->primary.loop = 0;
    animation->preanim_route_length = pathing->route_length;
    animation->pending_set = 0;
    world_restart_readyanim_under_action(animation, readyanim, delay);
}

void
World_ResolvePendingPrimaryAnimation(
    struct World* world,
    struct WorldEntityFacet_Animation* animation,
    struct WorldEntityFacet_Pathing const* pathing,
    int readyanim)
{
    int seq_id;
    int delay;

    assert(world);
    assert(animation);
    if( !animation->pending_set )
        return;
    assert(pathing);
    seq_id = animation->pending_anim_id;
    if( World_SeqPriority(world, seq_id) < 0 )
        return;
    if( animation->primary.anim_id != (int32_t)-1 && animation->primary.anim_id != 0 &&
        World_SeqPriority(world, animation->primary.anim_id) < 0 )
        return;
    /* The start delay counts from the packet, not from the load. */
    delay = animation->pending_delay - (world->cycle - animation->pending_cycle);
    animation->pending_set = 0;
    world_apply_primary_animation(
        world, animation, pathing, readyanim, seq_id, delay > 0 ? delay : 0);
}

void
World_PlayerSetPrimaryAnimation(
    struct World* world,
    int idx,
    int seq_id,
    int delay)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    player->seq_sent_id = (seq_id >= 0 && seq_id != 65535) ? seq_id : -1;
    player->seq_sent_cycle = world->cycle;
    if( player->seq_sent_id >= 0 )
        player->seq_sent_count++;
    world_apply_primary_animation(
        world,
        &player->animation,
        &player->pathing,
        player->idle_animations.readyanim,
        seq_id,
        delay);
}

void
World_NpcSetPrimaryAnimation(
    struct World* world,
    int idx,
    int seq_id,
    int delay)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    /* Stamped before the priority/replay rule below decides whether the seq
     * plays at all: see WorldEntity_NPC.seq_sent_id. -1 (stop) is not an
     * action and leaves the last one standing. */
    if( seq_id >= 0 )
    {
        npc->seq_sent_id = seq_id;
        npc->seq_sent_cycle = world->cycle;
    }
    world_apply_primary_animation(
        world,
        &npc->animation,
        &npc->pathing,
        npc->idle_animations.readyanim,
        seq_id,
        delay);
}

void
World_PlayerSetExactMove(
    struct World* world,
    int idx,
    int start_x,
    int start_z,
    int end_x,
    int end_z,
    int start_cycle_delta,
    int end_cycle_delta,
    int facing)
{
    World_PlayerSetExactMoveDetailed(
        world, idx, start_x, start_z, end_x, end_z, start_cycle_delta,
        end_cycle_delta, facing, false);
}

/*
 * The cycle an exact move's delays count from. Rev-239 reads packets after
 * `client.field742` is bumped (method1743), so a delay1 of 0 lands phase 1 on
 * the packet's own update and puts the actor back on the start tile before it
 * is drawn. Here a packet lands between World_Cycle calls and the next one
 * advances the clock before it steps, so rev-239 counts from that next cycle.
 * Counted from this one, the update was already past phase 1, and a teleport
 * sent with the move (Ba-Ba's boulders, every tick) drew the new tile until
 * the next frame boundary and then snapped back. Client-TS keeps its own
 * order (test_rev239_exact_move_order).
 */
static int
world_exact_move_base(struct World const* world)
{
    return world->cycle + (World_MoverModel(world) == TORIRS_MOVER_FRAME_DELTA ? 1 : 0);
}

void
World_PlayerSetExactMoveDetailed(
    struct World* world,
    int idx,
    int start_x,
    int start_z,
    int end_x,
    int end_z,
    int start_cycle_delta,
    int end_cycle_delta,
    int facing,
    bool facing_is_yaw)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);

    player->exact_move.start_x = (uint8_t)start_x;
    player->exact_move.start_z = (uint8_t)start_z;
    player->exact_move.end_x = (uint8_t)end_x;
    player->exact_move.end_z = (uint8_t)end_z;
    player->exact_move.move_start = world_exact_move_base(world) + start_cycle_delta;
    player->exact_move.move_end = world_exact_move_base(world) + end_cycle_delta;
    player->exact_move.facing = (uint16_t)facing;
    player->exact_move.facing_is_yaw = facing_is_yaw;

    /* rev-239 class95.method3132 -> Statics.method1301: route[0] is the end
     * tile, route length 0. */
    World_PlayerPathSetHead(world, idx, end_x, end_z);
}

void
World_NpcSetExactMove(
    struct World* world,
    int idx,
    int start_x,
    int start_z,
    int end_x,
    int end_z,
    int start_cycle_delta,
    int end_cycle_delta,
    int facing)
{
    World_NpcSetExactMoveDetailed(
        world, idx, start_x, start_z, end_x, end_z, start_cycle_delta,
        end_cycle_delta, facing, false);
}

void
World_NpcSetExactMoveDetailed(
    struct World* world,
    int idx,
    int start_x,
    int start_z,
    int end_x,
    int end_z,
    int start_cycle_delta,
    int end_cycle_delta,
    int facing,
    bool facing_is_yaw)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);

    npc->exact_move.start_x = (uint8_t)start_x;
    npc->exact_move.start_z = (uint8_t)start_z;
    npc->exact_move.end_x = (uint8_t)end_x;
    npc->exact_move.end_z = (uint8_t)end_z;
    npc->exact_move.move_start = world_exact_move_base(world) + start_cycle_delta;
    npc->exact_move.move_end = world_exact_move_base(world) + end_cycle_delta;
    npc->exact_move.facing = (uint16_t)facing;
    npc->exact_move.facing_is_yaw = facing_is_yaw;
    npc->pathing.route_length = 0;
}

void
World_LocChangePush(
    struct World* world,
    int level,
    int layer,
    int x,
    int z,
    int old_type,
    int old_angle,
    int old_shape,
    int new_type,
    int new_angle,
    int new_shape,
    int start_time,
    int end_time)
{
    static const char none[5][32] = { { 0 }, { 0 }, { 0 }, { 0 }, { 0 } };

    World_LocChangePushOps(
        world, level, layer, x, z, old_type, old_angle, old_shape, new_type, new_angle, new_shape,
        start_time, end_time, 0x1f, none);
}

void
World_LocChangePushOps(
    struct World* world,
    int level,
    int layer,
    int x,
    int z,
    int old_type,
    int old_angle,
    int old_shape,
    int new_type,
    int new_angle,
    int new_shape,
    int start_time,
    int end_time,
    int op_flags,
    const char ops[5][32])
{
    struct World_LocChange* loc = NULL;

    assert(world);
    assert(ops);
    /*
     * One record per (level, layer, x, z), as the deob holds one per key:
     * Statics.method5669 (gl.dw, osrs239 rl1.12.33) walks the worldview's list
     * for that key and creates a record -- capturing the loc that stands there
     * (method5668) -- only when there is none; a later change, LOC_MERGE's
     * countdown included (its call at Statics.java:45130), overwrites the new
     * loc and the timing of the one it found. So the key's old_* stays the loc
     * that stood before its FIRST change, the map's, which is what the
     * UPDATE_ZONE_FULL_FOLLOWS restore and the rebuild's re-place read.
     *
     * A record appended per change instead filled the 256 within ~64 ticks of
     * a zone the server re-sends every tick (an instance's four corner locs,
     * rev-241 recording 20261022T192814), and every change after that reached
     * the scene but not the list: the next rebuild re-placed, and the next
     * full-follows restored, a stale loc.
     */
    for( int i = 0; i < world->loc_change_count; i++ )
    {
        struct World_LocChange* rec = &world->loc_changes[i];

        if( rec->level == level && rec->layer == layer && rec->x == x && rec->z == z )
        {
            loc = rec;
            break;
        }
    }
    if( !loc )
    {
        if( world->loc_change_count >= WORLD_LOC_CHANGE_MAX )
        {
            /* The scene still takes the change (the caller applies it); what
             * is lost is its place in the list a rebuild re-places and a zone
             * reset restores from. Said on the first and every 256th, so a
             * scene past the bound is known rather than quietly wrong. */
            static unsigned dropped;

            if( dropped++ % 256 == 0 )
                TORIRS_ERR("world: the loc change list is full (%d keys); the change at level %d "
                           "layer %d (%d, %d) to loc %d is not recorded and will not survive a "
                           "rebuild (%u dropped so far)\n",
                           WORLD_LOC_CHANGE_MAX, level, layer, x, z, new_type, dropped);
            return;
        }
        if( !world->loc_changes )
            world->loc_changes =
                ToriMem_Calloc(ToriMem_Scene(), WORLD_LOC_CHANGE_MAX, sizeof(*world->loc_changes));
        assert(world->loc_changes);
        loc = &world->loc_changes[world->loc_change_count++];
        loc->level = level;
        loc->layer = layer;
        loc->x = x;
        loc->z = z;
        loc->old_type = old_type;
        loc->old_angle = old_angle;
        loc->old_shape = old_shape;
    }
    loc->new_type = new_type;
    loc->new_angle = new_angle;
    loc->new_shape = new_shape;
    loc->start_time = start_time;
    loc->end_time = end_time;
    loc->op_flags = op_flags;
    memcpy(loc->ops, ops, sizeof(loc->ops));
}

/* One record's key: the deob's pending-spawn identity (Statics.method5652
 * matches level, x, z and layer). */
static int
world_loc_change_same_key(
    struct World_LocChange const* a,
    struct World_LocChange const* b)
{
    return a->level == b->level && a->layer == b->layer && a->x == b->x && a->z == b->z;
}

int
World_LocChangesTakeStanding(
    struct World* world,
    struct World_LocChange* out,
    int max)
{
    int count = 0;

    assert(world);
    assert(out);
    (void)max; /* read only by the assert below */
    for( int i = 0; i < world->loc_change_count; i++ )
    {
        struct World_LocChange const* oldest = &world->loc_changes[i];
        struct World_LocChange const* latest = oldest;
        int first = 1;

        for( int j = 0; j < i && first; j++ )
            if( world_loc_change_same_key(&world->loc_changes[j], oldest) )
                first = 0;
        if( !first )
            continue;
        for( int k = i + 1; k < world->loc_change_count; k++ )
            if( world_loc_change_same_key(&world->loc_changes[k], oldest) )
                latest = &world->loc_changes[k];
        if( latest->end_time >= 0 )
            continue;
        if( latest->new_type == oldest->old_type &&
            (latest->new_type < 0 ||
             (latest->new_angle == oldest->old_angle && latest->new_shape == oldest->old_shape)) )
            continue;
        assert(count < max);
        out[count] = *latest;
        out[count].old_type = oldest->old_type;
        out[count].old_angle = oldest->old_angle;
        out[count].old_shape = oldest->old_shape;
        count++;
    }
    world->loc_change_count = 0;
    return count;
}

void
World_LocChangesClear(struct World* world)
{
    assert(world);
    world->loc_change_count = 0;
}

/* The row's graphic list owns nothing but its array. */
static void
world_spotanims_free(struct WorldEntityFacet_EntitySpotanims* spotanims)
{
    ToriMem_Free(ToriMem_Scene(), spotanims->items);
    spotanims->items = NULL;
    spotanims->count = 0;
    spotanims->cap = 0;
}

/* The actor goes: so do the scene elements its graphics are drawn as. */
static void
world_spotanims_emit_removed(
    struct World* world,
    struct WorldEntityFacet_EntitySpotanims const* spotanims)
{
    for( int i = 0; i < spotanims->count; i++ )
        World_EmitEntityRemoved(world, spotanims->items[i].element_id);
}

static bool
world_spotanims_have_element(
    struct WorldEntityFacet_EntitySpotanims const* spotanims,
    int element_id)
{
    for( int i = 0; i < spotanims->count; i++ )
        if( spotanims->items[i].element_id == element_id && spotanims->items[i].element_pickable )
            return true;
    return false;
}

int
World_EntitySpotanimActorElement(
    struct World* world,
    int element_id)
{
    struct World_EntityPool* pool;

    assert(world);
    assert(element_id >= 0);
    pool = &world->entities.npc;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_NPC const* npc = World_EntityPoolGet(pool, i);
        if( npc && world_spotanims_have_element(&npc->spotanims, element_id) )
            return npc->element_id;
    }
    pool = &world->entities.player;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_Player const* player = World_EntityPoolGet(pool, i);
        if( player && world_spotanims_have_element(&player->spotanims, element_id) )
            return player->element_id;
    }
    return -1;
}

struct WorldEntityFacet_EntitySpotanim const*
World_EntitySpotanimInSlot(
    struct WorldEntityFacet_EntitySpotanims const* spotanims,
    int slot)
{
    assert(spotanims);
    for( int i = 0; i < spotanims->count; i++ )
        if( spotanims->items[i].slot == slot )
            return &spotanims->items[i];
    return NULL;
}

/* The entry for wire slot `slot`: found, or inserted in slot order (the list
 * grows on ToriMem_Scene). NULL for a clear (`spotanim_id` -1) of a slot that
 * was never sent: there is nothing to clear. */
static struct WorldEntityFacet_EntitySpotanim*
world_spotanim_slot(
    struct WorldEntityFacet_EntitySpotanims* spotanims,
    int slot,
    int spotanim_id)
{
    int at = 0;

    assert(slot >= 0);
    assert(slot < WORLD_SPOTANIM_SLOT_MAX);
    while( at < spotanims->count && spotanims->items[at].slot < slot )
        at++;
    if( at < spotanims->count && spotanims->items[at].slot == slot )
        return &spotanims->items[at];
    if( spotanim_id < 0 )
        return NULL;
    if( spotanims->count == spotanims->cap )
    {
        spotanims->cap = spotanims->cap ? spotanims->cap * 2 : 4;
        assert(spotanims->cap <= WORLD_SPOTANIM_SLOT_MAX);
        spotanims->items = ToriMem_Realloc(
            ToriMem_Scene(), spotanims->items, (size_t)spotanims->cap * sizeof(*spotanims->items));
        assert(spotanims->items);
    }
    memmove(
        &spotanims->items[at + 1], &spotanims->items[at],
        (size_t)(spotanims->count - at) * sizeof(*spotanims->items));
    spotanims->count++;
    spotanims->items[at] = (struct WorldEntityFacet_EntitySpotanim){
        .slot = slot, .id = -1, .frame = -1, .element_id = -1, .element_spotanim_id = -1
    };
    return &spotanims->items[at];
}

static void
world_set_entity_spotanim(
    struct World* world,
    struct WorldEntityFacet_EntitySpotanim* spot,
    int spotanim_id,
    int height,
    int cycle_delay,
    bool loop)
{
    assert(spot);
    /* Asked now, not on the first cycle it is due: the App answers before
     * that cycle, so a resident graphic starts on time. */
    if( spotanim_id >= 0 )
        (void)World_SeqSpotanim(world, spotanim_id);
    spot->id = spotanim_id;
    spot->height = height;
    spot->last_cycle = world->cycle + cycle_delay;
    spot->frame = cycle_delay > 0 ? -1 : 0;
    spot->cycle = 0;
    spot->loop = loop;
}

void
World_PlayerSetSpotanim(
    struct World* world,
    int idx,
    int slot,
    int spotanim_id,
    int height,
    int cycle_delay,
    bool loop)
{
    assert(world);
    assert(slot >= 0);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    struct WorldEntityFacet_EntitySpotanim* spot =
        world_spotanim_slot(&player->spotanims, slot, spotanim_id);
    /* A clear of a slot that was never sent: nothing to clear. */
    if( !spot )
        return;
    world_set_entity_spotanim(world, spot, spotanim_id, height, cycle_delay, loop);
}

void
World_PlayerSetTint(
    struct World* world,
    int idx,
    int start_cycle_delta,
    int end_cycle_delta,
    int hue,
    int saturation,
    int lightness,
    int weight)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);

    player->tint.start_cycle = world->cycle + start_cycle_delta;
    player->tint.end_cycle = world->cycle + end_cycle_delta;
    player->tint.hue = (int8_t)hue;
    player->tint.saturation = (int8_t)saturation;
    player->tint.lightness = (int8_t)lightness;
    player->tint.weight = (int8_t)weight;
}

void
World_PlayerSetTransparency(
    struct World* world,
    int idx,
    int start_cycle_delta,
    int end_cycle_delta,
    int from,
    int to,
    bool use_start)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);

    WorldEntityTransparency_Set(&player->transparency, world->cycle,
                                world->cycle + start_cycle_delta, world->cycle + end_cycle_delta,
                                from, to, use_start);
}

void
World_NpcSetTint(
    struct World* world,
    int idx,
    int start_cycle_delta,
    int end_cycle_delta,
    int hue,
    int saturation,
    int lightness,
    int weight)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);

    npc->tint.start_cycle = world->cycle + start_cycle_delta;
    npc->tint.end_cycle = world->cycle + end_cycle_delta;
    npc->tint.hue = (int8_t)hue;
    npc->tint.saturation = (int8_t)saturation;
    npc->tint.lightness = (int8_t)lightness;
    npc->tint.weight = (int8_t)weight;
}

void
World_NpcSetTransparency(
    struct World* world,
    int idx,
    int start_cycle_delta,
    int end_cycle_delta,
    int from,
    int to,
    bool use_start)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);

    WorldEntityTransparency_Set(&npc->transparency, world->cycle,
                                world->cycle + start_cycle_delta, world->cycle + end_cycle_delta,
                                from, to, use_start);
}

void
World_NpcSetSpotanim(
    struct World* world,
    int idx,
    int slot,
    int spotanim_id,
    int height,
    int cycle_delay,
    bool loop)
{
    assert(world);
    assert(slot >= 0);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    if( spotanim_id >= 0 )
    {
        npc->spotanim_sent_id = spotanim_id;
        npc->spotanim_sent_cycle = world->cycle;
    }
    npc->spotanim_packet_id = (spotanim_id >= 0 && spotanim_id != 65535) ? spotanim_id : -1;
    struct WorldEntityFacet_EntitySpotanim* spot =
        world_spotanim_slot(&npc->spotanims, slot, spotanim_id);
    /* A clear of a slot that was never sent: nothing to clear. */
    if( !spot )
        return;
    world_set_entity_spotanim(world, spot, spotanim_id, height, cycle_delay, loop);
}

void
World_NpcSetHeadiconCustom(
    struct World* world,
    int idx,
    bool custom,
    int const group[WORLD_NPC_HEADICON_SLOTS],
    int const index[WORLD_NPC_HEADICON_SLOTS])
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    npc->headicon_custom = custom;
    for( int i = 0; i < WORLD_NPC_HEADICON_SLOTS; i++ )
    {
        npc->headicon_group[i] = custom ? group[i] : -1;
        npc->headicon_index[i] = custom ? index[i] : -1;
    }
}

/* A copy of `n` ints of `src`, sized from `n` (NULL for none). */
static int*
world_override_ints(
    int const* src,
    int n)
{
    int* owned;

    assert(n >= 0);
    if( n == 0 )
        return NULL;
    assert(src);
    owned = ToriMem_Alloc(ToriMem_Scene(), (size_t)n * sizeof(*owned));
    assert(owned);
    memcpy(owned, src, (size_t)n * sizeof(*owned));
    return owned;
}

static void
world_override_free(struct WorldNpcOverride* o)
{
    ToriMem_Free(ToriMem_Scene(), o->models);
    ToriMem_Free(ToriMem_Scene(), o->recolours);
    ToriMem_Free(ToriMem_Scene(), o->retextures);
    ToriMem_Free(ToriMem_Scene(), o->identkits);
    *o = (struct WorldNpcOverride){ 0 };
}

static void
world_freeze_free(struct WorldEntityFreeze* f)
{
    ToriMem_Free(ToriMem_Scene(), f->windows);
    *f = (struct WorldEntityFreeze){ 0 };
}

/* Give override `*ref` back to the table and clear the handle. */
static void
world_override_release(
    struct World* world,
    uint16_t* ref)
{
    struct WorldNpcOverride* o;

    if( *ref == 0 )
        return;
    assert(*ref <= world->npc_override_cap);
    o = &world->npc_overrides[*ref - 1];
    world_override_free(o);
    o->serial = (uint32_t)world->npc_override_free;
    world->npc_override_free = *ref;
    *ref = 0;
}

/* A free entry of the table, as a handle (index + 1). */
static uint16_t
world_override_take(struct World* world)
{
    uint16_t ref;

    if( world->npc_override_free == 0 )
    {
        int const old_cap = world->npc_override_cap;
        int const cap = old_cap ? old_cap * 2 : 8;
        struct WorldNpcOverride* grown = ToriMem_Realloc(
            ToriMem_Scene(), world->npc_overrides, (size_t)cap * sizeof(*grown));

        assert(grown);
        assert(cap < 0xFFFF);
        /* Chain the new entries: each names the next, the last none. */
        for( int i = old_cap; i < cap; i++ )
        {
            grown[i] = (struct WorldNpcOverride){ 0 };
            grown[i].serial = i + 1 < cap ? (uint32_t)(i + 2) : 0;
        }
        world->npc_overrides = grown;
        world->npc_override_cap = cap;
        world->npc_override_free = old_cap + 1;
    }
    ref = (uint16_t)world->npc_override_free;
    world->npc_override_free = (int)world->npc_overrides[ref - 1].serial;
    world->npc_overrides[ref - 1] = (struct WorldNpcOverride){ 0 };
    return ref;
}

void
World_NpcOverridesFree(
    struct World* world,
    struct WorldEntity_NPC* npc)
{
    assert(world);
    if( !npc )
        return;
    world_override_release(world, &npc->body_custom);
    world_override_release(world, &npc->head_custom);
    world_freeze_free(&npc->freeze);
}

struct WorldNpcOverride const*
World_NpcBodyCustom(
    struct World const* world,
    struct WorldEntity_NPC const* npc)
{
    static struct WorldNpcOverride const k_none;

    assert(world);
    assert(npc);
    if( npc->body_custom == 0 )
        return &k_none;
    assert(npc->body_custom <= world->npc_override_cap);
    return &world->npc_overrides[npc->body_custom - 1];
}

struct WorldNpcOverride const*
World_NpcHeadCustom(
    struct World const* world,
    struct WorldEntity_NPC const* npc)
{
    static struct WorldNpcOverride const k_none;

    assert(world);
    assert(npc);
    if( npc->head_custom == 0 )
        return &k_none;
    assert(npc->head_custom <= world->npc_override_cap);
    return &world->npc_overrides[npc->head_custom - 1];
}

static void
world_stop_primary(struct WorldEntityFacet_Animation* anim)
{
    anim->primary.anim_id = (int32_t)-1;
    anim->primary.frame = 0;
    anim->primary.cycle = 0;
    anim->primary.loop = 0;
    anim->primary.delay = 0;
}

static void
world_freeze_set(
    struct World* world,
    struct WorldEntityFreeze* f,
    struct WorldEntityFacet_Animation* anim,
    int delay,
    int duration,
    bool reset)
{
    int const now = (int)world->cycle;
    int start;
    int end;

    if( delay < 0 || duration < 0 )
    {
        /* method3627, then method3498 for the reset byte. The windows and
         * the snapshots go (field1510 / field1509 = null) and the frozen flag
         * (field1479) is left to the next step (Statics.method7852), so until
         * it runs the actor does not turn (Statics.method1 turns before that
         * step, `if (!field1479)`) and is drawn with no sequence: method3528
         * and method3603 answer null for a frozen actor with no snapshot, and
         * the model falls back to its held pose track (class105.method943,
         * field1461), which is the pose here -- held, as nothing steps it
         * while frozen. A window added before that step finds the flag still
         * set and takes no snapshot either (method7852's `if
         * (!var1.field1479)`), in the reference too. */
        f->count = 0;
        if( f->frozen )
        {
            f->drawn = *anim;
            f->drawn.primary.anim_id = (int32_t)-1;
            f->drawn.primary.frame = 0;
            f->drawn.primary.cycle = 0;
            f->drawn.primary.loop = 0;
            f->drawn.primary.delay = 0;
        }
        if( reset )
            world_stop_primary(anim);
        return;
    }
    start = now + delay;
    end = start + duration;
    /* A window that is over is reused (class431.method9827). */
    for( int i = 0; i < f->count; i++ )
    {
        struct WorldFreezeWindow* w = &f->windows[i];
        if( !(now >= w->start_cycle && now < w->end_cycle) && now >= w->end_cycle )
        {
            w->start_cycle = start;
            w->end_cycle = end;
            w->reset_seq = reset;
            return;
        }
    }
    if( f->count == f->cap )
    {
        int cap = f->cap ? f->cap * 2 : 4;
        f->windows = ToriMem_Realloc(ToriMem_Scene(), f->windows, (size_t)cap * sizeof(*f->windows));
        assert(f->windows);
        f->cap = cap;
    }
    f->windows[f->count++] = (struct WorldFreezeWindow){
        .start_cycle = start, .end_cycle = end, .seen_cycle = 0, .reset_seq = reset
    };
}

void
World_NpcFreeze(
    struct World* world,
    int idx,
    int delay,
    int duration,
    bool reset)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    world_freeze_set(world, &npc->freeze, &npc->animation, delay, duration, reset);
}

void
World_PlayerFreeze(
    struct World* world,
    int idx,
    int delay,
    int duration,
    bool reset)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    world_freeze_set(world, &player->freeze, &player->animation, delay, duration, reset);
}

struct WorldEntityFacet_Animation const*
World_EntityDrawnAnimation(
    struct WorldEntityFacet_Animation const* anim,
    struct WorldEntityFreeze const* freeze)
{
    assert(anim);
    assert(freeze);
    return freeze->frozen ? &freeze->drawn : anim;
}

/* Replace `o` with a copy of `in` (NULL: none). Every array as many as the
 * wire sent (the reference's `new int[count]`): no cap, so nothing a block
 * reads as valid is cut or written past (FAULTS E12). Copied before the old
 * arrays are freed, so `in` may point at `o`'s own. */
static void
world_override_set(
    struct World* world,
    uint16_t* ref,
    struct WorldNpcOverrideIn const* in)
{
    struct WorldNpcOverride next = { 0 };

    if( in )
    {
        assert(in->model_count >= 0);
        assert(in->recolour_count >= 0);
        assert(in->retexture_count >= 0);
        assert(in->identkit_count >= 0);
        next.active = true;
        next.serial = ++world->npc_override_serial;
        next.models_sent = in->models_sent;
        next.model_count = in->models_sent ? in->model_count : 0;
        next.models = world_override_ints(in->models, next.model_count);
        next.recolour_count = in->recolour_count;
        next.recolours = world_override_ints(in->recolours, in->recolour_count);
        next.retexture_count = in->retexture_count;
        next.retextures = world_override_ints(in->retextures, in->retexture_count);
        next.has_recolour_all = in->has_recolour_all;
        next.recolour_all = in->recolour_all;
        next.mirror = in->mirror;
        next.player = in->player;
        next.body_type = in->body_type;
        next.identkit_count = in->identkit_count;
        next.identkits = world_override_ints(in->identkits, in->identkit_count);
    }
    /* `in` may point at the old override's own arrays: copied above, freed
     * here. An override cleared (no `in`) gives its entry back. */
    world_override_release(world, ref);
    if( in )
    {
        *ref = world_override_take(world);
        world->npc_overrides[*ref - 1] = next;
    }
}

void
World_NpcSetBodyCustom(
    struct World* world,
    int idx,
    struct WorldNpcOverrideIn const* in)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    world_override_set(world, &npc->body_custom, in);
    npc->body_serial++;
}

void
World_NpcSetHeadCustom(
    struct World* world,
    int idx,
    struct WorldNpcOverrideIn const* in)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    world_override_set(world, &npc->head_custom, in);
}

int
World_NpcOverrideRecolour(
    struct WorldNpcOverride const* o,
    int i,
    int type_value)
{
    assert(o);
    assert(i >= 0);
    return o->active && i < o->recolour_count ? o->recolours[i] : type_value;
}

int
World_NpcOverrideRecolourAll(struct WorldNpcOverride const* o)
{
    assert(o);
    if( !o->active || !o->has_recolour_all )
        return -1;
    if( (o->recolour_all & 0xffff) == 0xffff )
        return -1;
    return o->recolour_all & 0xffff;
}

int
World_NpcRecolourAll(
    struct WorldNpcOverride const* o,
    int type_recolour_all)
{
    assert(o);
    if( o->active && o->has_recolour_all )
        return World_NpcOverrideRecolourAll(o);
    return type_recolour_all;
}

int64_t
World_NpcBodyModelKey(
    int npc_id,
    struct WorldNpcOverride const* o)
{
    assert(npc_id >= 0);
    assert(npc_id <= 0xffff);
    assert(o);
    return o->active ? (int64_t)npc_id | ((int64_t)o->serial << 16) : (int64_t)npc_id;
}

int
World_NpcOverrideRetexture(
    struct WorldNpcOverride const* o,
    int i,
    int type_value)
{
    assert(o);
    assert(i >= 0);
    return o->active && i < o->retexture_count ? o->retextures[i] : type_value;
}

void
World_NpcSetType(
    struct World* world,
    int idx,
    int npc_id,
    int size,
    struct WorldEntityFacet_IdleAnimations const* idle)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);

    npc->npc_id = npc_id;
    npc->size = size > 0 ? size : 1;
    if( idle )
        npc->idle_animations = *idle;
    /*
     * A transmog does NOT touch the transient animation.
     *
     * Clearing `primary` here is not reference ClientEntity behaviour:
     * `Client.ts`'s CHANGETYPE branch writes type, size, turnspeed, the four
     * walk anims and readyanim, and never goes near `primaryAnim` (the only
     * paths that clear it are RESET_ANIMS, the ABORTANIM postanim rule, and
     * the sequence running out). Clearing it here would silently destroy any
     * one-shot that shared a tick with a retype — and since the wire writes
     * the SEQUENCE block BEFORE the TRANSFORMATION block of the same packet,
     * `npc_anim(X)` followed by `npc_changetype(Y)` was *guaranteed* to be
     * that case, not merely at risk of it.
     *
     * The visible bug was the Queen Black Dragon having no death: content plays
     * her 9-second return-to-sleep and retypes her to the sleeping form, and
     * she snapped straight to the sleeping idle instead. It is the same defect
     * behind every transforming boss and every summoning familiar losing an
     * animation across a form change.
     *
     * Nothing has to be re-bound for this to render. The world tick is the
     * authority on the frame, and `app_world_apply_entity_anim_tracks` rebinds
     * (seq, frame) onto whatever element the npc currently owns every frame —
     * including the freshly-built model the retype just installed.
     */
}

void
World_PlayerSetAppearance(
    struct World* world,
    int idx,
    int const slots[12],
    int const identkit[12],
    int const colors[5],
    struct WorldEntityFacet_IdleAnimations const* idle,
    char const* name,
    int combat_level,
    int gender)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);

    if( slots )
        memcpy(player->appearance.slots, slots, sizeof(player->appearance.slots));
    if( identkit )
        memcpy(player->appearance.identkit, identkit, sizeof(player->appearance.identkit));
    else if( slots )
        memcpy(player->appearance.identkit, slots, sizeof(player->appearance.identkit));
    if( colors )
        memcpy(player->appearance.colors, colors, sizeof(player->appearance.colors));
    if( idle )
        player->idle_animations = *idle;
    if( name )
        World_PlayerSetName(world, player, name);
    player->combat_level = combat_level;
    player->gender = gender;
}

void
World_PlayerAddHitmark(
    struct World* world,
    int idx,
    int damage_type,
    int damage,
    int health,
    int total_health)
{
    World_PlayerAddHitmarkTimed(
        world,
        idx,
        damage_type,
        damage,
        health,
        total_health,
        0,
        WORLD_ENTITY_DAMAGE_SLOTS,
        WORLD_HITMARK_DEFAULT_DURATION,
        WORLD_HITMARK_POLICY_DISCARD);
}

void
World_PlayerAddHitmarkTimed(
    struct World* world,
    int idx,
    int damage_type,
    int damage,
    int health,
    int total_health,
    int delay,
    int slot_limit,
    int duration,
    int slot_policy)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    World_EntityAddHitmark(
        player->combat.damage_values,
        player->combat.damage_types,
        player->combat.damage_start_cycles,
        player->combat.damage_cycles,
        world->cycle,
        damage_type,
        damage,
        delay,
        slot_limit,
        duration,
        slot_policy);
    player->combat.health = health;
    player->combat.total_health = total_health;
    player->combat.combat_cycle = world->cycle + 400;
}

/*
 * Record one HEADBAR block.
 *
 * The fills are fractions of the healthbar TYPE's own width and mean nothing
 * without it, so nothing here interprets them -- the caller resolves the type
 * (it is the side that can reach the config table) and hands over the already
 * computed expiry. World's job is to remember what the server said until the
 * overlay build reads it back.
 */
void
World_PlayerSetHealthbar(
    struct World* world,
    int idx,
    struct WorldEntity_Headbar bar)
{
    struct WorldEntity_Player* player;

    assert(world);
    assert(bar.type >= 0);
    if( !World_EntityPoolIsActive(&world->entities.player, idx) )
        return;
    player = World_EntityPoolGet(&world->entities.player, idx);
    World_EntityApplyHeadbar(&player->combat, bar, world->cycle);
}

void
World_PlayerClearHealthbar(struct World* world, int idx)
{
    struct WorldEntity_Player* player;

    assert(world);
    if( !World_EntityPoolIsActive(&world->entities.player, idx) )
        return;
    player = World_EntityPoolGet(&world->entities.player, idx);
    player->combat.healthbar_type = -1;
}

int
World_ObjStackAdd(
    struct World* world,
    int element_id,
    int scene_x,
    int scene_z,
    int level,
    int obj_id,
    int count,
    char const* name,
    char const actions[5][32])
{
    struct World_EntityPool* pool;
    struct WorldEntity_ObjStack* stack;
    int idx;

    assert(world);
    pool = &world->entities.obj_stack;
    idx = World_EntityPoolAlloc(pool);
    if( idx < 0 )
        return -1;
    stack = World_EntityPoolGet(pool, idx);
    memset(stack, 0, sizeof(*stack));
    stack->element_id = element_id;
    /* Process-wide, so (pool index, serial) names one row in every world. */
    {
        static uint32_t s_obj_stack_serial;
        if( ++s_obj_stack_serial == 0 )
            ++s_obj_stack_serial;
        stack->serial = s_obj_stack_serial;
    }
    stack->grid_position.x = scene_x;
    stack->grid_position.z = scene_z;
    stack->grid_position.level = level;
    World_DrawPositionSet(&stack->draw_position, scene_x * 128 + 64, scene_z * 128 + 64);
    stack->obj_id = obj_id;
    stack->count = count;
    /* memset put zeroes here; the ownership half has to read "the server never
     * said" instead, which is -1. See entity_objstack.h. */
    stack->public_clock = -1;
    stack->despawn_clock = -1;
    stack->owner = 0;
    stack->never_becomes_public = 0;
    stack->enabled_ops = 0x1f;
    stack->customised = false;
    stack->custom_model = -1;
    stack->custom_tint = -1;
    stack->custom_recol_mask = 0;
    stack->custom_retex_mask = 0;
    if( name )
    {
        strncpy(stack->name, name, sizeof(stack->name) - 1);
        stack->name[sizeof(stack->name) - 1] = '\0';
    }
    World_CopyMenuActions(stack->actions, actions);
    return idx;
}

void
World_ObjStackSetOwnership(
    struct World* world,
    int idx,
    int public_clock,
    int despawn_clock,
    int owner,
    int never_becomes_public)
{
    struct WorldEntity_ObjStack* stack;

    assert(world);
    assert(idx >= 0);
    stack = World_EntityPoolGet(&world->entities.obj_stack, idx);
    assert(stack);
    stack->public_clock = public_clock;
    stack->despawn_clock = despawn_clock;
    stack->owner = owner;
    stack->never_becomes_public = never_becomes_public;
}

int
World_ObjStackFind(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int obj_id)
{
    struct World_EntityPool* pool;

    assert(world);
    pool = &world->entities.obj_stack;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack* stack = World_EntityPoolGet(pool, i);
        if( !stack )
            continue;
        if( stack->grid_position.x == scene_x && stack->grid_position.z == scene_z &&
            stack->grid_position.level == level &&
            (obj_id < 0 || stack->obj_id == obj_id) )
            return i;
    }
    return -1;
}

int
World_ObjStackCountAt(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int index,
    struct WorldEntity_ObjStack const** out_stack)
{
    struct World_EntityPool* pool;
    int count = 0;

    assert(world);
    assert(out_stack);

    pool = &world->entities.obj_stack;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack const* stack = World_EntityPoolGet(pool, i);

        /* No element-id test. A stack in this pool has a scene element by
         * construction -- World_ObjStackAdd takes one, and the one caller
         * refuses to add without it -- and World_ObjStackFind beside this does
         * not test for one either. Two walks over the same pool disagreeing
         * about what is in it is worse than a guard that cannot fire. */
        if( !stack )
            continue;
        if( stack->grid_position.x != scene_x || stack->grid_position.z != scene_z ||
            stack->grid_position.level != level )
            continue;
        if( count == index )
            *out_stack = stack;
        /* No break. The return value is the tile's total, and the caller asks
         * for it with the same call that asks for one entry. */
        count++;
    }
    return count;
}

struct WorldEntity_ObjStack*
World_ObjStackGetByElementId(
    struct World* world,
    int element_id)
{
    struct World_EntityPool* pool;

    assert(world);
    /* A placeholder stack carries -1 until its model lands; a lookup by -1
     * would hand it back as if it were the picked one. Nobody picks -1. */
    assert(element_id >= 0);
    pool = &world->entities.obj_stack;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack* stack = World_EntityPoolGet(pool, i);
        if( stack && stack->element_id == element_id )
            return stack;
    }
    return NULL;
}

void
World_ObjStackDel(
    struct World* world,
    int idx)
{
    struct World_EntityPool* pool;
    struct WorldEntity_ObjStack* stack;

    assert(world);
    pool = &world->entities.obj_stack;
    if( !World_EntityPoolIsActive(pool, idx) )
        return;
    stack = World_EntityPoolGet(pool, idx);
    World_EmitEntityRemoved(world, stack->element_id);
    World_EntityPoolRelease(pool, idx);
}

void
World_ObjStackSetElement(
    struct World* world,
    int idx,
    int element_id)
{
    struct WorldEntity_ObjStack* stack;

    assert(world);
    assert(idx >= 0);
    assert(element_id >= 0);
    stack = World_EntityPoolGet(&world->entities.obj_stack, idx);
    assert(stack);
    assert(stack->element_id < 0);
    stack->element_id = element_id;
}

void
World_ObjStackSetMenu(
    struct World* world,
    int idx,
    char const* name,
    char const actions[5][32])
{
    struct WorldEntity_ObjStack* stack;

    assert(world);
    assert(idx >= 0);
    assert(name);
    assert(actions);
    stack = World_EntityPoolGet(&world->entities.obj_stack, idx);
    assert(stack);
    snprintf(stack->name, sizeof(stack->name), "%s", name);
    World_CopyMenuActions(stack->actions, actions);
    for( int i = 0; i < 5; i++ )
        if( !(stack->enabled_ops & (1 << i)) )
            stack->actions[i].name[0] = '\0';
}

void
World_ObjStackSetEnabledOps(
    struct World* world,
    int idx,
    int enabled_ops)
{
    struct WorldEntity_ObjStack* stack;

    assert(world);
    assert(idx >= 0);
    stack = World_EntityPoolGet(&world->entities.obj_stack, idx);
    assert(stack);
    stack->enabled_ops = enabled_ops;
}

int
World_ObjStackFindExact(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int obj_id,
    int count)
{
    struct World_EntityPool* pool;

    assert(world);
    pool = &world->entities.obj_stack;
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(pool, i) )
    {
        struct WorldEntity_ObjStack const* stack = World_EntityPoolGet(pool, i);
        if( stack && stack->grid_position.x == scene_x && stack->grid_position.z == scene_z &&
            stack->grid_position.level == level && stack->obj_id == obj_id && stack->count == count )
            return i;
    }
    return -1;
}

void
World_ObjStackSetCount(
    struct World* world,
    int idx,
    int count)
{
    struct World_EntityPool* pool;
    struct WorldEntity_ObjStack* stack;

    assert(world);
    pool = &world->entities.obj_stack;
    if( !World_EntityPoolIsActive(pool, idx) )
        return;
    stack = World_EntityPoolGet(pool, idx);
    stack->count = count;
}

/* Client-TS LOC_SHAPE_TO_LAYER (LocShape.ts): shapes 0-3 = WALL, 4-8 =
 * WALL_DECOR, 9-21 = GROUND (scenery/centrepiece), 22 = GROUND_DECOR. A door is
 * a wall (shape 0-3) and lives in the WALL layer; the zone-packet mutations must
 * only touch the loc in that layer, not whatever else shares the tile. Returns
 * -1 for an out-of-range shape (treated as "match any layer"). */
int
World_LocShapeToLayer(int shape)
{
    if( shape < 0 )
        return -1;
    if( shape <= 3 )
        return 0; /* WALL */
    if( shape <= 8 )
        return 1; /* WALL_DECOR */
    if( shape <= 21 )
        return 2; /* GROUND */
    if( shape == 22 )
        return 3; /* GROUND_DECOR */
    return -1;
}

/* ---- THE SCENERY BY TILE (world.h) ------------------------------------------ */

static int
world_scenery_tile_bucket(
    int scene_x,
    int scene_z,
    int level)
{
    uint32_t const key = ((uint32_t)scene_x & 0x3ffu) | (((uint32_t)scene_z & 0x3ffu) << 10) |
                         (((uint32_t)level & 0xfu) << 20);
    return (int)((key * 2654435761u) >> 18) & (WORLD_SCENERY_TILE_BUCKETS - 1);
}

/* The per-entity arrays hold pool index `idx`. */
static void
world_scenery_tiles_reserve(
    struct World_SceneryTileIndex* index,
    int idx)
{
    int cap;
    int* next;
    int* bucket;

    if( idx < index->cap )
        return;
    cap = index->cap ? index->cap : 4096;
    while( cap <= idx )
        cap *= 2;
    next = ToriMem_Realloc(ToriMem_Scene(), index->next, (size_t)cap * sizeof(*next));
    assert(next);
    bucket = ToriMem_Realloc(ToriMem_Scene(), index->bucket, (size_t)cap * sizeof(*bucket));
    assert(bucket);
    for( int i = index->cap; i < cap; i++ )
    {
        next[i] = -1;
        bucket[i] = -1;
    }
    index->next = next;
    index->bucket = bucket;
    index->cap = cap;
}

/* Live entity `idx` at the end of its tile's bucket: the pool's newest, so
 * the chain stays in pool order. */
static void
world_scenery_tiles_append(
    struct World* world,
    int idx)
{
    struct World_SceneryTileIndex* index = &world->scenery_tiles;
    struct WorldEntity_Scenery const* scenery = World_EntityPoolAt(&world->entities.scenery, idx);
    int const b =
        world_scenery_tile_bucket(scenery->grid_position.x, scenery->grid_position.z, scenery->grid_position.level);
    int* link;

    world_scenery_tiles_reserve(index, idx);
    assert(index->bucket[idx] < 0);
    link = &index->head[b];
    while( *link >= 0 )
        link = &index->next[*link];
    *link = idx;
    index->next[idx] = -1;
    index->bucket[idx] = b;
}

/* Entity `idx` out of its bucket (a chain of a few). */
static void
world_scenery_tiles_unlink(
    struct World_SceneryTileIndex* index,
    int idx)
{
    int* link;

    if( idx >= index->cap || index->bucket[idx] < 0 )
        return;
    link = &index->head[index->bucket[idx]];
    while( *link != idx )
    {
        assert(*link >= 0);
        link = &index->next[*link];
    }
    *link = index->next[idx];
    index->next[idx] = -1;
    index->bucket[idx] = -1;
}

/* The index exact for the pool as it is: built again from it unless it is
 * already (one walk, in pool order). */
static struct World_SceneryTileIndex*
world_scenery_tiles(struct World* world)
{
    struct World_SceneryTileIndex* index = &world->scenery_tiles;
    struct World_EntityPool const* pool = &world->entities.scenery;

    if( index->valid && index->epoch == pool->epoch )
        return index;
    if( !index->head )
    {
        index->head = ToriMem_Alloc(ToriMem_Scene(), WORLD_SCENERY_TILE_BUCKETS * sizeof(*index->head));
        assert(index->head);
    }
    for( int b = 0; b < WORLD_SCENERY_TILE_BUCKETS; b++ )
        index->head[b] = -1;
    if( pool->count > 0 )
        world_scenery_tiles_reserve(index, pool->count - 1);
    for( int i = 0; i < index->cap; i++ )
    {
        index->next[i] = -1;
        index->bucket[i] = -1;
    }
    /* Once per change of the pool the index did not see itself. */
    for( int i = World_EntityPoolHead(pool); i != WORLD_ENTITY_NIL; i = World_EntityPoolNext(pool, i) )
        world_scenery_tiles_append(world, i);
    index->epoch = pool->epoch;
    index->valid = true;
    return index;
}

/* Is the index exact for the pool now (a change about to be made may keep
 * it so)? */
static bool
world_scenery_tiles_exact(struct World const* world)
{
    return world->scenery_tiles.valid && world->scenery_tiles.epoch == world->entities.scenery.epoch;
}

static void
world_scenery_tiles_free(struct World_SceneryTileIndex* index)
{
    ToriMem_Free(ToriMem_Scene(), index->head);
    ToriMem_Free(ToriMem_Scene(), index->next);
    ToriMem_Free(ToriMem_Scene(), index->bucket);
    memset(index, 0, sizeof(*index));
}

void
World_SceneryTilesPrepare(struct World* world)
{
    assert(world);
    (void)world_scenery_tiles(world);
}

int
World_SceneryFindAtAfter(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int loc_shape,
    int after)
{
    struct World_SceneryTileIndex const* index;
    struct World_EntityPool* pool;
    int const want_layer = World_LocShapeToLayer(loc_shape);
    int i;

    assert(world);
    pool = &world->entities.scenery;
    index = world_scenery_tiles(world);
    if( after < 0 )
        i = index->head[world_scenery_tile_bucket(scene_x, scene_z, level)];
    else
    {
        /* The previous answer of this walk: still indexed, as the pool has not
         * changed. */
        assert(after < index->cap);
        assert(index->bucket[after] == world_scenery_tile_bucket(scene_x, scene_z, level));
        i = index->next[after];
    }
    for( ; i >= 0; i = index->next[i] )
    {
        struct WorldEntity_Scenery const* scenery = World_EntityPoolAt(pool, i);
        if( scenery->grid_position.x != scene_x || scenery->grid_position.z != scene_z ||
            scenery->grid_position.level != level )
            continue;
        /* Match the reference locChangeCreate key: (level, x, z, layer). When the
         * caller passes a real shape (>= 0), only the loc in the same layer is a
         * hit — so a door (WALL) never mutates a centrepiece/floor-decor on the
         * same tile. loc_shape < 0 keeps the old "first on tile" behaviour. */
        if( want_layer >= 0 && World_LocShapeToLayer(scenery->shape) != want_layer )
            continue;
        return i;
    }
    return -1;
}

int
World_SceneryFindAt(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int loc_shape)
{
    return World_SceneryFindAtAfter(world, scene_x, scene_z, level, loc_shape, -1);
}

struct WorldEntity_Scenery*
World_SceneryFindByLocId(
    struct World* world,
    int scene_x,
    int scene_z,
    int level,
    int loc_id)
{
    struct World_SceneryTileIndex const* index;
    struct World_EntityPool* pool;

    assert(world);
    pool = &world->entities.scenery;
    index = world_scenery_tiles(world);
    for( int i = index->head[world_scenery_tile_bucket(scene_x, scene_z, level)]; i >= 0; i = index->next[i] )
    {
        struct WorldEntity_Scenery* scenery = World_EntityPoolAt(pool, i);
        if( scenery->loc_id != loc_id )
            continue;
        if( scenery->grid_position.x != scene_x || scenery->grid_position.z != scene_z ||
            scenery->grid_position.level != level )
            continue;
        return scenery;
    }
    return NULL;
}

struct World_SceneryJournalEntry const*
World_SceneryJournalAt(
    struct World const* world,
    uint64_t seq)
{
    assert(world);
    assert(seq < world->scenery_journal_head);
    if( world->scenery_journal_head - seq > WORLD_SCENERY_JOURNAL_MAX )
        return NULL;
    return &world->scenery_journal[seq % WORLD_SCENERY_JOURNAL_MAX];
}

void
World_SceneryRemove(
    struct World* world,
    int idx)
{
    struct World_EntityPool* pool;
    struct WorldEntity_Scenery* scenery;

    assert(world);
    pool = &world->entities.scenery;
    if( !World_EntityPoolIsActive(pool, idx) )
        return;
    scenery = World_EntityPoolGet(pool, idx);
    World_SceneryNoteChanged(world, scenery->element_id);
    world_scenery_journal_push(world, WORLD_SCENERY_REMOVED, idx);
    World_EmitEntityRemoved(world, scenery->element_id);
    if( scenery->runtime_spawn )
    {
        assert(world->runtime_spawn_count > 0);
        world->runtime_spawn_count--;
    }
    if( world_scenery_tiles_exact(world) )
    {
        world_scenery_tiles_unlink(&world->scenery_tiles, idx);
        World_EntityPoolRelease(pool, idx);
        world->scenery_tiles.epoch = pool->epoch;
        return;
    }
    World_EntityPoolRelease(pool, idx);
}

void
World_NpcAddHitmark(
    struct World* world,
    int idx,
    int damage_type,
    int damage,
    int health,
    int total_health)
{
    World_NpcAddHitmarkTimed(
        world,
        idx,
        damage_type,
        damage,
        health,
        total_health,
        0,
        WORLD_ENTITY_DAMAGE_SLOTS,
        WORLD_HITMARK_DEFAULT_DURATION,
        WORLD_HITMARK_POLICY_DISCARD);
}

void
World_NpcAddHitmarkTimed(
    struct World* world,
    int idx,
    int damage_type,
    int damage,
    int health,
    int total_health,
    int delay,
    int slot_limit,
    int duration,
    int slot_policy)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    World_EntityAddHitmark(
        npc->combat.damage_values,
        npc->combat.damage_types,
        npc->combat.damage_start_cycles,
        npc->combat.damage_cycles,
        world->cycle,
        damage_type,
        damage,
        delay,
        slot_limit,
        duration,
        slot_policy);
    npc->combat.health = health;
    npc->combat.total_health = total_health;
    npc->combat.combat_cycle = world->cycle + 400;
}

void
World_NpcSetHealthbar(
    struct World* world,
    int idx,
    struct WorldEntity_Headbar bar)
{
    struct WorldEntity_NPC* npc;

    assert(world);
    assert(bar.type >= 0);
    if( !World_EntityPoolIsActive(&world->entities.npc, idx) )
        return;
    npc = World_EntityPoolGet(&world->entities.npc, idx);
    World_EntityApplyHeadbar(&npc->combat, bar, world->cycle);
}

void
World_NpcClearHealthbar(struct World* world, int idx)
{
    struct WorldEntity_NPC* npc;

    assert(world);
    if( !World_EntityPoolIsActive(&world->entities.npc, idx) )
        return;
    npc = World_EntityPoolGet(&world->entities.npc, idx);
    npc->combat.healthbar_type = -1;
}

/* Reference chatTimer = 150 on every new message (Client.ts:8166); the per-
 * cycle decrement in world_cycle clears the message at 0. */
static void
world_entity_set_chat(
    struct World* world,
    struct WorldEntityFacet_Chat* chat,
    char const* message,
    int colour,
    int effect)
{
    /* null-sentinel: NULL clears the chat */
    if( !message || message[0] == '\0' )
    {
        World_ChatClear(world, chat);
        return;
    }
    chat->text = MoverText_Put(&world->mover_text, chat->text, message, WORLD_ENTITY_CHAT_MAXLEN - 1);
    chat->colour = (uint8_t)colour;
    chat->effect = (uint8_t)effect;
    chat->pattern_length = 0;
    chat->timer = 150;
}

char const*
World_PlayerName(
    struct World const* world,
    struct WorldEntity_Player const* player)
{
    assert(world);
    assert(player);
    return MoverText_Get(&world->mover_text, player->name_text);
}

void
World_PlayerSetName(
    struct World* world,
    struct WorldEntity_Player* player,
    char const* name)
{
    assert(world);
    assert(player);
    /* Unchanged is the common case: every appearance restates the name. */
    if( name && strcmp(name, MoverText_Get(&world->mover_text, player->name_text)) == 0 )
        return;
    player->name_text = MoverText_Put(&world->mover_text, player->name_text, name, 31);
}

char const*
World_PlayerNameExtra(
    struct World const* world,
    struct WorldEntity_Player const* player,
    int i)
{
    assert(world);
    assert(player);
    assert(i >= 0);
    assert(i < 3);
    return MoverText_Get(&world->mover_text, player->name_extras_text[i]);
}

void
World_PlayerSetNameExtra(
    struct World* world,
    struct WorldEntity_Player* player,
    int i,
    char const* text)
{
    assert(world);
    assert(player);
    assert(i >= 0);
    assert(i < 3);
    if( text && strcmp(text, MoverText_Get(&world->mover_text, player->name_extras_text[i])) == 0 )
        return;
    player->name_extras_text[i] =
        MoverText_Put(&world->mover_text, player->name_extras_text[i], text, 63);
}

static void
world_label_copy(
    char* dst,
    size_t size,
    char const* src)
{
    assert(src);
    snprintf(dst, size, "%s", src);
}

/* `npc` shows `probe` now: a reference to its set taken, then the one to the
 * set it showed given back (in that order, so an unchanged set is not freed
 * between the two). */
static void
world_npc_labels_set(
    struct World* world,
    struct WorldEntity_NPC* npc,
    struct WorldMoverLabels const* probe)
{
    uint16_t const held = MoverText_InternLabels(&world->mover_text, probe);

    MoverText_ReleaseLabels(&world->mover_text, npc->labels_handle);
    npc->labels_handle = held;
    npc->labels = MoverText_Labels(&world->mover_text, held);
}

void
World_NpcSetTypeLabels(
    struct World* world,
    struct WorldEntity_NPC* npc,
    char const* name,
    char const* const actions[5])
{
    struct WorldMoverLabels probe;

    assert(world);
    assert(npc);
    assert(npc->labels);
    assert(name);
    assert(actions);
    probe = *npc->labels;
    if( !(npc->overrides & WORLD_NPC_OVERRIDE_NAME) )
        world_label_copy(probe.name, sizeof(probe.name), name);
    for( int i = 0; i < 5; i++ )
        world_label_copy(probe.actions[i].name, sizeof(probe.actions[i].name), actions[i]);
    world_npc_labels_set(world, npc, &probe);
}

void
World_NpcSetName(
    struct World* world,
    struct WorldEntity_NPC* npc,
    char const* name)
{
    struct WorldMoverLabels probe;

    assert(world);
    assert(npc);
    assert(npc->labels);
    assert(name);
    probe = *npc->labels;
    world_label_copy(probe.name, sizeof(probe.name), name);
    world_npc_labels_set(world, npc, &probe);
}

char const*
World_ChatText(
    struct World const* world,
    struct WorldEntityFacet_Chat const* chat)
{
    assert(world);
    assert(chat);
    return MoverText_Get(&world->mover_text, chat->text);
}

void
World_ChatClear(
    struct World* world,
    struct WorldEntityFacet_Chat* chat)
{
    assert(world);
    assert(chat);
    MoverText_Drop(&world->mover_text, chat->text);
    chat->text = MOVER_TEXT_NONE;
    chat->timer = 0;
}

void
World_PlayerSetChat(
    struct World* world,
    int idx,
    char const* message,
    int colour,
    int effect)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.player;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_Player* player = World_EntityPoolAt(pool, idx);
    world_entity_set_chat(world, &player->chat, message, colour, effect);
}

void
World_PlayerSetChatPattern(
    struct World* world,
    int idx,
    uint8_t const* pattern,
    int length)
{
    struct WorldEntity_Player* player;

    assert(world);
    assert(pattern);
    assert(length > 0);
    assert(length <= WORLD_ENTITY_CHAT_PATTERN_MAX);
    assert(World_EntityPoolIsActive(&world->entities.player, idx));
    player = World_EntityPoolAt(&world->entities.player, idx);
    memcpy(player->chat.pattern, pattern, (size_t)length);
    player->chat.pattern_length = (uint8_t)length;
}

void
World_NpcSetChat(
    struct World* world,
    int idx,
    char const* message,
    int colour,
    int effect)
{
    assert(world);
    struct World_EntityPool* pool = &world->entities.npc;
    assert(World_EntityPoolIsActive(pool, idx));
    struct WorldEntity_NPC* npc = World_EntityPoolAt(pool, idx);
    world_entity_set_chat(world, &npc->chat, message, colour, effect);
}

#include "world/world_patch.u.c"
