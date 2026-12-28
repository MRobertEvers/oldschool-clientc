#ifndef WORLD_ZONE_FACTS_U_C
#define WORLD_ZONE_FACTS_U_C

/*
 * THE ZONE REUSE RULES (as RuneLite's GPU plugin keeps a zone across a
 * loadScene): which 8 x 8-tile zones of a rebuilt scene may keep the GPU
 * buffer the renderer holds for the same world zone, decided from what the two
 * builds READ, never from what they made. Each build records its FACTS here
 * as it goes -- cheap marks made where the builder already has the numbers,
 * once a build -- and publishes them for the window it built
 * (ToriDraw_SceneSetZoneFacts); the scene asks world_zone_facts_reusable of
 * the drawn window's facts and the next one's for each zone the renderer
 * holds, and adds what only it knows (the held zone's adds all delivered,
 * nothing made it dirty since, its records one for one the new members).
 *
 * What a zone's bake depends on, and the rule that covers it:
 *
 *   - Fixed-kernel reach: the underlay blend reads tiles -4..+5 around a
 *     tile, lighting and heights -1..+2, the shade a tile and its four
 *     neighbours. All of it is map data, the same in any window that holds
 *     it -- except at the SCENE EDGE: tiles 0 and size-1 are not meshed, the
 *     lightmap is 0 there, the blend is clipped on tiles 1..3 and size-5..
 *     size-2, the heights at size depend on the window ((centre + 7) % 8 for
 *     a centrezone build, never written for an instance). Rule: a zone of a
 *     window's EDGE RING (index 0 or size-1) is never kept, in the old window
 *     or the new. Every other zone's own tiles read only inside the window
 *     (index 1 starts at tile 8: the blend reaches 4; index size-2 ends at
 *     size-9: the blend reaches size-4, the lighting size-7).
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
 *     uncontoured). Rule: every zone such a loc's reach (its footprint, or
 *     contour box, grown by two tiles) touches is not kept -- judged in each
 *     build, so a loc present in either window counts.
 *
 *   - Missing assets: a loc whose config, multiloc child or model was not
 *     resident is skipped silently, an overlay texture not resident bakes its
 *     average colour into the tile. Rule: the zones around such a loc or
 *     tile (two tiles out, and their neighbours) are not kept, in the build
 *     that missed it -- and so neither the window before nor after. A
 *     sequence not resident leaves its loc in its rest pose until it lands
 *     (WorldBuilder_BindLocSequence): its own model differs (and, not ruled
 *     out, its neighbours' sharelight with it), and only while it is drawn
 *     from its zone, which ends when the sequence binds (its ANIM_LOAD hides
 *     the record). So a zone (and the zones beside it) is not kept INTO a
 *     window whose build missed a sequence there (its record would be drawn, and the drawn window's may
 *     be the posed model); kept FROM one it may be (the next build either has
 *     the sequence, and the record is hidden at the keep, or misses it too
 *     and makes the same rest pose).
 *
 *   - Scene-global inputs: the build kind, the low-memory rules
 *     (ToriRS_LowMem whole) and this build's level-only decision and level.
 *     Rule: equal, or nothing is kept. Only centrezone and instance builds
 *     keep anything (a chunklist build is the editor's and the offline
 *     loader's).
 *
 *   - Instances: a zone's content is its template's (source zone, level,
 *     rotation) and a void zone continues its neighbours' heights. Rule: the
 *     templates of the zone and its eight neighbours, on every level,
 *     including their void state, are equal.
 *
 *   - Varp-driven multilocs: resolved once, at placement, against the
 *     build's varps. A varp that moves afterwards re-places the loc at run
 *     time (app_world_loc_refresh_ops), and the next build resolves it the
 *     new way: the zones around it are marked dirty in the scene there
 *     (ToriDraw_SceneZoneMarkDirty), not here.
 *
 *   - Order: a zone's records are its elements in the order they were made
 *     (scenery square by square in absolute map order, each square's locs in
 *     its list order, terrain last, level, z, x), the same in any window --
 *     the scene's count check and the cross-check prove it on a run.
 *
 * Not covered, and why that is safe: the shademap is last-writer-wins, but the
 * writers in a zone's reach are the locs placed in both windows (the large
 * and edge-bound ones are refused above); environment switches
 * (TORIRS_STRIP_TEXTURES, TORIRS_ZBUFFER_LOCS) and the light profile do not
 * change within a session.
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

/* A build's facts begin: its window, kind and options; every zone off the
 * edge ring safe until a mark says otherwise. After World_ResetScene and the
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
    if( f->size > WORLD_ZONE_FACTS_SIDE )
        return;
    for( int zz = 1; zz < f->size - 1; zz++ )
        for( int zx = 1; zx < f->size - 1; zx++ )
            f->safe[zx + zz * f->size] = 1;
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

/* No zone touching the tiles [x0, x1] x [z0, z1] (scene tiles, clamped) is
 * kept. */
static void
world_zone_facts_unsafe_tiles(
    struct WorldBuilder* builder,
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
            f->safe[zx + zz * f->size] = 0;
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
    world_zone_facts_unsafe_tiles(builder, x - r, z - r, x + size_x - 1 + r, z + size_z - 1 + r);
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
    world_zone_facts_unsafe_tiles(builder, x0 - r, z0 - r, x1 + r, z1 + r);
}

/* A loc drawn in its rest pose at scene tile (x, z): its zone is not kept
 * into this window. */
static void
world_zone_facts_rest_pose(
    struct WorldBuilder* builder,
    int x,
    int z)
{
    struct WorldZoneFacts* f = &builder->zone_facts;
    if( !world_zone_facts_on(builder) )
        return;
    if( world_zone_facts_debug() )
        fprintf(stderr, "zone_facts: missing sequence at %d,%d (rest pose)\n", x, z);
    f->marks.missing_seq++;
    x = x < 0 ? 0 : (x >= f->size_tiles ? f->size_tiles - 1 : x);
    z = z < 0 ? 0 : (z >= f->size_tiles ? f->size_tiles - 1 : z);
    /* Its zone, and the zones beside it: whether a posed model merges its
     * normals with its neighbours' (sharelight) otherwise than the rest pose
     * does is not ruled out here. */
    for( int zz = z / 8 - 1; zz <= z / 8 + 1; zz++ )
        for( int zx = x / 8 - 1; zx <= x / 8 + 1; zx++ )
            if( zx >= 0 && zz >= 0 && zx < f->size && zz < f->size )
                f->not_into[zx + zz * f->size] = 1;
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
    world_zone_facts_unsafe_tiles(builder, x - r, z - r, x + r, z + r);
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

/* This build's facts so far, to the scene, for the pool it builds into. */
static void
world_zone_facts_send(struct WorldBuilder* builder)
{
    struct WorldZoneFacts const* f = &builder->zone_facts;

    ToriDraw_SceneSetZoneFacts(
        builder->scene,
        builder->static_pool,
        f->base_tile_x,
        f->base_tile_z,
        f->size_tiles,
        f,
        sizeof(*f));
}

/* The build is done: its facts go to the scene, for the pool it built into
 * and the window it built (a stream's Begin, or a build in place's End,
 * takes them). */
static void
world_zone_facts_publish(struct WorldBuilder* builder)
{
    struct WorldZoneFacts const* f = &builder->zone_facts;
    if( !builder->zone_facts_open )
        return;
    builder->zone_facts_open = 0;
    if( wb_timing_on() && f->size <= WORLD_ZONE_FACTS_SIDE )
    {
        int safe = 0;
        for( int i = 0; i < f->size * f->size; i++ )
            safe += f->safe[i];
        TORI_TELEM_LINE(
            REBUILD_TIMING,
            "zone_facts: base=%d,%d kind=%d pool=%d safe=%d/%d unsafe_large=%d unsafe_edge=%d "
            "missing_loc=%d "
            "missing_seq=%d missing_texture=%d\n",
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
    world_zone_facts_send(builder);
}

bool
WorldZoneFacts_Reusable(
    const void* drawn_facts,
    const void* next_facts,
    int zone_x,
    int zone_z)
{
    struct WorldZoneFacts const* a = (struct WorldZoneFacts const*)drawn_facts;
    struct WorldZoneFacts const* b = (struct WorldZoneFacts const*)next_facts;
    int ax;
    int az;
    int bx;
    int bz;
    assert(a);
    assert(b);
    assert(a->magic == WORLD_ZONE_FACTS_MAGIC);
    assert(b->magic == WORLD_ZONE_FACTS_MAGIC);
    /* The same kind of build, centrezone or instance, of a window the facts
     * describe. */
    if( a->kind != b->kind || (a->kind != WORLD_BUILD_CENTERZONE && a->kind != WORLD_BUILD_INSTANCE) )
        return false;
    if( a->size != b->size || a->size > WORLD_ZONE_FACTS_SIDE )
        return false;
    /* The same build options. */
    if( memcmp(&a->lowmem, &b->lowmem, sizeof(a->lowmem)) != 0 || a->lowmem_level_only != b->lowmem_level_only ||
        a->lowmem_level != b->lowmem_level )
        return false;
    ax = zone_x - a->base_tile_x / 8;
    az = zone_z - a->base_tile_z / 8;
    bx = zone_x - b->base_tile_x / 8;
    bz = zone_z - b->base_tile_z / 8;
    if( ax < 0 || az < 0 || ax >= a->size || az >= a->size || bx < 0 || bz < 0 || bx >= b->size || bz >= b->size )
        return false;
    /* Off the edge ring, no large or edge-bound loc reaching it, nothing
     * missing about it -- in both builds. */
    if( !a->safe[ax + az * a->size] || !b->safe[bx + bz * b->size] )
        return false;
    /* Not into a window that drew a loc of it in its rest pose. */
    if( b->not_into[bx + bz * b->size] )
        return false;
    /* An instance: the same templates about it, void or not. Off the edge
     * ring, its eight neighbours are in both windows. */
    if( a->kind == WORLD_BUILD_INSTANCE )
        for( int level = 0; level < 4; level++ )
            for( int dz = -1; dz <= 1; dz++ )
                for( int dx = -1; dx <= 1; dx++ )
                    if( a->templates[level][(ax + dx) + (az + dz) * a->size] !=
                        b->templates[level][(bx + dx) + (bz + dz) * b->size] )
                        return false;
    return true;
}

#endif
