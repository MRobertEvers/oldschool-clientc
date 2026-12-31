#ifndef WORLD_ZONE_FACTS_U_C
#define WORLD_ZONE_FACTS_U_C

/*
 * WHAT A BUILD READ OF EACH ZONE, so that a zone of 8 x 8 tiles that two windows
 * have is known to be the same without being made twice. Each build notes its
 * FACTS here as it goes, cheap marks made where the builder already has the
 * numbers; WorldZoneFacts_Same asks two windows' of a zone. The EDGE of a window,
 * where the ground is not meshed and the blend and the light stop short, is not
 * these rules': who streams the zones knows which stood at one
 * (src/worldstream, SEAMS).
 *
 * What a zone depends on, and the rule that covers it:
 *
 *   - Fixed-kernel reach: the underlay blend reads tiles -4..+5 around a tile,
 *     lighting and heights -1..+2, the shade a tile and its four neighbours. All
 *     of it is map data, the same in any window that holds it.
 *
 *   - Loc-driven reach: a loc's shadow writes the shade over its footprint
 *     (read by the light of the tiles beside it, two tiles out), its
 *     sharelight merges normals with the locs on the tiles beside its
 *     footprint, a contoured loc reads the heights under its model's box.
 *     A loc whose reach crosses into another zone makes that zone depend on
 *     the loc's presence and its own inputs. Those are the same in two
 *     windows unless the loc is LARGE (a footprint, or a contoured model's
 *     box, above 7 tiles: anchored outside one window it is not placed there
 *     at all, yet reaches inside) or EDGE-BOUND (its footprint touches the
 *     window's last tile, whose heights at `size` are the window's own, or
 *     its contour box leaves the heightmap, where the builder leaves it
 *     uncontoured). Rule: a zone a large loc's reach (its footprint, or contour
 *     box, grown by two tiles) touches is never the same; one an edge-bound
 *     loc's does is not, in a later window.
 *
 *   - Missing assets: a loc whose config, multiloc child or model was not
 *     resident is skipped silently, an overlay texture not resident bakes its
 *     average colour into the tile. Rule: the zones around such a loc or tile
 *     lack something (WorldZoneFacts_Lacks), and are made again in the next
 *     window. A sequence not resident leaves its loc in its rest pose, but not
 *     for long: it is bound where the loc stands (WorldBuilder_BindLocSequence).
 *
 *   - Scene-global inputs: the build kind, the low-memory rules
 *     (ToriRS_LowMem whole) and this build's level-only decision and level.
 *     Rule: equal, or nothing is the same. A chunklist build is the editor's and
 *     the offline loader's: never.
 *
 *   - Instances: a zone's content is its template's (source zone, level,
 *     rotation) and a void zone continues its neighbours' heights. Rule: the
 *     templates of the zone and of those of its eight neighbours that both
 *     windows have, on every level, including their void state, are equal.
 *
 *   - Varp-driven multilocs: resolved once, at placement, against the build's
 *     varps. The names of what stands in the zone say so (world_region_wire.u.c).
 *
 * Not covered, and why that is safe: the shademap is last-writer-wins, but the
 * writers in a zone's reach are the locs placed in both windows; environment
 * switches (TORIRS_STRIP_TEXTURES, TORIRS_ZBUFFER_LOCS) and the light profile do
 * not change within a session.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The zones a fact window may describe a side: a 104-tile scene. A larger
 * window (a chunklist build) records nothing and keeps nothing. */
#define WORLD_ZONE_FACTS_SIDE 13
#define WORLD_ZONE_FACTS_MAGIC 0x5A465431u /* "ZFT1" */
/* A footprint or contour box above this many tiles is LARGE. */
#define WORLD_ZONE_FACTS_LARGE_TILES 7
/* How far past a loc's footprint (or box) its reach goes: the light beside a
 * shaded tile, the sharelight beside a footprint. */
#define WORLD_ZONE_FACTS_REACH_TILES 2

/* TORIRS_ZONE_FACTS_DEBUG=1: every mark that makes a zone unsafe, on
 * stderr, with why (the rules' own account of a rebuild that kept less than
 * expected). */
static bool
world_zone_facts_debug(void)
{
    static int on = -1;
    if( on < 0 )
    {
        char const* v = getenv("TORIRS_ZONE_FACTS_DEBUG");
        on = v && v[0] == '1';
    }
    return on != 0;
}

static bool
world_zone_facts_on(struct WorldBuilder const* builder)
{
    return builder->zone_facts_open && builder->zone_facts.size <= WORLD_ZONE_FACTS_SIDE;
}

/* A build's facts begin: its window, kind and options; every zone safe until a
 * mark says otherwise. After World_ResetScene and the
 * low-memory decision (world_builder_alloc_build_maps). */
static void
world_zone_facts_begin(
    struct WorldBuilder* builder,
    enum WorldBuildKind kind)
{
    struct WorldZoneFacts* f = &builder->zone_facts;
    struct World const* world = builder->world;
    memset(f, 0, sizeof(*f));
    f->magic = WORLD_ZONE_FACTS_MAGIC;
    f->kind = (int32_t)kind;
    f->base_tile_x = world->_base_tile_x;
    f->base_tile_z = world->_base_tile_z;
    f->size_tiles = world->_scene_size;
    f->size = (world->_scene_size + 7) / 8;
    memcpy(&f->lowmem, &builder->lowmem, sizeof(f->lowmem));
    f->lowmem_level_only = builder->lowmem_level_only;
    f->lowmem_level = builder->lowmem_level_only ? builder->lowmem_level : 0;
    builder->zone_facts_open = 1;
    builder->zone_facts_missing_hit = 0;
    if( f->size <= WORLD_ZONE_FACTS_SIDE )
        memset(f->safe, 1, (size_t)f->size * (size_t)f->size);
}

/* An instance build: its template grid (PKT_MAP_REBUILD_ZONES, indexed
 * level * 169 + zx * 13 + zz; 0 a void zone). */
static void
world_zone_facts_instance(
    struct WorldBuilder* builder,
    const int32_t* zones)
{
    struct WorldZoneFacts* f = &builder->zone_facts;
    assert(zones);
    if( !builder->zone_facts_open )
        return;
    f->kind = WORLD_BUILD_INSTANCE;
    if( f->size > WORLD_ZONE_FACTS_SIDE )
        return;
    for( int level = 0; level < 4; level++ )
        for( int zx = 0; zx < f->size; zx++ )
            for( int zz = 0; zz < f->size; zz++ )
                f->templates[level][zx + zz * f->size] = zones[level * 169 + zx * 13 + zz];
}

/* The zones touching the tiles [x0, x1] x [z0, z1] (scene tiles, clamped) are
 * `value` in the table `marks`. */
static void
world_zone_facts_mark_tiles(
    struct WorldBuilder* builder,
    uint8_t* marks,
    uint8_t value,
    int x0,
    int z0,
    int x1,
    int z1)
{
    struct WorldZoneFacts* f = &builder->zone_facts;
    int const last = f->size_tiles - 1;
    if( !world_zone_facts_on(builder) )
        return;
    x0 = x0 < 0 ? 0 : x0;
    z0 = z0 < 0 ? 0 : z0;
    x1 = x1 > last ? last : x1;
    z1 = z1 > last ? last : z1;
    if( x1 < x0 || z1 < z0 )
        return;
    for( int zz = z0 / 8; zz <= z1 / 8; zz++ )
        for( int zx = x0 / 8; zx <= x1 / 8; zx++ )
            marks[zx + zz * f->size] = value;
}

/* A loc placed with footprint [x, x + size_x) x [z, z + size_z). */
static void
world_zone_facts_loc(
    struct WorldBuilder* builder,
    int x,
    int z,
    int size_x,
    int size_z)
{
    struct WorldZoneFacts* f = &builder->zone_facts;
    int const last = f->size_tiles - 1;
    int const r = WORLD_ZONE_FACTS_REACH_TILES;
    bool large;
    bool edge;
    if( !world_zone_facts_on(builder) )
        return;
    size_x = size_x > 0 ? size_x : 1;
    size_z = size_z > 0 ? size_z : 1;
    large = size_x > WORLD_ZONE_FACTS_LARGE_TILES || size_z > WORLD_ZONE_FACTS_LARGE_TILES;
    edge = x + size_x - 1 >= last || z + size_z - 1 >= last || x < 0 || z < 0;
    if( !large && !edge )
        return;
    if( large )
        f->marks.unsafe_large++;
    else
        f->marks.unsafe_edge++;
    if( world_zone_facts_debug() )
        fprintf(stderr, "zone_facts: loc %d at %d,%d size %dx%d %s\n", builder->scenery_base_loc_id, x, z, size_x,
            size_z, large ? "large" : "edge-bound");
    world_zone_facts_mark_tiles(
        builder,
        large ? f->safe : f->edge_bound,
        large ? 0 : 1,
        x - r,
        z - r,
        x + size_x - 1 + r,
        z + size_z - 1 + r);
}

/* A contoured loc: its model's box in scene tiles (from its vertices'
 * extents about its position), whether or not the builder could contour it. */
static void
world_zone_facts_contour(
    struct WorldBuilder* builder,
    int x0,
    int z0,
    int x1,
    int z1)
{
    struct WorldZoneFacts* f = &builder->zone_facts;
    int const last = f->size_tiles - 1;
    int const r = WORLD_ZONE_FACTS_REACH_TILES;
    bool large;
    bool edge;
    if( !world_zone_facts_on(builder) )
        return;
    large = x1 - x0 + 1 > WORLD_ZONE_FACTS_LARGE_TILES || z1 - z0 + 1 > WORLD_ZONE_FACTS_LARGE_TILES;
    /* The interpolation reads the heights a tile past the box: the last
     * tile's far corner is the window's own, and a box off the heightmap is
     * not contoured at all. */
    edge = x0 - 1 < 0 || z0 - 1 < 0 || x1 + 1 >= last || z1 + 1 >= last;
    if( !large && !edge )
        return;
    if( large )
        f->marks.unsafe_large++;
    else
        f->marks.unsafe_edge++;
    if( world_zone_facts_debug() )
        fprintf(stderr, "zone_facts: contour box %d,%d..%d,%d %s\n", x0, z0, x1, z1, large ? "large" : "edge-bound");
    world_zone_facts_mark_tiles(
        builder, large ? f->safe : f->edge_bound, large ? 0 : 1, x0 - r, z0 - r, x1 + r, z1 + r);
}

/* A loc at scene tile (x, z) stands in its rest pose: its sequence has not come. */
static void
world_zone_facts_rest_pose(
    struct WorldBuilder* builder,
    int x,
    int z)
{
    if( !world_zone_facts_on(builder) )
        return;
    if( world_zone_facts_debug() )
        fprintf(stderr, "zone_facts: missing sequence at %d,%d (rest pose)\n", x, z);
    builder->zone_facts.marks.missing_seq++;
}

enum WorldZoneFactsMissing
{
    WORLD_ZONE_FACTS_MISSING_LOC,
    WORLD_ZONE_FACTS_MISSING_TEXTURE,
};

/* Something this build needed at scene tile (x, z) was not resident: the
 * zones about it are not kept. */
static void
world_zone_facts_missing(
    struct WorldBuilder* builder,
    int x,
    int z,
    enum WorldZoneFactsMissing what)
{
    int const r = WORLD_ZONE_FACTS_REACH_TILES + 8;
    struct WorldZoneFacts* f = &builder->zone_facts;
    if( !world_zone_facts_on(builder) )
        return;
    if( world_zone_facts_debug() )
        fprintf(stderr, "zone_facts: missing %s at %d,%d\n", what == WORLD_ZONE_FACTS_MISSING_LOC ? "loc" : "texture",
            x, z);
    if( what == WORLD_ZONE_FACTS_MISSING_LOC )
        f->marks.missing_loc++;
    else
        f->marks.missing_texture++;
    world_zone_facts_mark_tiles(builder, f->safe, 0, x - r, z - r, x + r, z + r);
}

/* The flag the asset lookups below a placement raise (a model not loaded, a
 * multiloc child not supplied), taken by the placement loop. */
static void
world_zone_facts_take_missing(
    struct WorldBuilder* builder,
    int x,
    int z)
{
    if( !builder->zone_facts_missing_hit )
        return;
    builder->zone_facts_missing_hit = 0;
    world_zone_facts_missing(builder, x, z, WORLD_ZONE_FACTS_MISSING_LOC);
}

/* The build is done: what it marked, for the timing lines. */
static void
world_zone_facts_close(struct WorldBuilder* builder)
{
    struct WorldZoneFacts const* f = &builder->zone_facts;
    int safe = 0;

    if( !builder->zone_facts_open )
        return;
    builder->zone_facts_open = 0;
    if( !wb_timing_on() || f->size > WORLD_ZONE_FACTS_SIDE )
        return;
    for( int i = 0; i < f->size * f->size; i++ )
        safe += f->safe[i] && !f->edge_bound[i];
    TORI_TELEM_LINE(
        REBUILD_TIMING,
        "zone_facts: base=%d,%d kind=%d pool=%d safe=%d/%d unsafe_large=%d unsafe_edge=%d "
        "missing_loc=%d missing_seq=%d missing_texture=%d\n",
        f->base_tile_x / 8,
        f->base_tile_z / 8,
        f->kind,
        builder->static_pool,
        safe,
        f->size * f->size,
        f->marks.unsafe_large,
        f->marks.unsafe_edge,
        f->marks.missing_loc,
        f->marks.missing_seq,
        f->marks.missing_texture);
}

/* The template of zone (x, z) of the window on `level`; a zone it does not have
 * is no zone (-1). */
static int32_t
world_zone_facts_template(
    struct WorldZoneFacts const* f,
    int level,
    int x,
    int z)
{
    return x < 0 || z < 0 || x >= f->size || z >= f->size ? -1
                                                          : f->templates[level][x + z * f->size];
}

bool
WorldZoneFacts_Same(
    struct WorldZoneFacts const* old,
    struct WorldZoneFacts const* now,
    int zone_x,
    int zone_z)
{
    int ox;
    int oz;
    int x;
    int z;

    assert(old);
    assert(now);
    assert(now->magic == WORLD_ZONE_FACTS_MAGIC);
    if( old->magic != WORLD_ZONE_FACTS_MAGIC || old->kind != now->kind ||
        now->kind == WORLD_BUILD_CHUNKLIST || old->size > WORLD_ZONE_FACTS_SIDE ||
        now->size > WORLD_ZONE_FACTS_SIDE )
        return false;
    if( memcmp(&old->lowmem, &now->lowmem, sizeof(old->lowmem)) != 0 ||
        old->lowmem_level_only != now->lowmem_level_only || old->lowmem_level != now->lowmem_level )
        return false;
    ox = zone_x - old->base_tile_x / 8;
    oz = zone_z - old->base_tile_z / 8;
    x = zone_x - now->base_tile_x / 8;
    z = zone_z - now->base_tile_z / 8;
    if( ox < 0 || oz < 0 || ox >= old->size || oz >= old->size || x < 0 || z < 0 ||
        x >= now->size || z >= now->size )
        return false;
    /* What is bound to the edge of the window to come is better as it is. */
    if( !old->safe[ox + oz * old->size] || old->edge_bound[ox + oz * old->size] ||
        !now->safe[x + z * now->size] )
        return false;
    for( int i = 0; now->kind == WORLD_BUILD_INSTANCE && i < 4 * 9; i++ )
    {
        int const dx = i % 3 - 1;
        int const dz = i / 3 % 3 - 1;
        int32_t const was = world_zone_facts_template(old, i / 9, ox + dx, oz + dz);
        int32_t const is = world_zone_facts_template(now, i / 9, x + dx, z + dz);

        /* A neighbour only one of them has is the edge's business. */
        if( was != is && was != -1 && is != -1 )
            return false;
    }
    return true;
}

bool
WorldZoneFacts_Lacks(
    struct WorldZoneFacts const* facts,
    int zone)
{
    assert(facts);
    assert(facts->magic == WORLD_ZONE_FACTS_MAGIC);
    if( facts->size > WORLD_ZONE_FACTS_SIDE )
        return true;
    return !facts->safe[zone] || facts->edge_bound[zone];
}

#endif
