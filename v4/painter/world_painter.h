#ifndef V4_PAINTER_H
#define V4_PAINTER_H

/*
 * What of the World is seen, and in which order it is drawn: v3's painter. It is run on the World
 * for one picture and keeps nothing.
 *
 * THE GRID, what stands on which tile, is v3's Painter, one per map (painter_map.h). What stands
 * still is in it from the time it was made, under its SceneId: the ground in
 * World::terrain_element, walls and scenery by painter_add_*. What moves is put in here, for each
 * picture, from World's entities.
 *
 * THE LIST has v3's commands: a tile, or a thing. `_element_id` is the SceneId of what is drawn.
 * For an entity it is its look's number (world/entity_models.h) and WORLD_PAINTER_ENTITY: its model
 * is posed only now that it is known to be seen, and whoever poses it (game/paint.c) writes the
 * SceneId there.
 */
#include "painters/painters.h"
#include "render/world_picture_camera.h"

#include <stdbool.h>

struct GameWorld;
struct PainterMap;
struct EntityModels;
struct World;

/* As a kind of v3's element ids (toridraw_element_id.h), which its painter leaves alone. */
#define WORLD_PAINTER_ENTITY (1 << 30)

struct WorldPaint;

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
    struct GameWorld* boats;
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
    /* The renderer tests depth: what is seen, in no order. Else from back to front. */
    bool has_depth_test;
};

/* The paint order of the world for this frame, back to front, in `list`. Also notes in the
 * entity models where each entity was met. */
void
WorldPainter_BuildPaintOrder(
    struct World* world,
    struct WorldPaint* on, /* the grid of this map */
    struct EntityModels* looks,
    struct WorldPainterView const* view,
    struct PaintersBuffer* list);
/* How a loc that was added later stands in the grid, as v3's builder does it for one of the map.
 * Once for each new loc. `loc`: its place in World's pool; `half`: which of two (PlacedLoc). */
void
WorldPainter_SetLocPlacement(
    struct World* world,
    int loc,
    int half);
/* Frees the scratch lists that v3's sorting keeps between frames. */
void
WorldPainter_FreeScratch(void);

#endif
