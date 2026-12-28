/*
 * Deck-local <-> parent-view coordinate transform and view membership
 * (SAILING_PLAN C5.1/C5.2).
 *
 * Split out of wev.c on purpose: wev.c is linked into decode-only tests and
 * carries no dependency beyond libc, while these four functions need the
 * toridraw fixed-point trig tables. Keeping them here means test-wev's link
 * set is unchanged and the painter gate — which already links
 * graphics/shared_tables.c — picks up only this file.
 *
 * The transform is the exact inverse of the one C3's frame_view_push composes,
 * which is what makes a round trip land an actor back where the camera and the
 * server both think it is. Fine units (128/tile) throughout; angles 0..2047.
 */
#include "toridraw_math.h"
#include "wev.h"
#include "world.h"
#include "world_set.h"

#include <assert.h>

void
Wev_DeckBoxInParent(
    struct Wev const* wev,
    int deck_size_x_tiles,
    int deck_size_z_tiles,
    int parent_base_tile_x,
    int parent_base_tile_z,
    struct WevDeckBox* out_box)
{
    assert(wev);
    assert(wev->config);
    assert(out_box);

    /* Scene-local to the parent: absolute root fine units minus the parent
     * world's base tile, because that is the space the parent's scene elements
     * and painter grid live in. */
    out_box->pos_x = wev->x - (parent_base_tile_x << 7);
    out_box->pos_z = wev->z - (parent_base_tile_z << 7);
    out_box->angle = wev->angle;
    /* Half the deck rectangle, in fine units, plus the config's pivot: the
     * offset that puts the authored deck's own centre of rotation over the
     * hull's position rather than over the deck rectangle's corner. */
    out_box->recenter_x = -(deck_size_x_tiles * 64) - wev->config->pivot_x;
    out_box->recenter_z = -(deck_size_z_tiles * 64) - wev->config->pivot_z;
    out_box->size_x_tiles = deck_size_x_tiles;
    out_box->size_z_tiles = deck_size_z_tiles;
}

void
Wev_DeckFromParent(
    struct WevDeckBox const* box,
    int parent_x,
    int parent_z,
    int* out_deck_x,
    int* out_deck_z)
{
    int dx;
    int dz;
    int inv_angle;
    int cs;
    int sn;

    assert(box);
    assert(out_deck_x);
    assert(out_deck_z);

    dx = parent_x - box->pos_x;
    dz = parent_z - box->pos_z;

    /* R(-angle) as R(2048 - angle): one table, no negative-index special case.
     * Same expression app_wev_bind_view_cameras carries the eye through, so a
     * deck actor and the deck camera cannot disagree about where the deck is. */
    inv_angle = (2048 - (box->angle & 0x7ff)) & 0x7ff;
    cs = ToriDraw_Cos(inv_angle);
    sn = ToriDraw_Sin(inv_angle);

    *out_deck_x = ((dx * cs + dz * sn) >> 16) - box->recenter_x;
    *out_deck_z = ((dz * cs - dx * sn) >> 16) - box->recenter_z;
}

void
Wev_ParentFromDeck(
    struct WevDeckBox const* box,
    int deck_x,
    int deck_z,
    int* out_parent_x,
    int* out_parent_z)
{
    int lx;
    int lz;
    int angle;
    int cs;
    int sn;

    assert(box);
    assert(out_parent_x);
    assert(out_parent_z);

    lx = deck_x + box->recenter_x;
    lz = deck_z + box->recenter_z;

    angle = box->angle & 0x7ff;
    cs = ToriDraw_Cos(angle);
    sn = ToriDraw_Sin(angle);

    *out_parent_x = ((lx * cs + lz * sn) >> 16) + box->pos_x;
    *out_parent_z = ((lz * cs - lx * sn) >> 16) + box->pos_z;
}

void
Wev_DeckFromWireTarget(
    struct Wev const* wev,
    struct WevDeckBox const* current_box,
    int root_x, int root_z,
    int* out_deck_x, int* out_deck_z)
{
    assert(wev);
    assert(current_box);
    assert(out_deck_x);
    assert(out_deck_z);
    struct WevDeckBox target = *current_box;
    target.pos_x += wev->queue[0].x - wev->x;
    target.pos_z += wev->queue[0].z - wev->z;
    target.angle = wev->queue[0].angle;
    Wev_DeckFromParent(&target, root_x, root_z, out_deck_x, out_deck_z);
}

bool
Wev_DeckContainsDeckPoint(
    struct WevDeckBox const* box,
    int deck_x,
    int deck_z)
{
    assert(box);
    /* A deck whose size was never published (the window between spawn and the
     * first REBUILD_WORLDENTITY) has an empty rectangle and owns nothing —
     * which is the right answer, not a contract violation. */
    if( box->size_x_tiles <= 0 || box->size_z_tiles <= 0 )
        return false;
    if( deck_x < 0 || deck_z < 0 )
        return false;
    return deck_x < box->size_x_tiles * 128 && deck_z < box->size_z_tiles * 128;
}

bool
Wev_DeckContainsParentPoint(
    struct WevDeckBox const* box,
    int parent_x,
    int parent_z)
{
    int deck_x;
    int deck_z;

    assert(box);
    Wev_DeckFromParent(box, parent_x, parent_z, &deck_x, &deck_z);
    return Wev_DeckContainsDeckPoint(box, deck_x, deck_z);
}

/* ---- WorldSet (world_set.h): the cross-view questions, answered from data --- */

int
WorldSet_ActorRootFrame(
    struct WorldSet const* set,
    struct WorldEntityFacet_ViewPlacement const* placement,
    int* io_fine_x,
    int* io_fine_z,
    int* out_frame_yaw)
{
    struct Wev const* wev;
    struct Worldview const* view;
    struct WevDeckBox box;
    int id;

    assert(placement);
    assert(io_fine_x);
    assert(io_fine_z);
    assert(out_frame_yaw);

    *out_frame_yaw = 0;
    /* A world in no set has no decks: its caller tests world->set. */
    assert(set);
    assert(set->root);
    assert(set->views);
    assert(set->wevs);
    id = placement->view_id;
    assert(id >= 0);
    assert(id < WORLDVIEW_MAX);
    if( id == WORLDVIEW_ROOT || !set->wevs->wevs[id].live || !set->views->views[id].live )
        return 0;
    wev = &set->wevs->wevs[id];
    /* A deck aboard a deck: not pushed out (nothing nests yet). */
    if( wev->parent_view_id != WORLDVIEW_ROOT )
        return 0;
    view = &set->views->views[id];
    Wev_DeckBoxInParent(
        wev, view->size_x_tiles, view->size_z_tiles, set->root->_base_tile_x, set->root->_base_tile_z,
        &box);
    Wev_ParentFromDeck(&box, placement->x, placement->z, io_fine_x, io_fine_z);
    *out_frame_yaw = wev->angle & 0x7ff;
    return 1;
}

int
WorldSet_HullPlace(
    struct WorldSet const* set,
    int view_id,
    int* out_fine_x,
    int* out_fine_z,
    int* out_level)
{
    struct Wev const* wev;

    assert(set);
    assert(set->root);
    assert(set->views);
    assert(set->wevs);
    assert(view_id >= 0);
    assert(view_id < WORLDVIEW_MAX);
    assert(out_fine_x);
    assert(out_fine_z);
    assert(out_level);
    if( view_id == WORLDVIEW_ROOT || !set->wevs->wevs[view_id].live || !set->views->views[view_id].live )
        return 0;
    wev = &set->wevs->wevs[view_id];
    if( wev->parent_view_id != WORLDVIEW_ROOT )
        return 0;
    *out_fine_x = wev->x - (set->root->_base_tile_x << 7);
    *out_fine_z = wev->z - (set->root->_base_tile_z << 7);
    *out_level = wev->parent_level;
    return 1;
}

int
WorldSet_ViewBase(
    struct WorldSet const* set,
    int view_id,
    int* out_base_tile_x,
    int* out_base_tile_z)
{
    struct Worldview const* view;

    assert(out_base_tile_x);
    assert(out_base_tile_z);
    assert(set);
    assert(set->views);
    if( view_id <= 0 || view_id >= WORLDVIEW_MAX || !set->views->views[view_id].live )
        return 0;
    view = &set->views->views[view_id];
    if( view->base_x == 0 && view->base_z == 0 )
        return 0;
    *out_base_tile_x = view->base_x;
    *out_base_tile_z = view->base_z;
    return 1;
}
