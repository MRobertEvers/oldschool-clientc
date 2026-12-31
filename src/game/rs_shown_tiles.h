#ifndef SRC_GAME_RS_SHOWN_TILES_H
#define SRC_GAME_RS_SHOWN_TILES_H

/*
 * Which of the highlighted tiles (game/rs_highlight.h) are in the scene that is shown, and
 * where. Most of what the player has marked is elsewhere in the world; and a mark is a place
 * of the world map, so in an instance it shows in every copy of that place.
 */
#include <stdbool.h>

struct RS_HighlightState;
struct RS_InstanceGrid;

struct RS_ShownTile
{
    /** Its highlight group. */
    int group;
    /** The scene's tile, packed as CS2's `coord`. */
    int coord;
};

/**
 * Highlighted tiles as tiles of the scene. Looked up when the highlights or the scene
 * are others, not for each picture: an instance has 676 zones in which a mark may show.
 */
struct RS_ShownTiles
{
    struct RS_ShownTile* tiles;
    int count;
    int capacity;
    /** RS_HighlightState::revision that they are of. */
    int revision;
    bool is_current;
};

void
RS_ShownTiles_Cleanup(struct RS_ShownTiles* shown);

/** The scene is another one, or stands somewhere else. */
void
RS_ShownTiles_NoteSceneChange(struct RS_ShownTiles* shown);

/** `base_x`, `base_z`, `side`: the scene's tiles, for one that is no instance. */
void
RS_ShownTiles_Update(
    struct RS_ShownTiles* shown,
    struct RS_HighlightState const* highlights,
    struct RS_InstanceGrid const* grid,
    int base_x,
    int base_z,
    int side);

#endif /* SRC_GAME_RS_SHOWN_TILES_H */
