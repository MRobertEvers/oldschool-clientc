#ifndef V4_GAME_HELM_CHANGES_H
#define V4_GAME_HELM_CHANGES_H

/* GameCore's work for the module helm/: what the server is told, and how the arrows look. Included
 * by game/ alone. */
#include <stdbool.h>

struct GameCore;
struct WorldPainterView;

/* Which way from his boat a point of the canvas is, 0..15. False: none, or he may not steer. */
bool
GameCore_HeadingAt(
    struct GameCore* core,
    int x,
    int y,
    int* out_heading);
/* The server is told, and an arrow shows it for a while. */
void
GameCore_SetHeading(
    struct GameCore* core,
    int heading);
/* The arrows of this picture. */
void
GameCore_PutArrows(
    struct GameCore* core,
    struct WorldPainterView* view);

#endif
