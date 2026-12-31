#ifndef V4_GAME_WORLDMAP_CHANGES_H
#define V4_GAME_WORLDMAP_CHANGES_H

/*
 * The world map (worldmap/worldmap.h) in the game: GameCore tells it what the scripts have it show,
 * and answers what it asks for (worldmap_requests.c). While a component shows it, its entry in the
 * interface's list is filled at Paint, for the map glides while the list stands. Closed, it holds
 * nothing. Included by game/ alone.
 */
#include <stdbool.h>

struct GameCore;
struct UITreeEmitBuffer;

/* A new list, or none (NULL). */
void
GameCore_BindWorldMapEntry(
    struct GameCore* core,
    struct UITreeEmitBuffer* list);
/* For the picture. */
void
GameCore_PaintWorldMap(struct GameCore* core);
/* Dragging and clicking, once a frame. `taken`: the click was the menu's. */
void
GameCore_HandleWorldMapMouse(
    struct GameCore* core,
    bool taken);
/* Frees everything of the world map; if it is visible, it is loaded again. */
void
GameCore_FreeWorldMap(struct GameCore* core);

/* ---- worldmap_requests.c ---- */

/* Requests of the world map that need no loading. */
void
GameCore_HandleWorldMapRequests(struct GameCore* core);
/* If it asks for more, and none runs: the Task that answers it. */
void
GameCore_StartWorldMapTask(struct GameCore* core);

#endif
