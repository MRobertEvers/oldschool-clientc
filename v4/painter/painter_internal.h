#ifndef V4_PAINTER_INTERNAL_H
#define V4_PAINTER_INTERNAL_H

/* painter/ alone. */

struct GameWorld;
struct Looks;
struct Painter;
struct PaintersBuffer;
struct Scene;
struct World;
struct WorldPainterView;

struct Put
{
    struct World* world;  /* the map of this grid */
    struct World* actors; /* who has all players, npcs and projectiles: the big map */
    struct Painter* grid;
    struct Looks* looks;
    struct Scene const* scene;
    int view;
    int level;      /* of the big map: the one that the player is on. On a deck each has his own */
    int deck_level; /* that of a deck's npcs */
    struct WorldPainterView const* picture;
};

/* entities.c: all that moves, into the grid. */
void
WorldPainter_PutEntities(struct Put const* put);

/* decks.c. The boats that float on this map, each as one large loc. */
void
WorldPainter_PutBoats(struct Put const* put);
/* Each deck's grid is filled, and hung into the one of the map its boat floats on: the painter goes
 * down into it. */
void
WorldPainter_AttachDecks(
    struct Put const* root,
    int eye_x,
    int eye_z);
/* The water round a boat before the boat. */
void
WorldPainter_SortWater(
    struct GameWorld* boats,
    struct PaintersBuffer* list);

#endif
