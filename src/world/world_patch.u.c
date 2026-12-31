/*
 * A few zones of a built world replaced by another build's (World_Patch): an edit's.
 * Part of world.c's translation unit.
 */

#define PATCH_ZONE_TILES 8

/* The marks are by the other build's zones, whose window is `from`'s. */
struct WorldPatchArea
{
    uint8_t const* zones;
    int side;
    int size;
    int dx;
    int dz;
};

static bool
patch_area_has(
    struct WorldPatchArea const* area,
    int x,
    int z)
{
    x -= area->dx;
    z -= area->dz;
    return x >= 0 && z >= 0 && x < area->size && z < area->size &&
           area->zones[x / PATCH_ZONE_TILES + z / PATCH_ZONE_TILES * area->side];
}

/* ---- what stands ---------------------------------------------------------- */

/* As World_SceneryRemove, of a record whose element is somebody else's to free. */
static void
patch_scenery_let_go(
    struct World* world,
    int idx)
{
    struct World_EntityPool* const pool = &world->entities.scenery;
    struct WorldEntity_Scenery const* const scenery = World_EntityPoolAt(pool, idx);
    bool const tiles_exact = world_scenery_tiles_exact(world);

    World_SceneryNoteChanged(world, scenery->element_id);
    world_scenery_journal_push(world, WORLD_SCENERY_REMOVED, idx);
    if( scenery->runtime_spawn )
        world->runtime_spawn_count--;
    if( tiles_exact )
        world_scenery_tiles_unlink(&world->scenery_tiles, idx);
    World_EntityPoolRelease(pool, idx);
    if( tiles_exact )
        world->scenery_tiles.epoch = pool->epoch;
}

static void
patch_scenery_take(
    struct World* world,
    struct WorldEntity_Scenery const* source,
    int idx,
    int dx,
    int dz)
{
    struct World_EntityPool* const pool = &world->entities.scenery;
    bool const tiles_exact = world_scenery_tiles_exact(world);
    struct WorldEntity_Scenery* scenery;

    assert(idx >= pool->count || !World_EntityPoolIsActive(pool, idx));
    (void)World_EntityPoolEnsureSlot(pool, idx);
    scenery = World_EntityPoolAt(pool, idx);
    *scenery = *source;
    scenery->grid_position.x += dx;
    scenery->grid_position.z += dz;
    scenery->info = source->info ? World_SceneryInfoIntern(world, source->info) : NULL;
    World_SceneryNoteChanged(world, scenery->element_id);
    if( tiles_exact )
    {
        world_scenery_tiles_append(world, idx);
        world->scenery_tiles.epoch = pool->epoch;
    }
    world_scenery_journal_push(world, WORLD_SCENERY_PLACED, idx);
}

static void
patch_scenery(
    struct World* to,
    struct World* from,
    struct WorldPatchArea const* area,
    struct World_PatchSet gone,
    struct World_PatchSet come)
{
    struct World_EntityPool* const old = &to->entities.scenery;
    struct World_EntityPool* const made = &from->entities.scenery;

    for( int i = 0; i < gone.count && i < old->count; i++ )
        if( gone.has[i] && World_EntityPoolIsActive(old, i) )
            patch_scenery_let_go(to, i);
    /* In the order they were built. */
    for( int i = World_EntityPoolHead(made); i != WORLD_ENTITY_NIL;
         i = World_EntityPoolNext(made, i) )
        if( i < come.count && come.has[i] )
            patch_scenery_take(to, World_EntityPoolAt(made, i), i, area->dx, area->dz);
}

/* ---- the ground ----------------------------------------------------------- */

static void
patch_minimap_tile(
    struct Minimap* to,
    struct Minimap const* from,
    int x,
    int z,
    int level,
    int dx,
    int dz)
{
    struct MinimapCell const cell =
        from->cells[x + z * from->width + level * from->width * from->height];
    int const walls = minimap_tile_wall(to, x + dx, z + dz, level);

    minimap_set_tile_color(
        to, x + dx, z + dz, level, from->colours[cell.foreground], MINIMAP_FOREGROUND);
    minimap_set_tile_color(
        to, x + dx, z + dz, level, from->colours[cell.background], MINIMAP_BACKGROUND);
    minimap_set_tile_shape(
        to,
        x + dx,
        z + dz,
        level,
        (int)((cell.bits & MINIMAP_CELL_SHAPE_MASK) >> MINIMAP_CELL_SHAPE_SHIFT),
        (int)((cell.bits & MINIMAP_CELL_ROTATION_MASK) >> MINIMAP_CELL_ROTATION_SHIFT));
    if( walls )
        minimap_del_tile_wall(to, x + dx, z + dz, level, (enum MinimapWallFlag)walls);
    if( cell.bits & MINIMAP_CELL_WALL_MASK )
        minimap_add_tile_wall(
            to,
            x + dx,
            z + dz,
            level,
            (enum MinimapWallFlag)(cell.bits & MINIMAP_CELL_WALL_MASK));
}

static void
patch_tile(
    struct World* to,
    struct World* from,
    int x,
    int z,
    int level,
    int dx,
    int dz)
{
    int const source = World_TerrainTileIdx(from, x, z, level);
    int const tile = World_TerrainTileIdx(to, x + dx, z + dz, level);

    /* Its four corners. */
    for( int c = 0; c < 4; c++ )
        heightmap_set(
            to->heightmap,
            x + dx + (c & 1),
            z + dz + (c >> 1),
            level,
            heightmap_get(from->heightmap, x + (c & 1), z + (c >> 1), level));
    to->tile_flags[tile] = from->tile_flags[source];
    to->obj_raise[tile] = from->obj_raise[source];
    to->terrain_element[tile] = from->terrain_element[source];
    if( to->minimap && from->minimap )
        patch_minimap_tile(to->minimap, from->minimap, x, z, level, dx, dz);
}

static void
patch_ground(
    struct World* to,
    struct World* from,
    struct WorldPatchArea const* area)
{
    for( int z = 0; z < area->size; z++ )
        for( int x = 0; x < area->size; x++ )
        {
            if( !area->zones[x / PATCH_ZONE_TILES + z / PATCH_ZONE_TILES * area->side] )
                continue;
            for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS; level++ )
                patch_tile(to, from, x, z, level, area->dx, area->dz);
            for( int level = 0; level < COLLISION_LEVELS; level++ )
            {
                struct CollisionMap* const live = to->collision_maps[level];
                struct CollisionMap* const made = from->collision_maps[level];

                live->flags[collision_map_index_at(live, x + area->dx, z + area->dz)] =
                    made->flags[collision_map_index_at(made, x, z)];
            }
        }
}

/* ---- the lists ------------------------------------------------------------ */

static void
patch_icons(
    struct World* to,
    struct World* from,
    struct WorldPatchArea const* area)
{
    int kept = 0;

    for( int i = 0; i < to->mapscene_count; i++ )
        if( !patch_area_has(area, to->mapscenes[i].x, to->mapscenes[i].z) )
            to->mapscenes[kept++] = to->mapscenes[i];
    to->mapscene_count = kept;
    for( int i = 0; i < from->mapscene_count; i++ )
    {
        struct World_MapSceneIcon const icon = from->mapscenes[i];

        if( patch_area_has(area, icon.x + area->dx, icon.z + area->dz) )
            World_AddMapSceneIcon(
                to,
                icon.x + area->dx,
                icon.z + area->dz,
                icon.level,
                icon.mapscene,
                icon.width,
                icon.length);
    }
}

static void
patch_sounds(
    struct World* to,
    struct World* from,
    struct WorldPatchArea const* area)
{
    int kept = 0;

    for( int i = 0; i < to->area_sound_count; i++ )
        if( !patch_area_has(area, to->area_sounds[i].x, to->area_sounds[i].z) )
            to->area_sounds[kept++] = to->area_sounds[i];
    if( kept != to->area_sound_count )
        to->area_sound_generation++;
    to->area_sound_count = kept;
    for( int i = 0; i < from->area_sound_count; i++ )
    {
        struct World_AreaSound sound = from->area_sounds[i];

        sound.x += area->dx;
        sound.z += area->dz;
        if( patch_area_has(area, sound.x, sound.z) )
            World_AddAreaSound(to, &sound);
    }
}

void
World_Patch(
    struct World* to,
    struct World* from,
    uint8_t const* zones,
    struct World_PatchSet gone,
    struct World_PatchSet come)
{
    struct WorldPatchArea area;

    assert(to);
    assert(from);
    assert(zones);
    assert(gone.has);
    assert(come.has);
    assert(to->load_complete);
    assert(from->load_complete);
    area.zones = zones;
    area.size = from->_scene_size;
    area.side = (from->_scene_size + PATCH_ZONE_TILES - 1) / PATCH_ZONE_TILES;
    area.dx = from->_base_tile_x - to->_base_tile_x;
    area.dz = from->_base_tile_z - to->_base_tile_z;
    assert(area.dx >= 0);
    assert(area.dz >= 0);
    assert(area.dx + area.size <= to->_scene_size);
    assert(area.dz + area.size <= to->_scene_size);
    patch_scenery(to, from, &area, gone, come);
    patch_ground(to, from, &area);
    patch_icons(to, from, &area);
    patch_sounds(to, from, &area);
    to->geometry_serial++;
    to->minimap_seq++;
}
