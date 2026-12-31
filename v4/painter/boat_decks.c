/*
 * A boat's deck is a small world of its own, carried about the large one, and v3's painter goes
 * down into it: on the map that it floats on a boat is one large loc, and when that is its turn all
 * of the deck is drawn, from its own grid and as its own eye sees it. In the list it is between
 * PNTR_CMD_BEGIN_WORLD and PNTR_CMD_END_WORLD, which name the deck's view. (v3: app_wev.c.)
 */
#include "engine/world_builder/world_paint.h"
#include "game/sailing_paint_order.u.h"
#include "mem/torirs_mem.h"
#include "painter/painter_internal.h"
#include "painter/painter_map.h"
#include "painter/world_painter.h"
#include "world/game_world.h"
#include "world/map/heightmap.h"

#include <assert.h>

static bool
is_boat_visible(
    struct GameWorld const* boats,
    struct Wev const* boat)
{
    return boat->render_visible && GameWorld_HasMap(boats, boat->id);
}

static int
clamp_level(int level)
{
    return level < 0 ? 0 : level >= COLLISION_LEVELS ? COLLISION_LEVELS - 1 : level;
}

static void
add_boat(
    struct PainterPass const* p,
    struct Wev const* boat)
{
    struct World const* const world = p->world;
    int const tile_x = (boat->x >> 7) - world->_base_tile_x;
    int const tile_z = (boat->z >> 7) - world->_base_tile_z;
    int const size = world->_scene_size;
    int x;
    int z;
    int size_x;
    int size_z;

    if( tile_x < 0 || tile_z < 0 || tile_x >= size || tile_z >= size )
        return;
    Wev_PainterFootprint(boat, &x, &z, &size_x, &size_z);
    x -= world->_base_tile_x;
    z -= world->_base_tile_z;
    if( x >= 0 && z >= 0 && x + size_x <= size && z + size_z <= size )
        painter_add_world_entity(
            p->grid,
            World_LocPaintLevel(world, tile_x, tile_z, clamp_level(boat->parent_level)),
            x,
            z,
            boat->id,
            0,
            size_x,
            size_z);
}

/* The one that the player is on first, then by the groups in which the server has them. */
void
WorldPainter_AddBoats(struct PainterPass const* p)
{
    static int const groups[] = { 2, 0, 1 };
    struct GameWorld* const w = p->view_settings->boats;
    int const aboard = Wevs_AboardView(&w->boats);
    int const count = Wevs_ViewListCount(&w->boats, p->view);

    for( int pass = 0; pass < 4; pass++ )
        for( int i = 0; i < count; i++ )
        {
            struct Wev const* const boat = Wevs_ViewListAt(&w->boats, p->view, i);
            bool const now = p->view != WORLDVIEW_ROOT ? pass == 0
                             : pass == 0
                                 ? boat->id == aboard
                                 : boat->id != aboard && boat->priority_group == groups[pass - 1];

            if( now && is_boat_visible(w, boat) )
                add_boat(p, boat);
        }
}

static int
clamp_to_deck(
    int fine,
    int size)
{
    int const tile = fine >> 7;

    return tile < 0 ? 0 : tile >= size ? size - 1 : tile;
}

/* Those that float on `on`'s map, and theirs. The eye and `yaw`: as seen from that map. */
static void
attach_decks(
    struct PainterPass const* on,
    int eye_x,
    int eye_z,
    int yaw)
{
    struct GameWorld* const w = on->view_settings->boats;

    painter_clear_world_entity_views(on->grid);
    for( int i = 0; i < Wevs_ViewListCount(&w->boats, on->view); i++ )
    {
        struct Wev const* const boat = Wevs_ViewListAt(&w->boats, on->view, i);
        int const turned = (yaw - boat->angle) & 0x7ff;
        struct PainterPass deck = *on;
        struct WevDeckBox box;
        int size;
        int x;
        int z;

        if( !is_boat_visible(w, boat) )
            continue;
        if( boat->flattened )
        {
            if( on->view_settings->boat_footprints[boat->id] )
                painter_set_world_entity_element(
                    on->grid, boat->id, on->view_settings->boat_footprints[boat->id]);
            continue;
        }
        deck.world = w->views.views[boat->id].world;
        deck.grid = on->view_settings->deck_maps[boat->id]->grid->painter;
        deck.view = boat->id;
        deck.deck_level = GameWorld_GetDeckLevel(w, boat->id);
        size = deck.world->_scene_size;
        GameWorld_GetDeckBounds(w, boat->id, &box);
        Wev_DeckFromParent(&box, eye_x, eye_z, &x, &z);
        WorldPainter_AddEntities(&deck);
        painter_set_camera_angles(deck.grid, on->view_settings->eye.camera.pitch, turned);
        painter_set_level_mask(deck.grid, 0xf);
        painter_set_draw_distance(deck.grid, size);
        painter_set_world_entity_view(
            on->grid, boat->id, deck.grid, clamp_to_deck(x, size), clamp_to_deck(z, size), 0);
        attach_decks(&deck, x, z, turned);
    }
}

void
WorldPainter_AttachDecks(
    struct PainterPass const* root,
    int eye_x,
    int eye_z)
{
    attach_decks(root, eye_x, eye_z, root->view_settings->eye.camera.yaw);
}

/* ---- the water ----
 * A boat is a loc of one tile or two, and reaches over many: the water of those that are nearer is
 * drawn after it, over its hull. So the ground under it that is no higher goes before it; and a
 * flat boat before those that lie across it. */

static bool
is_tile_below_boat(
    void* user,
    struct SailingPaintSpan const* boat,
    int x,
    int z,
    int level)
{
    struct GameWorld const* const w = user;
    struct Heightmap* const heights = w->views.views[boat->parent].world->heightmap;

    if( !heights || x < 0 || z < 0 || x + 1 >= heights->size_x || z + 1 >= heights->size_z )
        return false;
    for( int i = 0; i < 4; i++ )
        if( heightmap_get(heights, x + i % 2, z + i / 2, level) < boat->surface_y )
            return false; /* a shore hides it: up is less */
    return true;
}

static struct SailingPaintSpan
make_boat_span(
    struct GameWorld const* w,
    struct Wev const* boat)
{
    struct Worldview const* const deck = &w->views.views[boat->id];
    struct World const* const on = w->views.views[boat->parent_view_id].world;
    struct SailingPaintSpan span = { .view = boat->id,
                                     .parent = boat->parent_view_id,
                                     .level = deck->parent_level,
                                     .surface_y = boat->y,
                                     .flat = boat->flattened };
    struct WevDeckBox box;
    int last_x;
    int last_z;

    GameWorld_GetDeckBounds(w, boat->id, &box);
    Wev_FootprintTiles(boat, 0, &span.x, &span.z, &span.width, &span.height);
    span.x -= on->_base_tile_x;
    span.z -= on->_base_tile_z;
    last_x = span.x + span.width - 1;
    last_z = span.z + span.height - 1;
    for( int corner = 0; corner < 4; corner++ )
    {
        int x = corner & 1 ? deck->size_x_tiles * 128 - 1 : 0;
        int z = corner & 2 ? deck->size_z_tiles * 128 - 1 : 0;

        Wev_ParentFromDeck(&box, x, z, &x, &z);
        x >>= 7;
        z >>= 7;
        span.x = x < span.x ? x : span.x;
        span.z = z < span.z ? z : span.z;
        last_x = x > last_x ? x : last_x;
        last_z = z > last_z ? z : last_z;
    }
    span.width = last_x - span.x + 1;
    span.height = last_z - span.z + 1;
    Wev_RenderBounds(boat, span.bounds);
    return span;
}

void
WorldPainter_SortWaterBeforeBoats(
    struct GameWorld* boats,
    struct PaintersBuffer* list)
{
    struct SailingPaintSpan spans[WORLDVIEW_MAX];
    int count = 0;

    for( int view = 1; view < WORLDVIEW_MAX; view++ )
        if( Wevs_IsLive(&boats->boats, view) && is_boat_visible(boats, &boats->boats.wevs[view]) )
            spans[count++] = make_boat_span(boats, &boats->boats.wevs[view]);
    if( count == 0 )
        return;
    (void)sailing_paint_order_flat(list, spans, count);
    (void)sailing_paint_order_ground(list, spans, count, is_tile_below_boat, boats);
}

void
WorldPainter_FreeScratch(void)
{
    ToriMem_Free(ToriMem_Render(), sailing_paint_scratch_ints);
    ToriMem_Free(ToriMem_Render(), sailing_paint_scratch_commands);
    sailing_paint_scratch_ints = NULL;
    sailing_paint_scratch_commands = NULL;
    sailing_paint_scratch_int_cap = 0;
    sailing_paint_scratch_command_cap = 0;
}
