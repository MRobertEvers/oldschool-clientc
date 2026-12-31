#ifndef V4_GAME_WORLDMAP_CHANGES_H
#define V4_GAME_WORLDMAP_CHANGES_H

/*
 * The world map (worldmap/worldmap.h) in the game: GameCore tells it what the scripts have it show,
 * and answers what it asks for (worldmap_requests.c). While a component shows it, its entry in the
 * interface's list is filled at Paint, for the map glides while the list stands. Closed, it holds
 * nothing. Included by game/ alone.
 *
 * To come: SET_HEATMAP_ENABLED, which nobody takes yet: where the players are, as colours over it.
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
/* A frame's mouse on it. `taken`: it was the menu's. */
void
GameCore_DragWorldMap(
    struct GameCore* core,
    bool taken);
/* It forgets all that it has. If it is seen, it comes again. Before Scene. */
void
GameCore_CloseWorldMap(struct GameCore* core);

/* ---- worldmap_requests.c ---- */

/* What it asks for and what takes no time. */
void
GameCore_AnswerWorldMap(struct GameCore* core);
/* If it asks for more, and none runs: the Task that answers it. */
void
GameCore_StartWorldMapTask(struct GameCore* core);

#endif
