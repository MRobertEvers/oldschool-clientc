#ifndef V4_POINTER_WORLD_CLICK_H
#define V4_POINTER_WORLD_CLICK_H

/*
 * A part of Pointer: WHAT A ROW OF THE WORLD COMES TO, as data: on whom or what, with what, and
 * where the player goes for it. GameCore sends the packet, and puts the flag on the map
 * (game/menu_world.c). It reads the world as it is now: what the row was about may be gone since
 * the menu was opened.
 */
#include "interface/item_cells.h"
#include "world/routes.h"

#include <stdbool.h>

struct GameWorld;
struct Interface;
struct MinimapView;
struct Pointer;
struct UIMinimenuPick;

enum WorldClickKind
{
    WORLD_CLICK_NOTHING, /* it is gone, or it is no row that does something there */
    WORLD_CLICK_NPC,
    WORLD_CLICK_PLAYER,
    WORLD_CLICK_LOC,
    WORLD_CLICK_ITEM,
    WORLD_CLICK_GROUND,
    WORLD_CLICK_BOAT,
    WORLD_CLICK_HEADING /* of the player's own boat */
};

struct WorldClick
{
    enum WorldClickKind kind;
    /* The server's slot of an npc and pid of a player; the type of a loc and of an item; the view
     * of a boat; a heading. */
    int what;
    int x; /* the tile, in the world; that of the ground, on its map */
    int z;
    int map_x; /* the corner of that map, in the world */
    int map_z;
    bool is_on_deck; /* the server finds the way there alone, and says itself where the flag goes */
    /* An npc, a player, a loc, an item: where the player goes with the same click. */
    struct WorldGoal goal;
    struct WorldGoal beside; /* an item that lies on a table: if the first cannot be reached */
    /* What is used on it; `with.obj` -1: a spell. Not `armed`: it is done with bare hands. */
    bool uses_selection;
    struct InterfaceCell selection;
};
struct WorldClick
Pointer_ResolveWorldRow(
    struct Pointer const* p,
    struct Interface* ui,
    struct GameWorld* world,
    struct UIMinimenuPick const* pick);

/* Whether a walk to this tile of the current map can be sent. While another map is loading, the
 * tile has to be on that one: the server counts from it already. The minimap can show tiles that
 * the current map does not have. */
bool
WorldClick_CanWalkTo(
    struct GameWorld* world,
    int x,
    int z);
/* Brings the tile nearer, so that it is at most `most` tiles from the player: the revision's
 * limit for a click on the ground. 0: no limit. */
void
WorldClick_ClampWalkDistance(
    struct GameWorld* world,
    int most,
    int* x,
    int* z);

struct MiniMapClick
{
    int x; /* the tile, on the map in use */
    int z;
    int at_x; /* in the round map, from its middle */
    int at_y;
    int yaw;    /* that it is turned by */
    int from_x; /* where the player stands, in fine units of the map */
    int from_z;
};
/* Which tile a click on the minimap means. False: the click is outside, or the minimap may not
 * be used for walking now. */
bool
WorldClick_ReadMiniMapClick(
    struct GameWorld* world,
    struct MinimapView const* view,
    int x,
    int y,
    struct MiniMapClick* click);

#endif
