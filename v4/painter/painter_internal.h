#ifndef V4_PAINTER_INTERNAL_H
#define V4_PAINTER_INTERNAL_H

/* painter/ alone. */
#include "painter/world_painter.h"

#include <stdint.h>

struct GameWorld;
struct EntityModels;
struct Painter;
struct PaintersBuffer;
struct World;

struct WorldPainter
{
    uint32_t picture; /* its number: what is of an older one is over */
    /* The picture in which somebody stood on this tile of the root map. */
    uint32_t* occupied_in;
    int side;
    /* By their place, the players that were painted. */
    struct PaintedPlayer
    {
        uint32_t picture;
        int entity;
    }* players;
    int player_count;
    /* By the number of an entity model: which entity of World that was, and on which map. */
    struct RecordedEntity
    {
        uint32_t picture;
        struct PaintedEntity where;
    }* entities;
    int entity_count;
};

struct PainterPass
{
    struct WorldPainter* painter;
    struct World const* world;  /* the map of this grid */
    struct World const* actors; /* who has all players, npcs and projectiles: the root map */
    struct Painter* grid;
    struct EntityModels const* entity_models;
    int view;
    int level;      /* of the root map: the one that the player is on. On a deck each has his own */
    int deck_level; /* that of a deck's npcs */
    struct WorldPainterView const* view_settings;
};

/* world_painter.c */
void
WorldPainter_RecordEntity(
    struct WorldPainter* painter,
    int number,
    struct PaintedEntity const* where);
void
WorldPainter_RecordPlayer(
    struct WorldPainter* painter,
    int at,
    int entity);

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
    struct GameWorld const* boats,
    struct PaintersBuffer* list);

/* Frees the scratch lists that v3's sorting keeps between frames. */
void
WorldPainter_FreeScratch(void);

#endif
