#ifndef WORLD_TERRAIN_U_C
#define WORLD_TERRAIN_U_C

#include "telemetry/telemetry.h"
#include "blendmap.h"
#include "engine/toridraw_model_from_torirs.h"
#include "engine/torirs_map_from_rscache.h"
#include "world/map/heightmap.h"
#include "lightmap.h"
#include "world/map/minimap.h"
#include "occluder_buildmap.h"
#include "osrs/palette.h"
#include "overlaymap.h"
#include "shademap.h"
#include "terrain_shapemap.h"
#include "toridraw_hsl16.h"
#include "toridraw_model.h"
#include "toridraw_scene.h"
#include "world_builder.h"
#include "world_decode_tile.h"

// clang-format off
#include "flag_map.u.c"
// clang-format on

#include <assert.h>
#include <stdint.h>

#define WORLD_TILE_SIZE 128

/*
 * One corner's light after the loc shadows around it are taken off: `light` is
 * the corner's sunlight (lightmap_build), the answer what the mesh reads.
 *
 * Split out of world_apply_shade so the EDIT layout can relight one corner
 * after a height or a shadow changed instead of the whole level -- the same
 * arithmetic, so the two cannot disagree about a corner.
 */
static int
world_terrain_shaded_light(
    struct WorldBuilder* builder,
    int x,
    int z,
    int level,
    int light)
{
    int shade_west = 0;
    int shade_east = 0;
    int shade_north = 0;
    int shade_south = 0;
    int shade = 0;

    assert(builder->shademap);

    if( shademap2_in_bounds(builder->shademap, x - 1, z, level) )
        shade_west = shademap2_get(builder->shademap, x - 1, z, level);
    if( shademap2_in_bounds(builder->shademap, x + 1, z, level) )
        shade_east = shademap2_get(builder->shademap, x + 1, z, level);
    if( shademap2_in_bounds(builder->shademap, x, z + 1, level) )
        shade_north = shademap2_get(builder->shademap, x, z + 1, level);
    if( shademap2_in_bounds(builder->shademap, x, z - 1, level) )
        shade_south = shademap2_get(builder->shademap, x, z - 1, level);

    int shade_center = shademap2_get(builder->shademap, x, z, level);

    shade = shade_center >> 1;
    shade += shade_west >> 2;
    shade += shade_east >> 3;
    shade += shade_north >> 3;
    shade += shade_south >> 2;

    int shaded = light - shade;
    if( shaded < 0 )
        shaded = 0;
    return shaded;
}

static void
world_apply_shade(
    struct WorldBuilder* builder,
    int level,
    int xboundmin,
    int xboundmax,
    int zboundmin,
    int zboundmax,
    int xmin,
    int xmax,
    int zmin,
    int zmax)
{
    (void)xboundmax;
    (void)xboundmin;
    (void)zboundmax;
    (void)zboundmin;
    assert(builder->shademap);

    assert(xboundmin <= xmin);
    assert(xboundmax >= xmax);
    assert(zboundmin <= zmin);
    assert(zboundmax >= zmax);

    for( int z = zmin; z < zmax; z++ )
    {
        for( int x = xmin; x < xmax; x++ )
        {
            int light = lightmap_get(builder->lightmap, x, z, level);
            lightmap_set(
                builder->lightmap,
                x,
                z,
                level,
                (uint8_t)world_terrain_shaded_light(builder, x, z, level, light));
        }
    }
}

/* TORIRS_MAP_DUMP=1: the raw decoded square as three base36 grids (underlay id,
 * overlay id, overlay shape) for level 0. This is the tile stream as stored,
 * before any flotype lookup, so it separates "the map says nothing here" from
 * "the flo lookup produced no colour". */
static void
map_terrain_dump(
    struct WorldBuilder* builder,
    struct ToriRS_MapTerrain* map_terrain,
    int mapx,
    int mapz)
{
    static char const* digits = "0123456789abcdefghijklmnopqrstuvwxyz";
    char const* level_env = getenv("TORIRS_MAP_DUMP");

    /* TORIRS_MAP_DUMP=2 additionally walks the whole loaded flo table, which is
     * how a wrong colour gets pinned on the right record: the table decodes
     * sequentially, so one mis-sized entry shifts every later one. */
    if( level_env && atoi(level_env) >= 2 )
    {
        for( int flo_id = 0; flo_id < 512; flo_id++ )
        {
            struct ToriRS_Flotype* flo = WorldAssets_Flotype(&builder->assets, flo_id);
            if( !flo )
                continue;
            fprintf(
                stderr,
                "flo[%d] rgb=%06X secondary=%d texture=%d hide_underlay=%d\n",
                flo_id,
                (unsigned)flo->rgb_color & 0xFFFFFFu,
                flo->secondary_rgb_color,
                flo->texture,
                (int)flo->hide_underlay);
        }
    }

    /* Distinct stored ids and what each resolves to, so a wrong colour can be
     * blamed on the flo table rather than on the tile stream (or vice versa). */
    for( int which = 0; which < 2; which++ )
    {
        int seen[256];
        int seen_count = 0;
        for( int i = 0; i < WORLD_MAP_TERRAIN_X * WORLD_MAP_TERRAIN_Z; i++ )
        {
            int tile_x = i % WORLD_MAP_TERRAIN_X;
            int tile_z = i / WORLD_MAP_TERRAIN_X;
            struct ToriRS_MapTile tile = ToriRS_MapTerrainTile(map_terrain, tile_x, tile_z, 0);
            int stored = which == 0 ? tile.underlay_id : tile.overlay_id;
            int dup = 0;
            if( stored <= 0 )
                continue;
            for( int s = 0; s < seen_count; s++ )
                dup |= seen[s] == stored;
            if( dup || seen_count >= 256 )
                continue;
            seen[seen_count++] = stored;

            struct ToriRS_Flotype* flo =
                which == 0 ? WorldAssets_Underlay(&builder->assets, stored - 1)
                           : WorldAssets_Flotype(&builder->assets, stored - 1);
            fprintf(
                stderr,
                "%s stored=%d id=%d %s rgb=%06X secondary=%d texture=%d hide_underlay=%d\n",
                which == 0 ? "underlay" : "overlay",
                stored,
                stored - 1,
                flo ? "ok" : "MISSING",
                flo ? (unsigned)flo->rgb_color & 0xFFFFFFu : 0,
                flo ? flo->secondary_rgb_color : 0,
                flo ? flo->texture : 0,
                flo ? (int)flo->hide_underlay : 0);
        }
    }

    for( int which = 0; which < 3; which++ )
    {
        fprintf(
            stderr,
            "map %d,%d level 0 %s\n",
            mapx,
            mapz,
            which == 0 ? "underlay_id" : which == 1 ? "overlay_id" : "shape");
        for( int tile_z = WORLD_MAP_TERRAIN_Z - 1; tile_z >= 0; tile_z-- )
        {
            fprintf(stderr, "%3d ", tile_z);
            for( int tile_x = 0; tile_x < WORLD_MAP_TERRAIN_X; tile_x++ )
            {
                struct ToriRS_MapTile t = ToriRS_MapTerrainTile(map_terrain, tile_x, tile_z, 0);
                int v = which == 0   ? t.underlay_id
                        : which == 1 ? t.overlay_id
                                     : ToriRS_MapTileShape(t);
                fputc(v == 0 ? '.' : (v > 0 && v < 36 ? digits[v] : '?'), stderr);
            }
            fputc('\n', stderr);
        }
    }
}

/*
 * One floor of a loaded map square, applied at one scene tile, its height
 * already resolved by the caller.
 *
 * Shared by the square loop below, the instanced build and the EDIT layout's
 * tile_set (one derived floor): an instanced scene copies terrain a zone at a
 * time, from a source tile that is neither at the same local position
 * (rotation) nor necessarily on the same plane as where it lands. Those are
 * exactly the things this takes separately — source (`tile_x`, `tile_z`,
 * `src_level`, for the TORIRS_TILEDATA print only) and destination
 * (`offset_x`, `offset_z`, `dst_level`). The square path passes them
 * equal-and-derived.
 */
static void
world_terrain_apply_floor(
    struct WorldBuilder* builder,
    const struct ToriRS_MapFloor* tile,
    int tile_x,
    int tile_z,
    int src_level,
    int offset_x,
    int offset_z,
    int dst_level,
    int zone_rotation)
{
    struct World* world = builder->world;
    int scene_size = world->_scene_size;

    {
        int level = dst_level;

        if( offset_x >= 0 && offset_z >= 0 && offset_x <= scene_size &&
            offset_z <= scene_size )
        {
            heightmap_set(world->heightmap, offset_x, offset_z, level, tile->height);
        }

        if( offset_x >= 0 && offset_z >= 0 && offset_x < scene_size &&
            offset_z < scene_size )
        {
            flag_map_set(builder->flag_map, offset_x, offset_z, level, tile->settings);
        }

        if( !(offset_x >= 0 && offset_z >= 0 && offset_x < scene_size &&
              offset_z < scene_size) )
        {
            return;
        }

                /* TORIRS_TILEDATA=x,z: the raw floor record at one column, every
                 * level. Answers "does this tile state any floor of its own"
                 * without guessing from what did or did not get drawn.
                 * Probed once per process: this sits inside the per-tile loop,
                 * where a getenv+sscanf pair per tile was hot enough to show in
                 * a whole-rebuild profile. */
                {
                    char const* env = wb_env_tiledata();
                    int qx = -1, qz = -1;
                    if( env && sscanf(env, "%d,%d", &qx, &qz) == 2 && offset_x == qx && offset_z == qz )
                        fprintf(stderr,
                                "tiledata src=%d,%d tile=%d,%d L%d/%d underlay=%d overlay=%d "
                                "shape=%d rot=%d settings=0x%02x height=%d\n",
                                tile_x, tile_z, offset_x, offset_z, src_level, dst_level,
                                tile->underlay_id, tile->overlay_id, tile->shape,
                                tile->rotation, tile->settings, tile->height);
                    if( env && sscanf(env, "%d,%d", &qx, &qz) == 2 && offset_x == qx &&
                        offset_z == qz && tile->overlay_id > 0 )
                    {
                        struct ToriRS_Flotype* f =
                            WorldAssets_Flotype(&builder->assets, tile->overlay_id - 1);
                        fprintf(stderr,
                                "  overlay %d: flotype=%p texture=%d texture_loads=%s rgb=%06x\n",
                                tile->overlay_id - 1, (void*)f, f ? f->texture : -2,
                                (f && f->texture >= 0 &&
                                 WorldAssets_Texture(&builder->assets, f->texture))
                                    ? "yes" : "NO",
                                f ? (unsigned)f->rgb_color : 0u);
                    }
                }

                int overlay_id = tile->overlay_id - 1;
                int underlay_id = tile->underlay_id - 1;
                struct ToriRS_Flotype* overlay_flotype = NULL;

                if( overlay_id != -1 )
                    overlay_flotype = WorldAssets_Flotype(&builder->assets, overlay_id);

                if( tile->underlay_id > 0 )
                {
                    int underlay_lookup_id = tile->underlay_id - 1;
                    struct ToriRS_Flotype* underlay =
                        WorldAssets_Underlay(&builder->assets, underlay_lookup_id);
                    if( underlay )
                    {
                        blendmap_set_underlay_rgb(
                            builder->blendmap,
                            offset_x,
                            offset_z,
                            level,
                            (uint32_t)underlay->rgb_color);
                    }
                }

                /* The id only: what it means is resolved where it is read
                 * (world_terrain_overlay_resolve). */
                if( overlay_flotype )
                    overlaymap_set_overlay(builder->overlaymap, offset_x, offset_z, level, overlay_id);

                if( underlay_id != -1 || overlay_id != -1 )
                {
                    int shape = 0;
                    int rotation = 0;
                    if( overlay_id != -1 )
                    {
                        shape = tile->shape + 1;
                        /* A turned zone turns its overlay shapes with it, as
                         * the reference's loader does (shape rotation + r). */
                        rotation = (tile->rotation + zone_rotation) & 3;
                    }

                    terrain_shape_map_set_tile(
                        builder->terrain_shapemap, offset_x, offset_z, level, shape, rotation,
                        underlay_id != -1);
                }

                /* Opacity half of the flat-floor occluder condition (Client-TS
                 * finishBuild). Flatness is applied later once all corner
                 * heights are known — the NE corner may belong to the next
                 * map square. Only levels > 0 contribute. */
                if( level > 0 && builder->occluder_buildmap )
                {
                    int has_underlay = tile->underlay_id > 0;
                    /* floors === PLAIN: raw overlay shape 0 (or absent). */
                    int overlay_plain = (overlay_id == -1) || (tile->shape == 0);
                    int occludes = has_underlay || overlay_plain;
                    if( overlay_id != -1 && overlay_flotype && !overlay_flotype->hide_underlay )
                        occludes = 0;
                    if( occludes )
                        occluder_buildmap_set_floor_opacity(
                            builder->occluder_buildmap, offset_x, offset_z, level, 1);
                }
    }
}

void
WorldBuilder_RebuildCenterzoneChunkTerrain(
    struct WorldBuilder* builder,
    int mapx,
    int mapz)
{
    struct World* world = builder->world;
    int map_id = WorldAssets_MapId(mapx, mapz);
    struct ToriRS_MapTerrain* map_terrain = WorldAssets_MapTerrain(&builder->assets, map_id);
    /* A map square can be legitimately absent (void/unreleased square, or an
     * xtea-locked one the loader already warned about). The loader tolerates it
     * and continues; match that here — leave the square flat void (the heightmap
     * is zeroed on scene reset) rather than aborting the whole rebuild. */
    if( !map_terrain )
        return;

    if( getenv("TORIRS_MAP_DUMP") )
        map_terrain_dump(builder, map_terrain, mapx, mapz);

    for( int tile_x = 0; tile_x < WORLD_MAP_TERRAIN_X; tile_x++ )
    {
        for( int tile_z = 0; tile_z < WORLD_MAP_TERRAIN_Z; tile_z++ )
        {
            int offset_x = World_ToSceneX(world, mapx, tile_x);
            int offset_z = World_ToSceneZ(world, mapz, tile_z);

            /* The column's floors with their heights resolved against this
             * square's own lower levels and Perlin at its own coordinates:
             * the square path lands every level where it was authored. */
            struct ToriRS_MapFloor column[WORLD_MAP_TERRAIN_LEVELS];

            ToriRS_MapTerrainColumn(map_terrain, tile_x, tile_z, column);
            for( int level = 0; level < WORLD_MAP_TERRAIN_LEVELS; level++ )
            {
                world_terrain_apply_floor(
                    builder, &column[level], tile_x, tile_z, level, offset_x, offset_z, level, 0);
                /* EDIT keeps the floor it baked, to compare the next tile_set
                 * against; NULL under STATIC. */
                if( builder->edit )
                    world_edit_note_bake_floor(builder, &column[level], offset_x, offset_z, level);
            }
        }
    }
}

/*
 * A copied tile's height, resolved against the plane it LANDS on.
 *
 * The square path resolves a tile against its square's own lower planes and
 * Perlin at that square's coords (ToriRS_MapTerrainColumn), because there the
 * planes under a tile are the same planes in the scene. An instance breaks
 * both: a zone authored on template plane 1 can land on scene plane 0, and the
 * zone under it in the scene is a different piece of map. The reference's
 * instanced loader applies the file's height opcode with the DESTINATION plane
 * and coords, so that is what this does:
 *
 *   authored h:  plane 0 -> -h*8,             plane N -> height[N-1] - h*8
 *   none:        plane 0 -> Perlin(dst world), plane N -> height[N-1] - 240
 *
 * Copying the resolved height instead stacked the Chambers of Xeric: every
 * template tile there authors h100 (-800 a plane), so Olm's chamber (template
 * plane 0) stamped onto scene plane 2 sat at -800 -- the height of the floor-1
 * rooms -- and a plane-1 room such as Tekton's stood 800 units above the
 * plane-0 room beside it on the same floor.
 *
 * Runs per level in order, so `dst_level - 1` is already resolved here
 * (WorldBuilder_RebuildInstance walks every zone of a level before the next).
 */
static int
world_instance_tile_height(
    struct World* world,
    const struct ToriRS_MapFloor* tile,
    int dst_x,
    int dst_z,
    int dst_level)
{
    int lower = 0;
    int authored;

    if( dst_level > 0 )
        lower = heightmap_get(world->heightmap, dst_x, dst_z, dst_level - 1);

    if( !tile->has_authored_height )
    {
        if( dst_level > 0 )
            return lower - RSCACHE_MAP_UNITS_LEVEL_HEIGHT;
        return RSCache_MapProceduralHeight(
            world->_chunk_sw_x * WORLD_MAP_TERRAIN_X + world->_offset_x + dst_x,
            world->_chunk_sw_z * WORLD_MAP_TERRAIN_Z + world->_offset_z + dst_z);
    }

    /* The wire spells an authored zero as 1 (fixup, and the reference). */
    authored = tile->authored_height == 1 ? 0 : tile->authored_height;
    return lower - authored * RSCACHE_MAP_UNITS_TILE_HEIGHT_BASIS;
}

/*
 * One 8x8 zone of an instanced scene's terrain.
 *
 * Walks the *destination* and asks where each tile came from, which is why the
 * rotation here is the inverse of the one the scenery pass uses. `src_zone_x` /
 * `src_zone_z` are absolute zone units, so the map square and the local tile both
 * fall out of them.
 *
 * Heights are written for the zone's own 8x8 only, as the client's own instanced
 * loader (rl4.method11044) writes them. A zone the descriptor leaves empty is
 * not left at 0 beside it: world_builder.c's instance_void_zone and
 * instance_void_edges continue the copied ground to its edge, as the deob's
 * rl4.method11033 and method11046 do.
 */
void
WorldBuilder_RebuildInstanceZoneTerrain(
    struct WorldBuilder* builder,
    int dst_zone_x,
    int dst_zone_z,
    int dst_level,
    int src_zone_x,
    int src_zone_z,
    int src_level,
    int rotation)
{
    int map_id = WorldAssets_MapId(src_zone_x >> 3, src_zone_z >> 3);
    struct ToriRS_MapTerrain* map_terrain = WorldAssets_MapTerrain(&builder->assets, map_id);
    int src_tile_x = (src_zone_x & 7) * 8;
    int src_tile_z = (src_zone_z & 7) * 8;

    if( !map_terrain )
        return;

    for( int dx = 0; dx < 8; dx++ )
    {
        for( int dz = 0; dz < 8; dz++ )
        {
            int sx;
            int sz;
            struct ToriRS_MapFloor floor;
            int height;

            world_instance_rotate_to_src(rotation, dx, dz, &sx, &sz);
            floor = ToriRS_MapTileFloor(
                ToriRS_MapTerrainTile(map_terrain, src_tile_x + sx, src_tile_z + sz, src_level),
                0);
            /* Resolved at the destination before the floor is applied: the
             * plane under it there is already built (levels run in order). */
            height = world_instance_tile_height(
                builder->world, &floor, dst_zone_x * 8 + dx, dst_zone_z * 8 + dz, dst_level);
            floor.height = (int16_t)height;
            world_terrain_apply_floor(
                builder,
                &floor,
                src_tile_x + sx,
                src_tile_z + sz,
                src_level,
                dst_zone_x * 8 + dx,
                dst_zone_z * 8 + dz,
                dst_level,
                rotation);
            heightmap_set(
                builder->world->heightmap,
                dst_zone_x * 8 + dx,
                dst_zone_z * 8 + dz,
                dst_level,
                height);
        }
    }
}

/*
 * One terrain tile's model, from the build maps: the body of the mesh loop in
 * world_build_scene_terrain, which also stamps the tile's minimap colours and
 * shape and its floor-occluder flatness on the way.
 *
 * Returns 0 for a tile with no terrain at all (its shape tile is inactive).
 * Otherwise 1, with *out_model the decoded model -- NULL when the decode
 * produced nothing. Shared by the bake's loop and the EDIT layout's remesh,
 * so a remeshed tile is the tile the bake would have made.
 */
/*
 * A tile's overlay as the terrain pass reads it, from the flotype the build
 * recorded (overlaymap_set_overlay): its colour, its minimap colour, and its
 * texture with that texture's average -- exactly what the fill used to store
 * per cell.
 */
static void
world_terrain_overlay_resolve(
    struct WorldBuilder* builder,
    int overlay_id,
    struct OverlaymapTile* out)
{
    struct ToriRS_Flotype* overlay_flotype;
    struct OverlaymapTile const* kept;

    overlaymap_tile_init(out);
    if( overlay_id < 0 )
        return;
    /* A build whose zones are made later, when nobody lends it a record, reads each
     * floor once, with the region. */
    kept = builder->build.apart ? overlaymap_kept(builder->overlaymap, overlay_id) : NULL;
    if( kept )
    {
        *out = *kept;
        return;
    }
    if( builder->build.apart && WorldBuilder_RegionComplete(builder) )
        return;
    overlay_flotype = WorldAssets_Flotype(&builder->assets, overlay_id);
    if( !overlay_flotype )
        return;
    out->active = true;
    out->rgb_color = (uint32_t)overlay_flotype->rgb_color;
    out->secondary_rgb_color = overlay_flotype->secondary_rgb_color;

    /* An overlay naming an HD-only texture falls back to its own colour --
     * SceneBuilder gates on textureLoader.isSd exactly here. Without the
     * gate the 643 desert path renders the HD rock texture instead of its
     * smooth brown. */
    if( overlay_flotype->texture != -1 &&
        WorldAssets_TextureIsSd(&builder->assets, overlay_flotype->texture) )
    {
        int texture_avg_hsl16 = palette_rgb_to_hsl16(overlay_flotype->rgb_color);
        struct ToriRS_Texture* gc_texture =
            WorldAssets_Texture(&builder->assets, overlay_flotype->texture);
        if( gc_texture && gc_texture->average_hsl != 0 )
            texture_avg_hsl16 = gc_texture->average_hsl;
        out->texture_id = (int16_t)overlay_flotype->texture;
        out->texture_avg_hsl16 = (uint16_t)texture_avg_hsl16;
    }

    if( overlay_flotype->secondary_rgb_color > 0 )
        out->minimap_rgb_color = (uint32_t)overlay_flotype->secondary_rgb_color;
    if( builder->build.apart )
        overlaymap_keep(builder->overlaymap, overlay_id, out);
}

/*
 * The colour a textured floor draws in under the low-memory mode
 * ([lowmem] ground_colour): the 2004 clients' table by texture id
 * (World.field330; a 2004 cache has no texture past its 50 entries, and a
 * row shorter than the cache answers the table's filler, 41), or the
 * texture's own average (the deob's class145.field2181, read from the
 * texture definition).
 */
static int
world_terrain_lowmem_ground_hsl(
    struct WorldBuilder* builder,
    int texture_id,
    struct ToriRS_Texture const* texture)
{
    struct ToriRS_LowMem const* lm = &builder->lowmem;

    assert(texture_id >= 0);
    assert(texture);
    if( lm->ground_colour_from_table )
    {
        assert(lm->ground_colour_table_count > 0);
        if( texture_id < lm->ground_colour_table_count )
            return lm->ground_colour_table[texture_id];
        return 41;
    }
    return texture->average_hsl & 0xFFFF;
}

/* The ground of a tile: what the minimap and the occluders are told of it, and its mesh
 * (`out_model`), or all but the mesh (NULL). 0: it has none. */
static int
world_terrain_build_tile(
    struct WorldBuilder* builder,
    int x,
    int z,
    int level,
    struct ToriDraw_Model** out_model)
{
    struct World* world = builder->world;

    if( out_model )
        *out_model = NULL;
    struct TerrainShapeMapTile* shape_tile =
        terrain_shape_map_get_tile(builder->terrain_shapemap, x, z, level);
    if( !shape_tile || !shape_tile->active )
        return 0;
    /* Low memory: a high-detail floor, or one off the player's level, is not
     * built -- no mesh, no minimap colour, as the reference's square never
     * gets its ground (world_builder_lowmem_skips_floor). */
    if( world_builder_lowmem_skips_floor(builder, x, z, level) )
        return 0;

    struct OverlaymapTile overlay_resolved;
    struct OverlaymapTile* const overlay_tile = &overlay_resolved;

    world_terrain_overlay_resolve(
        builder, overlaymap_overlay(builder->overlaymap, x, z, level), &overlay_resolved);

    int height_sw = heightmap_get(world->heightmap, x, z, level);
    int height_se = heightmap_get(world->heightmap, x + 1, z, level);
    int height_ne = heightmap_get(world->heightmap, x + 1, z + 1, level);
    int height_nw = heightmap_get(world->heightmap, x, z + 1, level);

    /* Flatness half of the floor occluder condition. */
    if( builder->occluder_buildmap )
        occluder_buildmap_mark_flat_floor(
            builder->occluder_buildmap,
            x,
            z,
            level,
            height_sw,
            height_se,
            height_ne,
            height_nw);

    int light_sw = lightmap_get(builder->lightmap, x, z, level);
    int light_se = lightmap_get(builder->lightmap, x + 1, z, level);
    int light_ne = lightmap_get(builder->lightmap, x + 1, z + 1, level);
    int light_nw = lightmap_get(builder->lightmap, x, z + 1, level);

    /*
     * The blend supplies the underlay's COLOUR; the map supplies
     * whether there is an underlay at all. Conflating the two paints
     * a floor over holes the map left on purpose: the blend averages
     * a +-5 neighbourhood, so a tile stating no underlay still comes
     * back carrying its neighbours' colour.
     *
     * TzKal-Zuk's alcove is exactly that tile — no underlay, and an
     * overlay whose colour is the 0xFF00FF "draw nothing" sentinel —
     * and it rendered as a flat orange quad hanging in the wall where
     * the official client shows a hole.
     */
    int32_t underlay_hsl = TERRAIN_UNDERLAY_HSL_NONE;
    if( shape_tile->has_underlay )
    {
        underlay_hsl = blendmap_get_blended_hsl16(builder->blendmap, x, z, level);
        if( underlay_hsl == BLENDMAP_HSL16_NONE )
            underlay_hsl = TERRAIN_UNDERLAY_HSL_NONE;
    }

    int overlay_hsl = 0;
    int texture_id = -1;
    struct ToriRS_Texture* overlay_texture = NULL;
    if( overlay_tile->texture_id != -1 )
    {
        texture_id = overlay_tile->texture_id;
        overlay_texture = WorldAssets_Texture(&builder->assets, texture_id);
        if( overlay_texture )
        {
            overlay_hsl = TERRAIN_OVERLAY_HSL_LIGHTNESS_ONLY;
        }
        else
        {
            texture_id = -1;
            overlay_hsl = terrain_adjust_lightness(
                (int)overlay_tile->texture_avg_hsl16, 96);
            /* Not resident: its colour is baked into the tile, which a build
             * that had it does not (world_zone_facts.u.c). */
            world_zone_facts_missing(builder, x, z, WORLD_ZONE_FACTS_MISSING_TEXTURE);
        }
    }
    else if( (overlay_tile->rgb_color & 0xFFFFFFu) == 0xFF00FFu )
    {
        overlay_hsl = TERRAIN_OVERLAY_HSL_TRANSPARENT;
        texture_id = -1;
    }
    else
    {
        int from_rgb = overlay_tile->secondary_rgb_color != -1
                           ? overlay_tile->secondary_rgb_color
                           : (int)overlay_tile->rgb_color;
        int hsl = palette_rgb_to_hsl16(from_rgb);
        overlay_hsl = terrain_adjust_lightness(hsl, 96);
        texture_id = -1;
    }

    int minimap_foreground_rgb = 0;
    int minimap_background_rgb = 0;

    if( overlay_tile->minimap_rgb_color != UINT32_MAX )
    {
        minimap_foreground_rgb = (int)(overlay_tile->minimap_rgb_color & 0x00FFFFFFu);
    }
    else if( overlay_hsl > 0 )
    {
        minimap_foreground_rgb = ToriDraw_Hsl16ToRgb((uint16_t)overlay_hsl);
    }
    else if( overlay_hsl == TERRAIN_OVERLAY_HSL_LIGHTNESS_ONLY )
    {
        /* Re-read the texture's average colour live rather than trusting
         * texture_avg_hsl16, which may have been frozen at population time
         * before the texture was resident (world_terrain_apply_floor runs
         * ahead of the minimap bake). A texture-only overlay flo — piers,
         * docks, bridges — has rgb_color == 0, so a stale/zero average bakes
         * the tile solid black. Mirrors worldmap_overlay_rgb's fresh lookup. */
        uint16_t avg_hsl = overlay_tile->texture_avg_hsl16;
        if( overlay_texture && overlay_texture->average_hsl != 0 )
            avg_hsl = (uint16_t)overlay_texture->average_hsl;
        minimap_foreground_rgb = ToriDraw_Hsl16ToRgb(avg_hsl);
    }
    else if( overlay_hsl == TERRAIN_OVERLAY_HSL_TRANSPARENT )
    {
        minimap_foreground_rgb = 0;
    }

    /* Reference bakes the underlay's minimap colour at a FIXED
     * lightness -- colourTable[getUCol(hsl, 96)] -- not the blend's
     * own. The overlay branch above already scales by 96; the
     * underlay was the one taking the raw blended hsl, which is
     * 128/96 too bright. Same in the official deob (rl4.method10634,
     * getUCol) as in Client-TS's ClientBuild.
     * (The reference also jitters hue/lightness per build --
     * t1RandColour -- which averages to this; not ported.) */
    if( underlay_hsl != TERRAIN_UNDERLAY_HSL_NONE )
        minimap_background_rgb = ToriDraw_Hsl16ToRgb(
            (uint16_t)terrain_adjust_lightness((int)underlay_hsl, 96));

    /* Every level, not just 0: the bake picks the player's level
     * and composites the VisBelow layer above it (reference
     * minimapBuildBuffer takes minusedlevel). */
    if( world->minimap )
    {
        minimap_set_tile_color(
            world->minimap, x, z, level, minimap_foreground_rgb, MINIMAP_FOREGROUND);
        minimap_set_tile_color(
            world->minimap, x, z, level, minimap_background_rgb, MINIMAP_BACKGROUND);
        minimap_set_tile_shape(
            world->minimap, x, z, level, shape_tile->shape, shape_tile->rotation);
    }

    if( !out_model )
        return 1;
    /* The tile is its zone's: one block for its arrays and its model, freed
     * with its terrain element. */
    struct WorldMemScope const tile_scope =
        world_zone_scope(builder, (x >> 3) + (z >> 3) * builder->zones.mem_size);
    if( texture_id != -1 && builder->lowmem.ground_untextured )
        *out_model = world_decode_tile_untextured(
            shape_tile->shape,
            shape_tile->rotation,
            height_sw,
            height_se,
            height_ne,
            height_nw,
            light_sw,
            light_se,
            light_ne,
            light_nw,
            (int)underlay_hsl,
            world_terrain_lowmem_ground_hsl(builder, texture_id, overlay_texture),
            builder->lowmem.ground_light_divisor);
    else
        *out_model = world_decode_tile(
            shape_tile->shape,
            shape_tile->rotation,
            texture_id,
            height_sw,
            height_se,
            height_ne,
            height_nw,
            light_sw,
            light_se,
            light_ne,
            light_nw,
            (int)underlay_hsl,
            overlay_hsl);
    world_mem_scope_leave(tile_scope);
    return 1;
}

/*
 * The terrain mesh, in units: the blend and the sunlight first (both read the
 * whole scene), then one level per unit -- its shade, then every tile's model.
 * A level reads only the maps the first unit finished and writes only its own
 * lightmap plane, its own elements and its own minimap level, so the levels in
 * order across calls are the levels in order in one call.
 */
static void
world_build_scene_terrain_init(struct WorldBuildTerrainMesh* cur)
{
    assert(cur);
    memset(cur, 0, sizeof(*cur));
}

/* One unit. Returns 1 once the mesh is complete. */
static int
world_build_scene_terrain_step(
    struct WorldBuilder* builder,
    struct WorldBuildTerrainMesh* cur)
{
    struct World* world = builder->world;
    int scene_size = world->_scene_size;
    int level;

    assert(cur);
    if( cur->stage == 0 )
    {
        blendmap_build(builder->blendmap);
        lightmap_build(builder->lightmap, world->heightmap);
        cur->stage = 1;
        cur->level = 0;
        return 0;
    }

    /* Counters for TORIRS_TERRAIN_DEBUG: how far each tile got down the build.
     * A blank viewport is either "no shape tile was ever set" (the map/flo layer
     * never reached the shapemap) or "shapes exist but decode/add dropped them" —
     * these separate the two without guessing. */
    level = cur->level;
    assert(level < WORLD_MAP_TERRAIN_LEVELS);
    {
        world_apply_shade(
            builder, level, 0, scene_size, 0, scene_size, 0, scene_size, 0, scene_size);

        for( int z = 1; z < scene_size - 1; z++ )
        {
            for( int x = 1; x < scene_size - 1; x++ )
            {
                struct ToriDraw_Model* td = NULL;

                if( builder->build.apart )
                {
                    /* Its mesh is made with its zone, by itself: here it gets a number
                     * after every element's (world_region_wire.u.c). */
                    if( world_terrain_build_tile(builder, x, z, level, NULL) )
                        World_TerrainSet(
                            world,
                            ElementId_Raw(ElementId_Make(
                                TORIDRAW_ELEMENT_KIND_TERRAIN,
                                ToriDraw_SceneElementSlotCount(builder->scene) +
                                    builder->build.tiles++)),
                            x,
                            z,
                            level);
                    continue;
                }
                if( !world_terrain_build_tile(builder, x, z, level, &td) )
                {
                    cur->dbg_inactive++;
                    continue;
                }
                cur->dbg_active++;
                if( !td )
                {
                    cur->dbg_no_model++;
                    continue;
                }

                /* Tile models are built field by field here, never through
                 * ToriDraw_ModelFromToriRS, so this is the only place the
                 * overlay's texture id gets reported to the loader. */
                world_builder_note_texture_wants(builder, td);

                struct ToriDraw_ModelHandle hnd = {
                    .kind = TORIDRAWMK_MODEL,
                    .u.model.model = td,
                };

                /* The builder's own static pool (WorldBuilder_SetSceneView),
                 * so a boat deck's terrain is freed with the boat. */
                int element_id = ElementId_Raw(ElementId_Make(
                    TORIDRAW_ELEMENT_KIND_TERRAIN,
                    ToriDraw_SceneElementAddPool(builder->scene, builder->static_pool)));
                if( element_id < 0 )
                {
                    ToriDraw_ModelFree(td);
                    continue;
                }

                ToriDraw_SceneElementSetModel(builder->scene, element_id, hnd);
                ToriDraw_SceneElementSetPosition(
                    builder->scene, element_id, x * WORLD_TILE_SIZE, 0, z * WORLD_TILE_SIZE, 0);

                /* The one copy: the painter reads the world's plane in place
                 * (painter_bind_terrain) to stamp terrain commands. */
                World_TerrainSet(world, element_id, x, z, level);
                cur->dbg_added++;
            }
        }
    }
    cur->level++;
    if( cur->level < WORLD_MAP_TERRAIN_LEVELS )
        return 0;

    if( ToriTelemetry_DebugEnv("TORIRS_TERRAIN_DEBUG") )
    {
        /* Height range as well as tile counts: a plausible tile count with wild
         * heights renders as smeared geometry rather than as nothing, which looks
         * like a camera or scale fault and is not one. */
        int hmin = 1 << 30;
        int hmax = -(1 << 30);
        for( int lv = 0; lv < WORLD_MAP_TERRAIN_LEVELS; lv++ )
            for( int z = 0; z < scene_size; z++ )
                for( int x = 0; x < scene_size; x++ )
                {
                    int h = heightmap_get(world->heightmap, x, z, lv);
                    if( h < hmin )
                        hmin = h;
                    if( h > hmax )
                        hmax = h;
                }

        fprintf(
            stderr,
            "terrain: scene_size=%d shapetiles active=%d inactive=%d "
            "tile_model_null=%d elements_added=%d height=[%d..%d]\n",
            scene_size,
            cur->dbg_active,
            cur->dbg_inactive,
            cur->dbg_no_model,
            cur->dbg_added,
            hmin,
            hmax);
    }
    return 1;
}

/* The whole mesh at once: the blocking build's End. */
static void
world_build_scene_terrain(struct WorldBuilder* builder)
{
    struct WorldBuildTerrainMesh cur;

    world_build_scene_terrain_init(&cur);
    while( !world_build_scene_terrain_step(builder, &cur) )
    {
    }
}

#endif
