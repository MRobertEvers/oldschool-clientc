#ifndef V4_WORLD_BOATS_H
#define V4_WORLD_BOATS_H

/*
 * A part of GameWorld: THE BOATS, and the views that their decks are. A boat is named by the view
 * of its deck; view 0 is the root map. (Where a deck lies on the map: GameWorld_GetDeckBounds,
 * _DeckToMap and the others in game_world.h.)
 *
 * PACKETS ARE FOR ONE VIEW: the server says which (SET_ACTIVE_WORLD), and at the end of each server
 * tick it is the root map again.
 */
#include <stdbool.h>

struct GameWorld;
struct Wev;
struct WevConfig;
struct Worldview;

/* ---- views ---- */

/* Is there such a view? Any number is fine. */
bool
GameWorld_HasView(
    struct GameWorld const* w,
    int view);
/* Its size, its place in the whole world and its level. One that there is. */
struct Worldview const*
GameWorld_GetView(
    struct GameWorld const* w,
    int view);
int
GameWorld_GetPacketView(struct GameWorld const* w);
/* `level`: the plane of it that the packets mean. */
void
GameWorld_SetPacketView(
    struct GameWorld* w,
    int view,
    int level);
void
GameWorld_ResetPacketView(struct GameWorld* w);
/* The view of the boat with this server id; WORLDVIEW_WIRE_ROOT: the root map's. -1: there is no
 * such boat. */
int
GameWorld_FindViewOfBoat(
    struct GameWorld const* w,
    int boat_id);

/* ---- boats ---- */

/* NULL: the view is no boat's. Any number is fine. */
struct Wev const*
GameWorld_GetBoat(
    struct GameWorld const* w,
    int view);
int
GameWorld_CountBoatsInView(
    struct GameWorld const* w,
    int view);
/* Those that float on this view's map, in the server's order: for( int i = 0; (boat =
 * GameWorld_GetBoatInView(w, view, i)); i++ ). NULL: there are not so many. */
struct Wev const*
GameWorld_GetBoatInView(
    struct GameWorld const* w,
    int view,
    int index);
/* The view of the boat that the local player is on; 0: of none. */
int
GameWorld_GetPlayerBoat(struct GameWorld const* w);
/* The cycles that boats move and are animated by: they have parts of one. */
double
GameWorld_GetBoatClock(struct GameWorld const* w);

struct NewBoat
{
    int id;     /* the server's */
    int size_x; /* of its deck, in tiles */
    int size_z;
    struct WevConfig const* type;
    int type_id;
    /* Fine units, from the corner of the map that the server counts from. */
    int x;
    int z;
    int angle;
    int priority_group;
    int op_mask;
};
/* On the map of the view that packets are for. The view of its deck; -1: it is impossible, or there
 * are too many. */
int
GameWorld_AddBoat(
    struct GameWorld* w,
    struct NewBoat const* boat);
/* With the boats on its deck. Players who were on it stand on the map again. */
void
GameWorld_RemoveBoat(
    struct GameWorld* w,
    int view);
struct BoatMove
{
    int dx; /* fine units */
    int dy;
    int dz;
    int turn;
    bool at_once; /* else it glides there */
};
void
GameWorld_MoveBoat(
    struct GameWorld* w,
    int view,
    struct BoatMove const* move);
/* A bit for each of its options that is shown. */
void
GameWorld_SetBoatOps(
    struct GameWorld* w,
    int view,
    int op_mask);
/* Once, after `delay` cycles; then its type's again. -1: what it plays ends. */
void
GameWorld_PlayBoatSequence(
    struct GameWorld* w,
    int view,
    int sequence,
    int delay);
/* It has been played to its end: its type's begins now. */
void
GameWorld_EndBoatSequence(
    struct GameWorld* w,
    int view);
/* How high the waves lift it now. */
void
GameWorld_SetBoatBob(
    struct GameWorld* w,
    int view,
    int height);
/* Which boats are drawn, and which lie flat: so many are drawn whole (`limit`, the player's
 * setting), and one that would hide a player, or an npc with an option, lies flat. Once for each
 * picture. */
void
GameWorld_SelectFlatBoats(
    struct GameWorld* w,
    int limit);

#endif
