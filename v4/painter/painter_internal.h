#ifndef V4_PAINTER_INTERNAL_H
#define V4_PAINTER_INTERNAL_H

/* painter/ alone. */

struct GameWorld;
struct EntityModels;
struct Painter;
struct PaintersBuffer;
struct World;
struct WorldPainterView;

struct PainterPass
{
    struct World* world;  /* the map of this grid */
    struct World* actors; /* who has all players, npcs and projectiles: the big map */
    struct Painter* grid;
    struct EntityModels* entity_models;
    int view;
    int level;      /* of the big map: the one that the player is on. On a deck each has his own */
    int deck_level; /* that of a deck's npcs */
    struct WorldPainterView const* view_settings;
};

/* Adds everything that moves to the grid. */
void
WorldPainter_AddEntities(struct PainterPass const* put);

/* boat_decks.c. The boats that float on this map, each as one large loc. */
void
WorldPainter_AddBoats(struct PainterPass const* put);
/* Fills the grid of each deck and links it to the grid of the map that its boat floats on, so
 * that the painter draws the deck when it reaches the boat. */
void
WorldPainter_AttachDecks(
    struct PainterPass const* root,
    int eye_x,
    int eye_z);
/* Moves the water around a boat before the boat in the paint order. */
void
WorldPainter_SortWaterBeforeBoats(
    struct GameWorld* boats,
    struct PaintersBuffer* list);

#endif
