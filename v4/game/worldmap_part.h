#ifndef V4_GAME_WORLDMAP_PART_H
#define V4_GAME_WORLDMAP_PART_H

/*
 * GameCore's part for the world map (worldmap_changes.c). While a component shows it, its entry in
 * the interface's list is filled at Paint, for the map glides while the list stands; and a Task
 * makes what the picture missed. Closed, it holds nothing. Included by game/ alone.
 *
 * step 8, with the pointer: it is dragged (v3's game/rs_worldmap_drag.h), and an icon is clicked.
 * And SET_HEATMAP_ENABLED, which nobody takes yet: where the players are, as colours over it.
 */
#include "game/rs_worldmap_drag.h"
#include "scene/scene_host.h"
#include "ui/uitree_worldmap_tile.h"
#include "worldmap/worldmap.h"

#include <stdbool.h>

struct GameCore;
struct ToriRS_Task;
struct UITreeEmitBuffer;
struct UITreeEmitDesc;

struct WorldMapPart
{
    struct WorldMap map;
    struct ToriRS_Task* task; /* that makes what is missing, or NULL */

    /* What an icon of the map is, by its number. */
    struct WorldMapElement
    {
        bool wanted;
        bool known;
        int category;
        SceneId sprite; /* 0: it is only a word */
    }* elements;
    int element_cap;
    int* wanted; /* those that the last pictures missed */
    int wanted_count;
    int wanted_cap;

    SceneId disc;     /* behind an icon that flashes. 0: not yet */
    SceneId overview; /* the small picture of all of `overview_area` */
    struct ToriRS_WorldMapArea const* overview_area;
    struct UITreeWorldMapTile overview_tile;

    /* In the interface's list; NULL: it shows none. Good until another list is made. */
    struct UITreeEmitDesc* shown;
    struct UIWorldMapDrag drag; /* v3's: a press on it that moves, moves the map */
    struct UITreeEmitDesc* shown_small;
};

void
GameCore_OpenWorldMap(struct GameCore* core); /* once the scripts' host is there */
void
GameCore_FreeWorldMap(struct GameCore* core); /* before Scene */
/* A new list, or none (NULL). */
void
GameCore_BindWorldMapEntry(
    struct GameCore* core,
    struct UITreeEmitBuffer* list);
/* For the picture. */
void
GameCore_PaintWorldMap(struct GameCore* core);

/* A frame's mouse on it. `taken`: it was the menu's. */
void
GameCore_DragWorldMap(
    struct GameCore* core,
    bool taken);

#endif
