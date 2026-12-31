/*
 * The server's copy of the scene: map squares in, collision and locs out.
 *
 * The collision rules are not restated here. `collision_map.c` is the client's
 * own implementation, ported from Client-TS, and it is *linked* — so the tiles
 * the server will let you walk on and the tiles the client would have let you
 * walk on come from one body of code. What this file does is the part the
 * client does inside its world builder and the server has never had: read the
 * lX_Z archives for the squares under the scene, decode terrain and locs, and
 * feed both to that map.
 *
 * Two things worth knowing before changing anything here:
 *
 * - **Map archives are XTEA-encrypted at rev 230** (the gate is revision 237).
 *   The keys ship beside the cache in xteas.json, the same file the client
 *   reads. No keys means no locs, which means an open field — accuracy lost,
 *   nothing broken.
 * - **A loc's footprint rotates with it.** An angle of 1 or 3 swaps size_x and
 *   size_z. Feeding the unrotated size to collision_map_add_loc blocks the
 *   wrong tiles for every non-square loc, which is invisible until someone
 *   walks through the long side of a table.
 */

#include "torirs_server_servpack.h"
#include "mem/torirs_mem.h"
#include "torirs_server_scene.h"

#include "torirs_server.h"
#include "torirs_server_mapinstance.h"

#include "world/map/collision_map.h"
#include "features/features.h"

#include <rscache.h>

#include <datatypes/maps.h>
#include <revisions/revisions.h>

#include <stdbool.h>
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* The scene is the same 104x104 window the entity streams cover. */
enum
{
    SCENE_TILES = COLLISION_SIZE,
    SCENE_LEVELS = COLLISION_LEVELS,
};

/* Era feature table: approach model + op-click nearest fallback. Resolved once
 * at boot; defaults to OSRS when nothing has been set yet (this server boots
 * against an OldSchool cache). */
static struct ToriRS_FeatureTable const* g_features;

/* Loc placement tracing, armed by TORIRS_TRACE_LOC (a loc id) in the
 * environment; resolved lazily at the first scene build. */
static int g_trace_loc = -1;

/*
 * ONE COLLISION STORE FOR THE WHOLE WORLD, KEPT PER 64x64 MAP SQUARE.
 *
 * This used to be one 104x104 window per watcher: every player held a private
 * copy of the map around them -- four levels of walk and boat collision, the
 * tile tables and every loc -- and overlapping windows were kept equal by
 * replaying each change into each copy. At ~2.2 MB a copy that was most of
 * what a player cost (1,000 players measured 2.3 GB, 2026-10-28), and almost
 * all of it duplicated.
 *
 * Now there is one store (`struct SceneSquare`, one per map square anyone
 * needs) and a window is only an origin plus the squares it holds:
 *
 *   - A square is a pure function of the cache and the ZoneMap (the world's
 *     record of runtime changes), so it can be dropped when nobody needs it
 *     and rebuilt identically. The ZoneMap stays the authority.
 *   - A square is built from the cache's 3x3 squares around it, clipped to its
 *     own 64x64: a wall on its edge, or a 2x2 loc whose origin is in the
 *     neighbour, stamps the right tiles whichever square loads first. A
 *     square loading next to loaded ones takes their runtime loc state across
 *     the edge (square_take_neighbours), and the world replays the ZoneMap's
 *     records for it (the load hook).
 *   - A window holds the squares its 104x104 view overlaps plus a ring of one
 *     square around them, so every square anybody can see has all eight
 *     neighbours loaded: nothing whose collision reaches into a viewed square
 *     is missing.
 *   - Queries read the squares through a VIEW: the asked-about box (plus a
 *     margin) copied into a scratch CollisionMap, so collision_map.c -- which
 *     the client shares -- runs unchanged. A tile in a square that is not
 *     loaded reads COLL_FLAG_BOUNDS, the same answer a window's outer ring
 *     gave, except that now it is the edge of the loaded world rather than the
 *     edge of whichever window happened to be bound.
 *   - Loc slots are handles into the store (square slot, generation, index),
 *     the same for every caller, so binding a window no longer changes what a
 *     slot means.
 */

/* Map squares, and how far a square build reaches into its neighbours: the
 * scratch build area is 104 tiles wide, so a square at its middle gets 24
 * tiles of the squares west and south and 16 east and north. Every loc is far
 * smaller than that, so every loc whose footprint reaches into the square is
 * read. */
enum
{
    SQUARE_TILES = 64,
    SQUARE_BUILD_MARGIN = 24,
    /* Squares one window can hold: its view plus a square of ring each side
     * spans at most five squares per axis. */
    WINDOW_SQUARES_MAX = 25,
    /* Loaded squares at once. The cache ships 2,934 map squares; instances
     * add theirs. */
    SQUARE_SLOTS = 4096,
    /* How far west / south of a tile the origin of a loc covering it can be,
     * in tiles: the largest loc footprint in the cache is well under this. */
    LOC_REACH = 16,
    /* Ticks an unreferenced square stays loaded, so a player pacing an edge
     * does not reload the same square over and over. */
    SQUARE_LINGER_TICKS = 100,
};

/* Map squares the coordinate space can name (the map-instance pool sits in
 * the same 256x256). */
#define SQUARE_GRID 256

struct SceneSquare
{
    int square_x;
    int square_z;
    int slot;
    /** Matches the slot's generation while this square is the one in it. */
    int generation;
    /** Windows holding it. */
    int interest;
    /** The tick it may be dropped after, once `interest` is 0; -1 = held. */
    int linger_until;
    /** Walk and boat collision, [level][x * 64 + z], collision_map.c's flag
     *  layout. Boat collision is its own domain: hulls never see occupancy. */
    int32_t walk[SCENE_LEVELS][SQUARE_TILES * SQUARE_TILES];
    int32_t boat[SCENE_LEVELS][SQUARE_TILES * SQUARE_TILES];
    uint8_t settings[SCENE_LEVELS][SQUARE_TILES][SQUARE_TILES];
    uint8_t ocean[SCENE_LEVELS][SQUARE_TILES][SQUARE_TILES];
    uint8_t link_below[SQUARE_TILES][SQUARE_TILES];
    uint8_t deck_padding[SQUARE_TILES][SQUARE_TILES];
    /** Locs whose ORIGIN tile is in this square. */
    struct ToriRSServerSceneLoc* locs;
    int loc_count;
    int loc_capacity;
};

static struct SceneSquare* g_square_at[SQUARE_GRID][SQUARE_GRID];
static struct SceneSquare* g_square_slots[SQUARE_SLOTS];
static int g_square_slot_generation[SQUARE_SLOTS];
static int g_square_count;
/* Told about every square that loads, so the world can replay its ZoneMap
 * records, restamp who stands there and reapply hull rules. */
static ToriRSServerSceneSquareHook g_square_hook;
static void* g_square_hook_ctx;

/*
 * The scratch area: a 104x104 working copy the existing build and stamp code
 * runs on. A square build fills the whole of it from the cache and keeps the
 * middle 64x64; a runtime loc change copies in just the tiles its stamp can
 * reach, runs the same stamp functions, and writes those tiles back. One area,
 * because nothing uses it re-entrantly: the load hook runs after a build has
 * been taken out of it.
 */
struct SceneArea
{
    struct CollisionMap* collision[SCENE_LEVELS];
    struct CollisionMap* boat_collision[SCENE_LEVELS];
    uint8_t ocean[SCENE_LEVELS][SCENE_TILES][SCENE_TILES];
    uint8_t deck_padding[SCENE_TILES][SCENE_TILES];
    /* Absolute tile of the area's (0,0); -1 = not built. */
    int base_x;
    int base_z;
    unsigned char link_below[SCENE_TILES][SCENE_TILES];
    uint8_t settings[SCENE_LEVELS][SCENE_TILES][SCENE_TILES];
    /* A build's locs, or a stamp's neighbours (copies, for the re-stamp after
     * a removal). */
    struct ToriRSServerSceneLoc* locs;
    int loc_count;
    int loc_capacity;
};

static struct SceneArea* g_area;

/* What a window is now: an origin and the squares it holds. */
struct ToriRSServerSceneWindow
{
    /* Absolute tile of the window's (0,0); -1 = not built. */
    int base_x;
    int base_z;
    uint64_t build_count;
    struct SceneSquare* held[WINDOW_SQUARES_MAX];
    int held_count;
};

/*
 * The window pool, by index (0 = the root, 1 + pid = players, then vessel
 * decks). A window is a few hundred bytes now; it is still allocated when
 * first asked for and freed on release, which keeps "an index nobody uses
 * costs a pointer" true.
 */
static struct ToriRSServerSceneWindow* g_windows[TORIRSSERVER_SCENE_WINDOW_MAX];
static int g_window_top;
/* What a player with no window is judged against: never built, never bound
 * (WorldSetActive binds only a built window), never released. Not in the
 * pool, so no walk visits it. */
static struct ToriRSServerSceneWindow g_window_none = { .base_x = -1, .base_z = -1 };
static struct ToriRSServerSceneWindow* g_bound;
static int g_windows_ready;

_Static_assert(TORIRSSERVER_SCENE_WINDOW_MAX ==
                   1 + TORIRSSERVER_PLAYER_MAX + TORIRSSERVER_SCENE_VESSEL_WINDOW_MAX,
               "the window pool is the root, one per player slot, one per vessel deck");

static struct ToriRSServerSceneWindow*
scene_window_new(void)
{
    struct ToriRSServerSceneWindow* window =
        ToriMem_Calloc(ToriMem_ServerWorld(), 1, sizeof(*window));

    assert(window);
    /* Zero would read as "built at tile 0". */
    window->base_x = -1;
    window->base_z = -1;
    return window;
}

static void
scene_area_ensure(void)
{
    if( g_area )
        return;
    g_area = ToriMem_Calloc(ToriMem_ServerWorld(), 1, sizeof(*g_area));
    assert(g_area);
    for( int level = 0; level < SCENE_LEVELS; level++ )
    {
        g_area->collision[level] = collision_map_new(ToriMem_ServerWorld(), SCENE_TILES, SCENE_TILES);
        assert(g_area->collision[level]);
        g_area->boat_collision[level] =
            collision_map_new(ToriMem_ServerWorld(), SCENE_TILES, SCENE_TILES);
        assert(g_area->boat_collision[level]);
    }
    g_area->base_x = -1;
    g_area->base_z = -1;
}

static void
scene_windows_ensure(void)
{
    if( g_windows_ready )
        return;
    g_windows[0] = scene_window_new();
    g_window_top = 1;
    g_bound = g_windows[0];
    g_windows_ready = 1;
    scene_area_ensure();
}

static void scene_instance_changed(struct RSCache_Dat2Disk* disk, int x0, int z0, int x1, int z1);

/*
 * The scratch area's fields under the names the build and stamp code was
 * written with. Everything that reads these runs against the area, which is
 * either a square being built or the tiles of one runtime change.
 */
#define g_collision (g_area->collision)
#define g_boat_collision (g_area->boat_collision)
#define g_ocean (g_area->ocean)
#define g_base_x (g_area->base_x)
#define g_base_z (g_area->base_z)
#define g_link_below (g_area->link_below)
#define g_settings (g_area->settings)
#define g_deck_padding (g_area->deck_padding)
#define g_locs (g_area->locs)
#define g_loc_count (g_area->loc_count)
#define g_loc_capacity (g_area->loc_capacity)

static int
window_contains(
    const struct ToriRSServerSceneWindow* window,
    int x,
    int z)
{
    if( window->base_x < 0 )
        return 0;
    return x >= window->base_x && x < window->base_x + SCENE_TILES && z >= window->base_z &&
           z < window->base_z + SCENE_TILES;
}

static int
area_contains(
    int x,
    int z)
{
    if( g_area->base_x < 0 )
        return 0;
    return x >= g_area->base_x && x < g_area->base_x + SCENE_TILES && z >= g_area->base_z &&
           z < g_area->base_z + SCENE_TILES;
}

/* ------------------------------------------------------------------ */
/* The store                                                           */
/* ------------------------------------------------------------------ */

/* The loaded square holding tile (x, z), or NULL. */
static struct SceneSquare*
square_of(
    int x,
    int z)
{
    int sx = x >> 6;
    int sz = z >> 6;

    if( x < 0 || z < 0 || sx >= SQUARE_GRID || sz >= SQUARE_GRID )
        return NULL;
    return g_square_at[sx][sz];
}

static struct SceneSquare*
square_at(
    int sx,
    int sz)
{
    if( sx < 0 || sz < 0 || sx >= SQUARE_GRID || sz >= SQUARE_GRID )
        return NULL;
    return g_square_at[sx][sz];
}

static int
square_any_loaded(void)
{
    return g_square_count > 0;
}

/* Copy one level of one domain for the box [x0, x0 + w) x [z0, z0 + h) into
 * `flags` (collision_map.c's layout for a w x h map). Tiles in squares that are
 * not loaded read COLL_FLAG_BOUNDS. Column by column, one memcpy per square a
 * column crosses. */
static void
store_read_box(
    int level,
    int boat,
    int x0,
    int z0,
    int w,
    int h,
    int* flags)
{
    for( int dx = 0; dx < w; dx++ )
    {
        int x = x0 + dx;
        int dz = 0;

        while( dz < h )
        {
            int z = z0 + dz;
            int run = SQUARE_TILES - (z & (SQUARE_TILES - 1));
            struct SceneSquare* square = square_of(x, z);

            if( z < 0 )
                run = 1;
            if( run > h - dz )
                run = h - dz;
            if( square )
            {
                const int32_t* src = boat ? square->boat[level] : square->walk[level];

                memcpy(&flags[dx * h + dz], &src[(x & 63) * SQUARE_TILES + (z & 63)],
                       (size_t)run * sizeof(int));
            }
            else
            {
                for( int i = 0; i < run; i++ )
                    flags[dx * h + dz + i] = COLL_FLAG_BOUNDS;
            }
            dz += run;
        }
    }
}

/*
 * A query's view: the box, plus a two-tile margin (collision_map.c reads a
 * tile's neighbours, and treats a map's outer ring as its edge), copied out of
 * the store into a scratch map. Valid until the next view of the same kind.
 * NULL for a level outside the world.
 */
struct SceneView
{
    struct CollisionMap map;
    int capacity;
    int base_x;
    int base_z;
};

static struct SceneView g_query_view;
/* SceneCollision / SceneBoatCollision hand out a whole window's worth that a
 * caller may hold across other scene calls, so those get their own. */
static struct SceneView g_window_view[2][SCENE_LEVELS];

static struct CollisionMap*
view_fill(
    struct SceneView* view,
    int level,
    int boat,
    int x0,
    int z0,
    int w,
    int h)
{
    if( level < 0 || level >= SCENE_LEVELS || w < 1 || h < 1 )
        return NULL;
    if( view->capacity < w * h )
    {
        view->map.flags =
            ToriMem_Realloc(ToriMem_ServerWorld(), view->map.flags, (size_t)(w * h) * sizeof(int));
        assert(view->map.flags);
        view->capacity = w * h;
    }
    view->map.mem = ToriMem_ServerWorld();
    view->map.size_x = w;
    view->map.size_z = h;
    view->map.route_window = ToriRSServer_SceneFeatures()->route_window_tiles;
    view->base_x = x0;
    view->base_z = z0;
    store_read_box(level, boat, x0, z0, w, h, view->map.flags);
    return &view->map;
}

/* The view a query between tiles A and B reads: the box between them, grown
 * by `grow` tiles on the high sides for the footprints sitting on them. NULL
 * when A and B are not both in loaded squares -- the answer a query outside
 * every window got. */
static struct CollisionMap*
scene_view(
    int level,
    int ax,
    int az,
    int bx,
    int bz,
    int grow,
    int* base_x,
    int* base_z)
{
    struct CollisionMap* map;
    int lo_x = ax < bx ? ax : bx;
    int lo_z = az < bz ? az : bz;
    int hi_x = (ax < bx ? bx : ax) + grow;
    int hi_z = (az < bz ? bz : az) + grow;

    if( !square_of(ax, az) || !square_of(bx, bz) )
        return NULL;
    map = view_fill(&g_query_view, level, 0, lo_x - 2, lo_z - 2, hi_x - lo_x + 5,
                    hi_z - lo_z + 5);
    if( map )
    {
        *base_x = g_query_view.base_x;
        *base_z = g_query_view.base_z;
    }
    return map;
}

/* The origin of the first built window in the pool holding both tiles, or
 * INT_MIN. */
static int
route_window_holding(
    int from_x,
    int from_z,
    int to_x,
    int to_z,
    int* base_z)
{
    for( int i = 0; i < g_window_top; i++ )
    {
        const struct ToriRSServerSceneWindow* window = g_windows[i];

        if( window && window_contains(window, from_x, from_z) &&
            window_contains(window, to_x, to_z) )
        {
            *base_z = window->base_z;
            return window->base_x;
        }
    }
    return INT_MIN;
}

/*
 * A route's view. A route searches outward from its start, so it needs room,
 * not just the box between its ends. The acting player's own window when that
 * holds both ends -- the same 104x104 the route was always judged in, so a
 * player's paths do not change -- otherwise 104x104 centred on the two ends.
 */
static struct CollisionMap*
scene_route_view(
    int level,
    int from_x,
    int from_z,
    int to_x,
    int to_z,
    int* base_x,
    int* base_z)
{
    struct CollisionMap* map;
    int x0;
    int z0;

    if( !square_of(from_x, from_z) || !square_of(to_x, to_z) )
        return NULL;
    if( g_bound && window_contains(g_bound, from_x, from_z) &&
        window_contains(g_bound, to_x, to_z) )
    {
        x0 = g_bound->base_x;
        z0 = g_bound->base_z;
    }
    else if( (x0 = route_window_holding(from_x, from_z, to_x, to_z, &z0)) != INT_MIN )
    {
        /* Another window that holds both ends, first in pool order: the
         * region a route was judged in when windows were the store. */
    }
    else
    {
        /* Ends further apart than a window is wide were never routed. */
        if( abs(to_x - from_x) > SCENE_TILES - 4 || abs(to_z - from_z) > SCENE_TILES - 4 )
            return NULL;
        x0 = (from_x + to_x) / 2 - SCENE_TILES / 2;
        z0 = (from_z + to_z) / 2 - SCENE_TILES / 2;
    }
    map = view_fill(&g_query_view, level, 0, x0, z0, SCENE_TILES, SCENE_TILES);
    if( map )
    {
        *base_x = x0;
        *base_z = z0;
    }
    return map;
}

/* ------------------------------------------------------------------ */
/* Window pool API                                                     */
/* ------------------------------------------------------------------ */

static void square_release(struct SceneSquare* square);

/* Let go of every square the window holds. */
static void
window_drop_squares(struct ToriRSServerSceneWindow* window)
{
    for( int i = 0; i < window->held_count; i++ )
        square_release(window->held[i]);
    window->held_count = 0;
}

static void
window_reset(struct ToriRSServerSceneWindow* window)
{
    window_drop_squares(window);
    window->base_x = -1;
    window->base_z = -1;
}

static int g_cache_revision = TORIRSSERVER_CACHE_REVISION;
/* The cache revision's table, when one was picked by name: a derived revision
 * (osrs243_<set>, the wide ids the server cache's stamp records). NULL is the
 * revision number's own table. */
static const struct RSCache_Rev* g_cache_rev;

void
ToriRSServer_SetCacheRevision(int revision)
{
    assert(revision > 0);
    g_cache_revision = revision;
    g_cache_rev = NULL;
}

void
ToriRSServer_SetCacheRevisionName(const char* name)
{
    struct RSCache profile = RSCache_ProfileZero();
    bool found;

    assert(name);
    found = RSCache_ProfileByName(name, &profile);
    /* The name is the boot's (RSCache_RevDerived of the cache's revision). */
    assert(found);
    (void)found;
    assert(profile.revision == g_cache_revision);
    g_cache_rev = profile.rev;
}

int
ToriRSServer_CacheRevision(void)
{
    return g_cache_revision;
}

static struct RSCache
revision_profile(int revision)
{
    struct RSCache profile = RSCache_ProfileForIdentity(
        RSCACHE_GAME_OLDSCHOOL, RSCACHE_EPOCH_DAT2, revision, RSCACHE_QUIRK_NONE);

    /* The revision names one 3rd/rscache has no table for. */
    assert(profile.rev);
    return profile;
}

struct RSCache
ToriRSServer_CacheProfile(void)
{
    if( g_cache_rev )
        return RSCache_ProfileFromRev(g_cache_rev);
    return revision_profile(g_cache_revision);
}

static int g_pack_revision;

void
ToriRSServer_SetPackRevision(int revision)
{
    assert(revision >= 0);
    g_pack_revision = revision;
}

struct RSCache
ToriRSServer_PackProfile(void)
{
    /* The content tree's revision, when it names another; else the cache's,
     * the revision picked by name included. */
    struct RSCache profile = (g_pack_revision > 0 && g_pack_revision != g_cache_revision)
                                 ? revision_profile(g_pack_revision)
                                 : ToriRSServer_CacheProfile();

    /* Server bodies carry 32-bit param keys where the revision has the forms
     * for them (cachepack pack_server_records widens the same way); a
     * revision without them keeps its own. */
    (void)RSCache_ProfileWiden(&profile, RSCache_ProfileWide(&profile) | RSCACHE_WIDE_PARAM);
    return profile;
}

struct ToriRSServerSceneWindow*
ToriRSServer_SceneWindowRoot(void)
{
    scene_windows_ensure();
    return g_windows[0];
}

struct ToriRSServerSceneWindow*
ToriRSServer_SceneWindowByIndex(int index)
{
    scene_windows_ensure();
    assert(index >= 0);
    assert(index < TORIRSSERVER_SCENE_WINDOW_MAX);
    if( !g_windows[index] )
    {
        g_windows[index] = scene_window_new();
        if( index >= g_window_top )
            g_window_top = index + 1;
    }
    return g_windows[index];
}

struct ToriRSServerSceneWindow*
ToriRSServer_SceneWindowNone(void)
{
    return &g_window_none;
}

int
ToriRSServer_SceneWindowOriginIs(
    const struct ToriRSServerSceneWindow* window,
    int zone_x,
    int zone_z)
{
    assert(window);
    /* The build's own arithmetic (ToriRSServer_SceneBuild: base = (zone - 6) * 8). */
    return window->base_x >= 0 && window->base_x == (zone_x - 6) * 8 &&
           window->base_z == (zone_z - 6) * 8;
}

struct ToriRSServerSceneWindow*
ToriRSServer_SceneWindowPeek(int index)
{
    scene_windows_ensure();
    assert(index >= 0);
    assert(index < TORIRSSERVER_SCENE_WINDOW_MAX);
    return g_windows[index];
}

int
ToriRSServer_SceneWindowTop(void)
{
    scene_windows_ensure();
    return g_window_top;
}

void
ToriRSServer_SceneBindWindow(struct ToriRSServerSceneWindow* window)
{
    scene_windows_ensure();
    assert(window);
    g_bound = window;
}

struct ToriRSServerSceneWindow*
ToriRSServer_SceneBoundWindow(void)
{
    scene_windows_ensure();
    return g_bound;
}

int
ToriRSServer_SceneWindowBuilt(const struct ToriRSServerSceneWindow* window)
{
    assert(window);
    return window->base_x >= 0;
}

int
ToriRSServer_SceneWindowContains(
    const struct ToriRSServerSceneWindow* window,
    int x,
    int z)
{
    assert(window);
    return window_contains(window, x, z);
}

struct ToriRSServerSceneWindow*
ToriRSServer_SceneWindowFind(
    int x,
    int z)
{
    scene_windows_ensure();
    if( window_contains(g_bound, x, z) )
        return g_bound;
    for( int i = 0; i < g_window_top; i++ )
    {
        if( g_windows[i] && window_contains(g_windows[i], x, z) )
            return g_windows[i];
    }
    return NULL;
}

void
ToriRSServer_SceneWindowRelease(struct ToriRSServerSceneWindow* window)
{
    /* A deallocator: NULL accepted, like every *Free in the tree; so is the
     * no-window placeholder, which owns nothing. */
    if( !window || window == &g_window_none )
        return;
    scene_windows_ensure();
    window_reset(window);
    /* The bound window must always be a live pool entry; a released one falls
     * back to the root, the same default a world with no player bound gets. */
    if( g_bound == window )
        g_bound = g_windows[0];
    /* Every window but the root goes back to the heap; asking for its index
     * again allocates a fresh, unbuilt one. */
    if( window == g_windows[0] )
        return;
    for( int i = 1; i < g_window_top; i++ )
    {
        if( g_windows[i] != window )
            continue;
        ToriMem_Free(ToriMem_ServerWorld(), window);
        g_windows[i] = NULL;
        while( g_window_top > 1 && !g_windows[g_window_top - 1] )
            g_window_top--;
        return;
    }
    assert(0 && "released a window that is not in the pool");
}

/* Loc configs, decoded on demand: a door swap needs the *new* loc's
 * footprint, which is not in the map square — but decoding all 62,400 up
 * front held ~22.6MB of structs for a scene that touches a few thousand.
 * The raw config bytes stay resident in one arena (`g_loc_raw`), and decoded
 * structs live in `g_loc_configs` bounded by a CLOCK ring: an access sets
 * the id's referenced bit, an insert over a full ring evicts the first
 * cached id whose bit it does not have to clear first. A just-returned
 * config therefore survives at least one full cursor lap, which is what
 * makes the two-configs-in-hand callers (door swaps) safe. */
enum
{
    LOC_CONFIG_CACHE_CAP = 1024,
};
/* Every table below is indexed by loc SLOT (torirs_server_idslot.h): a
 * client-range loc is its own slot, a server-only one folds on past the
 * highest client-range record. `g_loc_config_count` is the slots in use. */
static struct RSCache_Dat2ConfigLoc** g_loc_configs;
static int g_loc_config_count;
static struct ToriRSServerIdSlots g_loc_config_slots;
static unsigned char* g_loc_raw;
static uint32_t* g_loc_raw_offset;
static int32_t* g_loc_raw_size; /* 0 = the cache has no file for this id */
static unsigned char* g_loc_ref;
static int g_loc_clock_slots[LOC_CONFIG_CACHE_CAP];
static int g_loc_clock_cursor;
static struct RSCache g_loc_profile;

static struct ToriRSServerSceneLoc* square_loc_append(struct SceneSquare* square);

/* ------------------------------------------------------------------ */
/* Accessors                                                           */
/* ------------------------------------------------------------------ */

/* The bound window's whole 104x104, one view per domain and level. Valid until
 * the next call for the same domain and level; a window that is not built has
 * none. */
static struct CollisionMap*
bound_window_view(
    int level,
    int boat)
{
    struct ToriRSServerSceneWindow* window = ToriRSServer_SceneBoundWindow();

    if( level < 0 || level >= SCENE_LEVELS || window->base_x < 0 )
        return NULL;
    return view_fill(&g_window_view[boat][level], level, boat, window->base_x, window->base_z,
                     SCENE_TILES, SCENE_TILES);
}

struct CollisionMap*
ToriRSServer_SceneCollision(int level)
{
    return bound_window_view(level, 0);
}

struct CollisionMap*
ToriRSServer_SceneBoatCollision(int level)
{
    return bound_window_view(level, 1);
}

/* Empty reservation padding around a hull is not deck: mark it and block it,
 * in every loaded square it reaches. A square that loads later gets it from
 * the world's load hook, which reapplies every live hull's rule. */
void
ToriRSServer_SceneRestrictDeckWalk(
    int base_x, int base_z, int width, int height,
    int min_x, int min_z, int max_x, int max_z)
{
    assert(width > 0);
    assert(height > 0);
    for( int x = base_x; x < base_x + width; ++x )
        for( int z = base_z; z < base_z + height; ++z )
        {
            struct SceneSquare* square = square_of(x, z);

            if( !square || (x >= min_x && x < max_x && z >= min_z && z < max_z) )
                continue;
            square->deck_padding[x & 63][z & 63] = 1;
            for( int level = 0; level < SCENE_LEVELS; ++level )
                square->walk[level][(x & 63) * SQUARE_TILES + (z & 63)] |= COLL_FLAG_FLOOR;
        }
}

int
ToriRSServer_SceneBaseX(void)
{
    return ToriRSServer_SceneBoundWindow()->base_x;
}

int
ToriRSServer_SceneBaseZ(void)
{
    return ToriRSServer_SceneBoundWindow()->base_z;
}

uint64_t
ToriRSServer_SceneWindowBuildCount(const struct ToriRSServerSceneWindow* window)
{
    assert(window);
    return window->build_count;
}

int
ToriRSServer_SceneContains(
    int x,
    int z)
{
    return square_of(x, z) != NULL;
}

/* One tile's flags straight out of its square; BOUNDS-free tiles only. */
static int
store_tile(
    int level,
    int boat,
    int x,
    int z,
    int* out)
{
    struct SceneSquare* square = square_of(x, z);

    if( !square || level < 0 || level >= SCENE_LEVELS )
        return 0;
    *out = (boat ? square->boat[level] : square->walk[level])[(x & 63) * SQUARE_TILES + (z & 63)];
    return 1;
}

int
ToriRSServer_SceneCollisionFlagsAt(
    int level,
    int x,
    int z)
{
    int flags;

    if( !store_tile(level, 0, x, z, &flags) )
        return -1;
    return flags;
}

int
ToriRSServer_SceneWalkBlocked(
    int level,
    int x,
    int z)
{
    int flags;

    if( !store_tile(level, 0, x, z, &flags) )
        return 1;
    return (flags & COLL_FLAG_WALK_BLOCKED) ? 1 : 0;
}

/*
 * Loc handles.
 *
 * (square slot << 19) | (generation << 15) | index: 12 bits of slot, 4 of the
 * slot's generation, 15 of index, a positive int. A square that is dropped and
 * loaded again (or a slot reused by another square) moves the generation, so a
 * handle kept from before reads as no loc rather than as whichever loc now
 * sits at that index -- unless the slot has been reloaded a multiple of 16
 * times since, which a handle held across that many reloads of one square
 * does not live to see.
 *
 * The index is wide because instances are dense: a Tombs of Amascut room
 * square holds 9,442 locs (2026-10-28), past the 8,192 a 13-bit index held,
 * and the overflow ran into the generation and made every later handle in the
 * square read as stale.
 */
enum
{
    LOC_HANDLE_INDEX_BITS = 15,
    LOC_HANDLE_GEN_BITS = 4,
};
_Static_assert(SQUARE_SLOTS <= (1 << (31 - LOC_HANDLE_INDEX_BITS - LOC_HANDLE_GEN_BITS)),
               "a square slot fits the handle's slot bits");

static int
loc_handle(
    const struct SceneSquare* square,
    int index)
{
    assert(index >= 0);
    assert(index < (1 << LOC_HANDLE_INDEX_BITS));
    assert(square->slot < (1 << (31 - LOC_HANDLE_INDEX_BITS - LOC_HANDLE_GEN_BITS)));
    return (square->slot << (LOC_HANDLE_INDEX_BITS + LOC_HANDLE_GEN_BITS)) |
           ((square->generation & ((1 << LOC_HANDLE_GEN_BITS) - 1)) << LOC_HANDLE_INDEX_BITS) |
           index;
}

static struct SceneSquare*
loc_handle_square(
    int handle,
    int* index)
{
    int slot;
    int generation;
    struct SceneSquare* square;

    if( handle < 0 )
        return NULL;
    slot = handle >> (LOC_HANDLE_INDEX_BITS + LOC_HANDLE_GEN_BITS);
    generation = (handle >> LOC_HANDLE_INDEX_BITS) & ((1 << LOC_HANDLE_GEN_BITS) - 1);
    *index = handle & ((1 << LOC_HANDLE_INDEX_BITS) - 1);
    if( slot >= SQUARE_SLOTS )
        return NULL;
    square = g_square_slots[slot];
    if( !square || (square->generation & ((1 << LOC_HANDLE_GEN_BITS) - 1)) != generation ||
        *index >= square->loc_count )
        return NULL;
    return square;
}

struct ToriRSServerSceneLoc*
ToriRSServer_SceneLoc(int slot)
{
    int index;
    struct SceneSquare* square = loc_handle_square(slot, &index);

    return square ? &square->locs[index] : NULL;
}

/* ------------------------------------------------------------------ */
/* Loc configs                                                         */
/* ------------------------------------------------------------------ */

/* Make room in the CLOCK ring and claim a slot for `loc_id`. */
static void
loc_config_cache_admit(int loc_id)
{
    for( ;; )
    {
        int* slot = &g_loc_clock_slots[g_loc_clock_cursor];

        g_loc_clock_cursor = (g_loc_clock_cursor + 1) % LOC_CONFIG_CACHE_CAP;
        if( *slot < 0 )
        {
            *slot = loc_id;
            return;
        }
        if( g_loc_ref[*slot] )
        {
            g_loc_ref[*slot] = 0;
            continue;
        }
        RSCache_Dat2ConfigLocFree(g_loc_configs[*slot]);
        g_loc_configs[*slot] = NULL;
        *slot = loc_id;
        return;
    }
}

/* The slot `loc_id`'s config occupies, or -1. */
static int
loc_config_slot(int loc_id)
{
    int slot;

    if( !g_loc_configs )
        return -1;
    slot = ToriRSServer_IdSlot(&g_loc_config_slots, loc_id);
    return slot < g_loc_config_count ? slot : -1;
}

static const struct RSCache_Dat2ConfigLoc*
loc_config(int id)
{
    struct RSCache_Dat2ConfigLoc* config;
    /* From here `loc_id` is the SLOT: every table it indexes is by slot, and
     * the CLOCK ring holds slots. */
    int const loc_id = loc_config_slot(id);

    if( loc_id < 0 )
        return NULL;
    config = g_loc_configs[loc_id];
    if( !config )
    {
        if( g_loc_raw_size[loc_id] <= 0 )
            return NULL;
        config = RSCache_Dat2ConfigLocNewDecodeProfile(
            &g_loc_profile,
            (char*)(g_loc_raw + g_loc_raw_offset[loc_id]),
            g_loc_raw_size[loc_id]);
        if( !config )
            return NULL;
        loc_config_cache_admit(loc_id);
        g_loc_configs[loc_id] = config;
    }
    g_loc_ref[loc_id] = 1;
    return config;
}

/*
 * A FRESH decode of `loc_id`'s client record -- the bytes the client codec
 * reads -- for a reader outside the scene (the in-process script runner builds
 * its bots' collision from it, as a client builds its own from the cache). The
 * caller owns the result (RSCache_Dat2ConfigLocFree). NULL when the id has no
 * record.
 */
struct RSCache_Dat2ConfigLoc*
ToriRSServer_SceneLocConfigDecode(int loc_id)
{
    int slot = loc_config_slot(loc_id);

    if( !g_loc_raw || slot < 0 || g_loc_raw_size[slot] <= 0 )
        return NULL;
    return RSCache_Dat2ConfigLocNewDecodeProfile(
        &g_loc_profile, (char*)(g_loc_raw + g_loc_raw_offset[slot]), g_loc_raw_size[slot]);
}

/* ------------------------------------------------------------------ */
/* Authored loc ops (rank 1)                                           */
/* ------------------------------------------------------------------ */

/*
 * A `.loc` block's `op1=`..`op5=`, pushed in by the content loader.
 *
 * Pushed rather than pulled, which is the whole design of it. The obvious shape
 * — `ToriRSServer_SceneLocOp` calling `ToriRSServer_ContentLoc` and reading the def —
 * points this file at the content tree, and this file is deliberately the half
 * that knows nothing about one: `collision_doors_test` links `torirs_server_scene.c`
 * against the cache alone and would stop linking. So content *tells* the scene,
 * the same way it tells `ToriRSServer_LocInfoParamOverlay` about a param and
 * `ToriRSServer_ObjInfoCategoryOverlay` about a category, and a binary with no
 * content simply has no overlays and reads rank 0 — which is the right answer
 * for one, not a degraded one.
 *
 * Keyed by loc id and sparse: sixteen trees and a handful of rock families is
 * the whole of it today, so a linear scan over a growable array beats indexing
 * 62,194 loc ids five pointers wide.
 */
struct LocOpOverlay
{
    int loc_id;
    char* ops[5];
};

static struct LocOpOverlay* g_loc_op_overlays;
static int g_loc_op_overlay_count;
static int g_loc_op_overlay_capacity;

static struct LocOpOverlay*
loc_op_overlay(int loc_id)
{
    for( int i = 0; i < g_loc_op_overlay_count; i++ )
    {
        if( g_loc_op_overlays[i].loc_id == loc_id )
            return &g_loc_op_overlays[i];
    }
    return NULL;
}

void
ToriRSServer_SceneLocOpOverlay(
    int loc_id,
    int op_num,
    const char* text)
{
    struct LocOpOverlay* entry;

    assert(text);
    assert(loc_id >= 0);
    assert(op_num >= 1);
    assert(op_num <= 5);

    entry = loc_op_overlay(loc_id);
    if( !entry )
    {
        if( g_loc_op_overlay_count == g_loc_op_overlay_capacity )
        {
            int capacity = g_loc_op_overlay_capacity ? g_loc_op_overlay_capacity * 2 : 32;
            struct LocOpOverlay* grown = (struct LocOpOverlay*)ToriMem_Realloc(
                ToriMem_ServerContent(), g_loc_op_overlays, (size_t)capacity * sizeof(*grown));

            assert(grown);
            g_loc_op_overlays = grown;
            g_loc_op_overlay_capacity = capacity;
        }
        entry = &g_loc_op_overlays[g_loc_op_overlay_count++];
        memset(entry, 0, sizeof(*entry));
        entry->loc_id = loc_id;
    }
    /* Last statement wins, so a later block can restate an earlier one's op. */
    ToriMem_Free(ToriMem_ServerContent(), entry->ops[op_num - 1]);
    entry->ops[op_num - 1] = ToriMem_Strdup(ToriMem_ServerContent(), text);
    assert(entry->ops[op_num - 1]);
}

void
ToriRSServer_SceneLocOpOverlayClear(
    int loc_id,
    int op_num)
{
    struct LocOpOverlay* entry;

    assert(loc_id >= 0);
    assert(op_num >= 1);
    assert(op_num <= 5);

    entry = loc_op_overlay(loc_id);
    if( !entry )
        return;
    ToriMem_Free(ToriMem_ServerContent(), entry->ops[op_num - 1]);
    entry->ops[op_num - 1] = NULL;
}

void
ToriRSServer_SceneLocOpOverlayReset(void)
{
    for( int i = 0; i < g_loc_op_overlay_count; i++ )
    {
        for( int op = 0; op < 5; op++ )
            ToriMem_Free(ToriMem_ServerContent(), g_loc_op_overlays[i].ops[op]);
    }
    ToriMem_Free(ToriMem_ServerContent(), g_loc_op_overlays);
    g_loc_op_overlays = NULL;
    g_loc_op_overlay_count = 0;
    g_loc_op_overlay_capacity = 0;
}

int
ToriRSServer_SceneLocOpOverlayCount(void)
{
    return g_loc_op_overlay_count;
}

static void
free_loc_configs(void)
{
    for( int i = 0; i < g_loc_config_count; i++ )
    {
        if( g_loc_configs[i] )
            RSCache_Dat2ConfigLocFree(g_loc_configs[i]);
    }
    ToriMem_Free(ToriMem_ServerContent(), g_loc_configs);
    g_loc_configs = NULL;
    g_loc_config_count = 0;
    memset(&g_loc_config_slots, 0, sizeof(g_loc_config_slots));
    ToriMem_Free(ToriMem_ServerContent(), g_loc_raw);
    g_loc_raw = NULL;
    ToriMem_Free(ToriMem_ServerContent(), g_loc_raw_offset);
    g_loc_raw_offset = NULL;
    ToriMem_Free(ToriMem_ServerContent(), g_loc_raw_size);
    g_loc_raw_size = NULL;
    ToriMem_Free(ToriMem_ServerContent(), g_loc_ref);
    g_loc_ref = NULL;
    for( int i = 0; i < LOC_CONFIG_CACHE_CAP; i++ )
        g_loc_clock_slots[i] = -1;
    g_loc_clock_cursor = 0;
}

void
ToriRSServer_SceneLocConfigsFree(void)
{
    free_loc_configs();
}

/*
 * Every loc config the scene decodes, from the server pack's client records (the
 * merged tree). Once per process: loc configs are not window state. The scene's
 * map squares still come from the cache directory -- they are world data, not
 * config records.
 */
int
ToriRSServer_SceneLocConfigsLoad(struct RSCache_ServerPack* pack)
{
    struct ToriRSServerKindRecords records;
    int count;

    assert(pack);
    if( g_loc_configs )
        return g_loc_config_count;
    if( !ToriRSServer_ServPackKindLoad(pack, RSCACHE_DAT2_CONFIG_KIND_LOCS, &records) )
        return -1;
    count = ToriRSServer_SceneLocConfigsLoadRecords(&records);
    ToriRSServer_ServPackKindFree(&records);
    return count;
}

const struct ToriRSServerIdSlots*
ToriRSServer_SceneLocConfigSlots(void)
{
    return &g_loc_config_slots;
}

int
ToriRSServer_SceneLocConfigsLoadRecords(const struct ToriRSServerKindRecords* records_in)
{
    struct ToriRSServerKindRecords records;
    struct RSCache profile = ToriRSServer_PackProfile();

    assert(records_in);
    records = *records_in;
    if( g_loc_configs )
        return g_loc_config_count;

    ToriRSServer_IdSlotsDense(records.ids, records.count, &g_loc_config_slots);
    g_loc_config_count = ToriRSServer_IdSlotsUsed(&g_loc_config_slots);
    g_loc_configs = ToriMem_Calloc(
        ToriMem_ServerContent(),
        (size_t)(g_loc_config_count > 0 ? g_loc_config_count : 1),
        sizeof(*g_loc_configs));
    assert(g_loc_configs);

    /* Keep the raw bytes, not the decoded structs — loc_config() decodes on
     * demand into the CLOCK-bounded cache. One arena rather than a block per
     * file: 62,400 separate mallocs is a megabyte of allocator headers. */
    {
        size_t total = 0;
        size_t cursor = 0;

        for( int i = 0; i < records.count; i++ )
            total += (size_t)records.sizes[i];
        g_loc_raw = ToriMem_Alloc(ToriMem_ServerContent(), total > 0 ? total : 1);
        assert(g_loc_raw);
        g_loc_raw_offset = ToriMem_Calloc(
            ToriMem_ServerContent(), (size_t)g_loc_config_count + 1, sizeof(*g_loc_raw_offset));
        assert(g_loc_raw_offset);
        g_loc_raw_size = ToriMem_Calloc(
            ToriMem_ServerContent(), (size_t)g_loc_config_count + 1, sizeof(*g_loc_raw_size));
        assert(g_loc_raw_size);
        g_loc_ref = ToriMem_Calloc(
            ToriMem_ServerContent(), (size_t)g_loc_config_count + 1, sizeof(*g_loc_ref));
        assert(g_loc_ref);

        for( int i = 0; i < records.count; i++ )
        {
            int id = records.ids[i];

            if( records.sizes[i] == 0 )
                continue;
            memcpy(g_loc_raw + cursor, records.files[i], (size_t)records.sizes[i]);
            g_loc_raw_offset[ToriRSServer_IdSlot(&g_loc_config_slots, id)] = (uint32_t)cursor;
            g_loc_raw_size[ToriRSServer_IdSlot(&g_loc_config_slots, id)] = (int)records.sizes[i];
            cursor += (size_t)records.sizes[i];
        }
    }

    g_loc_profile = profile;
    for( int i = 0; i < LOC_CONFIG_CACHE_CAP; i++ )
        g_loc_clock_slots[i] = -1;
    g_loc_clock_cursor = 0;
    return g_loc_config_count;
}

const char*
ToriRSServer_SceneLocOp(
    int loc_id,
    int op_num)
{
    const struct LocOpOverlay* overlay;
    const struct RSCache_Dat2ConfigLoc* config;

    if( op_num < 1 || op_num > 5 )
        return NULL;

    /*
     * Rank 1 over rank 0 — the same merge `ToriRSServer_LocCategory` applies one
     * field over, and for the same reason: the cache states what the *client*
     * offers, and a server op the client must not offer has nowhere else to live.
     * `op3=hidden` in a `.loc` block is the whole point, and until this read
     * existed a skilling script could not resume on a hidden op, because the op
     * it named was empty here and `p_oploc` returns silently on an empty op.
     *
     * Ungated on the cache record existing: a loc the overlay names and the cache
     * does not is still a loc, and answering NULL for it would put an authored op
     * back out of reach for exactly the records that need one most.
     */
    overlay = loc_op_overlay(loc_id);
    if( overlay && overlay->ops[op_num - 1] )
    {
        /* The overlay is the merged record, so a slot the cache spells
         * `Hidden` arrives here in the cache's spelling: one spelling out. */
        if( strcasecmp(overlay->ops[op_num - 1], "hidden") == 0 )
            return "hidden";
        return overlay->ops[op_num - 1];
    }

    config = loc_config(loc_id);
    if( !config )
        return NULL;
    /*
     * The cache's own `Hidden` serves the same as a server line's `hidden`.
     * The decoder holds a stated "Hidden" (any case) as no action, exactly as
     * the client does, and keeps the spelling aside in `hidden_actions`;
     * reading only `actions` answered "no op" for it, so a skilling script
     * could resume on the hidden op only if a server section restated
     * `op3=hidden` -- a client-read key the server then disagreed with the
     * cache on (`Hidden` vs `hidden`). One spelling out, whichever the record
     * used, so the OPLOC refusal and `p_oploc` see one answer.
     */
    if( !config->actions[op_num - 1] && config->hidden_actions[op_num - 1] )
        return "hidden";
    return config->actions[op_num - 1];
}

int
ToriRSServer_LocResolveTransform(
    struct ToriRSServerPlayer* player,
    int base_loc_id)
{
    const struct RSCache_Dat2ConfigLoc* cfg;
    int index = -1;
    int last;

    assert(player);
    cfg = loc_config(base_loc_id);
    if( !cfg || cfg->transform_count <= 0 || !cfg->transforms )
        return base_loc_id;

    if( cfg->transform_varbit != -1 )
        index = ToriRSServer_VarbitGet(player, cfg->transform_varbit);
    else if( cfg->transform_varp != -1 )
    {
        if( ToriRSServer_VarpSlot(cfg->transform_varp) >= 0 )
            index = (int)ToriRSServer_Varp(player, cfg->transform_varp);
    }

    /* Same rule as VarPManager_ResolveTransform / OpenRS2 getMultiLoc: a valid
     * in-range non-hide slot wins; otherwise the last entry (often -1). */
    if( index >= 0 && index < cfg->transform_count - 1 && cfg->transforms[index] != -1 )
        return cfg->transforms[index];

    last = cfg->transforms[cfg->transform_count - 1];
    return last;
}

/* ------------------------------------------------------------------ */
/* Building collision                                                  */
/* ------------------------------------------------------------------ */

static void apply_terrain_column(int scene_x, int scene_z);
static void restamp_after_removal(const struct ToriRSServerSceneLoc* removed);

/*
 * Which collision primitive a loc contributes, by shape. Mirrors
 * src/engine/world_builder/world_collision.u.c — the client's own switch — and
 * has to keep mirroring it: the whole value of this file is that both ends
 * block the same tiles.
 *
 * LINK_BELOW is not this function's business any more: `loc->level` is the
 * level the loc is *walked from*, shifted once by `record_loc_at` where the
 * map square is read (LostCity GameMap.loadLocations `actualLevel`), and a
 * `loc_add` names that same level because it comes from a content coord. This
 * used to shift again here, which meant a runtime loc on a bridge deck asked
 * for collision level -1 and got none at all. See docs/archive/2026-08/COLLISION_MAP.md.
 */
static void
apply_loc_collision(
    struct ToriRSServerSceneLoc* loc,
    int add)
{
    const struct RSCache_Dat2ConfigLoc* config = loc_config(loc->loc_id);
    struct CollisionMap* map;
    enum CollisionLocAngle angle;
    int blockwalk;
    int blockrange;
    int scene_x, scene_z;

    if( !config || loc->level < 0 || loc->level >= SCENE_LEVELS )
        return;

    scene_x = loc->x - g_base_x;
    scene_z = loc->z - g_base_z;
    if( scene_x < 0 || scene_x >= SCENE_TILES || scene_z < 0 || scene_z >= SCENE_TILES )
        return;

    map = g_collision[loc->level];
    if( !map )
        return;

    angle = (enum CollisionLocAngle)(loc->angle & 3);
    /*
     * The SERVER's collision reads what the loc DECLARED. `breakroutefinding`
     * (opcode 74) zeroes blockwalk/blockrange for the client's route finder
     * only -- a loc so marked is a wall the server enforces and the client
     * walks through (inviswall_serverside; the Chambers' abyss floors, which
     * keep a raider 7 tiles off Vespula's portal: wiki "The portal is seven
     * tiles away from the accessible area"). Reading the collapsed pair let a
     * raider walk the abyss to the portal (docs/minigames/cox/rooms/
     * vespula_spec.md A28).
     */
    blockwalk = config->declared_blocks_walk;
    blockrange = config->declared_blocks_projectiles ? 1 : 0;

    /* Loc mutations stamp both domains; entity occupancy never reaches boats. */
    for( int domain = 0; domain < 2; domain++ )
    {
        map = domain ? g_boat_collision[loc->level] : g_collision[loc->level];
        assert(map);
        switch( loc->shape )
        {
        case RSCACHE_LOC_SHAPE_FLOOR_DECORATION:
            /* Interact type 1. The 2004 reference also asks for active; the
             * Old School client does not (deob class85.method6698). The
             * era's ground_decor_blocks_inactive says which, the field the
             * client's world_collision.u.c reads, so the two maps agree. */
            if( blockwalk == 1 &&
                (config->is_interactive || ToriRSServer_SceneFeatures()->ground_decor_blocks_inactive) )
            {
                if( add )
                    collision_map_add_floor(map, scene_x, scene_z);
                else
                    collision_map_del_floor(map, scene_x, scene_z);
            }
            break;
        case RSCACHE_LOC_SHAPE_WALL_SINGLE_SIDE:
        case RSCACHE_LOC_SHAPE_WALL_TRI_CORNER:
        case RSCACHE_LOC_SHAPE_WALL_TWO_SIDES:
        case RSCACHE_LOC_SHAPE_WALL_RECT_CORNER:
            if( blockwalk != 0 )
            {
                if( add )
                    collision_map_add_wall(map, scene_x, scene_z, loc->shape, angle, blockrange);
                else
                    collision_map_del_wall(map, scene_x, scene_z, loc->shape, angle, blockrange);
            }
            break;
        case RSCACHE_LOC_SHAPE_WALL_DIAGONAL:
        case RSCACHE_LOC_SHAPE_SCENERY:
        case RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL:
        case RSCACHE_LOC_SHAPE_ROOF_SLOPED:
        case RSCACHE_LOC_SHAPE_ROOF_SLOPED_OUTER_CORNER:
        case RSCACHE_LOC_SHAPE_ROOF_SLOPED_INNER_CORNER:
        case RSCACHE_LOC_SHAPE_ROOF_SLOPED_HARD_INNER_CORNER:
        case RSCACHE_LOC_SHAPE_ROOF_SLOPED_HARD_OUTER_CORNER:
        case RSCACHE_LOC_SHAPE_ROOF_FLAT:
        case RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG:
        case RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG_OUTER_CORNER:
        case RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG_INNER_CORNER:
        case RSCACHE_LOC_SHAPE_ROOF_SLOPED_OVERHANG_HARD_OUTER_CORNER:
            if( blockwalk != 0 )
            {
                /*
                 * The UN-rotated extents, deliberately.
                 *
                 * `collision_map_loc_apply` (collision_map.c:120-125) already swaps
                 * size_x/size_z itself for COLL_ANGLE_NORTH (1) and _SOUTH (3) —
                 * which is exactly `angle & 1`. `record_loc` pre-rotates into
                 * `loc->size_x`/`loc->size_z` for the same angles, so passing those
                 * applied the swap twice and it cancelled: every non-square loc at
                 * angle 1 or 3 (rotated tables, benches, 1x2 stairs, stalls) blocked
                 * its un-rotated rectangle, i.e. the wrong tiles.
                 *
                 * Do NOT "fix" this by removing the pre-rotation in `record_loc` —
                 * `ToriRSServer_SceneFindLoc` and `interaction_target` both need the
                 * rotated footprint. The two consumers want different things and
                 * this is the one that wants the raw config.
                 */
                if( add )
                    collision_map_add_loc(map, scene_x, scene_z, config->size_x, config->size_z,
                                          angle, blockrange);
                else
                    collision_map_del_loc(map, scene_x, scene_z, config->size_x, config->size_z,
                                          angle, blockrange);
            }
            break;
        default:
            /* Wall decorations (4..8) are ornaments hung on a wall that already
             * blocks. They contribute nothing, which is not the same as being
             * unhandled — hence the explicit case rather than a silent fallthrough.
             */
            break;
        }
    }

    /* A removal takes the bits it shares with whatever else is still standing.
     * Put those back — see restamp_after_removal. */
    if( !add )
        restamp_after_removal(loc);
}

/*
 * The tiles a loc's collision stamp can reach, in absolute coordinates and
 * inclusive: its footprint, plus one tile of margin because a wall stamps the
 * complementary bit onto the neighbour across its edge.
 */
static void
loc_stamp_box(
    const struct ToriRSServerSceneLoc* loc,
    int* x0,
    int* z0,
    int* x1,
    int* z1)
{
    int w = loc->size_x > 0 ? loc->size_x : 1;
    int h = loc->size_z > 0 ? loc->size_z : 1;

    *x0 = loc->x - 1;
    *z0 = loc->z - 1;
    *x1 = loc->x + w;
    *z1 = loc->z + h;
}

/*
 * Collision is a function of the loc set, not a running total.
 *
 * `collision_map_del_wall` / `del_loc` / `del_floor` clear their bits
 * unconditionally — that is the reference's own primitive — and two things
 * routinely share a bit. A wall on the east edge of (x,z) and a wall on the
 * west edge of (x+1,z) are the *same edge*, so they stamp the same two flags;
 * a ground-decor loc's FLOOR is the same bit the map square's own Block
 * setting stamps; and a door that swings flush against a wall lands on the
 * very tile that wall already covers. Clearing one used to take the other with
 * it and nothing put it back, so the hole was permanent.
 *
 * Measured over every map square in cache.osrs239: 75 of the game's doors
 * punched a hole in a neighbouring wall the first time they were opened and
 * closed again, making 44 wall edges walkable that are not. `test-collision-doors`
 * is the regression.
 *
 * So a removal is "clear, then put back everything else that is still there":
 * the map square's terrain for the tiles the stamp could have touched, and
 * every other active loc whose own stamp reaches them. Adds are ORs, so
 * re-stamping more than strictly necessary costs time and nothing else.
 */
static void
restamp_after_removal(const struct ToriRSServerSceneLoc* removed)
{
    int x0, z0, x1, z1;

    if( g_base_x < 0 )
        return;
    loc_stamp_box(removed, &x0, &z0, &x1, &z1);

    for( int x = x0; x <= x1; x++ )
    {
        for( int z = z0; z <= z1; z++ )
        {
            int scene_x = x - g_base_x;
            int scene_z = z - g_base_z;

            if( scene_x < 0 || scene_x >= SCENE_TILES || scene_z < 0 ||
                scene_z >= SCENE_TILES )
                continue;
            apply_terrain_column(scene_x, scene_z);
        }
    }

    for( int i = 0; i < g_loc_count; i++ )
    {
        struct ToriRSServerSceneLoc* other = &g_locs[i];
        int ox0, oz0, ox1, oz1;

        /* A covered square loc has no collision while its cover stands
         * (scene_cover_static); re-stamping it here would wall the tile again. */
        if( other == removed || !other->active || other->covered )
            continue;
        loc_stamp_box(other, &ox0, &oz0, &ox1, &oz1);
        if( ox1 < x0 || ox0 > x1 || oz1 < z0 || oz0 > z1 )
            continue;
        apply_loc_collision(other, 1);
    }
}

/*
 * Record one loc at an absolute tile.
 *
 * The tile, level and angle are arguments rather than read off `map_loc`
 * because the instanced build passes a *transformed* placement: the same cache
 * record lands on a different tile, on a different plane, turned by the zone's
 * rotation. The cache path passes the record's own values.
 *
 * The level the record carries is the *cache* level, and a bridge deck is
 * authored one level above the level it is walked from. LostCity's
 * `GameMap.loadLocations` resolves that once, at read time, and hands
 * `actualLevel` to both the collision stamp and `Zone.addStaticLoc` — so a
 * player standing on a bridge is on the same plane as the locs he can see and
 * click, and content addressing them with a plain coord finds them. This
 * server only shifted the collision stamp, which left every bridged loc a
 * plane above every lookup that could reach it: `ToriRSServer_SceneFindLoc` (the
 * click), `loc_find` (content), and the ZoneMap the wire is built from. The
 * Dragonkin coffer is the case that surfaced it — `~rs2012_qbd_prepare_coffer`
 * found nothing on the player's level and added a *second* coffer beside the
 * one the map had already placed.
 */
static void
record_loc_at(
    const struct RSCache_MapLoc* map_loc,
    int abs_x,
    int abs_z,
    int level,
    int angle)
{
    const struct RSCache_Dat2ConfigLoc* config = loc_config(map_loc->loc_id);
    struct ToriRSServerSceneLoc* loc;

    if( !config )
        return;
    /* The area being built: a square build reads the locs of the squares
     * around it too, so the ones whose footprint reaches in are stamped. */
    if( !area_contains(abs_x, abs_z) )
        return;

    if( g_link_below[abs_x - g_base_x][abs_z - g_base_z] )
        level--;
    if( level < 0 )
        return;

    if( g_loc_count == g_loc_capacity )
    {
        int capacity = g_loc_capacity ? g_loc_capacity * 2 : 1024;
        struct ToriRSServerSceneLoc* grown =
            ToriMem_Realloc(ToriMem_ServerWorld(), g_locs, (size_t)capacity * sizeof(*grown));

        assert(grown);
        g_locs = grown;
        g_loc_capacity = capacity;
    }

    loc = &g_locs[g_loc_count++];
    loc->loc_id = map_loc->loc_id;
    loc->shape = map_loc->shape_select;
    loc->angle = angle & 3;
    loc->x = abs_x;
    loc->z = abs_z;
    loc->level = level;
    /* Rotated footprint. An odd angle turns the loc a quarter turn, which
     * swaps its extents; getting this wrong is silent for every square loc and
     * wrong for every other one. */
    if( (loc->angle & 1) != 0 )
    {
        loc->size_x = config->size_z;
        loc->size_z = config->size_x;
    }
    else
    {
        loc->size_x = config->size_x;
        loc->size_z = config->size_z;
    }
    loc->active = 1;
    /* From the map square, which is what makes its slot a tombstone rather than
     * reusable once something removes it — see ToriRSServer_SceneAddLoc. */
    loc->is_static = 1;
    loc->covered = 0;
    loc->cache_loc_id = loc->loc_id;
    loc->cache_angle = loc->angle;
    /* The map square carries no menu of its own: what this loc offers is what
     * its loctype offers. */
    ToriRSServer_LocOpsDefault(&loc->ops);

    apply_loc_collision(loc, 1);
}

static void
record_loc(
    const struct RSCache_MapLoc* map_loc,
    int map_x,
    int map_z)
{
    record_loc_at(map_loc, map_x * 64 + map_loc->chunk_pos_x,
                  map_z * 64 + map_loc->chunk_pos_z, map_loc->chunk_pos_level,
                  map_loc->orientation);
}

/*
 * Gather a map square's tile settings into the scene's settings buffer.
 *
 * Gathering and *applying* are two passes rather than one, which they were until
 * map instances existed. The reason is LINK_BELOW: it is a property of the
 * column, read at level 1 and applied to every level of that column. In a
 * cache-built scene a column never crosses a map square, so reading it while
 * walking one square was safe. In an *instanced* scene each plane of a
 * destination zone has its own source descriptor, so the four levels of one
 * column can come from four different places and the column is not complete
 * until every plane has been copied. Splitting the passes is what lets both
 * builds share one copy of the rules below.
 */
/* The revision-239 cache's ocean overlay families, not player BLOCK flags.
 * Map overlay IDs are one-based; the cache's overlay records 441..624 are
 * the sea textures. The transparent middle record of each triplet is an
 * underlay companion, not proof of water. Partial shore tiles also refuse a
 * hull. See docs/archive/2026-09/sailing_collision.md for cache evidence and fixture coords.
 *
 * Two kinds of sea, because the walk rule differs (the boat rule does not):
 *
 * TERRAIN_OCEAN_SEA blocks walking even where the cache omits BLOCK -- open
 * sea carries no BLOCK, and nothing else stops a player walking onto it.
 *
 * TERRAIN_OCEAN_WADE is the Penguin Agility Course's wading water, map
 * overlay 537 (config overlay_536, texture 160). It is in the sea family,
 * but in the whole revision-239 cache it appears only in m41_63, on 271
 * level-0 tiles (2626..2651 x 4048..4066), and there the cache sets BLOCK
 * tile by tile: the corridor the player wades through (2628..2634 x
 * 4054..4055 and the crushers' squares) is clear, the ice around it is
 * BLOCK. The wiki puts the Crushers (npc 856-859, 2629..2634 x 4053..4056)
 * and the climbed first stepping stone in that water ("Climb down the steps
 * and into the water. Avoid the moving ice in the water. Climb the stepping
 * stone at the end." -- Cold War/Quick guide), so the cache's own BLOCK is
 * the walk rule there, as it is on land. The boat domain still reads it as
 * sea, so no hull's world changes. */
enum TerrainOceanKind
{
    TERRAIN_OCEAN_NONE = 0,
    TERRAIN_OCEAN_SEA = 1,
    TERRAIN_OCEAN_WADE = 2,
};

#define TERRAIN_OVERLAY_PENGUIN_COURSE_WADE 537

static enum TerrainOceanKind
terrain_ocean_kind(const struct RSCache_MapFloor* tile, int source_level)
{
    int overlay;

    assert(tile);
    overlay = tile->overlay_id;
    if( ToriRSServer_CacheRevision() < 239 || source_level != 0 || tile->shape != 0 ||
        overlay < 442 || overlay > 625 || (overlay - 442) % 3 == 1 )
        return TERRAIN_OCEAN_NONE;
    if( overlay == TERRAIN_OVERLAY_PENGUIN_COURSE_WADE )
        return TERRAIN_OCEAN_WADE;
    return TERRAIN_OCEAN_SEA;
}

static void
gather_terrain_square(
    const struct RSCache_MapTerrain* terrain,
    int map_x,
    int map_z)
{
    for( int local_x = 0; local_x < 64; local_x++ )
    {
        for( int local_z = 0; local_z < 64; local_z++ )
        {
            int scene_x = map_x * 64 + local_x - g_base_x;
            int scene_z = map_z * 64 + local_z - g_base_z;

            if( scene_x < 0 || scene_x >= SCENE_TILES || scene_z < 0 ||
                scene_z >= SCENE_TILES )
                continue;

            for( int level = 0; level < SCENE_LEVELS; level++ )
            {
                const struct RSCache_MapFloor* tile =
                    &terrain->tiles_xyz[RSCACHE_MAP_TILE_COORD(local_x, local_z, level)];
                g_settings[level][scene_x][scene_z] = tile->settings;
                g_ocean[level][scene_x][scene_z] = (uint8_t)terrain_ocean_kind(tile, level);
            }
        }
    }
}

/*
 * Terrain: a tile whose settings carry BLOCK is not walkable.
 *
 * LINK_BELOW uses Client-TS / LostCity place-time trueLevel-- (stamp onto the
 * playable collision level). Loc collision does the same shift in
 * apply_loc_collision. A post-hoc whole-word column overwrite used to split
 * dual-tile wall stamps — docs/archive/2026-08/COLLISION_MAP.md.
 *
 * Roof bits stay on the raw cache level (LostCity changeRoofCollision).
 */
/* One column's terrain rules, so a runtime restamp can redo a handful of tiles
 * without walking the scene. `g_link_below` must already be filled — it is a
 * property of the whole column and the build pass above owns it. */
static void
apply_terrain_column(
    int scene_x,
    int scene_z)
{
    int link_below = g_link_below[scene_x][scene_z];

    for( int level = 0; level < SCENE_LEVELS; level++ )
    {
        uint8_t settings = g_settings[level][scene_x][scene_z];
        int true_level = level;

        if( g_deck_padding[scene_x][scene_z] )
            collision_map_add_floor(g_collision[level], scene_x, scene_z);

        /* Unknown, inland, partial shore and empty upper planes all block
         * boats. Ocean itself blocks walking even where the cache omits BLOCK.
         * Player bridge shifts still apply: water below a raised pier must not
         * replace the pier's walkable deck with blocked floor.
         *
         * A ROOFED sea tile is not open ocean: it is the inside of something
         * standing in the water, and the cache left it walkable on purpose.
         * The Ghosts Ahoy wreck's lower hull (3613..3621,3542..3544,0: jm2
         * `o507;0;0 f4`, REMOVE_ROOF and no BLOCK) is flooded floor under a
         * deck; blocking it walled the player in on the chest square, and the
         * lobster and both chests answered "I can't reach that!" (seam20
         * wreck_lower_hull_reach). The reference stamps FLOOR from BLOCK alone
         * (LostCity GameMap.ts:225); the ocean rule is this port's own, for
         * open sea that carries no BLOCK, and open sea is never roofed. The
         * boat domain above is unchanged: a hull still sails the tile.
         *
         * Wading water (TERRAIN_OCEAN_WADE, the Penguin Agility Course) is
         * walked by the cache's own BLOCK, like land; see terrain_ocean_kind. */
        int ocean_blocks_walk = g_ocean[level][scene_x][scene_z] == TERRAIN_OCEAN_SEA &&
                                (settings & RSCACHE_FLOFLAG_REMOVE_ROOF) == 0;

        if( level != 0 || !g_ocean[level][scene_x][scene_z] )
            collision_map_add_floor(g_boat_collision[level], scene_x, scene_z);
        if( (settings & RSCACHE_FLOFLAG_BLOCK) != 0 || ocean_blocks_walk )
        {
            if( link_below )
                true_level--;
            if( true_level >= 0 && true_level < SCENE_LEVELS && g_collision[true_level] )
                collision_map_add_floor(g_collision[true_level], scene_x, scene_z);
        }

        /* Roofed-ness, which is what moverestrict=indoors/outdoors reads.
         * REMOVE_ROOF marks the tiles the client hides roofs over, i.e. the
         * ones that are indoors, and it is the same bit the reference stamps
         * ROOF from (LostCity GameMap). Raw cache level, no bridge shift. */
        if( (settings & RSCACHE_FLOFLAG_REMOVE_ROOF) != 0 && g_collision[level] )
            collision_map_change_roof(g_collision[level], scene_x, scene_z, 1);
    }
}

static void
apply_terrain_rules(void)
{
    for( int scene_x = 0; scene_x < SCENE_TILES; scene_x++ )
        for( int scene_z = 0; scene_z < SCENE_TILES; scene_z++ )
            if( (g_settings[1][scene_x][scene_z] & RSCACHE_FLOFLAG_LINK_BELOW) != 0 )
                g_link_below[scene_x][scene_z] = 1;

    /* LINK_BELOW for the whole scene first: the shift below reads it, and a
     * column is not complete until every plane has been gathered. */
    for( int scene_x = 0; scene_x < SCENE_TILES; scene_x++ )
        for( int scene_z = 0; scene_z < SCENE_TILES; scene_z++ )
            apply_terrain_column(scene_x, scene_z);
}

/*
 * Formerly a whole-flag-word column overwrite. Loc/terrain collision now use
 * place-time LinkBelow shift; this remains so build's call site is stable.
 */
static void
apply_bridges(void)
{
}

/* TEMPORARY DEBUG: raw tile settings + link_below, for the ToB map survey. */
int
ToriRSServer_SceneDebugSettings(int level, int x, int z)
{
    int sx = x - g_base_x;
    int sz = z - g_base_z;

    if( sx < 0 || sx >= SCENE_TILES || sz < 0 || sz >= SCENE_TILES )
        return -1;
    if( level < 0 || level >= SCENE_LEVELS )
        return -1;
    return g_settings[level][sx][sz] | (g_link_below[sx][sz] ? 0x100 : 0);
}

/* ------------------------------------------------------------------ */
/* Build                                                               */
/* ------------------------------------------------------------------ */

/*
 * Everything both builds do before they diverge: throw the old scene away, set
 * the origin, allocate collision. The squares are read from the server's own
 * cache handle (struct ToriRSServer.cache), opened once for its lifetime; the
 * map keys beside it were loaded with it. This used to open the whole cache
 * directory, decode every reference table and reread xteas.json for each
 * square: ~20 ms an open, 25 of them for one login's view.
 */
static void
scene_build_begin(
    int zone_x,
    int zone_z)
{
    /* The scratch area is rebuilt; the store and the shared loc configs stay
     * exactly as they are. */
    scene_area_ensure();
    g_area->loc_count = 0;

    g_base_x = (zone_x - 6) * 8;
    g_base_z = (zone_z - 6) * 8;

    for( int level = 0; level < SCENE_LEVELS; level++ )
    {
        collision_map_reset(g_collision[level]);
        collision_map_reset(g_boat_collision[level]);
        collision_map_set_route_window(g_collision[level],
                                       ToriRSServer_SceneFeatures()->route_window_tiles);
    }
    memset(g_link_below, 0, sizeof(g_link_below));
    memset(g_settings, 0, sizeof(g_settings));
    memset(g_deck_padding, 0, sizeof(g_deck_padding));
    memset(g_ocean, 0, sizeof(g_ocean));

    /* Loc configs are loaded once at boot from the server pack
     * (ToriRSServer_SceneLocConfigsLoad) and shared by every window. */
    assert(g_loc_configs);
}

static void
area_build_cache(
    struct RSCache_Dat2Disk* disk,
    int zone_x,
    int zone_z)
{
    int square_x0, square_x1, square_z0, square_z1;
    int locs_before;

    assert(disk);
    scene_build_begin(zone_x, zone_z);

    square_x0 = g_base_x >> 6;
    square_x1 = (g_base_x + SCENE_TILES - 1) >> 6;
    square_z0 = g_base_z >> 6;
    square_z1 = (g_base_z + SCENE_TILES - 1) >> 6;

    for( int map_x = square_x0; map_x <= square_x1; map_x++ )
    {
        for( int map_z = square_z0; map_z <= square_z1; map_z++ )
        {
            struct RSCache_MapTerrain* terrain =
                RSCache_PorcelainMapTerrainNewFromCache(disk, map_x, map_z);

            if( !terrain )
                continue;
            gather_terrain_square(terrain, map_x, map_z);
            RSCache_MapTerrainFree(terrain);
        }
    }
    apply_terrain_rules();

    /* Locs after every column's terrain, because apply_loc_collision reads
     * g_link_below to decide which collision level a loc lands on. */
    for( int map_x = square_x0; map_x <= square_x1; map_x++ )
    {
        for( int map_z = square_z0; map_z <= square_z1; map_z++ )
        {
            struct RSCache_MapLocs* locs = RSCache_PorcelainMapLocsNewFromCache(disk, map_x, map_z);

            if( !locs )
                continue;
            for( int i = 0; i < locs->locs_count; i++ )
                record_loc(&locs->locs[i], map_x, map_z);
            RSCache_MapLocsFree(locs);
        }
    }

    apply_bridges();

    locs_before = g_loc_count;
    if( getenv("TORIRSSERVER_VERBOSE") )
        fprintf(stderr, "torirsserver: square area built at zone %d,%d (base %d,%d — %d locs)\n",
                zone_x, zone_z, g_base_x, g_base_z, locs_before);
}

/* ------------------------------------------------------------------ */
/* Instanced build                                                     */
/* ------------------------------------------------------------------ */

/*
 * Copy one source zone's tile settings into one destination zone, turned.
 *
 * Walks the *destination* and asks where each tile came from, which is why this
 * uses `ToriRSServer_MapInstanceRotateToSrc` and the loc pass below uses the other
 * one. Only the settings byte is copied: collision is all the server wants from
 * terrain. Heights, overlays and tile shapes matter to the client and travel
 * over the wire as a descriptor for it to resolve itself.
 */
static void
gather_terrain_zone(
    const struct RSCache_MapTerrain* terrain,
    const struct ToriRSServerMapInstanceZone* zone,
    int dst_level,
    int dst_zone_x,
    int dst_zone_z)
{
    int src_local_zone_x = zone->src_zone_x & 7;
    int src_local_zone_z = zone->src_zone_z & 7;

    for( int dx = 0; dx < 8; dx++ )
    {
        for( int dz = 0; dz < 8; dz++ )
        {
            int scene_x = dst_zone_x * 8 + dx;
            int scene_z = dst_zone_z * 8 + dz;
            int sx;
            int sz;

            if( scene_x < 0 || scene_x >= SCENE_TILES || scene_z < 0 ||
                scene_z >= SCENE_TILES )
                continue;
            ToriRSServer_MapInstanceRotateToSrc(zone->rotation, dx, dz, &sx, &sz);
            const struct RSCache_MapFloor* tile =
                &terrain->tiles_xyz[RSCACHE_MAP_TILE_COORD(src_local_zone_x * 8 + sx,
                                                          src_local_zone_z * 8 + sz,
                                                          zone->src_level)];
            g_settings[dst_level][scene_x][scene_z] = tile->settings;
            g_ocean[dst_level][scene_x][scene_z] =
                (uint8_t)terrain_ocean_kind(tile, zone->src_level);
        }
    }
}

/*
 * Copy one source zone's locs into one destination zone, turned.
 *
 * Walks the source's records — the other direction from the terrain pass — so
 * the transform is `_to_dst`, and it takes the loc's footprint because a
 * quarter-turn moves a multi-tile loc's south-west corner to a different corner
 * of its own rectangle.
 *
 * The loc's angle gains the zone's rotation. That is the whole of "the building
 * is turned": every wall, door and stair inside it turns with it, and a wall
 * whose angle did not follow would end up facing out of the room.
 */
static void
record_locs_zone(
    const struct RSCache_MapLocs* locs,
    const struct ToriRSServerMapInstanceZone* zone,
    int dst_level,
    int dst_zone_x,
    int dst_zone_z)
{
    int src_tile_x0 = (zone->src_zone_x & 7) * 8;
    int src_tile_z0 = (zone->src_zone_z & 7) * 8;

    for( int i = 0; i < locs->locs_count; i++ )
    {
        const struct RSCache_MapLoc* map_loc = &locs->locs[i];
        const struct RSCache_Dat2ConfigLoc* config = loc_config(map_loc->loc_id);
        int sx = map_loc->chunk_pos_x - src_tile_x0;
        int sz = map_loc->chunk_pos_z - src_tile_z0;
        int size_x;
        int size_z;
        int dx;
        int dz;
        int angle;

        if( g_trace_loc && map_loc->loc_id == g_trace_loc && sx >= 0 && sx < 8 && sz >= 0 &&
            sz < 8 )
            fprintf(stderr, "TRACE zone loc=%d cpl=%d srclvl=%d sx=%d sz=%d cfg=%d dst=%d\n",
                    map_loc->loc_id, map_loc->chunk_pos_level, zone->src_level, sx, sz,
                    config != NULL, dst_level);
        if( map_loc->chunk_pos_level != zone->src_level )
            continue;
        if( sx < 0 || sx >= 8 || sz < 0 || sz >= 8 )
            continue;
        if( !config )
            continue;

        /* The footprint as placed, i.e. after the loc's own angle has had its
         * say — the same swap record_loc_at applies. The rotation correction
         * needs the extents that actually run along each axis. */
        if( (map_loc->orientation & 1) != 0 )
        {
            size_x = config->size_z;
            size_z = config->size_x;
        }
        else
        {
            size_x = config->size_x;
            size_z = config->size_z;
        }

        ToriRSServer_MapInstanceRotateToDst(zone->rotation, sx, sz, size_x, size_z, &dx, &dz);
        angle = (map_loc->orientation + zone->rotation) & 3;
        record_loc_at(map_loc, g_base_x + dst_zone_x * 8 + dx,
                      g_base_z + dst_zone_z * 8 + dz, dst_level, angle);
    }
}

/*
 * The distinct source map squares a window references.
 *
 * Both instanced passes are grouped by source square rather than by destination
 * zone: a house is dozens of destination zones pointing at a handful of source
 * squares — often one — and each `RSCache_PorcelainMapTerrainNewFromCache` decrypts and
 * decodes a whole 64x64x4 square. Walking destinations in the obvious order
 * would decode the same square up to 676 times.
 *
 * Returns the count written to `out_x`/`out_z`, capped at `capacity`.
 */
static int
window_source_squares(
    const struct ToriRSServerMapInstanceWindow* window,
    int* out_x,
    int* out_z,
    int capacity)
{
    int count = 0;

    for( int level = 0; level < TORIRSSERVER_MAPINSTANCE_LEVELS; level++ )
    {
        for( int zx = 0; zx < TORIRSSERVER_MAPINSTANCE_SCENE_ZONES; zx++ )
        {
            for( int zz = 0; zz < TORIRSSERVER_MAPINSTANCE_SCENE_ZONES; zz++ )
            {
                const struct ToriRSServerMapInstanceZone* zone = &window->zones[level][zx][zz];
                int map_x;
                int map_z;
                int seen = 0;

                if( !zone->set )
                    continue;
                map_x = zone->src_zone_x >> 3;
                map_z = zone->src_zone_z >> 3;
                for( int i = 0; i < count && !seen; i++ )
                {
                    if( out_x[i] == map_x && out_z[i] == map_z )
                        seen = 1;
                }
                if( seen || count >= capacity )
                    continue;
                out_x[count] = map_x;
                out_z[count] = map_z;
                count++;
            }
        }
    }
    return count;
}

static void
area_build_instance(
    struct RSCache_Dat2Disk* disk,
    int zone_x,
    int zone_z,
    const struct ToriRSServerMapInstanceWindow* window)
{
    /* One per descriptor is the ceiling: every zone could name a different
     * square. In practice this is 1 to 4. */
    int square_x[TORIRSSERVER_MAPINSTANCE_LEVELS * TORIRSSERVER_MAPINSTANCE_SCENE_ZONES *
                 TORIRSSERVER_MAPINSTANCE_SCENE_ZONES];
    int square_z[TORIRSSERVER_MAPINSTANCE_LEVELS * TORIRSSERVER_MAPINSTANCE_SCENE_ZONES *
                 TORIRSSERVER_MAPINSTANCE_SCENE_ZONES];
    int square_count;
    int locs_before;

    assert(disk);
    assert(window);
    scene_build_begin(zone_x, zone_z);

    square_count =
        window_source_squares(window, square_x, square_z, (int)(sizeof(square_x) / sizeof(*square_x)));
    if( g_trace_loc < 0 )
    {
        const char* t = getenv("TORIRS_TRACE_LOC");
        g_trace_loc = t ? atoi(t) : 0;
    }
    if( g_trace_loc )
    {
        fprintf(stderr, "TRACE build zone=%d,%d base=%d,%d squares=%d:", zone_x, zone_z, g_base_x,
                g_base_z, square_count);
        for( int q = 0; q < square_count; q++ )
            fprintf(stderr, " %d_%d", square_x[q], square_z[q]);
        fprintf(stderr, "\n");
    }

    for( int s = 0; s < square_count; s++ )
    {
        struct RSCache_MapTerrain* terrain =
            RSCache_PorcelainMapTerrainNewFromCache(disk, square_x[s], square_z[s]);

        if( !terrain )
            continue;
        for( int level = 0; level < TORIRSSERVER_MAPINSTANCE_LEVELS; level++ )
            for( int zx = 0; zx < TORIRSSERVER_MAPINSTANCE_SCENE_ZONES; zx++ )
                for( int zz = 0; zz < TORIRSSERVER_MAPINSTANCE_SCENE_ZONES; zz++ )
                {
                    const struct ToriRSServerMapInstanceZone* zone = &window->zones[level][zx][zz];

                    if( !zone->set || (zone->src_zone_x >> 3) != square_x[s] ||
                        (zone->src_zone_z >> 3) != square_z[s] )
                        continue;
                    gather_terrain_zone(terrain, zone, level, zx, zz);
                }
        RSCache_MapTerrainFree(terrain);
    }
    apply_terrain_rules();

    /* Locs after every column's terrain — apply_loc_collision reads
     * g_link_below, and in an instanced scene a column's four planes can come
     * from four different source squares. */
    for( int s = 0; s < square_count; s++ )
    {
        struct RSCache_MapLocs* locs =
            RSCache_PorcelainMapLocsNewFromCache(disk, square_x[s], square_z[s]);

        if( !locs )
            continue;
        for( int level = 0; level < TORIRSSERVER_MAPINSTANCE_LEVELS; level++ )
            for( int zx = 0; zx < TORIRSSERVER_MAPINSTANCE_SCENE_ZONES; zx++ )
                for( int zz = 0; zz < TORIRSSERVER_MAPINSTANCE_SCENE_ZONES; zz++ )
                {
                    const struct ToriRSServerMapInstanceZone* zone = &window->zones[level][zx][zz];

                    if( !zone->set || (zone->src_zone_x >> 3) != square_x[s] ||
                        (zone->src_zone_z >> 3) != square_z[s] )
                        continue;
                    record_locs_zone(locs, zone, level, zx, zz);
                }
        RSCache_MapLocsFree(locs);
    }

    apply_bridges();

    locs_before = g_loc_count;
    if( getenv("TORIRSSERVER_VERBOSE") )
        fprintf(stderr,
                "torirsserver: instanced square area built at zone %d,%d (base %d,%d — %d source "
                "zones, %d locs)\n",
                zone_x, zone_z, g_base_x, g_base_z, window->set_count, locs_before);
}

/* ------------------------------------------------------------------ */
/* The store: loading, holding, dropping                               */
/* ------------------------------------------------------------------ */

static int g_scene_tick;

/*
 * Copy the tiles [x0..x1] x [z0..z1] -- every level, both domains, and their
 * tile tables -- out of the store into the area, placed so a loc whose origin
 * is up to LOC_REACH west or south of the box still lands inside it (the
 * re-stamp after a removal puts such locs back whole). Tiles in squares that
 * are not loaded read as the edge of the world.
 */
static void
area_load_box(
    int x0,
    int z0,
    int x1,
    int z1)
{
    scene_area_ensure();
    assert(x1 - x0 + 1 + LOC_REACH + 2 <= SCENE_TILES);
    assert(z1 - z0 + 1 + LOC_REACH + 2 <= SCENE_TILES);
    g_area->base_x = x0 - LOC_REACH - 2;
    g_area->base_z = z0 - LOC_REACH - 2;
    g_area->loc_count = 0;
    for( int x = x0; x <= x1; x++ )
        for( int z = z0; z <= z1; z++ )
        {
            struct SceneSquare* square = square_of(x, z);
            int ax = x - g_area->base_x;
            int az = z - g_area->base_z;
            int local = (x & 63) * SQUARE_TILES + (z & 63);

            for( int level = 0; level < SCENE_LEVELS; level++ )
            {
                int index = collision_map_index_at(g_collision[level], ax, az);

                g_collision[level]->flags[index] = square ? square->walk[level][local] : COLL_FLAG_BOUNDS;
                g_boat_collision[level]->flags[index] =
                    square ? square->boat[level][local] : COLL_FLAG_BOUNDS;
                g_settings[level][ax][az] = square ? square->settings[level][x & 63][z & 63] : 0;
                g_ocean[level][ax][az] = square ? square->ocean[level][x & 63][z & 63] : 0;
            }
            g_link_below[ax][az] = square ? square->link_below[x & 63][z & 63] : 0;
            g_deck_padding[ax][az] = square ? square->deck_padding[x & 63][z & 63] : 0;
        }
}

/* The box's collision back into whichever of its squares are loaded. */
static void
area_store_box(
    int x0,
    int z0,
    int x1,
    int z1)
{
    for( int x = x0; x <= x1; x++ )
        for( int z = z0; z <= z1; z++ )
        {
            struct SceneSquare* square = square_of(x, z);
            int local = (x & 63) * SQUARE_TILES + (z & 63);

            if( !square )
                continue;
            for( int level = 0; level < SCENE_LEVELS; level++ )
            {
                int index =
                    collision_map_index_at(g_collision[level], x - g_area->base_x, z - g_area->base_z);

                square->walk[level][local] = g_collision[level]->flags[index];
                square->boat[level][local] = g_boat_collision[level]->flags[index];
            }
        }
}

/* Every other loc a removal's re-stamp may have to put back: active, not
 * covered, its stamp touching the box. Copies, in the area's list. */
static void
area_gather_locs(
    int x0,
    int z0,
    int x1,
    int z1,
    const struct ToriRSServerSceneLoc* except)
{
    for( int sx = (x0 - LOC_REACH) >> 6; sx <= x1 >> 6; sx++ )
        for( int sz = (z0 - LOC_REACH) >> 6; sz <= z1 >> 6; sz++ )
        {
            struct SceneSquare* square = square_at(sx, sz);

            if( !square )
                continue;
            for( int i = 0; i < square->loc_count; i++ )
            {
                const struct ToriRSServerSceneLoc* other = &square->locs[i];
                int ox0, oz0, ox1, oz1;

                if( other == except || !other->active || other->covered )
                    continue;
                loc_stamp_box(other, &ox0, &oz0, &ox1, &oz1);
                if( ox1 < x0 || ox0 > x1 || oz1 < z0 || oz0 > z1 )
                    continue;
                if( g_loc_count == g_loc_capacity )
                {
                    int capacity = g_loc_capacity ? g_loc_capacity * 2 : 256;

                    g_locs = ToriMem_Realloc(ToriMem_ServerWorld(), g_locs,
                                             (size_t)capacity * sizeof(*g_locs));
                    assert(g_locs);
                    g_loc_capacity = capacity;
                }
                g_locs[g_loc_count++] = *other;
            }
        }
}

/*
 * Stamp (add) or unstamp (remove, then put back whatever else still stands) one
 * loc's collision in the store. The loc's own record is not in the copied
 * neighbour list, so a removal never puts it back.
 */
static void
store_stamp_loc(
    struct ToriRSServerSceneLoc* loc,
    int add)
{
    int x0, z0, x1, z1;

    loc_stamp_box(loc, &x0, &z0, &x1, &z1);
    area_load_box(x0, z0, x1, z1);
    if( !add )
        area_gather_locs(x0, z0, x1, z1, loc);
    apply_loc_collision(loc, add);
    area_store_box(x0, z0, x1, z1);
}

/*
 * A square that loads next to loaded ones was built from the cache, which
 * knows nothing of what happened to its neighbours' locs. Where one of those
 * reaches across the edge, bring this square up to date: a map loc that was
 * removed, covered or replaced takes the cache's stamp back off (and the
 * re-stamp puts back what still stands, the loc's current self included), and
 * a runtime add is stamped.
 */
static void
square_take_neighbours(const struct SceneSquare* square)
{
    int x0 = square->square_x * SQUARE_TILES;
    int z0 = square->square_z * SQUARE_TILES;
    int x1 = x0 + SQUARE_TILES - 1;
    int z1 = z0 + SQUARE_TILES - 1;

    for( int sx = square->square_x - 1; sx <= square->square_x + 1; sx++ )
        for( int sz = square->square_z - 1; sz <= square->square_z + 1; sz++ )
        {
            struct SceneSquare* other = square_at(sx, sz);

            if( !other || other == square )
                continue;
            for( int i = 0; i < other->loc_count; i++ )
            {
                struct ToriRSServerSceneLoc* loc = &other->locs[i];
                int lx0, lz0, lx1, lz1;

                loc_stamp_box(loc, &lx0, &lz0, &lx1, &lz1);
                if( lx1 < x0 || lx0 > x1 || lz1 < z0 || lz0 > z1 )
                    continue;
                if( loc->is_static && (!loc->active || loc->covered ||
                                       loc->loc_id != loc->cache_loc_id ||
                                       loc->angle != loc->cache_angle) )
                {
                    /* The cache's version of it, which is what this square
                     * was built with. */
                    struct ToriRSServerSceneLoc as_cached = *loc;
                    const struct RSCache_Dat2ConfigLoc* config = loc_config(loc->cache_loc_id);

                    if( !config )
                        continue;
                    as_cached.loc_id = loc->cache_loc_id;
                    as_cached.angle = loc->cache_angle;
                    as_cached.size_x = (as_cached.angle & 1) ? config->size_z : config->size_x;
                    as_cached.size_z = (as_cached.angle & 1) ? config->size_x : config->size_z;
                    store_stamp_loc(&as_cached, 0);
                }
                else if( !loc->is_static && loc->active && !loc->covered )
                    store_stamp_loc(loc, 1);
            }
        }
}

static int square_reload(struct RSCache_Dat2Disk* disk, int sx, int sz);

/* An instance was built or freed over these tiles: what the store holds there
 * was built from what used to be there. Rebuild every loaded square of it, in
 * place, keeping who holds it. */
static void
scene_instance_changed(
    struct RSCache_Dat2Disk* disk,
    int x0,
    int z0,
    int x1,
    int z1)
{
    assert(disk);
    for( int sx = x0 >> 6; sx <= x1 >> 6; sx++ )
        for( int sz = z0 >> 6; sz <= z1 >> 6; sz++ )
            if( square_at(sx, sz) )
                square_reload(disk, sx, sz);
}

/*
 * Before a square leaves the store: put what its locs stamped across its edges
 * back to the cache's version, in whichever neighbours are loaded.
 *
 * A neighbour was built from the cache, so the cache's stamps of this square's
 * locs are its baseline; runtime changes moved it from there. When this square
 * loads again it is built from the cache and the world replays the ZoneMap
 * onto it -- which re-applies every change still standing across the edge, but
 * cannot take back one that was undone while the square was away (a door
 * whose timer ran out, an add that was removed). Returning the neighbours to
 * the baseline first makes the next load's replay the whole truth.
 */
static void
square_revert_edges(struct SceneSquare* square)
{
    int x0 = square->square_x * SQUARE_TILES;
    int z0 = square->square_z * SQUARE_TILES;
    int x1 = x0 + SQUARE_TILES - 1;
    int z1 = z0 + SQUARE_TILES - 1;

    for( int i = 0; i < square->loc_count; i++ )
    {
        struct ToriRSServerSceneLoc* loc = &square->locs[i];
        int lx0, lz0, lx1, lz1;

        loc_stamp_box(loc, &lx0, &lz0, &lx1, &lz1);
        if( lx0 >= x0 && lz0 >= z0 && lx1 <= x1 && lz1 <= z1 )
            continue;
        if( loc->is_static )
        {
            const struct RSCache_Dat2ConfigLoc* config;
            struct ToriRSServerSceneLoc as_cached;

            if( loc->active && !loc->covered && loc->loc_id == loc->cache_loc_id &&
                loc->angle == loc->cache_angle )
                continue;
            config = loc_config(loc->cache_loc_id);
            if( !config )
                continue;
            if( loc->active && !loc->covered )
            {
                /* Off the stamp of what it is now... */
                loc->active = 0;
                store_stamp_loc(loc, 0);
                loc->active = 1;
            }
            /* ...and on with what the cache had. */
            as_cached = *loc;
            as_cached.loc_id = loc->cache_loc_id;
            as_cached.angle = loc->cache_angle;
            as_cached.size_x = (as_cached.angle & 1) ? config->size_z : config->size_x;
            as_cached.size_z = (as_cached.angle & 1) ? config->size_x : config->size_z;
            store_stamp_loc(&as_cached, 1);
        }
        else if( loc->active && !loc->covered )
            store_stamp_loc(loc, 0);
    }
}

static void
square_free(struct SceneSquare* square)
{
    assert(square);
    assert(square->interest == 0);
    g_square_at[square->square_x][square->square_z] = NULL;
    g_square_slots[square->slot] = NULL;
    g_square_count--;
    ToriMem_Free(ToriMem_ServerWorld(), square->locs);
    ToriMem_Free(ToriMem_ServerWorld(), square);
}

/*
 * Build square (sx, sz): a 104x104 area with the square 24 tiles in from its
 * west and south edges, from the cache (or the map instance occupying it), of
 * which the middle 64x64 is kept. NULL when there is no cache to read.
 */
static struct SceneSquare*
square_load(
    struct RSCache_Dat2Disk* disk,
    int sx,
    int sz)
{
    struct SceneSquare* square;
    /* The area's origin is (zone - 6) * 8; this puts the square
     * SQUARE_BUILD_MARGIN tiles in from its west and south edges. */
    int zone_x = sx * 8 + 6 - SQUARE_BUILD_MARGIN / 8;
    int zone_z = sz * 8 + 6 - SQUARE_BUILD_MARGIN / 8;
    int centre_x = sx * SQUARE_TILES + SQUARE_TILES / 2;
    int centre_z = sz * SQUARE_TILES + SQUARE_TILES / 2;
    int slot;

    assert(disk);
    if( ToriRSServer_MapInstanceFind(centre_x, centre_z) != 0 )
    {
        struct ToriRSServerMapInstanceWindow instance;

        ToriRSServer_MapInstanceWindow(zone_x, zone_z, &instance);
        area_build_instance(disk, zone_x, zone_z, &instance);
    }
    else
        area_build_cache(disk, zone_x, zone_z);
    assert(g_base_x == sx * SQUARE_TILES - SQUARE_BUILD_MARGIN);
    assert(g_base_z == sz * SQUARE_TILES - SQUARE_BUILD_MARGIN);

    for( slot = 0; slot < SQUARE_SLOTS && g_square_slots[slot]; slot++ )
        ;
    /* More squares than the cache ships plus every instance: a leak of held
     * windows, not a load level. Checked in release builds too -- a loc
     * handle cannot name a slot past it. */
    if( slot >= SQUARE_SLOTS )
    {
        fprintf(stderr, "torirsserver: %d map squares loaded, the store's limit\n", g_square_count);
        abort();
    }
    square = ToriMem_Calloc(ToriMem_ServerWorld(), 1, sizeof(*square));
    assert(square);
    square->square_x = sx;
    square->square_z = sz;
    square->slot = slot;
    square->generation = ++g_square_slot_generation[slot];
    square->linger_until = -1;

    for( int level = 0; level < SCENE_LEVELS; level++ )
        for( int x = 0; x < SQUARE_TILES; x++ )
        {
            int from = collision_map_index_at(g_collision[level], x + SQUARE_BUILD_MARGIN,
                                              SQUARE_BUILD_MARGIN);

            memcpy(&square->walk[level][x * SQUARE_TILES], &g_collision[level]->flags[from],
                   SQUARE_TILES * sizeof(int32_t));
            memcpy(&square->boat[level][x * SQUARE_TILES], &g_boat_collision[level]->flags[from],
                   SQUARE_TILES * sizeof(int32_t));
            memcpy(square->settings[level][x], &g_settings[level][x + SQUARE_BUILD_MARGIN][SQUARE_BUILD_MARGIN],
                   SQUARE_TILES);
            memcpy(square->ocean[level][x], &g_ocean[level][x + SQUARE_BUILD_MARGIN][SQUARE_BUILD_MARGIN],
                   SQUARE_TILES);
        }
    for( int x = 0; x < SQUARE_TILES; x++ )
    {
        memcpy(square->link_below[x], &g_link_below[x + SQUARE_BUILD_MARGIN][SQUARE_BUILD_MARGIN],
               SQUARE_TILES);
        memcpy(square->deck_padding[x], &g_deck_padding[x + SQUARE_BUILD_MARGIN][SQUARE_BUILD_MARGIN],
               SQUARE_TILES);
    }
    for( int i = 0; i < g_loc_count; i++ )
    {
        const struct ToriRSServerSceneLoc* loc = &g_locs[i];

        if( (loc->x >> 6) != sx || (loc->z >> 6) != sz )
            continue;
        *square_loc_append(square) = *loc;
    }

    g_square_at[sx][sz] = square;
    g_square_slots[slot] = square;
    g_square_count++;
    square_take_neighbours(square);
    if( g_square_hook )
        g_square_hook(g_square_hook_ctx, sx * SQUARE_TILES, sz * SQUARE_TILES,
                      sx * SQUARE_TILES + SQUARE_TILES - 1, sz * SQUARE_TILES + SQUARE_TILES - 1);
    return square;
}

static struct SceneSquare*
square_acquire(
    struct RSCache_Dat2Disk* disk,
    int sx,
    int sz)
{
    struct SceneSquare* square;

    if( sx < 0 || sz < 0 || sx >= SQUARE_GRID || sz >= SQUARE_GRID )
        return NULL;
    square = g_square_at[sx][sz];
    if( !square )
        square = square_load(disk, sx, sz);
    square->interest++;
    square->linger_until = -1;
    return square;
}

static void
square_release(struct SceneSquare* square)
{
    assert(square);
    assert(square->interest > 0);
    if( --square->interest == 0 )
        square->linger_until = g_scene_tick + SQUARE_LINGER_TICKS;
}

void
ToriRSServer_SceneSquaresSweep(int tick)
{
    g_scene_tick = tick;
    for( int slot = 0; slot < SQUARE_SLOTS; slot++ )
    {
        struct SceneSquare* square = g_square_slots[slot];

        if( square && square->interest == 0 && tick >= square->linger_until )
        {
            square_revert_edges(square);
            square_free(square);
        }
    }
}

void
ToriRSServer_SceneSquaresDropUnheld(void)
{
    for( int slot = 0; slot < SQUARE_SLOTS; slot++ )
    {
        struct SceneSquare* square = g_square_slots[slot];

        if( square && square->interest == 0 )
            square_free(square);
    }
}

int
ToriRSServer_SceneSquareCount(void)
{
    return g_square_count;
}

void
ToriRSServer_SceneSetSquareHook(
    ToriRSServerSceneSquareHook hook,
    void* ctx)
{
    g_square_hook = hook;
    g_square_hook_ctx = ctx;
    ToriRSServer_MapInstanceSetChangeHook(scene_instance_changed);
}

/*
 * Point the bound window at the view whose zone origin is (zone_x, zone_z):
 * hold every square its 104x104 overlaps and one ring of squares around them,
 * loading any that are not loaded. The new squares are taken before the old
 * are let go, so a window moving a few zones keeps the squares it still needs
 * without a reload.
 */
static int
window_attach(
    struct RSCache_Dat2Disk* disk,
    int zone_x,
    int zone_z)
{
    struct ToriRSServerSceneWindow* window = ToriRSServer_SceneBoundWindow();
    struct SceneSquare* held[WINDOW_SQUARES_MAX];
    int count = 0;
    int base_x = (zone_x - 6) * 8;
    int base_z = (zone_z - 6) * 8;

    assert(disk);
    for( int sx = (base_x >> 6) - 1; sx <= ((base_x + SCENE_TILES - 1) >> 6) + 1; sx++ )
        for( int sz = (base_z >> 6) - 1; sz <= ((base_z + SCENE_TILES - 1) >> 6) + 1; sz++ )
        {
            struct SceneSquare* square = square_acquire(disk, sx, sz);

            if( square )
            {
                assert(count < WINDOW_SQUARES_MAX);
                held[count++] = square;
            }
        }
    window_drop_squares(window);
    memcpy(window->held, held, (size_t)count * sizeof(held[0]));
    window->held_count = count;
    window->build_count++;
    window->base_x = base_x;
    window->base_z = base_z;
    return 1;
}

int
ToriRSServer_SceneBuild(
    struct RSCache_Dat2Disk* disk,
    int zone_x,
    int zone_z)
{
    return window_attach(disk, zone_x, zone_z);
}

int
ToriRSServer_SceneBuildInstance(
    struct RSCache_Dat2Disk* disk,
    int zone_x,
    int zone_z,
    const struct ToriRSServerMapInstanceWindow* window)
{
    /* The squares an instance occupies build themselves from it
     * (square_load); the window only says where the view is. */
    assert(window);
    (void)window;
    return window_attach(disk, zone_x, zone_z);
}

int
ToriRSServer_SceneBuildWithoutCache(void)
{
    struct ToriRSServerSceneWindow* window = ToriRSServer_SceneBoundWindow();

    /* What a window over a cacheless world is: no squares, no collision, and
     * a base that no tile is inside (ToriRSServer_CacheOpen said why, once). */
    window_drop_squares(window);
    window->held_count = 0;
    window->build_count++;
    window->base_x = -1;
    window->base_z = -1;
    return 0;
}

void
ToriRSServer_SceneWindowsShutdown(void)
{
    if( !g_windows_ready )
        return;
    for( int i = g_window_top - 1; i >= 1; i-- )
        ToriRSServer_SceneWindowRelease(g_windows[i]);
    window_reset(g_windows[0]);
    ToriMem_Free(ToriMem_ServerWorld(), g_windows[0]);
    g_windows[0] = NULL;
    g_window_top = 0;
    g_bound = NULL;
    g_windows_ready = 0;
    ToriRSServer_SceneSquaresDropUnheld();
    for( int boat = 0; boat < 2; boat++ )
        for( int level = 0; level < SCENE_LEVELS; level++ )
        {
            ToriMem_Free(ToriMem_ServerWorld(), g_window_view[boat][level].map.flags);
            memset(&g_window_view[boat][level], 0, sizeof(g_window_view[boat][level]));
        }
    ToriMem_Free(ToriMem_ServerWorld(), g_query_view.map.flags);
    memset(&g_query_view, 0, sizeof(g_query_view));
    if( g_area )
    {
        for( int level = 0; level < SCENE_LEVELS; level++ )
        {
            collision_map_free(g_area->collision[level]);
            collision_map_free(g_area->boat_collision[level]);
        }
        ToriMem_Free(ToriMem_ServerWorld(), g_area->locs);
        ToriMem_Free(ToriMem_ServerWorld(), g_area);
        g_area = NULL;
    }
}

void
ToriRSServer_SceneFree(void)
{
    /* The bound window lets go of its squares; the store keeps whatever other
     * windows still hold. */
    window_reset(ToriRSServer_SceneBoundWindow());
    free_loc_configs();
}

/* Squares whose locs can cover tile (x, z): the tile's own and those up to
 * LOC_REACH tiles west and south, in the order a window's loc list held them
 * (map x, then map z) so "the first match" is the same match. */
#define FOR_LOC_SQUARES_COVERING(x, z, square)                                                    \
    for( int _sx = ((x) - LOC_REACH) >> 6; _sx <= (x) >> 6; _sx++ )                             \
        for( int _sz = ((z) - LOC_REACH) >> 6; _sz <= (z) >> 6; _sz++ )                         \
            if( ((square) = square_at(_sx, _sz)) != NULL )

int
ToriRSServer_SceneFindLoc(
    int x,
    int z,
    int level,
    int loc_id)
{
    int fallback = -1;
    struct SceneSquare* square;

    /* The click names a TILE; a large loc covering it may have its origin in
     * a square to the west or south. */
    FOR_LOC_SQUARES_COVERING(x, z, square)
    {
        for( int i = 0; i < square->loc_count; i++ )
        {
            struct ToriRSServerSceneLoc* loc = &square->locs[i];

            if( !loc->active || loc->level != level )
                continue;
            if( x < loc->x || x >= loc->x + loc->size_x || z < loc->z ||
                z >= loc->z + loc->size_z )
                continue;
            if( loc_id >= 0 && loc->loc_id == loc_id )
                return loc_handle(square, i);
            if( fallback < 0 )
                fallback = loc_handle(square, i);
        }
    }
    return fallback;
}

int
ToriRSServer_SceneLocsInRect(
    int x0,
    int z0,
    int x1,
    int z1,
    int level,
    int* out_slots,
    int max)
{
    int n = 0;

    assert(out_slots);
    assert(max > 0);
    if( x1 < x0 || z1 < z0 )
        return 0;
    for( int sx = (x0 < 0 ? 0 : x0) >> 6; sx <= x1 >> 6 && n < max; sx++ )
    {
        for( int sz = (z0 < 0 ? 0 : z0) >> 6; sz <= z1 >> 6 && n < max; sz++ )
        {
            struct SceneSquare* square = square_at(sx, sz);

            if( !square )
                continue;
            for( int i = 0; i < square->loc_count && n < max; i++ )
            {
                const struct ToriRSServerSceneLoc* loc = &square->locs[i];

                if( !loc->active || loc->level != level )
                    continue;
                if( loc->x < x0 || loc->x > x1 || loc->z < z0 || loc->z > z1 )
                    continue;
                out_slots[n++] = loc_handle(square, i);
            }
        }
    }
    return n;
}

int
ToriRSServer_SceneFindLocId(
    int x,
    int z,
    int level,
    int loc_id)
{
    struct SceneSquare* square = square_of(x, z);

    if( !square )
        return -1;
    for( int i = 0; i < square->loc_count; i++ )
    {
        struct ToriRSServerSceneLoc* loc = &square->locs[i];

        if( !loc->active || loc->level != level )
            continue;
        if( loc->x != x || loc->z != z || loc->loc_id != loc_id )
            continue;
        return loc_handle(square, i);
    }
    return -1;
}

/*
 * The record at an exact (tile, level, shape) -- the wire's key -- preferring a
 * runtime add over the map square's own, and that over a removed map loc's
 * tombstone. Runtime adds are found newest first.
 */
int
ToriRSServer_SceneFindLocExact(
    int x,
    int z,
    int level,
    int shape)
{
    struct SceneSquare* square = square_of(x, z);
    int added = -1;
    int from_square = -1;
    int tombstone = -1;

    if( !square )
        return -1;
    for( int i = square->loc_count - 1; i >= 0; i-- )
    {
        struct ToriRSServerSceneLoc* loc = &square->locs[i];

        if( loc->x != x || loc->z != z || loc->level != level || loc->shape != shape )
            continue;
        if( loc->active && !loc->is_static )
        {
            if( added < 0 )
                added = i;
        }
        else if( loc->active )
        {
            if( from_square < 0 )
                from_square = i;
        }
        else if( loc->is_static && tombstone < 0 )
            tombstone = i;
    }
    if( added >= 0 )
        return loc_handle(square, added);
    if( from_square >= 0 )
        return loc_handle(square, from_square);
    return tombstone >= 0 ? loc_handle(square, tombstone) : -1;
}

int
ToriRSServer_SceneFindStaticLoc(
    int x,
    int z,
    int level,
    int shape)
{
    struct SceneSquare* square = square_of(x, z);

    if( !square )
        return -1;
    for( int i = 0; i < square->loc_count; i++ )
    {
        struct ToriRSServerSceneLoc* loc = &square->locs[i];

        if( loc->is_static && loc->x == x && loc->z == z && loc->level == level &&
            loc->shape == shape )
            return loc_handle(square, i);
    }
    return -1;
}

static void store_stamp_loc(struct ToriRSServerSceneLoc* loc, int add);

int
ToriRSServer_SceneReplaceLoc(
    int slot,
    int loc_id,
    int angle)
{
    struct ToriRSServerSceneLoc* loc = ToriRSServer_SceneLoc(slot);
    const struct RSCache_Dat2ConfigLoc* config;

    if( !loc )
        return 0;
    config = loc_config(loc_id);
    if( !config )
        return 0;
    if( getenv("TORIRSSERVER_DOORTRACE") && loc->x == 3226 && loc->z == 3223 && loc->level == 0 )
        fprintf(stderr, "  DOORTRACE replace slot=%d %d -> %d\n", slot, loc->loc_id, loc_id);
    if( loc->active && !loc->covered )
        store_stamp_loc(loc, 0);
    loc->active = 1;
    loc->loc_id = loc_id;
    loc->angle = angle;
    if( (angle & 1) != 0 )
    {
        loc->size_x = config->size_z;
        loc->size_z = config->size_x;
    }
    else
    {
        loc->size_x = config->size_x;
        loc->size_z = config->size_z;
    }
    if( !loc->covered )
        store_stamp_loc(loc, 1);
    return 1;
}

/*
 * A runtime add over a map square's own loc covers it: the map loc keeps its
 * record (so removing the add brings it back) but has no collision while the
 * cover stands.
 */
static void
scene_cover_static(
    struct SceneSquare* square,
    int x,
    int z,
    int level,
    int shape,
    int cover)
{
    for( int i = 0; !cover && i < square->loc_count; i++ )
    {
        const struct ToriRSServerSceneLoc* loc = &square->locs[i];

        if( loc->x == x && loc->z == z && loc->level == level && loc->shape == shape &&
            loc->active && !loc->is_static )
            return;
    }
    for( int i = 0; i < square->loc_count; i++ )
    {
        struct ToriRSServerSceneLoc* loc = &square->locs[i];

        if( loc->x != x || loc->z != z || loc->level != level || loc->shape != shape )
            continue;
        if( !loc->active || !loc->is_static )
            continue;
        if( cover && !loc->covered )
        {
            store_stamp_loc(loc, 0);
            loc->covered = 1;
        }
        else if( !cover && loc->covered )
        {
            loc->covered = 0;
            store_stamp_loc(loc, 1);
        }
    }
}

static struct ToriRSServerSceneLoc*
square_loc_append(struct SceneSquare* square)
{
    if( square->loc_count == square->loc_capacity )
    {
        int capacity = square->loc_capacity ? square->loc_capacity * 2 : 256;

        square->locs = ToriMem_Realloc(ToriMem_ServerWorld(), square->locs,
                                       (size_t)capacity * sizeof(*square->locs));
        assert(square->locs);
        square->loc_capacity = capacity;
    }
    /* A limit of the handle, so a release build must stop here too: past it,
     * handles silently name the wrong loc. */
    if( square->loc_count >= (1 << LOC_HANDLE_INDEX_BITS) )
    {
        fprintf(stderr, "torirsserver: map square %d,%d holds %d locs, the most a loc handle can name\n",
                square->square_x, square->square_z, square->loc_count);
        abort();
    }
    return &square->locs[square->loc_count++];
}

int
ToriRSServer_SceneAddLoc(
    int x,
    int z,
    int level,
    int loc_id,
    int shape,
    int angle)
{
    const struct RSCache_Dat2ConfigLoc* config = loc_config(loc_id);
    struct SceneSquare* square = square_of(x, z);
    struct ToriRSServerSceneLoc* loc;

    if( !config )
        return -1;
    /* A loc lives in the square of its origin tile; one nobody has loaded is
     * the ZoneMap's to carry until somebody does. */
    if( !square )
        return -1;

    {
        int prior = ToriRSServer_SceneFindLocExact(x, z, level, shape);
        struct ToriRSServerSceneLoc* held = ToriRSServer_SceneLoc(prior);

        if( held && held->active && !held->is_static )
            ToriRSServer_SceneRemoveLoc(prior);
    }
    scene_cover_static(square, x, z, level, shape, 1);

    loc = NULL;
    for( int i = 0; i < square->loc_count; i++ )
    {
        if( !square->locs[i].active && !square->locs[i].is_static )
        {
            loc = &square->locs[i];
            break;
        }
    }
    if( !loc )
        loc = square_loc_append(square);

    loc->loc_id = loc_id;
    loc->shape = shape;
    loc->angle = angle;
    loc->x = x;
    loc->z = z;
    loc->level = level;
    if( (angle & 1) != 0 )
    {
        loc->size_x = config->size_z;
        loc->size_z = config->size_x;
    }
    else
    {
        loc->size_x = config->size_x;
        loc->size_z = config->size_z;
    }
    loc->active = 1;
    loc->is_static = 0;
    loc->covered = 0;
    loc->cache_loc_id = -1;
    loc->cache_angle = 0;
    ToriRSServer_LocOpsDefault(&loc->ops);
    store_stamp_loc(loc, 1);
    return loc_handle(square, (int)(loc - square->locs));
}

void
ToriRSServer_SceneLocSetOps(
    int slot,
    const struct ToriRSServerLocOps* ops)
{
    struct ToriRSServerSceneLoc* loc = ToriRSServer_SceneLoc(slot);

    assert(ops);
    assert(loc);
    assert(loc->active);
    loc->ops = *ops;
}

const char*
ToriRSServer_SceneLocPlacementOp(
    int slot,
    int loc_id,
    int op_num)
{
    const struct ToriRSServerSceneLoc* loc = ToriRSServer_SceneLoc(slot);
    const char* type_op = ToriRSServer_SceneLocOp(loc_id, op_num);

    if( op_num < 1 || op_num > 5 )
        return NULL;
    if( !loc )
        return type_op;
    return ToriRSServer_LocOpsLabel(&loc->ops, op_num, type_op);
}

int
ToriRSServer_SceneRemoveLoc(int slot)
{
    struct ToriRSServerSceneLoc* loc = ToriRSServer_SceneLoc(slot);

    if( !loc || !loc->active )
        return 0;
    if( getenv("TORIRSSERVER_DOORTRACE") && loc->x == 3226 && loc->z == 3223 && loc->level == 0 )
        fprintf(stderr, "  DOORTRACE remove slot=%d id=%d\n", slot, loc->loc_id);
    if( loc->covered )
        loc->covered = 0;
    else
    {
        /* Inactive first: the re-stamp after the removal puts back every
         * other loc touching these tiles, and must not put this one back. */
        loc->active = 0;
        store_stamp_loc(loc, 0);
    }
    loc->active = 0;
    if( !loc->is_static )
        scene_cover_static(square_of(loc->x, loc->z), loc->x, loc->z, loc->level, loc->shape, 0);
    return 1;
}

/*
 * `ToriRSServer_SceneNextChangedLoc` was here, and with it the `changed` flag on
 * every scene loc.
 *
 * It had one caller — phase 10, re-sending opened doors after a REBUILD_NORMAL —
 * and it could never have worked: `ToriRSServer_SceneBuild` calls
 * `ToriRSServer_SceneFree` first, so by the time the rebuild's re-send ran, the
 * array carrying the flags had been freed and re-read from the cache. The
 * durable record of a loc mutation is `struct ToriRSServerZoneLoc` in the ZoneMap
 * now, which is also what puts collision back (`ToriRSServer_WorldLocsReapply`).
 */

/* ------------------------------------------------------------------ */
/* Routing                                                             */
/* ------------------------------------------------------------------ */

/* Direction index -> tile delta, in the client's World_CoordStep numbering:
 * 0 NW, 1 N, 2 NE, 3 W, 4 E, 5 SW, 6 S, 7 SE. */
static const int k_step_dx[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
static const int k_step_dz[8] = { 1, 1, 1, 0, 0, -1, -1, -1 };

void
ToriRSServer_SceneSetFeatures(struct ToriRS_FeatureTable const* features)
{
    g_features = features;
}

struct ToriRS_FeatureTable const*
ToriRSServer_SceneFeatures(void)
{
    if( !g_features )
        g_features = ToriRS_Features_OSRS();
    return g_features;
}

int
ToriRSServer_SceneCanStep(
    int level,
    int x,
    int z,
    int dir)
{
    return ToriRSServer_SceneCanStepExtra(level, x, z, dir, 0);
}

int
ToriRSServer_SceneCanStepExtra(
    int level,
    int x,
    int z,
    int dir,
    int extra_flag)
{
    return ToriRSServer_SceneCanStepTyped(level, x, z, dir, extra_flag, COLL_TYPE_NORMAL);
}

int
ToriRSServer_SceneCanStepTyped(
    int level,
    int x,
    int z,
    int dir,
    int extra_flag,
    int coll_type)
{
    if( dir < 0 || dir > 7 )
        return 0;
    return ToriRSServer_SceneCanTravelTyped(
        level, x, z, k_step_dx[dir], k_step_dz[dir], 1, extra_flag, coll_type);
}

int
ToriRSServer_SceneCanTravel(
    int level,
    int x,
    int z,
    int offset_x,
    int offset_z,
    int size,
    int extra_flag)
{
    return ToriRSServer_SceneCanTravelTyped(
        level, x, z, offset_x, offset_z, size, extra_flag, COLL_TYPE_NORMAL);
}

int
ToriRSServer_SceneCanTravelTyped(
    int level,
    int x,
    int z,
    int offset_x,
    int offset_z,
    int size,
    int extra_flag,
    int coll_type)
{
    /* The footprint at both ends of the step, not two corners: a size-3 npc
     * reads two tiles past its anchor. */
    int fx0 = offset_x < 0 ? x + offset_x : x;
    int fz0 = offset_z < 0 ? z + offset_z : z;
    int fx1 = (offset_x > 0 ? x + offset_x : x) + (size > 1 ? size - 1 : 0);
    int fz1 = (offset_z > 0 ? z + offset_z : z) + (size > 1 ? size - 1 : 0);
    int view_x;
    int view_z;
    struct CollisionMap* map;

    if( size < 1 || !square_of(x, z) || !square_of(x + offset_x, z + offset_z) )
        return 0;
    map = scene_view(level, fx0, fz0, fx1, fz1, 0, &view_x, &view_z);
    if( !map )
        return 0;
    return collision_map_can_travel_typed(map, x - view_x, z - view_z, offset_x, offset_z, size,
                                          extra_flag, coll_type);
}

/* Raw collision flags at an absolute tile, 0 outside the built scene. A probe
 * for tests and diagnostics: "is this blocked" has several right answers
 * depending on who is asking, so this hands back the bits and lets the caller
 * decide which question it meant. */
int
ToriRSServer_SceneTileFlags(int level, int x, int z)
{
    int flags;

    if( !store_tile(level, 0, x, z, &flags) )
        return 0;
    return flags;
}

int
ToriRSServer_SceneBoatTileFlags(int level, int x, int z)
{
    int flags;

    if( !store_tile(level, 1, x, z, &flags) )
        return COLL_FLAG_BOUNDS;
    return flags;
}

int
ToriRSServer_SceneLineOfSight(
    int level,
    int sx,
    int sz,
    int dx,
    int dz,
    int sw,
    int sh,
    int dw,
    int dh,
    int extra)
{
    int view_x;
    int view_z;
    struct CollisionMap* map = scene_view(level, sx, sz, dx, dz, LOC_REACH, &view_x, &view_z);

    if( !map )
        return 0;
    return collision_map_line_of_sight(map, sx - view_x, sz - view_z,
                                       dx - view_x, dz - view_z, sw, sh, dw, dh,
                                       extra);
}

int
ToriRSServer_SceneLineOfWalk(
    int level,
    int sx,
    int sz,
    int dx,
    int dz,
    int sw,
    int sh,
    int dw,
    int dh,
    int extra)
{
    int view_x;
    int view_z;
    struct CollisionMap* map = scene_view(level, sx, sz, dx, dz, LOC_REACH, &view_x, &view_z);

    if( !map )
        return 0;
    return collision_map_line_of_walk(map, sx - view_x, sz - view_z,
                                      dx - view_x, dz - view_z, sw, sh, dw, dh,
                                      extra);
}

int
ToriRSServer_SceneCheckvis(
    int checkvis,
    int level,
    int from_x,
    int from_z,
    int to_x,
    int to_z)
{
    /* HuntVis.OFF / LINEOFSIGHT / LINEOFWALK — LostCity HuntVis.ts. */
    if( checkvis == 1 )
        return ToriRSServer_SceneLineOfSight(level, from_x, from_z, to_x, to_z, 1, 1, 1, 1,
                                           0);
    if( checkvis == 2 )
        return ToriRSServer_SceneLineOfWalk(level, from_x, from_z, to_x, to_z, 1, 1, 1, 1, 0);
    return 1;
}

int
ToriRSServer_SceneApproached(
    int level,
    int sx,
    int sz,
    int dx,
    int dz,
    int sw,
    int sh,
    int dw,
    int dh)
{
    int view_x;
    int view_z;
    struct CollisionMap* map = scene_view(level, sx, sz, dx, dz, LOC_REACH, &view_x, &view_z);

    if( !map )
        return 0;
    return collision_map_approached(map, sx - view_x, sz - view_z,
                                    dx - view_x, dz - view_z, sw, sh, dw, dh);
}

int
ToriRSServer_SceneApproachedPvp(
    int level,
    int sx,
    int sz,
    int dx,
    int dz,
    int sw,
    int sh,
    int dw,
    int dh)
{
    int view_x;
    int view_z;
    struct CollisionMap* map = scene_view(level, sx, sz, dx, dz, LOC_REACH, &view_x, &view_z);

    if( !map )
        return 0;
    if( !ToriRSServer_SceneFeatures()->los_symmetric_pvp )
        return ToriRSServer_SceneApproached(level, sx, sz, dx, dz, sw, sh, dw, dh);
    return collision_map_approached_symmetric(map, sx - view_x, sz - view_z,
                                              dx - view_x, dz - view_z, sw, sh,
                                              dw, dh);
}

/*
 * Occupancy is BROADCAST: every built window covering the tile gets the stamp,
 * not just the bound one. This is half of the coherence invariant that lets a
 * query resolve through any covering window — an npc stamped only into the
 * window that happened to be bound would be walk-through-able from a player
 * whose window also covers it. Adds are ORs and removals are followed by
 * world_occupancy_restamp after rebuilds, so over-stamping costs nothing.
 */
void
ToriRSServer_SceneChangeOccupancy(
    int level,
    int x,
    int z,
    int size,
    int mask,
    int add)
{
    if( size < 1 || mask == 0 )
        return;
    if( level < 0 || level >= SCENE_LEVELS )
        return;
    /* Straight into the store, tile by tile, so a large npc standing across a
     * square edge marks both squares. A tile in a square nobody has loaded is
     * skipped; the world re-stamps whoever stands in a square when it loads. */
    for( int dx = 0; dx < size; dx++ )
        for( int dz = 0; dz < size; dz++ )
        {
            struct SceneSquare* square = square_of(x + dx, z + dz);
            int32_t* flags;

            if( !square )
                continue;
            flags = &square->walk[level][((x + dx) & 63) * SQUARE_TILES + ((z + dz) & 63)];
            if( add )
                *flags |= mask;
            else
                *flags &= ~mask;
        }
}

int
ToriRSServer_SceneNaivePath(
    int level,
    int src_x,
    int src_z,
    int dest_x,
    int dest_z,
    int src_width,
    int src_height,
    int dest_width,
    int dest_height,
    int extra_flag,
    unsigned* rng,
    int* out_x,
    int* out_z)
{
    int view_x;
    int view_z;
    struct CollisionMap* map = scene_view(level, src_x, src_z, dest_x, dest_z, LOC_REACH, &view_x, &view_z);
    int sx;
    int sz;
    int ok;

    assert(out_x);
    assert(out_z);
    if( !map )
        return 0;
    ok = collision_map_naive_path(map, src_x - view_x, src_z - view_z,
                                  dest_x - view_x, dest_z - view_z, src_width,
                                  src_height, dest_width, dest_height, extra_flag, rng, &sx,
                                  &sz);
    if( !ok )
        return 0;
    *out_x = sx + view_x;
    *out_z = sz + view_z;
    if( !square_of(*out_x, *out_z) )
        return 0;
    return 1;
}

/* Straight-line interpolation. Used ONLY when there is no collision map at
 * all (cache missing), so a caller never has to know. An out-of-scene endpoint
 * with a loaded map must refuse rather than walk through walls. */
static int
route_straight(
    int from_x,
    int from_z,
    int to_x,
    int to_z,
    int* path_x,
    int* path_z,
    int max_steps)
{
    int x = from_x;
    int z = from_z;
    int count = 0;

    while( (x != to_x || z != to_z) && count < max_steps )
    {
        if( x < to_x )
            x++;
        else if( x > to_x )
            x--;
        if( z < to_z )
            z++;
        else if( z > to_z )
            z--;
        path_x[count] = x;
        path_z[count] = z;
        count++;
    }
    return count;
}

/* LocType.forceapproach rotation into the placed frame — same formula the
 * client applies at scenery register time. The value is a 4-bit DirectionFlag
 * nibble; mask before shifting so high bits (seen on some OSRS records, e.g.
 * cooksquestrange=29) cannot leak into the rotated result via the right-shift. */
static int
rotate_force_approach(int force_approach, int angle)
{
    force_approach &= 0xf;
    angle &= 3;
    if( angle == 0 )
        return force_approach;
    return ((force_approach << angle) & 0xf) + (force_approach >> (4 - angle));
}

void
ToriRSServer_SceneLocApproach(
    int slot,
    struct CollisionApproach* out)
{
    struct ToriRSServerSceneLoc* loc;
    struct ToriRS_FeatureTable const* features = ToriRSServer_SceneFeatures();
    const struct RSCache_Dat2ConfigLoc* config;
    int shape;
    int sized;
    int force;

    assert(out);
    memset(out, 0, sizeof(*out));
    out->mover_size = 1;
    out->kind = COLL_APPROACH_EXACT;

    loc = ToriRSServer_SceneLoc(slot);
    if( !loc || !loc->active )
        return;

    shape = loc->shape;
    sized = shape == RSCACHE_LOC_SHAPE_SCENERY || shape == RSCACHE_LOC_SHAPE_SCENERY_DIAGONAL ||
            shape == RSCACHE_LOC_SHAPE_FLOOR_DECORATION;
    config = loc_config(loc->loc_id);
    force = config ? rotate_force_approach(config->force_approach, loc->angle) : 0;

    if( features->approach_model != TORIRS_APPROACH_RECT )
    {
        out->kind = COLL_APPROACH_LEGACY_SHAPE;
        if( sized )
        {
            out->loc_width = loc->size_x > 0 ? loc->size_x : 1;
            out->loc_length = loc->size_z > 0 ? loc->size_z : 1;
            out->forceapproach = force;
        }
        else
        {
            out->loc_angle = loc->angle;
            out->loc_shape = shape + 1;
        }
        return;
    }

    collision_approach_from_shape(
        shape, loc->angle, loc->size_x, loc->size_z, force, 1, out);
}

void
ToriRSServer_SceneNpcApproach(
    int size,
    struct CollisionApproach* out)
{
    struct ToriRS_FeatureTable const* features = ToriRSServer_SceneFeatures();
    int s;

    assert(out);
    s = features->npc_approach_uses_size && size > 0 ? size : 1;
    if( features->approach_model == TORIRS_APPROACH_RECT )
        collision_approach_from_shape(-2, 0, s, s, 0, 1, out);
    else
    {
        memset(out, 0, sizeof(*out));
        out->mover_size = 1;
        out->kind = COLL_APPROACH_LEGACY_SHAPE;
        out->loc_width = s;
        out->loc_length = s;
    }
}

void
ToriRSServer_SceneObjApproach(
    int retry_adjacent,
    struct CollisionApproach* out)
{
    struct ToriRS_FeatureTable const* features = ToriRSServer_SceneFeatures();

    assert(out);
    memset(out, 0, sizeof(*out));
    out->mover_size = 1;
    if( !retry_adjacent )
    {
        out->kind = COLL_APPROACH_EXACT;
        return;
    }
    if( features->approach_model == TORIRS_APPROACH_RECT )
    {
        /* Adjacent pickup retry: exclusive 1x1 so standing on the pile is the
         * EXACT attempt, and this arm only accepts a cardinal neighbour. */
        collision_approach_from_shape(-2, 0, 1, 1, 0, 1, out);
    }
    else
    {
        out->kind = COLL_APPROACH_LEGACY_SHAPE;
        out->loc_width = 1;
        out->loc_length = 1;
    }
}

void
ToriRSServer_SceneOpNearestOpts(struct CollisionNearestOpts* out)
{
    struct ToriRS_FeatureTable const* features = ToriRSServer_SceneFeatures();

    assert(out);
    out->range = features->op_click_nearest_range;
    out->max_dist = 100;
    out->rank_by_rect_distance = features->nearest_ranks_by_rect_distance;
    /* Op clicks never take the whole-flood last resort (that is a ground/minimap
     * feature, see SceneGroundNearestOpts); write it so a caller's stack
     * struct never carries garbage into collision_map_route_tiles. */
    out->unbounded = 0;
}

void
ToriRSServer_SceneGroundNearestOpts(struct CollisionNearestOpts* out)
{
    struct ToriRS_FeatureTable const* features = ToriRSServer_SceneFeatures();

    assert(out);
    collision_nearest_opts_from_model(features->ground_click_nearest_model, out);
    /* The click landed where no route can end: walk as close as the flood got
     * rather than not at all. Ground/minimap only — see the field. */
    out->unbounded = features->ground_click_nearest_unbounded;
}

static void
route_trace(
    int level,
    int from_x,
    int from_z,
    int to_x,
    int to_z,
    int steps,
    int nearest,
    int arrive_x,
    int arrive_z)
{
    if( !getenv("TORIRSSERVER_VERBOSE") )
        return;
    fprintf(stderr,
            "torirsserver: route level=%d from=%d,%d to=%d,%d steps=%d nearest=%d arrive=%d,%d\n",
            level, from_x, from_z, to_x, to_z, steps, nearest, arrive_x, arrive_z);
}

/*
 * What a player's route may not enter: the npcs that block players
 * (`blockwalk=all`, COLL_FLAG_BLOCK_NPC_AND_PLAYERS), the same bit the
 * player's own step refuses (`player_travel_extra`). Routing through them
 * walked a click into the npc and left the player standing at its edge with
 * the rest of the route refused, where the route should have gone around.
 *
 * A player who already stands under one (it walked onto them) routes as
 * before: every tile around them is blocked, and refusing them all would
 * leave them no way out.
 */
static int
scene_player_enter_block(
    struct CollisionMap* map,
    int x,
    int z)
{
    assert(map);
    if( collision_map_tile(map, x, z) & COLL_FLAG_BLOCK_NPC_AND_PLAYERS )
        return 0;
    return COLL_FLAG_BLOCK_NPC_AND_PLAYERS;
}

int
ToriRSServer_SceneRoute(
    int level,
    int from_x,
    int from_z,
    int to_x,
    int to_z,
    int* path_x,
    int* path_z,
    int max_steps)
{
    int view_x;
    int view_z;
    struct CollisionMap* map = scene_route_view(level, from_x, from_z, to_x, to_z, &view_x, &view_z);
    int steps;
    int nearest = 0;
    int arrive_x = to_x;
    int arrive_z = to_z;

    if( from_x == to_x && from_z == to_z )
        return 0;

    if( !map )
    {
        /* No collision anywhere (cache missing): the announced open-field
         * fallback. */
        if( !square_any_loaded() )
            return route_straight(from_x, from_z, to_x, to_z, path_x, path_z, max_steps);
        /* Collision exists but no one window covers both endpoints: the target
         * is unreachable — do not straight-line through walls the map has not
         * been asked about. */
        route_trace(level, from_x, from_z, to_x, to_z, -1, 0, to_x, to_z);
        return -1;
    }

    {
        /*
         * The unreachable fallback for a bare ground / minimap click. Under the
         * osrs era this is the official BOX10_RECT search, which is what makes
         * a click across a river or into a walled compound walk the player up
         * to the obstacle instead of doing nothing: the modern client sends
         * MOVE_GAMECLICK and no path, so every bit of "as close as it can get"
         * is decided right here.
         */
        struct CollisionNearestOpts nearest_opts;

        ToriRSServer_SceneGroundNearestOpts(&nearest_opts);
        steps = collision_map_route_tiles_blocked(
            map, from_x - view_x, from_z - view_z, to_x - view_x,
            to_z - view_z, NULL, &nearest_opts,
            scene_player_enter_block(map, from_x - view_x, from_z - view_z),
            path_x, path_z, max_steps, &nearest, &arrive_x, &arrive_z);
    }
    if( steps < 0 )
    {
        route_trace(level, from_x, from_z, to_x, to_z, -1, 0, to_x, to_z);
        return -1;
    }
    for( int i = 0; i < steps; i++ )
    {
        path_x[i] += view_x;
        path_z[i] += view_z;
    }
    arrive_x += view_x;
    arrive_z += view_z;
    route_trace(level, from_x, from_z, to_x, to_z, steps, nearest, arrive_x, arrive_z);
    return steps;
}

int
ToriRSServer_SceneRouteOp(
    int level,
    int from_x,
    int from_z,
    int to_x,
    int to_z,
    struct CollisionApproach const* approach,
    int* path_x,
    int* path_z,
    int max_steps,
    int* out_arrive_x,
    int* out_arrive_z)
{
    int view_x;
    int view_z;
    struct CollisionMap* map = scene_route_view(level, from_x, from_z, to_x, to_z, &view_x, &view_z);
    struct CollisionNearestOpts nearest_opts;
    int steps;
    int nearest = 0;
    int arrive_x = to_x;
    int arrive_z = to_z;

    assert(approach);
    assert(path_x);
    assert(path_z);

    if( from_x == to_x && from_z == to_z &&
        ( !map || collision_map_reached(map, from_x - view_x, from_z - view_z,
                                        to_x - view_x, to_z - view_z,
                                        approach) ) )
    {
        if( out_arrive_x )
            *out_arrive_x = from_x;
        if( out_arrive_z )
            *out_arrive_z = from_z;
        return 0;
    }

    if( !map )
    {
        /* Same split as ToriRSServer_SceneRoute: open-field fallback only when
         * no collision exists anywhere; otherwise out-of-window is a refusal. */
        if( !square_any_loaded() )
            return route_straight(from_x, from_z, to_x, to_z, path_x, path_z, max_steps);
        route_trace(level, from_x, from_z, to_x, to_z, -1, 0, to_x, to_z);
        return -1;
    }

    ToriRSServer_SceneOpNearestOpts(&nearest_opts);
    steps = collision_map_route_tiles_blocked(
        map, from_x - view_x, from_z - view_z, to_x - view_x,
        to_z - view_z, approach, &nearest_opts,
        scene_player_enter_block(map, from_x - view_x, from_z - view_z), path_x,
        path_z, max_steps, &nearest, &arrive_x, &arrive_z);
    if( steps < 0 )
    {
        route_trace(level, from_x, from_z, to_x, to_z, -1, 0, to_x, to_z);
        return -1;
    }
    for( int i = 0; i < steps; i++ )
    {
        path_x[i] += view_x;
        path_z[i] += view_z;
    }
    arrive_x += view_x;
    arrive_z += view_z;
    if( out_arrive_x )
        *out_arrive_x = arrive_x;
    if( out_arrive_z )
        *out_arrive_z = arrive_z;
    route_trace(level, from_x, from_z, to_x, to_z, steps, nearest, arrive_x, arrive_z);
    return steps;
}

int
ToriRSServer_SceneRouteSized(
    int level,
    int from_x,
    int from_z,
    int to_x,
    int to_z,
    struct CollisionApproach const* approach,
    int extra_flag,
    int coll_type,
    int* path_x,
    int* path_z,
    int max_steps,
    int* out_arrive_x,
    int* out_arrive_z)
{
    int view_x;
    int view_z;
    struct CollisionMap* map = scene_route_view(level, from_x, from_z, to_x, to_z, &view_x, &view_z);
    int arrive_x = to_x;
    int arrive_z = to_z;
    int steps;

    assert(approach);
    assert(approach->mover_size >= 1);
    assert(path_x);
    assert(path_z);
    assert(max_steps > 0);
    /* No window covering both ends is no route: never a straight line
     * through walls nobody has built. */
    if( !map )
    {
        route_trace(level, from_x, from_z, to_x, to_z, -1, 0, to_x, to_z);
        return -1;
    }
    steps = collision_map_route_tiles_sized(
        map, from_x - view_x, from_z - view_z, to_x - view_x,
        to_z - view_z, approach, approach->mover_size, extra_flag, coll_type, path_x,
        path_z, max_steps, &arrive_x, &arrive_z);
    if( steps < 0 )
    {
        route_trace(level, from_x, from_z, to_x, to_z, -1, 0, to_x, to_z);
        return -1;
    }
    for( int i = 0; i < steps; i++ )
    {
        path_x[i] += view_x;
        path_z[i] += view_z;
    }
    arrive_x += view_x;
    arrive_z += view_z;
    if( out_arrive_x )
        *out_arrive_x = arrive_x;
    if( out_arrive_z )
        *out_arrive_z = arrive_z;
    route_trace(level, from_x, from_z, to_x, to_z, steps, 0, arrive_x, arrive_z);
    return steps;
}

/*
 * Melee reach between a 1x1 attacker square and an entity's footprint: the
 * reference's reachRectangle for an entity target (shape -2, exclusive -- never
 * on the footprint, never across a corner) with the SHARED EDGE's wall bit
 * read. LostCity decides every melee op this way (PathingEntity
 * inOperableDistance -> ReachStrategy.reached, rsmod reachExclusiveRectangle):
 * a monster behind a closed door or a fence is not in reach of the player on
 * the other side, and neither is the player in reach of it.
 *
 * Where no collision window covers the two squares there is no wall to read,
 * and the caller's own footprint test (flush and cardinal) is the whole answer,
 * so this answers yes.
 */
int
ToriRSServer_SceneMeleeReached(
    int level,
    int x,
    int z,
    int dst_x,
    int dst_z,
    int dst_size)
{
    int view_x;
    int view_z;
    struct CollisionMap* map = scene_view(level, x, z, dst_x, dst_z, LOC_REACH, &view_x, &view_z);
    struct CollisionApproach approach = {
        .kind = COLL_APPROACH_RECT_EXCLUSIVE,
        .loc_width = dst_size > 0 ? dst_size : 1,
        .loc_length = dst_size > 0 ? dst_size : 1,
        .mover_size = 1,
    };

    if( !map )
        return 1;
    return collision_map_reached(map, x - view_x, z - view_z,
                                 dst_x - view_x, dst_z - view_z, &approach);
}

int
ToriRSServer_SceneReached(
    int level,
    int x,
    int z,
    int dst_x,
    int dst_z,
    struct CollisionApproach const* approach)
{
    int view_x;
    int view_z;
    struct CollisionMap* map = scene_view(level, x, z, dst_x, dst_z, LOC_REACH, &view_x, &view_z);

    if( !map )
    {
        if( !square_any_loaded() )
        {
            /* No collision anywhere: fall back to Chebyshev adjacent / exact
             * for EXACT. */
            int dx = x - dst_x;
            int dz = z - dst_z;
            if( dx < 0 )
                dx = -dx;
            if( dz < 0 )
                dz = -dz;
            /* null-sentinel: no approach rule: the exact tile */
            if( !approach || approach->kind == COLL_APPROACH_EXACT )
                return dx == 0 && dz == 0;
            return dx <= 1 && dz <= 1 && !(dx == 1 && dz == 1);
        }
        return 0;
    }
    return collision_map_reached(map, x - view_x, z - view_z,
                                 dst_x - view_x, dst_z - view_z, approach);
}

/* ------------------------------------------------------------------ */
/* Store checks (tests)                                                */
/* ------------------------------------------------------------------ */

/* The tiles of the area that a fresh build fills honestly. Not its outer
 * ring, which collision_map_reset paints as the edge; and not the strip along
 * its west and south sides, where a large loc whose origin lies outside the
 * area should reach in but is never read -- the very thing the store's squares
 * get right by reading their neighbours. */
static int
area_interior(
    int ax,
    int az)
{
    return ax >= LOC_REACH + 1 && az >= LOC_REACH + 1 && ax < SCENE_TILES - 1 &&
           az < SCENE_TILES - 1;
}

/* Is (x, z) within `reach` tiles of a map square edge? */
static int
near_square_edge(
    int x,
    int z,
    int reach)
{
    int lx = x & 63;
    int lz = z & 63;

    return lx < reach || lx >= SQUARE_TILES - reach || lz < reach || lz >= SQUARE_TILES - reach;
}

int
ToriRSServer_SceneDebugCompareFresh(
    struct RSCache_Dat2Disk* disk,
    int zone_x,
    int zone_z,
    struct ToriRSServerSceneCompare* out)
{
    struct CollisionMap* fresh;
    int printed = 0;

    assert(disk);
    assert(out);
    memset(out, 0, sizeof(*out));
    /* The reference: one area built straight from the cache with this view in
     * its interior, the way every window used to be -- one build stamping both
     * sides of every square edge inside it. */
    area_build_cache(disk, zone_x, zone_z);
    fresh = g_collision[0];

    for( int ax = 0; ax < SCENE_TILES; ax++ )
        for( int az = 0; az < SCENE_TILES; az++ )
        {
            int x = g_base_x + ax;
            int z = g_base_z + az;

            if( !area_interior(ax, az) || !square_of(x, z) )
                continue;
            for( int level = 0; level < SCENE_LEVELS; level++ )
                for( int boat = 0; boat < 2; boat++ )
                {
                    int got;
                    int want = collision_map_tile(boat ? g_boat_collision[level] : g_collision[level],
                                                  ax, az);

                    store_tile(level, boat, x, z, &got);
                    out->tiles++;
                    if( got == want )
                        continue;
                    out->tile_mismatches++;
                    if( printed++ < 8 )
                        fprintf(stderr,
                                "  store differs at %d,%d level %d %s: store 0x%x, fresh 0x%x\n",
                                x, z, level, boat ? "boat" : "walk", got, want);
                }
        }

    /* Steps across and along every square edge in the interior, sizes 1-3:
     * the step check reads a tile's neighbours, which on an edge are in the
     * other square. */
    for( int ax = LOC_REACH + 4; ax < SCENE_TILES - 4; ax++ )
        for( int az = LOC_REACH + 4; az < SCENE_TILES - 4; az++ )
        {
            int x = g_base_x + ax;
            int z = g_base_z + az;

            if( !near_square_edge(x, z, 3) || !square_of(x, z) )
                continue;
            for( int size = 1; size <= 3; size++ )
                for( int dir = 0; dir < 8; dir++ )
                {
                    int want = collision_map_can_travel_typed(fresh, ax, az, k_step_dx[dir],
                                                              k_step_dz[dir], size, 0,
                                                              COLL_TYPE_NORMAL);
                    int got = ToriRSServer_SceneCanTravel(0, x, z, k_step_dx[dir], k_step_dz[dir],
                                                         size, 0);

                    out->steps++;
                    if( got == want )
                        continue;
                    out->step_mismatches++;
                    if( printed++ < 8 )
                        fprintf(stderr, "  step differs at %d,%d dir %d size %d: store %d, fresh %d\n",
                                x, z, dir, size, got, want);
                }
        }

    /* Lines of sight and walk that cross an edge, from every edge tile to a
     * spread of tiles on the far side. */
    for( int ax = LOC_REACH + 12; ax < SCENE_TILES - 12; ax++ )
        for( int az = LOC_REACH + 12; az < SCENE_TILES - 12; az++ )
        {
            int x = g_base_x + ax;
            int z = g_base_z + az;
            int along_x = (x & 63) == 63;
            int along_z = (z & 63) == 63;

            if( !along_x && !along_z )
                continue;
            for( int d = -6; d <= 6; d += 3 )
            {
                int dx = along_x ? 7 : d;
                int dz = along_x ? d : 7;
                int want_los = collision_map_line_of_sight(fresh, ax - 4, az - 1, ax + dx, az + dz,
                                                           1, 1, 1, 1, 0);
                int got_los = ToriRSServer_SceneLineOfSight(0, x - 4, z - 1, x + dx, z + dz, 1, 1,
                                                          1, 1, 0);
                int want_low = collision_map_line_of_walk(fresh, ax - 4, az - 1, ax + dx, az + dz,
                                                          1, 1, 1, 1, 0);
                int got_low = ToriRSServer_SceneLineOfWalk(0, x - 4, z - 1, x + dx, z + dz, 1, 1,
                                                         1, 1, 0);

                out->lines += 2;
                if( want_los != got_los || want_low != got_low )
                {
                    out->line_mismatches++;
                    if( printed++ < 8 )
                        fprintf(stderr,
                                "  line differs %d,%d -> %d,%d: sight %d/%d walk %d/%d (store/fresh)\n",
                                x - 4, z - 1, x + dx, z + dz, got_los, want_los, got_low, want_low);
                }
            }
        }
    return 1;
}

/*
 * Routes across square edges: a route searched on the fresh area and the same
 * route searched on the store's view of the same 104x104 must arrive at the
 * same tile by the same number of steps. The store's view is the bound
 * window's, so bind a window at (zone_x, zone_z) first.
 */
int
ToriRSServer_SceneDebugCompareRoutes(
    struct RSCache_Dat2Disk* disk,
    int zone_x,
    int zone_z,
    struct ToriRSServerSceneCompare* out)
{
    static int fresh_x[512], fresh_z[512], store_x[512], store_z[512];
    struct CollisionNearestOpts nearest;
    int printed = 0;

    assert(disk);
    assert(out);
    area_build_cache(disk, zone_x, zone_z);
    ToriRSServer_SceneOpNearestOpts(&nearest);
    for( int ax = LOC_REACH + 20; ax < SCENE_TILES - 20; ax += 3 )
        for( int az = LOC_REACH + 20; az < SCENE_TILES - 20; az += 3 )
        {
            int x = g_base_x + ax;
            int z = g_base_z + az;
            int fresh_used = 0, store_used = 0;
            int fresh_ax = 0, fresh_az = 0, store_ax = 0, store_az = 0;
            int fresh_steps;
            int store_steps;
            int view_x;
            int view_z;
            struct CollisionMap* view;

            if( !near_square_edge(x, z, 4) )
                continue;
            /* Across the nearest edge and back a little: 14 tiles east and 9
             * north, so the search has to cross at least one edge. */
            fresh_steps = collision_map_route_tiles(g_collision[0], ax - 7, az - 5, ax + 7, az + 4,
                                                   NULL, &nearest, fresh_x, fresh_z, 512,
                                                   &fresh_used, &fresh_ax, &fresh_az);
            view = scene_route_view(0, x - 7, z - 5, x + 7, z + 4, &view_x, &view_z);
            if( !view )
                continue;
            store_steps = collision_map_route_tiles(view, x - 7 - view_x, z - 5 - view_z,
                                                   x + 7 - view_x, z + 4 - view_z, NULL, &nearest,
                                                   store_x, store_z, 512, &store_used, &store_ax,
                                                   &store_az);
            out->routes++;
            if( fresh_steps == store_steps && fresh_used == store_used &&
                fresh_ax + g_base_x == store_ax + view_x && fresh_az + g_base_z == store_az + view_z )
                continue;
            out->route_mismatches++;
            if( printed++ < 8 )
                fprintf(stderr,
                        "  route differs from %d,%d: store %d steps to %d,%d, fresh %d steps to %d,%d\n",
                        x - 7, z - 5, store_steps, store_ax + view_x, store_az + view_z, fresh_steps,
                        fresh_ax + g_base_x, fresh_az + g_base_z);
        }
    return 1;
}

/* A loc, in the store, whose collision crosses a square edge: a wall-shaped
 * map loc on an edge tile, or a large loc reaching over one. -1 if none
 * around (x, z). `skip` passes over that many earlier matches. */
int
ToriRSServer_SceneDebugFindEdgeLoc(
    int x,
    int z,
    int skip)
{
    struct SceneSquare* square = square_of(x, z);

    if( !square )
        return -1;
    for( int i = 0; i < square->loc_count; i++ )
    {
        const struct ToriRSServerSceneLoc* loc = &square->locs[i];
        int x0, z0, x1, z1;
        const struct RSCache_Dat2ConfigLoc* config = loc_config(loc->loc_id);

        if( !loc->active || !loc->is_static || loc->level != 0 || !config ||
            !config->declared_blocks_walk )
            continue;
        loc_stamp_box(loc, &x0, &z0, &x1, &z1);
        /* Its stamp, inner tiles included, must touch two squares. */
        if( ((x0 + 1) >> 6) == (x1 >> 6) && ((z0 + 1) >> 6) == (z1 >> 6) &&
            (x0 >> 6) == ((x0 + 1) >> 6) && (z0 >> 6) == ((z0 + 1) >> 6) )
            continue;
        if( skip-- > 0 )
            continue;
        return loc_handle(square, i);
    }
    return -1;
}

/*
 * After a runtime change to `handle`'s loc: build a fresh area around it, make
 * the same change there with the same stamp code, and count the tiles of its
 * stamp (plus a margin) where the store disagrees. `replace_id` < 0 means the
 * loc was removed; otherwise it was replaced by that id at `replace_angle`.
 */
int
ToriRSServer_SceneDebugCheckChange(
    struct RSCache_Dat2Disk* disk,
    int x,
    int z,
    int level,
    int shape,
    int replace_id,
    int replace_angle)
{
    struct ToriRSServerSceneLoc* found = NULL;
    int mismatches = 0;
    int x0, z0, x1, z1;

    assert(disk);
    /* Centred on the loc: zone origin so the area's base is 52 tiles west. */
    area_build_cache(disk, ((x - 52) >> 3) + 6, ((z - 52) >> 3) + 6);
    for( int i = 0; i < g_loc_count; i++ )
        if( g_locs[i].x == x && g_locs[i].z == z && g_locs[i].level == level &&
            g_locs[i].shape == shape && g_locs[i].is_static )
            found = &g_locs[i];
    if( !found )
        return -1;
    apply_loc_collision(found, 0);
    found->active = 0;
    if( replace_id >= 0 )
    {
        const struct RSCache_Dat2ConfigLoc* config = loc_config(replace_id);

        assert(config);
        found->active = 1;
        found->loc_id = replace_id;
        found->angle = replace_angle;
        found->size_x = (replace_angle & 1) ? config->size_z : config->size_x;
        found->size_z = (replace_angle & 1) ? config->size_x : config->size_z;
        apply_loc_collision(found, 1);
    }
    loc_stamp_box(found, &x0, &z0, &x1, &z1);
    for( int tx = x0 - 2; tx <= x1 + 2; tx++ )
        for( int tz = z0 - 2; tz <= z1 + 2; tz++ )
            for( int lvl = 0; lvl < SCENE_LEVELS; lvl++ )
            {
                int got;
                int want = collision_map_tile(g_collision[lvl], tx - g_base_x, tz - g_base_z);

                if( !store_tile(lvl, 0, tx, tz, &got) )
                    continue;
                /* Occupancy is the world's, and this check runs without one. */
                if( got == want )
                    continue;
                if( mismatches++ < 6 )
                    fprintf(stderr, "  change differs at %d,%d level %d: store 0x%x, fresh 0x%x\n",
                            tx, tz, lvl, got, want);
            }
    return mismatches;
}

/* Drop square (sx, sz) and load it again from the cache, keeping who holds
 * it: what a square goes through when it lingers out and is needed again. */
int
ToriRSServer_SceneDebugReloadSquare(
    struct RSCache_Dat2Disk* disk,
    int sx,
    int sz)
{
    assert(disk);
    return square_reload(disk, sx, sz);
}

/*
 * The live reload's squares (docs/MAPED_DESIGN.html #run, "Map squares"): what
 * was the debug hook above, maintained. A square the store holds is dropped
 * and read again from the cache -- the build wrote a new one -- with its
 * collision restamped and its locs re-read, and every window that held it
 * holds the fresh copy. A square nobody holds needs nothing: the next load
 * reads the cache as it now is.
 *
 * The windows' derived views (the collision copies a player routes on) are
 * the world's to rebuild (ToriRSServer_WorldReloadSquares), as is the client's
 * REBUILD.
 */
int
ToriRSServer_SceneReloadSquares(
    struct RSCache_Dat2Disk* disk,
    const int* map_x,
    const int* map_z,
    int count,
    int* out_resident)
{
    int reloaded = 0;
    int resident = 0;

    if( count <= 0 )
    {
        if( out_resident )
            *out_resident = 0;
        return 0;
    }
    assert(disk);
    assert(map_x);
    assert(map_z);
    for( int i = 0; i < count; i++ )
    {
        if( !square_at(map_x[i], map_z[i]) )
        {
            reloaded++;
            continue;
        }
        resident++;
        if( square_reload(disk, map_x[i], map_z[i]) )
            reloaded++;
        else
            fprintf(stderr, "torirsserver: reload: m%d_%d did not load again from the cache\n",
                    map_x[i], map_z[i]);
    }
    if( out_resident )
        *out_resident = resident;
    return reloaded;
}

int
ToriRSServer_SceneWindowCoversSquare(
    const struct ToriRSServerSceneWindow* window,
    int sx,
    int sz)
{
    int x0;
    int z0;

    assert(window);
    if( window->base_x < 0 )
        return 0;
    x0 = sx * SQUARE_TILES;
    z0 = sz * SQUARE_TILES;
    return window->base_x < x0 + SQUARE_TILES && x0 < window->base_x + TORIRSSERVER_SCENE_TILES &&
           window->base_z < z0 + SQUARE_TILES && z0 < window->base_z + TORIRSSERVER_SCENE_TILES;
}

static int
square_reload(
    struct RSCache_Dat2Disk* disk,
    int sx,
    int sz)
{
    struct SceneSquare* square = square_at(sx, sz);
    struct SceneSquare* again;
    int interest;
    struct ToriRSServerSceneWindow* holders[TORIRSSERVER_SCENE_WINDOW_MAX];
    int holder_slot[TORIRSSERVER_SCENE_WINDOW_MAX];
    int holder_count = 0;

    if( !square )
        return 0;
    interest = square->interest;
    for( int i = 0; i < g_window_top; i++ )
    {
        if( !g_windows[i] )
            continue;
        for( int h = 0; h < g_windows[i]->held_count; h++ )
            if( g_windows[i]->held[h] == square )
            {
                holders[holder_count] = g_windows[i];
                holder_slot[holder_count++] = h;
            }
    }
    square->interest = 0;
    square_revert_edges(square);
    square_free(square);
    again = square_load(disk, sx, sz);
    again->interest = interest;
    for( int i = 0; i < holder_count; i++ )
        holders[i]->held[holder_slot[i]] = again;
    return 1;
}

/*
 * Walk the locs of the bound window's view: every loc record whose origin is in
 * its 104x104, square by square in the order the window holds them. Start with
 * -1; -1 back means done. What a loop over a window's slots 0, 1, 2, ... was,
 * now that a slot is a handle into the store.
 */
int
ToriRSServer_SceneLocNext(int after)
{
    struct ToriRSServerSceneWindow* window = ToriRSServer_SceneBoundWindow();
    int held = 0;
    int index = 0;

    if( window->base_x < 0 )
        return -1;
    if( after >= 0 )
    {
        int at;
        struct SceneSquare* square = loc_handle_square(after, &at);

        if( !square )
            return -1;
        for( held = 0; held < window->held_count && window->held[held] != square; held++ )
            ;
        if( held == window->held_count )
            return -1;
        index = at + 1;
    }
    for( ; held < window->held_count; held++, index = 0 )
    {
        struct SceneSquare* square = window->held[held];

        for( ; index < square->loc_count; index++ )
            if( window_contains(window, square->locs[index].x, square->locs[index].z) )
                return loc_handle(square, index);
    }
    return -1;
}

/*
 * Write tiles of a map ToriRSServer_SceneCollision / SceneBoatCollision handed
 * out back into the store: the tiles [x0..x1] x [z0..z1] (absolute,
 * inclusive) that a caller changed in it. Those maps are copies of the store,
 * so a change made to one is a proposal until it is committed.
 */
void
ToriRSServer_SceneCollisionCommit(
    int level,
    int boat,
    int x0,
    int z0,
    int x1,
    int z1)
{
    struct SceneView* view;

    assert(level >= 0);
    assert(level < SCENE_LEVELS);
    assert(boat == 0 || boat == 1);
    view = &g_window_view[boat][level];
    assert(view->map.flags);
    for( int x = x0; x <= x1; x++ )
        for( int z = z0; z <= z1; z++ )
        {
            struct SceneSquare* square = square_of(x, z);
            int vx = x - view->base_x;
            int vz = z - view->base_z;

            if( !square || vx < 0 || vz < 0 || vx >= view->map.size_x || vz >= view->map.size_z )
                continue;
            (boat ? square->boat[level] : square->walk[level])[(x & 63) * SQUARE_TILES + (z & 63)] =
                view->map.flags[collision_map_index_at(&view->map, vx, vz)];
        }
}
