#include "painters.h"
#include "toridraw_types.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"

#include "painters_i.h"
#include "scene_occluders.h"

#include <assert.h>
#include <limits.h>
#include <stdbool.h>

struct TorirsPaintCensus g_torirs_paint_census;
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// clang-format off
#include "painters_intqueue.u.c"
#include "painters_cullmap.u.c"
#include "painters_cullspan.u.c"
// clang-format on

/* Uncomment to disable all cullmap visibility checks (every tile treated as visible). */
// #define DISABLE_CULLMAPS 1

static inline void
init_painter_tile(
    struct GridCell* tile,
    int slevel)
{
    painters_tile_set_visible_gte_level(tile, (uint8_t)slevel);
    painters_tile_set_paintgrid_level(tile, (uint8_t)slevel);
    painters_tile_set_mesh_level(tile, (uint8_t)slevel);
    painters_tile_set_flags(tile, 0);
    /* Its own mesh and nothing else until the world build says otherwise. */
    tile->terrain_levels = (uint8_t)(1u << (slevel & 3));
    tile->spans = 0;
    /* Holds nothing: the shared empty record. */
    tile->content = 0;
}

static inline bool
tile_is_east_inbounds(
    int tile_sx,
    int camera_sx,
    int max_draw_x)
{
    return tile_sx >= camera_sx && tile_sx + 1 < max_draw_x;
}

static inline bool
tile_is_west_inbounds(
    int tile_sx,
    int camera_sx,
    int min_draw_x)
{
    return tile_sx <= camera_sx && tile_sx - 1 >= min_draw_x;
}

static inline bool
tile_is_north_inbounds(
    int tile_sz,
    int camera_sz,
    int max_draw_z)
{
    return tile_sz >= camera_sz && tile_sz + 1 < max_draw_z;
}

static inline bool
tile_is_south_inbounds(
    int tile_sz,
    int camera_sz,
    int min_draw_z)
{
    return tile_sz <= camera_sz && tile_sz - 1 >= min_draw_z;
}

static inline bool
tile_inward_east_inbounds(
    int tile_sx,
    int camera_sx,
    int max_draw_x)
{
    return tile_sx <= camera_sx && tile_sx + 1 < max_draw_x;
}

static inline bool
tile_inward_west_inbounds(
    int tile_sx,
    int camera_sx,
    int min_draw_x)
{
    return tile_sx >= camera_sx && tile_sx - 1 >= min_draw_x;
}

static inline bool
tile_inward_north_inbounds(
    int tile_sz,
    int camera_sz,
    int max_draw_z)
{
    return tile_sz <= camera_sz && tile_sz + 1 < max_draw_z;
}

static inline bool
tile_inward_south_inbounds(
    int tile_sz,
    int camera_sz,
    int min_draw_z)
{
    return tile_sz >= camera_sz && tile_sz - 1 >= min_draw_z;
}

/* Mode ctx init/free (defined in painters_*.u.c, included later in this TU). */

static int
bucket_ctx_init(struct Painter* painter);
static void
bucket_ctx_free(struct Painter* painter);
static int
w3d_ctx_init(struct Painter* painter);
static void
w3d_ctx_free(struct Painter* painter);
static int
distmetric_ctx_init(struct Painter* painter);
static void
distmetric_ctx_free(struct Painter* painter);

static int
scenery_min_dist_sq_cam(
    const struct PaintersElement* el,
    int cam_sx,
    int cam_sz)
{
    int min_dist_sq = INT_MAX;
    for( int tx = 0; tx < el->_scenery.size_x; tx++ )
    {
        for( int tz = 0; tz < el->_scenery.size_z; tz++ )
        {
            int dx = (el->sx + tx) - cam_sx;
            int dz = (el->sz + tz) - cam_sz;
            int d = dx * dx + dz * dz;
            if( d < min_dist_sq )
                min_dist_sq = d;
        }
    }
    return min_dist_sq;
}

/* Ascending min corner dist^2 - farthest first (painter's algorithm). This is
 * the only scenery order left: the qsort variant it replaced needed three
 * file-scope statics to smuggle the painter and camera into the comparator,
 * and an outer paint, still live below the descent, would have found them
 * rewritten by the inner one the moment PNTR_CMD_BEGIN_WORLD landed. */
static void
scenery_queue_insertion_sort(
    int* queue,
    int len,
    struct Painter* painter,
    int cam_sx,
    int cam_sz)
{
    for( int i = 1; i < len; i++ )
    {
        int val = queue[i];
        int d_val = scenery_min_dist_sq_cam(&painter->elements[val], cam_sx, cam_sz);
        int j = i - 1;
        while( j >= 0 )
        {
            int d_j = scenery_min_dist_sq_cam(&painter->elements[queue[j]], cam_sx, cam_sz);
            if( d_j <= d_val )
                break;
            queue[j + 1] = queue[j];
            j--;
        }
        queue[j + 1] = val;
    }
}

static inline int
painter_push_element(struct Painter* painter)
{
    int element = painter->element_count++;
    /* A tile names its walls, decor and scenery chain nodes by this index in
     * a PainterIndex (struct GridContent, struct SceneryNode): past
     * PAINTER_INDEX_MAX it would wrap negative and name another element. The
     * add asked painter_room first, so this holds in a release build too. It
     * counts this painter's registrations, not scene element ids, so two
     * scenes resident at once (a background rebuild's staging world has its
     * own painter) do not add up here. */
    assert(element < painter->element_limit);
    if( element >= painter->element_capacity )
    {
        painter->element_capacity *= 2;
        painter->elements = ToriMem_Realloc(
            ToriMem_Scene(),
            painter->elements,
            painter->element_capacity * sizeof(struct PaintersElement));

        painter->element_paints = ToriMem_Realloc(
            ToriMem_Scene(),
            painter->element_paints,
            painter->element_capacity * sizeof(struct ElementPaint));
    }
    memset(&painter->elements[element], 0, sizeof(struct PaintersElement));
    return element;
}

static inline int
painter_coord_idx(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel)
{
    assert(sx >= 0);
    assert(sz >= 0);
    assert(slevel >= 0);
    assert(sx < painter->width);
    assert(sz < painter->height);
    assert(slevel < painter->levels);

    return sx + sz * painter->width + slevel * painter->width * painter->height;
}

/* Clears tile_paints only in [min_x,max_x)×[min_z,max_z)×[0,max_level). */
static void
painter_clear_tile_paints_region(
    struct Painter* painter,
    int min_draw_x,
    int max_draw_x,
    int min_draw_z,
    int max_draw_z,
    int max_level)
{
    for( int s = 0; s < max_level; s++ )
    {
        for( int z = min_draw_z; z < max_draw_z; z++ )
        {
            int base = painter_coord_idx(painter, min_draw_x, z, s);
            memset(
                &painter->tile_paints[base],
                0,
                (size_t)(max_draw_x - min_draw_x) * sizeof(struct TilePaint));
        }
    }
}

static inline int
step_idx_east(
    struct Painter* painter,
    int tile_idx)
{
    (void)painter;
    return tile_idx + 1;
}

static inline int
step_idx_west(
    struct Painter* painter,
    int tile_idx)
{
    (void)painter;
    return tile_idx - 1;
}

static inline int
step_idx_north(
    struct Painter* painter,
    int tile_idx)
{
    return tile_idx + painter->width;
}

static inline int
step_idx_south(
    struct Painter* painter,
    int tile_idx)
{
    return tile_idx - painter->width;
}

static inline int
step_idx_up(
    struct Painter* painter,
    int tile_idx)
{
    return tile_idx + painter->width * painter->height;
}

static inline int
step_idx_down(
    struct Painter* painter,
    int tile_idx)
{
    return tile_idx - painter->width * painter->height;
}

static void
scenery_pool_ensure(
    struct Painter* painter,
    int extra)
{
    if( painter->scenery_pool_count + extra <= painter->scenery_pool_capacity )
        return;
    int need = painter->scenery_pool_count + extra;
    int cap = painter->scenery_pool_capacity ? painter->scenery_pool_capacity : 256;
    /* A tile names its chain's head in a PainterIndex (struct GridContent),
     * as it names its elements (painter_push_element); the add asked
     * painter_room first. */
    assert(need <= painter->scenery_limit);
    while( cap < need )
        cap *= 2;
    painter->scenery_pool = ToriMem_Realloc(
        ToriMem_Scene(), painter->scenery_pool, (size_t)cap * sizeof(struct SceneryNode));
    painter->scenery_pool_capacity = cap;
}

const char*
painter_pool_name(enum PainterPool pool)
{
    if( pool == PAINTER_POOL_ELEMENTS )
        return "element list";
    if( pool == PAINTER_POOL_SCENERY )
        return "scenery pool";
    if( pool == PAINTER_POOL_RECORDS )
        return "tile records";
    return "none";
}

/* Count a registration refused because `pool` is at `limit`: the element is
 * not drawn and nothing is linked. painter_refusal_flush says so. */
static int
painter_refuse(
    struct Painter* painter,
    enum PainterPool pool,
    int used,
    int limit)
{
    if( painter->refused_cycle == 0 )
    {
        painter->refused_pool = pool;
        painter->refused_used = used;
        painter->refused_limit = limit;
    }
    painter->refused_cycle++;
    return 0;
}

/* Room for one more element, `nodes` more scenery nodes and `records` more
 * tile records; when there is not, the refusal is counted and 0 returned. The
 * check is real in a release build: the asserts behind it (push_element,
 * scenery_pool_ensure, SceneGrid_ContentEnsure) are compiled out there, and an
 * index past its type's ceiling wraps into another element's slot. */
static int
painter_room(
    struct Painter* painter,
    int nodes,
    int records)
{
    if( painter->element_count >= painter->element_limit )
        return painter_refuse(painter, PAINTER_POOL_ELEMENTS, painter->element_count, painter->element_limit);
    if( painter->scenery_pool_count + nodes > painter->scenery_limit )
        return painter_refuse(painter, PAINTER_POOL_SCENERY, painter->scenery_pool_count, painter->scenery_limit);
    if( !SceneGrid_ContentRoom(&painter->grid, records, painter->record_limit) )
        return painter_refuse(painter, PAINTER_POOL_RECORDS, painter->grid.content_count, painter->record_limit);
    return 1;
}

/* Room for a single-slot element (a wall, decor, a ground object) on `tile`:
 * a record only when the tile holds nothing yet. */
static int
painter_room_tile(
    struct Painter* painter,
    int tile)
{
    return painter_room(painter, 0, SceneGrid_Cell(&painter->grid, tile)->content == 0 ? 1 : 0);
}

/* A chain walk took more steps than the pool has nodes: the chain is a cycle
 * (or names a node past the pool), and walking on would never end. A debug
 * build stops here; a release build empties the tile's chain -- its scenery is
 * not drawn, but the frame finishes -- and says so. */
static void
painter_chain_cut(
    struct Painter* painter,
    int tile_idx)
{
    assert(!"scenery chain longer than the pool: a cycle or a stale index");
    painter->chains_cut++;
    SceneGrid_ContentEnsure(&painter->grid, tile_idx)->scenery_head = -1;
    SceneGrid_Cell(&painter->grid, tile_idx)->spans = 0;
    TORIRS_ERR("painter: tile %d's scenery chain is corrupt (a cycle); it was emptied (%d so far)\n", tile_idx,
        painter->chains_cut);
}

/* A chain index is a live pool node. */
static inline int
painter_chain_node_ok(
    struct Painter const* painter,
    int32_t node)
{
    return node >= 0 && node < painter->scenery_pool_count;
}

/*
 * Append at the tail: every consumer walks scenery_head -> next, so tail insertion is what makes
 * the per-tile draw order equal the add order (locs come in map-file order; dynamics re-added
 * after painter_reset_to_static land after the statics on their tile). Prepending here reversed
 * both. Chains are a handful of nodes, so the walk is cheaper than carrying a tail index in the
 * tile's record.
 */
static void
scenery_append(
    struct Painter* painter,
    int tile_idx,
    PainterIndex element_idx,
    uint8_t span_flags)
{
    struct GridContent* content;

    scenery_pool_ensure(painter, 1);
    int idx = painter->scenery_pool_count++;
    painter->scenery_pool[idx] = (struct SceneryNode){
        .element_idx = element_idx,
        .span = span_flags,
        .next = -1,
    };

    content = SceneGrid_ContentEnsure(&painter->grid, tile_idx);
    if( content->scenery_head == -1 )
    {
        content->scenery_head = (PainterIndex)idx;
    }
    else
    {
        int32_t tail = content->scenery_head;
        int steps = painter->scenery_pool_count;
        while( painter_chain_node_ok(painter, tail) && painter->scenery_pool[tail].next != -1 && --steps > 0 )
            tail = painter->scenery_pool[tail].next;
        if( !painter_chain_node_ok(painter, tail) || painter->scenery_pool[tail].next != -1 )
        {
            painter_chain_cut(painter, tile_idx);
            content = SceneGrid_ContentEnsure(&painter->grid, tile_idx);
            content->scenery_head = (PainterIndex)idx;
        }
        else
            painter->scenery_pool[tail].next = idx;
    }

    SceneGrid_Cell(&painter->grid, tile_idx)->spans |= span_flags;
}

static void
tile_recalculate_spans(
    struct Painter* painter,
    int tile_idx)
{
    struct GridCell* cell = SceneGrid_Cell(&painter->grid, tile_idx);

    int steps = painter->scenery_pool_count;

    cell->spans = 0;
    for( int32_t n = SceneGrid_Content(&painter->grid, tile_idx)->scenery_head; n != -1;
         n = painter->scenery_pool[n].next )
    {
        if( !painter_chain_node_ok(painter, n) || --steps < 0 )
        {
            painter_chain_cut(painter, tile_idx);
            return;
        }
        cell->spans |= painter->scenery_pool[n].span;
    }
}

/*
 * Strip an element from a tile's chain without ever leaving a node at or
 * above `high_water` linked in place of a static one. Every unlink goes
 * through here -- the reset's (a dynamic element, so the pool can be
 * truncated to `high_water` afterwards) and painter_release_scenery's (a loc
 * change taking a static OR a dynamic element out mid-frame).
 *
 * The paint's scenery_chain_sort_once permutes (element, span) PAYLOADS
 * between a chain's nodes and leaves the links alone. After a sort the
 * dynamic element's payload may therefore sit in a node BELOW the static
 * high-water and a static payload in the node the dynamic add appended
 * ABOVE it. Unlinking by payload alone would then drop a static node and
 * leave the above-high-water node linked: the truncation hands that index
 * out again, the next append writes a fresh `next` into it, and the chain
 * is a cycle the paint walks forever (the 2026-09-01 freeze).
 *
 * So the node that leaves the chain is always one at or above the high-water:
 * if the payload's node is a static one, the payload of some above-high-water
 * node in the same chain is moved into it first. Usually one exists for every
 * dynamic element registered on the tile. A static scenery release can have
 * already removed that node after sorting put the released static payload in
 * it; in that case the below-high-water victim is now an unused hole and can
 * be unlinked directly.
 *
 * painter_release_scenery unlinked by payload alone until 2026-09-23, and a
 * loc change releases whatever element holds the old loc's scene id -- for a
 * runtime-spawned loc that is THIS cycle's dynamic registration. After a sort
 * that payload sits in the static node, so the static node left the chain
 * and the dynamic node stayed linked holding the static loc's payload; the
 * next reset could not see it (its dynamic element was already gone), the
 * truncation handed its index out again, and the chain was a cycle. That hung
 * the whole client in bucket_paint_world the moment Dondakan's
 * %dwarfrock_gold_cannonball write changed the dwarf rock (Between a Rock,
 * seam11). A static node may leave the chain; an above-high-water node may
 * never stay in it with a payload the reset does not own.
 */
static void
tile_unlink_scenery_element(
    struct Painter* painter,
    int tile_idx,
    int element,
    int high_water)
{
    struct GridContent* content;
    int32_t head;
    int32_t* link;
    struct SceneryNode* victim = NULL;
    int steps = painter->scenery_pool_count;

    /* A tile with no chain holds nothing of this element. */
    if( SceneGrid_Content(&painter->grid, tile_idx)->scenery_head == -1 )
        return;
    /* The chain is edited through a 32-bit link: the head is copied out of
     * its PainterIndex slot and written back at the end. */
    content = SceneGrid_ContentEnsure(&painter->grid, tile_idx);
    head = content->scenery_head;
    link = &head;

    /* Bounded: a chain has at most as many nodes as the pool. A longer walk
     * is a cycle, and this loop is where the 2026-12-13 hang spun. */
    while( *link != -1 )
    {
        struct SceneryNode* node;
        if( !painter_chain_node_ok(painter, *link) || --steps < 0 )
        {
            painter_chain_cut(painter, tile_idx);
            return;
        }
        node = &painter->scenery_pool[*link];
        if( node->element_idx == element )
        {
            victim = node;
            break;
        }
        link = &node->next;
    }
    if( !victim )
    {
        tile_recalculate_spans(painter, tile_idx);
        return;
    }

    if( *link < high_water )
    {
        /* The payload was permuted into a static node: take an
         * above-high-water node's payload into it and retire that node. */
        int32_t* dyn_link = &head;
        steps = painter->scenery_pool_count;
        while( *dyn_link != -1 && *dyn_link < high_water )
        {
            if( !painter_chain_node_ok(painter, *dyn_link) || --steps < 0 )
            {
                painter_chain_cut(painter, tile_idx);
                return;
            }
            dyn_link = &painter->scenery_pool[*dyn_link].next;
        }
        if( *dyn_link == -1 )
        {
            *link = victim->next;
        }
        else
        {
            struct SceneryNode* dyn = &painter->scenery_pool[*dyn_link];
            victim->element_idx = dyn->element_idx;
            victim->span = dyn->span;
            *dyn_link = dyn->next;
        }
    }
    else
    {
        *link = victim->next;
    }
    content->scenery_head = (PainterIndex)head;
    tile_recalculate_spans(painter, tile_idx);
}

struct Painter*
painter_new(
    int width,
    int height,
    int levels,
    uint32_t init_contexts)
{
    struct Painter* painter = ToriMem_Alloc(ToriMem_Scene(), sizeof(struct Painter));
    memset(painter, 0, sizeof(struct Painter));

    painter->width = width;
    painter->height = height;
    painter->levels = levels;

    int tile_count = width * height * levels;

    SceneGrid_Init(&painter->grid, width, height, levels);
    painter->tile_capacity = tile_count;

    painter->scenery_pool = NULL;
    painter->scenery_pool_count = 0;
    painter->scenery_pool_capacity = 0;
    painter->static_scenery_pool_count = 0;

    painter->terrain_element = NULL;

    painter->dyn_recording = 0;
    painter->dyn_skip_override = -1;
    painter->dyn_journal = NULL;
    painter->dyn_journal_count = 0;
    painter->dyn_journal_capacity = 0;
    painter->dyn_previous = NULL;
    painter->dyn_previous_count = 0;
    painter->dyn_previous_capacity = 0;
    painter->dyn_previous_valid = 0;
    painter->static_generation = 0;
    painter->dyn_previous_generation = 0;
    painter->dyn_skipped_count = 0;

    /* Every tile at its own level, holding nothing. */
    for( int i = 0; i < tile_count; i++ )
        init_painter_tile(&painter->grid.cells[i], i / (width * height));

    painter->tile_paints = ToriMem_Alloc(ToriMem_Scene(), tile_count * sizeof(struct TilePaint));
    memset(painter->tile_paints, 0, tile_count * sizeof(struct TilePaint));

    painter->elements = ToriMem_Alloc(ToriMem_Scene(), 128 * sizeof(struct PaintersElement));
    painter->element_count = 0;
    painter->element_capacity = 128;

    /* The index type's ceilings: indices 0..PAINTER_INDEX_MAX, -1 = none. */
    painter->element_limit = PAINTER_INDEX_MAX;
    painter->scenery_limit = PAINTER_INDEX_MAX;
    painter->record_limit = SCENEGRID_CONTENT_MAX;

    painter->element_paints = ToriMem_Alloc(ToriMem_Scene(), 128 * sizeof(struct ElementPaint));
    memset(painter->element_paints, 0, 128 * sizeof(struct ElementPaint));

    painter->bucket_ctx = NULL;
    painter->w3d_ctx = NULL;
    painter->distmetric_ctx = NULL;

    int ctx_ok = 1;
    if( init_contexts & PAINTER_NEW_CTX_BUCKET )
        ctx_ok = bucket_ctx_init(painter) == 0;
    if( ctx_ok && (init_contexts & PAINTER_NEW_CTX_WORLD3D) )
        ctx_ok = w3d_ctx_init(painter) == 0;
    if( ctx_ok && (init_contexts & PAINTER_NEW_CTX_DISTMETRIC) )
        ctx_ok = distmetric_ctx_init(painter) == 0;

    if( !ctx_ok )
    {
        bucket_ctx_free(painter);
        w3d_ctx_free(painter);
        distmetric_ctx_free(painter);
        SceneGrid_Free(&painter->grid);
        ToriMem_Free(ToriMem_Scene(), painter->scenery_pool);
        ToriMem_Free(ToriMem_Scene(), painter->tile_paints);
        ToriMem_Free(ToriMem_Scene(), painter->elements);
        ToriMem_Free(ToriMem_Scene(), painter->element_paints);
        ToriMem_Free(ToriMem_Scene(), painter);
        return NULL;
    }

    painter->cullmap = NULL;
    painter->camera_pitch = 0;
    painter->camera_yaw = 0;
    painter->cull_camera_key = 0;
    painter->cullspan_active = 0;
    memset(&painter->cullspan, 0, sizeof(painter->cullspan));
    painter->cullspan.empty = 1;
    painter->has_draw_center = 0;
    painter->draw_center_sx = -1;
    painter->draw_center_sz = -1;
    painter->draw_distance = OCCLUDER_DRAW_DISTANCE_MIN;
    painter->level_mask = 0xFu;
    painter->min_level = 0;

    return painter;
}

void
painter_set_level_mask(
    struct Painter* painter,
    uint8_t mask)
{
    assert(painter);
    painter->level_mask = mask;
    painter->min_level = 0;
    if( mask == 0u )
        return;
    for( int i = 0; i < 8; i++ )
    {
        if( mask & (1u << i) )
        {
            painter->min_level = (uint8_t)i;
            return;
        }
    }
}

void
painter_set_level_range(
    struct Painter* painter,
    int lo,
    int hi)
{
    assert(painter);
    if( lo > hi )
    {
        int t = lo;
        lo = hi;
        hi = t;
    }
    if( lo < 0 )
        lo = 0;
    if( hi > 7 )
        hi = 7;
    unsigned mask = 0u;
    for( int i = lo; i <= hi; i++ )
        mask |= 1u << (unsigned)i;
    painter_set_level_mask(painter, (uint8_t)mask);
}

static void
painter_cullmap_refresh_camera_key(struct Painter* painter)
{
    const struct PaintersCullMap* cm = painter->cullmap;
    if( !cm || cm->all_visible )
    {
        painter->cull_camera_key = 0;
        return;
    }
    int pitch_idx;
    int yaw_idx;
    painters_cullmap_indices_from_angles(
        cm, painter->camera_pitch, painter->camera_yaw, &pitch_idx, &yaw_idx);
    painter->cull_camera_key = painters_cullmap_camera_key_from_indices(cm, pitch_idx, yaw_idx);
}

static inline bool
painter_cullmap_tile_visible(
    const struct Painter* painter,
    const struct TilePaint* tile_paint,
    int tile_sx,
    int tile_sz,
    int camera_sx,
    int camera_sz)
{
#ifdef DISABLE_CULLMAPS
    (void)painter;
    (void)tile_paint;
    (void)tile_sx;
    (void)tile_sz;
    (void)camera_sx;
    (void)camera_sz;
    return true;
#else
    int dx;
    int dz;
    if( tile_paint->step != PAINT_STEP_READY )
        return true;
    dx = tile_sx - camera_sx;
    dz = tile_sz - camera_sz;
    if( painter->cullspan_active )
        return painters_cullspan_visible(&painter->cullspan, dx, dz) != 0;
    if( painter->cullmap == NULL )
        return true;
    return painters_cullmap_visible_keyed(painter->cullmap, dx, dz, painter->cull_camera_key) != 0;
#endif
}

void
painter_set_cullmap(
    struct Painter* painter,
    struct PaintersCullMap* cm)
{
    assert(painter);
    painter->cullmap = (const struct PaintersCullMap*)cm;
}

void
painter_set_cullspan(
    struct Painter* painter,
    const struct PaintersCullSpan* span)
{
    assert(painter);
    /* null-sentinel: NULL span: no cull span */
    if( !span || span->empty )
    {
        painter->cullspan_active = 0;
        painter->cullspan.empty = 1;
        return;
    }
    painter->cullspan = *span;
    painter->cullspan_active = 1;
}

const struct PaintersCullSpan*
painter_get_cullspan(const struct Painter* painter)
{
    assert(painter);
    if( !painter->cullspan_active )
        return NULL;
    return &painter->cullspan;
}

void
painter_set_occluders(
    struct Painter* painter,
    struct SceneOccluders* occ)
{
    assert(painter);
    if( painter->occluders && painter->occluders != occ )
        scene_occluders_free(painter->occluders);
    painter->occluders = occ;
}

struct SceneOccluders*
painter_get_occluders(struct Painter* painter)
{
    assert(painter);
    return painter->occluders;
}

void
painter_set_camera_angles(
    struct Painter* painter,
    int pitch,
    int yaw)
{
    assert(painter);
    painter->camera_pitch = pitch;
    painter->camera_yaw = yaw;
}

void
painter_set_draw_center(
    struct Painter* painter,
    int sx,
    int sz)
{
    assert(painter);
    if( sx < 0 || sz < 0 )
    {
        painter->has_draw_center = 0;
        painter->draw_center_sx = -1;
        painter->draw_center_sz = -1;
        return;
    }
    painter->has_draw_center = 1;
    painter->draw_center_sx = sx;
    painter->draw_center_sz = sz;
}

void
painter_set_draw_distance(
    struct Painter* painter,
    int draw_distance)
{
    assert(painter);
    if( draw_distance < OCCLUDER_DRAW_DISTANCE_MIN )
        draw_distance = OCCLUDER_DRAW_DISTANCE_MIN;
    if( draw_distance > OCCLUDER_DRAW_DISTANCE_MAX )
        draw_distance = OCCLUDER_DRAW_DISTANCE_MAX;
    painter->draw_distance = draw_distance;
}

int
painter_get_draw_distance(const struct Painter* painter)
{
    assert(painter);
    return painter->draw_distance;
}

void
painter_free(struct Painter* painter)
{
    if( !painter )
        return;
    SceneGrid_Free(&painter->grid);
    ToriMem_Free(ToriMem_Scene(), painter->scenery_pool);
    ToriMem_Free(ToriMem_Scene(), painter->tile_paints);
    ToriMem_Free(ToriMem_Scene(), painter->elements);
    ToriMem_Free(ToriMem_Scene(), painter->element_paints);
    ToriMem_Free(ToriMem_Scene(), painter->dyn_journal);
    ToriMem_Free(ToriMem_Scene(), painter->dyn_previous);
    bucket_ctx_free(painter);
    w3d_ctx_free(painter);
    distmetric_ctx_free(painter);
    if( painter->occluders )
        scene_occluders_free(painter->occluders);
    ToriMem_Free(ToriMem_Scene(), painter);
}

int
painter_max_levels(struct Painter* painter)
{
    return painter->levels;
}

/* The view of tile `idx`: what the reference-order painters (world3d, the
 * distance metric) read a tile through. Not the frame's walk: the bucket
 * painter reads the cell and its record in place. */
static void
painter_tile_view_idx(
    struct Painter* painter,
    int idx,
    struct PaintersTileView* out)
{
    struct GridCell const* cell = SceneGrid_Cell(&painter->grid, idx);
    struct GridContent const* content = SceneGrid_Content(&painter->grid, idx);
    int level;

    assert(out);
    SceneGrid_TileXZ(&painter->grid, idx, &out->sx, &out->sz, &level);
    out->wall_a = content->wall_a;
    out->wall_b = content->wall_b;
    out->wall_decor_a = content->wall_decor_a;
    out->wall_decor_b = content->wall_decor_b;
    out->ground_decor = content->ground_decor;
    out->ground_object_bottom = content->ground_object_bottom;
    out->ground_object_middle = content->ground_object_middle;
    out->ground_object_top = content->ground_object_top;
    out->scenery_head = content->scenery_head;
    out->bridge_tile = painter_tile_underpass_idx(painter, idx, cell);
    out->spans = cell->spans;
    out->terrain_levels = cell->terrain_levels;
    out->visible_gte_level = painters_tile_get_visible_gte_level(cell);
    out->paintgrid_level = painters_tile_get_paintgrid_level(cell);
    out->mesh_level = painters_tile_get_mesh_level(cell);
    out->flags = painters_tile_get_flags(cell);
}

void
painter_tile_view(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    struct PaintersTileView* out)
{
    assert(painter);
    painter_tile_view_idx(painter, painter_coord_idx(painter, sx, sz, slevel), out);
}

struct PaintersElement*
painter_element_at(
    struct Painter* painter, //
    int element)
{
    assert(element < painter->element_count);
    return &painter->elements[element];
}

void
painter_tile_push_down_column(
    struct Painter* painter,
    int sx,
    int sz)
{
    int const top = painter->levels - 1;
    struct GridCell bottom;

    assert(painter);
    assert(top >= 1);
    /* The cells move, and each cell's record (its walls, decor and scenery
     * chain) moves with it: the record is the cell's by index, so nothing is
     * copied and no chain is cloned. */
    bottom = painter->grid.cells[painter_coord_idx(painter, sx, sz, 0)];
    for( int level = 0; level < top; level++ )
    {
        struct GridCell* dest = &painter->grid.cells[painter_coord_idx(painter, sx, sz, level)];

        *dest = painter->grid.cells[painter_coord_idx(painter, sx, sz, level + 1)];
        /* paintgrid_level follows the destination slot; mesh_level stays the
         * source's, so the ground pass still draws the mesh it came with. */
        painters_tile_set_paintgrid_level(dest, (uint8_t)level);
    }
    {
        struct GridCell* underpass = &painter->grid.cells[painter_coord_idx(painter, sx, sz, top)];
        struct GridCell* surface = &painter->grid.cells[painter_coord_idx(painter, sx, sz, 0)];

        *underpass = bottom;
        painters_tile_set_paintgrid_level(underpass, (uint8_t)top);
        painters_tile_or_flags(underpass, PAINTERS_TILE_FLAG_BRIDGE);
        assert(top <= (int)(PAINTERS_TILE_FLAG_UNDERPASS_LEVEL_MASK >> PAINTERS_TILE_FLAG_UNDERPASS_LEVEL_SHIFT));
        painters_tile_or_flags(
            surface,
            (uint16_t)(PAINTERS_TILE_FLAG_HAS_UNDERPASS |
                       ((unsigned)top << PAINTERS_TILE_FLAG_UNDERPASS_LEVEL_SHIFT)));
    }
}

void
painter_tile_set_terrain_levels(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    unsigned levels)
{
    struct GridCell* tile = &painter->grid.cells[painter_coord_idx(painter, sx, sz, slevel)];
    tile->terrain_levels = (uint8_t)(levels & 0xFu);
}

unsigned
painter_tile_get_terrain_levels(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel)
{
    return painter->grid.cells[painter_coord_idx(painter, sx, sz, slevel)].terrain_levels;
}

void
painter_tile_set_draw_level(
    struct Painter* painter, //
    int sx,
    int sz,
    int slevel,
    int draw_level)
{
    struct GridCell* tile = &painter->grid.cells[painter_coord_idx(painter, sx, sz, slevel)];
    assert(draw_level >= 0);
    assert(draw_level < painter->levels);
    painters_tile_set_visible_gte_level(tile, (uint8_t)draw_level);
}

static inline struct TilePaint*
tile_paint_at_idx(
    struct Painter* painter,
    int idx)
{
    return &painter->tile_paints[idx];
}

static void
compute_normal_scenery_spans(
    struct Painter* painter,
    int loc_x,
    int loc_z,
    int loc_level,
    int size_x,
    int size_z,
    int element)
{
    int min_tile_x = loc_x;
    int min_tile_z = loc_z;

    // The max tile is not actually included in the span
    int max_tile_exclusive_x = loc_x + size_x - 1;
    int max_tile_exclusive_z = loc_z + size_z - 1;
    if( max_tile_exclusive_x > painter->width - 1 )
        max_tile_exclusive_x = painter->width - 1;
    if( max_tile_exclusive_z > painter->height - 1 )
        max_tile_exclusive_z = painter->height - 1;

    for( int x = min_tile_x; x <= max_tile_exclusive_x; x++ )
    {
        for( int z = min_tile_z; z <= max_tile_exclusive_z; z++ )
        {
            int span_flags = 0;
            if( x > min_tile_x )
            {
                // Block until the west tile underlay is drawn.
                span_flags |= SPAN_FLAG_WEST;
            }

            if( x < max_tile_exclusive_x )
            {
                // Block until the east tile underlay is drawn.
                span_flags |= SPAN_FLAG_EAST;
            }

            if( z > min_tile_z )
            {
                // Block until the south tile underlay is drawn.
                span_flags |= SPAN_FLAG_SOUTH;
            }

            if( z < max_tile_exclusive_z )
            {
                // Block until the north tile underlay is drawn.
                span_flags |= SPAN_FLAG_NORTH;
            }

            scenery_append(
                painter, painter_coord_idx(painter, x, z, loc_level), (PainterIndex)element, (uint8_t)span_flags);
        }
    }
}

/*
 * The dynamic journal (see painter_dynamics_begin in the header).
 *
 * The three registration entry points the per-cycle pass uses are split in
 * two: the public function records or bumps and delegates, the _apply half
 * does the work. The replay in painter_dynamics_commit calls the _apply
 * halves directly, so a rebuild neither re-records itself nor counts as a
 * change to the static set.
 */
static int
painter_dyn_skip_enabled(struct Painter* painter)
{
    /* TORIRS_PAINTER_DYN_SKIP=1 keeps the previous cycle's dynamic
     * registrations in place when this cycle's are identical; the default
     * rebuilds every cycle. OFF BY DEFAULT ON MEASUREMENT: on the Moto X
     * (rs289lc, ~30 dynamics) the journal and its compare cost more than the
     * rebuild they avoid -- two interleaved client pairs, CPU ms/frame,
     * 13.10 / 13.28 with the skip against 11.98 / 12.28 without. The entities
     * move most cycles, so the skip rarely fires and the bookkeeping is
     * pure overhead. Read once. */
    static int cached = -1;

    if( painter->dyn_skip_override >= 0 )
        return painter->dyn_skip_override;
    if( cached < 0 )
    {
        char const* v = getenv("TORIRS_PAINTER_DYN_SKIP");
        cached = (v && v[0] == '1') ? 1 : 0;
    }
    return cached;
}

static void
painter_dyn_record(
    struct Painter* painter,
    const struct PainterDynRecord* record)
{
    assert(painter);
    assert(record);
    assert(painter->dyn_recording);
    if( painter->dyn_journal_count == painter->dyn_journal_capacity )
    {
        int cap = painter->dyn_journal_capacity ? painter->dyn_journal_capacity * 2 : 256;
        painter->dyn_journal = ToriMem_Realloc(
            ToriMem_Scene(), painter->dyn_journal, (size_t)cap * sizeof(struct PainterDynRecord));
        assert(painter->dyn_journal);
        painter->dyn_journal_capacity = cap;
    }
    painter->dyn_journal[painter->dyn_journal_count++] = *record;
}

static int
painter_add_normal_scenery_apply(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity,
    int size_x,
    int size_z,
    int model_height,
    uint8_t flags);

int
painter_add_normal_scenery_ex(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity,
    int size_x,
    int size_z,
    int model_height,
    uint8_t flags)
{
    assert(painter);
    if( painter->dyn_recording )
    {
        struct PainterDynRecord record;
        memset(&record, 0, sizeof(record));
        record.op = PAINTER_DYN_OP_SCENERY;
        record.flags = flags;
        record.level = (uint8_t)slevel;
        record.sx = (int16_t)sx;
        record.sz = (int16_t)sz;
        record.size_x = (int16_t)size_x;
        record.size_z = (int16_t)size_z;
        record.entity = entity;
        record.model_height = model_height;
        painter_dyn_record(painter, &record);
        return -1;
    }
    painter->static_generation++;
    return painter_add_normal_scenery_apply(
        painter, sx, sz, slevel, entity, size_x, size_z, model_height, flags);
}

static int
painter_add_normal_scenery_apply(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity,
    int size_x,
    int size_z,
    int model_height,
    uint8_t flags)
{
    /* Scene ids are 0..TORIDRAW_SCENE_MAX_ELEMENTS-1, and the command word
     * packs that index in 20 bits. The id may also carry a kind above it,
     * which travels in its own field, so the bound is on the INDEX and not
     * on the whole id. */
    _Static_assert(TORIDRAW_SCENE_MAX_ELEMENTS <= (1 << 20), "the command word's 20-bit index");
    assert(entity >= 0);
    assert(ElementId_Index(ElementId_FromRaw(entity)) < TORIDRAW_SCENE_MAX_ELEMENTS);
    /* Loc configs can yield 0 (bad cache/orientation swap); spans require positive footprint. */
    if( size_x < 1 )
        size_x = 1;
    if( size_z < 1 )
        size_z = 1;
    /* Clamping here truncates the footprint the span gate is built from, which
     * lets the loc draw before the ground it covers. Only the field width
     * bounds it now; see struct NormalScenery. */
    if( size_x > PAINTER_SCENERY_MAX_SIZE )
        size_x = PAINTER_SCENERY_MAX_SIZE;
    if( size_z > PAINTER_SCENERY_MAX_SIZE )
        size_z = PAINTER_SCENERY_MAX_SIZE;
    if( model_height < 0 )
        model_height = 0;
    if( model_height > UINT16_MAX )
        model_height = UINT16_MAX;

    {
        /* The tiles compute_normal_scenery_spans links (the footprint, cut at
         * the scene's edge): a node each, a record for each that holds
         * nothing yet. */
        int nodes = 0;
        int records = 0;
        for( int x = sx; x < sx + size_x && x < painter->width; x++ )
        {
            for( int z = sz; z < sz + size_z && z < painter->height; z++ )
            {
                nodes++;
                records += SceneGrid_Cell(&painter->grid, painter_coord_idx(painter, x, z, slevel))->content == 0;
            }
        }
        if( !painter_room(painter, nodes, records) )
            return -1;
    }

    int element = painter_push_element(painter);

    compute_normal_scenery_spans(painter, sx, sz, slevel, size_x, size_z, element);

    painter->elements[element] = (struct PaintersElement){
        .kind = PNTRELEM_SCENERY,
        .sx = sx,
        .sz = sz,
        .source_level = slevel,
        ._scenery = {
            .entity = entity,
            .size_x = size_x,
            .size_z = size_z,
            .model_height = (uint16_t)model_height,
            .flags = flags,
        },
    };
    return element;
}

void
painter_set_world_entity_view(
    struct Painter* painter,
    int view_id,
    struct Painter* view_painter,
    int camera_sx,
    int camera_sz,
    int camera_slevel)
{
    assert(painter);
    assert(view_painter);
    assert(view_id > 0);
    assert(view_id < PAINTER_MAX_WORLD_VIEWS);
    assert(view_painter != painter);
    painter->world_entity_views[view_id] = (struct PainterWorldEntityView){
        .painter = view_painter,
        .camera_sx = camera_sx,
        .camera_sz = camera_sz,
        .camera_slevel = camera_slevel,
        .active = 1,
    };
}

void
painter_set_world_entity_element(
    struct Painter* painter,
    int view_id,
    int element_id)
{
    assert(painter);
    assert(view_id > 0);
    assert(view_id < PAINTER_MAX_WORLD_VIEWS);
    assert(element_id >= 0);
    painter->world_entity_views[view_id] = (struct PainterWorldEntityView){
        .active = 1,
        .element_only = 1,
        .element_id = element_id,
    };
}

void
painter_clear_world_entity_views(struct Painter* painter)
{
    assert(painter);
    memset(painter->world_entity_views, 0x00, sizeof(painter->world_entity_views));
}

int
painter_add_world_entity(
    struct Painter* painter,
    int level,
    int sx,
    int sz,
    int view_id,
    int model_height,
    int size_x,
    int size_z)
{
    assert(painter);
    assert(view_id > 0);
    assert(view_id < PAINTER_MAX_WORLD_VIEWS);
    assert(size_x > 0);
    assert(size_z > 0);
    /* size_x/size_z land in uint8_t fields; the largest hull is 13 zones. */
    assert(size_x <= 255);
    assert(size_z <= 255);
    return painter_add_normal_scenery_ex(
        painter,
        sx,
        sz,
        level,
        view_id,
        size_x,
        size_z,
        model_height,
        PNTR_SCENERY_WORLDENTITY);
}

int
painter_add_normal_scenery(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity,
    int size_x,
    int size_z,
    int model_height)
{
    return painter_add_normal_scenery_ex(
        painter, sx, sz, slevel, entity, size_x, size_z, model_height, 0);
}

/* End of a registration cycle (the static build at the mark, a dynamic cycle
 * at the reset that starts the next): keep its refusal count for
 * painter_refused_count, and write one line when the total changes -- a burst
 * of refused spawn previews is one line, not one a frame. A total that keeps
 * changing says so at most every 250 cycles (about 5 s at 50 a second). */
static void
painter_refusal_flush(
    struct Painter* painter,
    int is_static)
{
    int total;
    int same_pool;

    if( is_static )
        painter->refused_static = painter->refused_cycle;
    else
        painter->refused_dynamic = painter->refused_cycle;
    painter->refused_cycle = 0;
    total = painter->refused_static + painter->refused_dynamic;
    painter->refused_quiet_cycles++;
    /* The same count from the same store: the line already said it. Another
     * count from it inside the quiet window too. A different store says so
     * at once. */
    same_pool = total == 0 || painter->refused_pool == painter->refused_reported_pool;
    if( total == painter->refused_reported && same_pool )
        return;
    if( painter->refused_reported != 0 && total != 0 && painter->refused_quiet_cycles < 250 && same_pool )
        return;
    if( total > 0 )
        TORIRS_ERR("painter: %s full (%d of %d), %d elements not drawn\n", painter_pool_name(painter->refused_pool),
            painter->refused_used, painter->refused_limit, total);
    else
        TORIRS_ERR("painter: every element is drawn again\n");
    painter->refused_reported = total;
    painter->refused_reported_pool = painter->refused_pool;
    painter->refused_quiet_cycles = 0;
}

int
painter_refused_count(
    struct Painter const* painter,
    enum PainterPool* out_pool,
    int* out_used,
    int* out_limit)
{
    int total;

    assert(painter);
    total = painter->refused_static + painter->refused_dynamic;
    if( out_pool )
        *out_pool = total > 0 ? painter->refused_pool : PAINTER_POOL_NONE;
    if( out_used )
        *out_used = painter->refused_used;
    if( out_limit )
        *out_limit = painter->refused_limit;
    return total;
}

void
painter_set_limits(
    struct Painter* painter,
    int max_elements,
    int max_scenery_nodes,
    int max_records)
{
    assert(painter);
    assert(max_elements >= 0);
    assert(max_scenery_nodes >= 0);
    assert(max_records >= 0);
    assert(max_elements <= PAINTER_INDEX_MAX);
    assert(max_scenery_nodes <= PAINTER_INDEX_MAX);
    assert(max_records <= SCENEGRID_CONTENT_MAX);
    if( max_elements > 0 )
        painter->element_limit = max_elements;
    if( max_scenery_nodes > 0 )
        painter->scenery_limit = max_scenery_nodes;
    if( max_records > 0 )
        painter->record_limit = max_records;
}

void
painter_mark_static_count(struct Painter* painter)
{
    assert(painter);
    painter_refusal_flush(painter, 1);
    painter->static_element_count = painter->element_count;
    painter->static_scenery_pool_count = painter->scenery_pool_count;
    SceneGrid_MarkStatic(&painter->grid);
    painter->static_generation++;
}

void
painter_bind_terrain(
    struct Painter* painter,
    int32_t const* terrain_element,
    int16_t const* ground_heights,
    int heights_width,
    int heights_height)
{
    assert(painter);
    assert(terrain_element);
    assert(ground_heights);
    assert(heights_width > painter->width);
    assert(heights_height > painter->height);
    painter->terrain_element = terrain_element;
    painter->ground_heights = ground_heights;
    painter->ground_heights_width = heights_width;
    painter->ground_heights_height = heights_height;
}

int
painter_terrain_element_at(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel)
{
    assert(painter);
    assert(painter->terrain_element);
    return painter->terrain_element[painter_coord_idx(painter, sx, sz, slevel)];
}

void
painter_set_dynamics_skip(
    struct Painter* painter,
    int enabled)
{
    assert(painter);
    painter->dyn_skip_override = enabled;
}

void
painter_dynamics_begin(struct Painter* painter)
{
    assert(painter);
    assert(!painter->dyn_recording);
    if( !painter_dyn_skip_enabled(painter) )
    {
        painter_reset_to_static(painter);
        return;
    }
    painter->dyn_recording = 1;
    painter->dyn_journal_count = 0;
}

static int painter_add_wall_apply(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity,
    int wall_ab,
    int side);

static int painter_add_ground_decor_dynamic_apply(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity);

int
painter_dynamics_commit(struct Painter* painter)
{
    struct PainterDynRecord* swap;
    int swap_capacity;

    assert(painter);
    /* The control arm: begin already reset and the adds applied themselves. */
    if( !painter->dyn_recording )
        return 1;
    painter->dyn_recording = 0;

    if( painter->dyn_previous_valid &&
        painter->dyn_previous_generation == painter->static_generation &&
        painter->dyn_previous_count == painter->dyn_journal_count &&
        (painter->dyn_journal_count == 0 ||
         memcmp(
             painter->dyn_previous,
             painter->dyn_journal,
             (size_t)painter->dyn_journal_count * sizeof(struct PainterDynRecord)) == 0) )
    {
        painter->dyn_skipped_count++;
        return 0;
    }

    painter_reset_to_static(painter);
    for( int i = 0; i < painter->dyn_journal_count; i++ )
    {
        const struct PainterDynRecord* r = &painter->dyn_journal[i];
        switch( r->op )
        {
        case PAINTER_DYN_OP_SCENERY:
            painter_add_normal_scenery_apply(
                painter,
                r->sx,
                r->sz,
                r->level,
                r->entity,
                r->size_x,
                r->size_z,
                r->model_height,
                r->flags);
            break;
        case PAINTER_DYN_OP_WALL:
            painter_add_wall_apply(
                painter, r->sx, r->sz, r->level, r->entity, r->wall_ab, r->side);
            break;
        case PAINTER_DYN_OP_GROUND_DECOR:
            painter_add_ground_decor_dynamic_apply(
                painter, r->sx, r->sz, r->level, r->entity);
            break;
        default:
            assert(false);
            abort();
        }
    }

    /* This cycle's list becomes the one the next cycle compares against; the
     * old list's storage is reused for the next recording. */
    swap = painter->dyn_previous;
    swap_capacity = painter->dyn_previous_capacity;
    painter->dyn_previous = painter->dyn_journal;
    painter->dyn_previous_count = painter->dyn_journal_count;
    painter->dyn_previous_capacity = painter->dyn_journal_capacity;
    painter->dyn_journal = swap;
    painter->dyn_journal_count = 0;
    painter->dyn_journal_capacity = swap_capacity;
    painter->dyn_previous_valid = 1;
    painter->dyn_previous_generation = painter->static_generation;
    return 1;
}

void
painter_set_suppress_slot_registration(struct Painter* painter, int suppress)
{
    painter->suppress_slot_registration = suppress ? 1 : 0;
}

int
painter_ground_decor_enabled(void)
{
    /* TORIRS_NO_GROUND_DECOR=1: drop every ground-decor emit. A bisection
     * knob — ground decor is a whole class of geometry (shape 22 locs: floor
     * plates, paths, the Inferno's lava floor planes) that is easy to mistake
     * for terrain in a screenshot, and turning it off answers "is that thing
     * decor or floor?" in one frame instead of by pixel attribution. Read
     * once; it changes nothing when unset. */
    static int enabled = -1;
    if( enabled < 0 )
    {
        char const* env = getenv("TORIRS_NO_GROUND_DECOR");
        enabled = (env && env[0] && env[0] != '0') ? 0 : 1;
    }
    return enabled;
}

void
painter_reset_to_static(struct Painter* painter)
{
    int tile = -1;
    struct GridContent* content = NULL;

    /* What the cycle that ends here refused (spawn previews past a ceiling). */
    painter_refusal_flush(painter, 0);
    /* Newest first. The single-slot kinds below hand a tile back to whatever
     * they displaced, and two dynamics can chain on one tile within a frame
     * (B displaced A, A displaced the baked one). Unwinding oldest-first would
     * restore A — an element this same loop is about to throw away. */
    for( int i = painter->element_count - 1; i >= painter->static_element_count; i-- )
    {
        /* Dynamic walls (runtime-spawned locs re-registered per frame): free
         * the exclusive tile slot so next frame's painter_add_wall re-claims
         * it instead of tripping the wall_a/wall_b == -1 assert. */
        if( painter->elements[i].kind == PNTRELEM_WALL_A ||
            painter->elements[i].kind == PNTRELEM_WALL_B )
        {
            tile = painter_coord_idx(
                painter,
                painter->elements[i].sx,
                painter->elements[i].sz,
                painter->elements[i].source_level);
            /* The add gave the tile a record: this is it. */
            content = SceneGrid_ContentEnsure(&painter->grid, tile);
            if( painter->elements[i].kind == PNTRELEM_WALL_A && content->wall_a == i )
                content->wall_a = -1;
            if( painter->elements[i].kind == PNTRELEM_WALL_B && content->wall_b == i )
                content->wall_b = -1;
            continue;
        }

        /* Dynamic ground decor: hand the tile back to whatever the add
         * displaced — usually -1, but a runtime spawn can land on a tile that
         * baked its own floor decor, and truncating the element without
         * restoring would leave tile->ground_decor naming a slot this reset is
         * about to give away. */
        if( painter->elements[i].kind == PNTRELEM_GROUND_DECOR )
        {
            tile = painter_coord_idx(
                painter,
                painter->elements[i].sx,
                painter->elements[i].sz,
                painter->elements[i].source_level);
            content = SceneGrid_ContentEnsure(&painter->grid, tile);
            if( content->ground_decor == i )
                content->ground_decor = (PainterIndex)painter->elements[i]._ground_decor.prev_slot;
            continue;
        }

        if( painter->elements[i].kind != PNTRELEM_SCENERY )
            continue;

        int size_x = painter->elements[i]._scenery.size_x;
        int size_z = painter->elements[i]._scenery.size_z;

        for( int x = 0; x < size_x; x++ )
        {
            for( int z = 0; z < size_z; z++ )
            {
                int tx = painter->elements[i].sx + x;
                int tz = painter->elements[i].sz + z;
                /* A footprint may legally overhang the scene edge — a 2x2 loc
                 * on the last column is half off the map. The add clamps to
                 * width-1/height-1 (compute_normal_scenery_spans) and registers
                 * only the tiles that exist, so the unwind must stop at the same
                 * edge; walking the full size_x*size_z rectangle asks
                 * painter_coord_idx for a tile the add never touched and aborts on
                 * its bounds assert. Same guard as painter_release_scenery. */
                if( tx >= painter->width || tz >= painter->height )
                    continue;
                tile = painter_coord_idx(painter, tx, tz, painter->elements[i].source_level);
                tile_unlink_scenery_element(
                    painter, tile, i, painter->static_scenery_pool_count);
            }
        }
    }

#ifndef NDEBUG
    /* The invariant the truncation below rests on: every pool node a dynamic
     * element appended sits at or above the static high-water, and the unlink
     * loop above has taken every one of them out of its chain. Only the tiles
     * under a dynamic footprint could ever have held one, so those are the
     * chains checked. */
    for( int i = painter->element_count - 1; i >= painter->static_element_count; i-- )
    {
        if( painter->elements[i].kind != PNTRELEM_SCENERY )
            continue;
        for( int x = 0; x < painter->elements[i]._scenery.size_x; x++ )
        {
            for( int z = 0; z < painter->elements[i]._scenery.size_z; z++ )
            {
                int tx = painter->elements[i].sx + x;
                int tz = painter->elements[i].sz + z;
                if( tx >= painter->width || tz >= painter->height )
                    continue;
                int steps = painter->scenery_pool_count;
                tile = painter_coord_idx(painter, tx, tz, painter->elements[i].source_level);
                for( int32_t n = SceneGrid_Content(&painter->grid, tile)->scenery_head; n != -1;
                     n = painter->scenery_pool[n].next )
                {
                    assert(n < painter->static_scenery_pool_count);
                    assert(--steps >= 0);
                }
            }
        }
    }
    /* And the stronger form, every chain in the painter: a node above the
     * high-water still linked from ANY tile -- one appended by something that
     * is not a dynamic element, or by a dynamic element whose footprint the
     * unlink above did not cover -- would be handed out again by the next
     * append and turn that chain into a cycle the paint walks forever. */
    for( int at = 1; at < painter->grid.content_count; at++ )
    {
        int steps = painter->scenery_pool_count;
        for( int32_t n = painter->grid.contents[at].scenery_head; n != -1;
             n = painter->scenery_pool[n].next )
        {
            assert(n < painter->static_scenery_pool_count);
            assert(--steps >= 0);
        }
    }
#endif
    assert(painter->scenery_pool_count >= painter->static_scenery_pool_count);
    /* Give the dynamic nodes back. Before this the pool only grew: every
     * cycle's re-registration appended fresh nodes and nothing ever reclaimed
     * them (~1.4 KB a frame in Lumbridge, reallocating to 2 MB in minutes). */
    painter->scenery_pool_count = painter->static_scenery_pool_count;

    painter->element_count = painter->static_element_count;
    /* The records the dynamics made for tiles that held nothing: empty again. */
    SceneGrid_ResetToStatic(&painter->grid);
}

void
painter_release_wall(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity)
{
    int const tile = painter_coord_idx(painter, sx, sz, slevel);
    struct GridContent const* held = SceneGrid_Content(&painter->grid, tile);
    painter->static_generation++;
    if( held->wall_a >= 0 && (int)painter->elements[held->wall_a]._wall.entity == entity )
        SceneGrid_ContentEnsure(&painter->grid, tile)->wall_a = -1;
    held = SceneGrid_Content(&painter->grid, tile);
    if( held->wall_b >= 0 && (int)painter->elements[held->wall_b]._wall.entity == entity )
        SceneGrid_ContentEnsure(&painter->grid, tile)->wall_b = -1;
}

void
painter_release_scenery(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity)
{
    int const anchor = painter_coord_idx(painter, sx, sz, slevel);
    int matches[8];
    int match_count = 0;

    painter->static_generation++;

    /* Collect first, unlink after: tile_unlink_scenery_element rewrites the
     * chain this walk stands in. The anchor tile is enough to find the element —
     * a loc is registered on every tile of its footprint, so its own tile is
     * always one of them — and the element then names the footprint the unlink
     * has to cover. */
    int steps = painter->scenery_pool_count;
    for( int32_t sn = SceneGrid_Content(&painter->grid, anchor)->scenery_head; sn != -1 && match_count < 8;
         sn = painter->scenery_pool[sn].next )
    {
        int element;
        if( !painter_chain_node_ok(painter, sn) || --steps < 0 )
        {
            painter_chain_cut(painter, anchor);
            break;
        }
        element = painter->scenery_pool[sn].element_idx;
        struct PaintersElement const* el = &painter->elements[element];
        if( el->kind == PNTRELEM_SCENERY && (int)el->_scenery.entity == entity )
            matches[match_count++] = element;
    }

    /* Every level of each footprint tile, not el->source_level: the bridge
     * push-down (painter_tile_push_down_column) moves a link-below column's chains a
     * level down and leaves source_level at the cache level, so on such a
     * column the element is linked one level off it -- and a footprint can
     * straddle bridge and plain columns. An element is linked at most once
     * per tile, and a tile that does not hold it is left as it was. */
    for( int m = 0; m < match_count; m++ )
    {
        struct PaintersElement const* el = &painter->elements[matches[m]];
        for( int x = 0; x < (int)el->_scenery.size_x; x++ )
        {
            for( int z = 0; z < (int)el->_scenery.size_z; z++ )
            {
                int tx = (int)el->sx + x;
                int tz = (int)el->sz + z;
                if( tx < 0 || tz < 0 || tx >= painter->width || tz >= painter->height )
                    continue;
                for( int g = 0; g < painter->levels; g++ )
                    tile_unlink_scenery_element(
                        painter,
                        painter_coord_idx(painter, tx, tz, g),
                        matches[m],
                        painter->static_scenery_pool_count);
            }
        }
    }
}

void
painter_release_decor(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity)
{
    int const tile_idx = painter_coord_idx(painter, sx, sz, slevel);
    struct GridContent* tile;
    int at;
    int above = -1;

    painter->static_generation++;
    /* Nothing on the tile: nothing to release. */
    if( painter->grid.cells[tile_idx].content == 0 )
        return;
    tile = SceneGrid_ContentEnsure(&painter->grid, tile_idx);
    if( tile->wall_decor_a >= 0 && (int)painter->elements[tile->wall_decor_a]._wall_decor.entity == entity )
        tile->wall_decor_a = -1;
    if( tile->wall_decor_b >= 0 && (int)painter->elements[tile->wall_decor_b]._wall_decor.entity == entity )
        tile->wall_decor_b = -1;

    /* The baked ground decor may sit under this frame's dynamic ones (each
     * holds what it displaced in prev_slot, painter_reset_to_static hands it
     * back): unlink it from wherever it is in that chain, or the reset puts
     * the dead slot back. */
    for( at = tile->ground_decor; at >= 0; above = at, at = painter->elements[at]._ground_decor.prev_slot )
    {
        struct PaintersElement const* el = &painter->elements[at];
        if( at >= painter->static_element_count || el->_ground_decor.entity != entity )
            continue;
        if( above < 0 )
            tile->ground_decor = (PainterIndex)el->_ground_decor.prev_slot;
        else
            painter->elements[above]._ground_decor.prev_slot = el->_ground_decor.prev_slot;
        break;
    }
}

int
painter_add_wall(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity,
    int wall_ab,
    int side)
{
    assert(painter);
    if( painter->dyn_recording )
    {
        struct PainterDynRecord record;
        memset(&record, 0, sizeof(record));
        record.op = PAINTER_DYN_OP_WALL;
        record.level = (uint8_t)slevel;
        record.wall_ab = (int8_t)wall_ab;
        record.side = (int8_t)side;
        record.sx = (int16_t)sx;
        record.sz = (int16_t)sz;
        record.entity = entity;
        painter_dyn_record(painter, &record);
        return -1;
    }
    painter->static_generation++;
    return painter_add_wall_apply(painter, sx, sz, slevel, entity, wall_ab, side);
}

static int
painter_add_wall_apply(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity,
    int wall_ab,
    int side)
{
    struct GridContent* tile;
    enum PaintersElementKind kind;
    int element;

    if( painter->suppress_slot_registration )
        return -1;
    if( !painter_room_tile(painter, painter_coord_idx(painter, sx, sz, slevel)) )
        return -1;

    tile = SceneGrid_ContentEnsure(&painter->grid, painter_coord_idx(painter, sx, sz, slevel));
    element = painter_push_element(painter);

    switch( wall_ab )
    {
    case WALL_A:
        assert(tile->wall_a == -1);
        kind = PNTRELEM_WALL_A;
        tile->wall_a = element;
        break;
    case WALL_B:
        assert(tile->wall_b == -1);
        kind = PNTRELEM_WALL_B;
        tile->wall_b = element;
        break;
    default:
        /* abort(), not just assert(false): the OPT=1 lane defines NDEBUG, and
         * without a noreturn here `kind` reaches the initialiser below
         * uninitialised rather than the caller's bad wall_ab stopping. */
        assert(false);
        abort();
    }

    painter->elements[element] = (struct PaintersElement){
        .kind = kind,
        .sx = sx,
        .sz = sz,
        .source_level = slevel,
        ._wall = { .entity = entity, .side = side },
    };

    return element;
}

int
painter_add_wall_decor(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity,
    int wall_ab,
    int side,
    int through_wall_flags,
    int model_height)
{
    struct GridContent* tile;
    int element;

    if( painter->suppress_slot_registration )
        return -1;

    painter->static_generation++;

    if( model_height < 0 )
        model_height = 0;
    if( model_height > UINT16_MAX )
        model_height = UINT16_MAX;
    if( !painter_room_tile(painter, painter_coord_idx(painter, sx, sz, slevel)) )
        return -1;

    tile = SceneGrid_ContentEnsure(&painter->grid, painter_coord_idx(painter, sx, sz, slevel));
    element = painter_push_element(painter);

    switch( wall_ab )
    {
    case WALL_A:
        assert(tile->wall_decor_a == -1);
        tile->wall_decor_a = element;
        break;
    case WALL_B:
        assert(tile->wall_decor_b == -1);
        tile->wall_decor_b = element;
        break;
    default:
        assert(false);
    }

    painter->elements[element] = (struct PaintersElement){
        .kind = PNTRELEM_WALL_DECOR,
        .sx = sx,
        .sz = sz,
        .source_level = slevel,
        ._wall_decor = { //
            .entity = entity, //
            ._bf_side = side,
            ._bf_through_wall_flags = through_wall_flags,
            .model_height = (uint16_t)model_height,
        },
    };
    return element;
}

void
painter_set_model_height(
    struct Painter* painter,
    int element,
    int model_height)
{
    struct PaintersElement* e;

    assert(painter);
    assert(element >= 0);
    assert(element < painter->element_count);
    if( model_height < 0 )
        model_height = 0;
    if( model_height > UINT16_MAX )
        model_height = UINT16_MAX;
    e = &painter->elements[element];
    if( e->kind == PNTRELEM_WALL_DECOR )
        e->_wall_decor.model_height = (uint16_t)model_height;
    else
    {
        assert(e->kind == PNTRELEM_SCENERY);
        e->_scenery.model_height = (uint16_t)model_height;
    }
}

int
painter_add_ground_decor(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity)
{
    struct GridContent* tile;
    int element;

    if( painter->suppress_slot_registration )
        return -1;

    painter->static_generation++;
    if( !painter_room_tile(painter, painter_coord_idx(painter, sx, sz, slevel)) )
        return -1;
    tile = SceneGrid_ContentEnsure(&painter->grid, painter_coord_idx(painter, sx, sz, slevel));
    element = painter_push_element(painter);

    assert(tile->ground_decor == -1);
    tile->ground_decor = element;

    painter->elements[element] = (struct PaintersElement){
        .kind = PNTRELEM_GROUND_DECOR,
        .sx = sx,
        .sz = sz,
        .source_level = slevel,
        ._ground_decor = { .entity = entity, .prev_slot = -1 },
    };
    return element;
}

int
painter_add_ground_decor_dynamic(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity)
{
    assert(painter);
    if( painter->dyn_recording )
    {
        struct PainterDynRecord record;
        memset(&record, 0, sizeof(record));
        record.op = PAINTER_DYN_OP_GROUND_DECOR;
        record.level = (uint8_t)slevel;
        record.sx = (int16_t)sx;
        record.sz = (int16_t)sz;
        record.entity = entity;
        painter_dyn_record(painter, &record);
        return -1;
    }
    painter->static_generation++;
    return painter_add_ground_decor_dynamic_apply(painter, sx, sz, slevel, entity);
}

static int
painter_add_ground_decor_dynamic_apply(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity)
{
    struct GridContent* tile;
    int element;
    int prev;

    /* No suppress_slot_registration test here on purpose. That flag is set
     * around WorldBuilder_ApplyLocChange so the build path does not touch the
     * baked slots; this entry point is the per-frame re-registration that runs
     * afterwards, and its whole job is to claim the slot. */
    if( !painter_room_tile(painter, painter_coord_idx(painter, sx, sz, slevel)) )
        return -1;
    tile = SceneGrid_ContentEnsure(&painter->grid, painter_coord_idx(painter, sx, sz, slevel));
    element = painter_push_element(painter);

    prev = tile->ground_decor;
    tile->ground_decor = element;

    painter->elements[element] = (struct PaintersElement){
        .kind = PNTRELEM_GROUND_DECOR,
        .sx = sx,
        .sz = sz,
        .source_level = slevel,
        ._ground_decor = { .entity = entity, .prev_slot = prev },
    };
    return element;
}

int
painter_add_ground_object(
    struct Painter* painter,
    int sx,
    int sz,
    int slevel,
    int entity,
    int bottom_middle_top)
{
    struct GridContent* tile;
    int element;

    painter->static_generation++;
    if( !painter_room_tile(painter, painter_coord_idx(painter, sx, sz, slevel)) )
        return -1;
    tile = SceneGrid_ContentEnsure(&painter->grid, painter_coord_idx(painter, sx, sz, slevel));
    element = painter_push_element(painter);

    switch( bottom_middle_top )
    {
    case GROUND_OBJECT_BOTTOM:
        assert(tile->ground_object_bottom == -1);
        tile->ground_object_bottom = element;
        break;
    case GROUND_OBJECT_MIDDLE:
        assert(tile->ground_object_middle == -1);
        tile->ground_object_middle = element;
        break;
    case GROUND_OBJECT_TOP:
        assert(tile->ground_object_top == -1);
        tile->ground_object_top = element;
        break;
    default:
        assert(false);
    }

    painter->elements[element] = (struct PaintersElement){
        .kind = PNTRELEM_GROUND_OBJECT,
        .sx = sx,
        .sz = sz,
        .source_level = slevel,
        ._ground_object = { .entity = entity },
    };
    return element;
}

/**
 * ****
 * The Painters Algorithm
 * ****
 */

static inline void
ensure_command_capacity(
    struct PaintersBuffer* buffer,
    int count)
{
    if( buffer->command_count + count > buffer->command_capacity )
    {
        buffer->command_capacity *= 2;
        buffer->commands = ToriMem_Realloc(
            ToriMem_Render(),
            buffer->commands,
            buffer->command_capacity * sizeof(struct PaintersElementCommand));
    }
}

static inline void
push_command_entity(
    struct PaintersBuffer* buffer,
    int entity)
{
    int count = buffer->command_count;

    PAINTER_DBG_TRAP_COMMAND(count);

    buffer->command_count += 1;
    ensure_command_capacity(buffer, 1);
    buffer->commands[count] = (struct PaintersElementCommand){
        ._entity = {
            ._bf_kind = PNTR_CMD_ELEMENT,
            ._bf_entity = (uint32_t)ElementId_Index(ElementId_FromRaw(entity)),
            ._bf_entity_kind = (uint32_t)ElementId_Kind(ElementId_FromRaw(entity)),
        },
        ._element_id = entity,
    };
}

static inline void
push_command_terrain(
    struct Painter* painter,
    struct PaintersBuffer* buffer,
    int sx,
    int sz,
    int slevel)
{
    PAINTER_DBG_TRAP_COMMAND(buffer->command_count);

    ensure_command_capacity(buffer, 1);
    buffer->commands[buffer->command_count++] = (struct PaintersElementCommand){
        ._terrain = {
            ._bf_kind = PNTR_CMD_TERRAIN,
            ._bf_terrain_x = sx,
            ._bf_terrain_z = sz,
            ._bf_terrain_y = slevel,
        },
        ._element_id = painter->terrain_element[painter_coord_idx(painter, sx, sz, slevel)],
    };
}

static inline void
push_command_terrain_pick_only(
    struct Painter* painter,
    struct PaintersBuffer* buffer,
    int sx,
    int sz,
    int slevel)
{
    ensure_command_capacity(buffer, 1);
    buffer->commands[buffer->command_count++] = (struct PaintersElementCommand){
        ._terrain = {
            ._bf_kind = PNTR_CMD_TERRAIN_PICK_ONLY,
            ._bf_terrain_x = sx,
            ._bf_terrain_z = sz,
            ._bf_terrain_y = slevel,
        },
        ._element_id = painter->terrain_element[painter_coord_idx(painter, sx, sz, slevel)],
    };
}

static inline int
far_wall_flags(
    int camera_sx,
    int camera_sz,
    int sx,
    int sz)
{
    int flags = 0;

    int camera_is_north = sz < camera_sz;
    int camera_is_east = sx < camera_sx;

    if( camera_is_north )
        flags |= WALL_SIDE_SOUTH | WALL_CORNER_SOUTHEAST | WALL_CORNER_SOUTHWEST;

    if( !camera_is_north )
        flags |= WALL_SIDE_NORTH | WALL_CORNER_NORTHWEST | WALL_CORNER_NORTHEAST;

    if( camera_is_east )
        flags |= WALL_SIDE_WEST | WALL_CORNER_NORTHWEST | WALL_CORNER_SOUTHWEST;

    if( !camera_is_east )
        flags |= WALL_SIDE_EAST | WALL_CORNER_NORTHEAST | WALL_CORNER_SOUTHEAST;

    return flags;
}

/* A command buffer belongs to whoever draws from it (the app's views), not to
 * the painter that fills it: RENDER, freed by painter_buffer_free. */
struct PaintersBuffer*
painter_buffer_new()
{
    struct PaintersBuffer* buffer = ToriMem_Calloc(ToriMem_Render(), 1, sizeof(struct PaintersBuffer));

    buffer->command_capacity = 128;
    buffer->commands =
        ToriMem_Alloc(ToriMem_Render(), sizeof(struct PaintersElementCommand) * buffer->command_capacity);
    return buffer;
}

void
painter_buffer_free(struct PaintersBuffer* buffer)
{
    if( !buffer )
        return;
    ToriMem_Free(ToriMem_Render(), buffer->commands);
    ToriMem_Free(ToriMem_Render(), buffer);
}

/* The perimeter-seed generator both drains reseed from; see the file header. */
#include "painters_seedgen.u.c"

/** Resolve draw-box centre (orbit target) and clamp a radius-R square to the
 * painter grid. Eye-relative distance / wall logic still uses camera_s*. */
static void
painter_resolve_draw_box(
    const struct Painter* painter,
    int camera_sx,
    int camera_sz,
    int radius,
    int* out_center_sx,
    int* out_center_sz,
    int* out_min_x,
    int* out_max_x,
    int* out_min_z,
    int* out_max_z)
{
    int cx;
    int cz;
    int min_x;
    int max_x;
    int min_z;
    int max_z;
    assert(painter);
    assert(out_center_sx && out_center_sz);
    assert(out_min_x && out_max_x && out_min_z && out_max_z);

    cx = painter->has_draw_center ? painter->draw_center_sx : camera_sx;
    cz = painter->has_draw_center ? painter->draw_center_sz : camera_sz;

    max_x = cx + radius;
    max_z = cz + radius;
    if( max_x >= painter->width )
        max_x = painter->width;
    if( max_z >= painter->height )
        max_z = painter->height;
    if( max_x < 0 )
        max_x = 0;
    if( max_z < 0 )
        max_z = 0;

    min_x = cx - radius;
    min_z = cz - radius;
    if( min_x < 0 )
        min_x = 0;
    if( min_z < 0 )
        min_z = 0;
    if( min_x > painter->width )
        min_x = painter->width;
    if( min_z > painter->height )
        min_z = painter->height;

    *out_center_sx = cx;
    *out_center_sz = cz;
    *out_min_x = min_x;
    *out_max_x = max_x;
    *out_min_z = min_z;
    *out_max_z = max_z;
}

/* The wedge log, the draw-order dump, the world-entity trace and the two
 * debugger traps. Compiled out unless PAINTERS_DEBUG=1; here, below the
 * element accessors and command decoding it reads, and above the three drains
 * that call it. */
#include "debug/painters_debug.u.c"

// clang-format off
#include "painters_bucket.u.c"
#include "painters_world3d.u.c"
#include "painters_distancemetric.u.c"
// clang-format on
