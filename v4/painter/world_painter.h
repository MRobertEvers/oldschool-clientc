#ifndef V4_PAINTER_H
#define V4_PAINTER_H

/*
 * What of the World is seen, and in which order it is drawn: v3's painter. It is run on the World
 * for one picture, and only reads it. What it remembers is its own: which entities it has painted,
 * and where.
 *
 * THE GRID, what stands on which tile, is v3's Painter, one per map (painter_map.h). What stands
 * still is in it from the time it was made, under its SceneId: the ground in
 * PainterMap::ground, walls and scenery by painter_add_*. What moves is put in here, for each
 * picture, from World's entities.
 *
 * THE LIST has v3's commands: a tile, or a thing. `_element_id` is the SceneId of what is drawn.
 * For an entity it is its look's number (world/entity_models.h) and WORLD_PAINTER_ENTITY: its model
 * is posed only now that it is known to be seen, and whoever poses it (game/paint.c) writes the
 * SceneId there.
 */
#include "painters/painters.h"
#include "render/world_picture_camera.h"
#include "world/entity_models.h"

#include <stdbool.h>

struct GameWorld;
struct PainterMap;
struct EntityModels;
struct Painter;
struct World;
struct WorldPainter;

/* As a kind of v3's element ids (toridraw_element_id.h), which its painter leaves alone. */
#define WORLD_PAINTER_ENTITY (1 << 30)

struct WorldPainterView
{
    struct WorldPictureCamera eye; /* the picture is drawn with it */
    struct WorldPictureCamera
        steady_eye;   /* without the shake: which roofs go is asked of this one */
    bool is_cutscene; /* a cutscene has other rules for roofs */
    int width;        /* of the rectangle that it is drawn in */
    int height;
    int distance;                   /* tiles */
    bool hides_roofs;               /* all: the player's setting */
    bool projectiles_on_all_levels; /* projectiles too that fly on another than his */
    /* The local player: fine units. */
    bool has_player;
    int player_x;
    int player_z;
    int player_level;
    bool is_on_boat; /* on a boat: there is no roof over him */
    /* Whose boats float there; NULL: none. */
    struct GameWorld const* boats;
    struct PainterMap* const* deck_maps; /* the maps of their decks, by view */
    /* By the view of its deck: the thing that is drawn of a boat that lies flat. 0: nothing. */
    int const* boat_footprints;
    struct WorldPainterArrow
    {
        int entity;
        int x; /* fine units of the map */
        int z;
        int level;
    } arrows[2];
    int arrow_count;
    struct WorldPainterArrow const* plugin_objects; /* what plugins have put there: the same */
    int plugin_object_count;
    /* The graphics that an actor wears are drawn as one model with the actor: they are not in the
     * list. Those of an actor who has no model yet are. */
    bool merges_worn_graphics;
    /* The renderer tests depth: what is seen, in no order. Else from back to front. */
    bool has_depth_test;
};

/* An entity that was painted: World's pool of this kind, its index there, and the view on whose map
 * it stands. A graphic that an actor wears is painted with them: `worn` is which of his it is, and
 * -1 for all others, and for the actor. */
struct PaintedEntity
{
    enum EntityModelKind kind;
    int pool_index;
    int worn;
    int view;
};

struct WorldPainter*
WorldPainter_New(void);
void
WorldPainter_Free(struct WorldPainter* painter); /* NULL is fine */
/* `looks`: how World's entities look. */
void
WorldPainter_BuildPaintOrder(
    struct WorldPainter* painter,
    struct World const* world,
    struct Painter* grid, /* of this map */
    struct EntityModels const* looks,
    struct WorldPainterView const* view,
    struct PaintersBuffer* list);
/* Of an entity in the list. A loc of the map as it was made is in the grid from the start and is
 * not recorded: its entity model says which it is. */
struct PaintedEntity
WorldPainter_GetPaintedEntity(
    struct WorldPainter const* painter,
    struct EntityModel const* look);
/* Was he on the ground in the last picture? (Not: hidden, off the map, or under another on the same
 * tile.) His name is shown by it. `at`: his place; `entity`: his EntityId. */
bool
WorldPainter_IsPlayerPainted(
    struct WorldPainter const* painter,
    int at,
    int entity);

#endif
