#ifndef V4_GAME_SAILING_CHANGES_H
#define V4_GAME_SAILING_CHANGES_H

/* GameCore's work for the module sailing/: what the server is told, and how the arrows look.
 * Included by game/ alone. */
#include <stdbool.h>

struct GameCore;
struct WorldPainterView;

/* The heading from the boat to a point of the canvas, 0..15. False: none, or the player may not
 * steer. */
bool
GameCore_FindHeadingAtPoint(
    struct GameCore* core,
    int x,
    int y,
    int* out_heading);
/* The server is told, and an arrow shows it for a while. */
void
GameCore_SendHeading(
    struct GameCore* core,
    int heading);
/* The arrows of this picture. */
void
GameCore_AddHelmArrows(
    struct GameCore* core,
    struct WorldPainterView* view);

#endif
