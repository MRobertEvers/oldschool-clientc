#ifndef V4_SAILING_BOATS_H
#define V4_SAILING_BOATS_H

/*
 * How boats look on the water: how high the waves lift one, and where its deck is drawn. World has
 * the boats and moves them (world/boats.h); these are calculations about them, and keep nothing.
 */
#include <stdbool.h>

struct GameWorld;
struct PictureDeck;
struct ToriDraw_Animation;
struct Wev;

/* How high the waves lift the boat at `clock` (GameWorld_GetBoatClock). `single`: the animation of
 * the sequence that the server asked for; `idle`: that of its type. NULL: it has none, or it is not
 * loaded, and then the boat is not lifted. False: `single` has been played to its end, so the boat
 * must be told (GameWorld_EndBoatSequence), and this be asked again. */
bool
SailingBoat_CalculateBob(
    struct Wev const* boat,
    double clock,
    struct ToriDraw_Animation const* single,
    struct ToriDraw_Animation const* idle,
    int* height);

/* Where the deck of each boat is drawn that has a map, on the root map or on another boat's deck;
 * one that lies flat is under the water, and almost without height. `decks`: WORLDVIEW_MAX of them,
 * by view; those of other views stay as they are. */
void
SailingBoat_CalculateDeckPositions(
    struct GameWorld const* world,
    struct PictureDeck* decks);

/* The entity models (EntityModel::number) of the locs on this view's map that packets have changed,
 * which are not of the painter's grid. `numbers` NULL: how many there are. */
int
SailingBoat_ListChangedLocs(
    struct GameWorld* world,
    int view,
    int* numbers);

#endif
