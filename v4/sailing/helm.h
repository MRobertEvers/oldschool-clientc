#ifndef V4_SAILING_HELM_H
#define V4_SAILING_HELM_H

/*
 * THE HELM of a boat: may the player say where it goes, which way a point of the picture is, and
 * the arrows round the boat for the heading that was chosen and the one under the pointer. v3's
 * rules (game/rs_sailing_hud.h, app_wev.c). It reads the boats of World and the varps of the
 * server, and sends nothing: that is GameCore's (game/sailing_changes.c).
 *
 * A heading is one of sixteen, 0..15: 0 is south, 4 west, 8 north, 12 east.
 */
#include "game/rs_sailing_hud.h"

#include <stdbool.h>
#include <stdint.h>

struct RevConfigRefs;
struct ToriDraw_Camera;
struct ToriDraw_Position;
struct VarPManager;
struct Wev;

struct SailingHelm
{
    struct RS_SailingHud hud; /* v3's: its numbers in the cache, and what was chosen last */
    int hovered_heading;      /* the heading under the pointer. -1: none */
};

void
SailingHelm_Reset(
    struct SailingHelm* h,
    struct RevConfigRefs const* refs);

/* The player holds the helm, and not one of the crew. */
bool
SailingHelm_IsPlayerAtHelm(
    struct SailingHelm const* h,
    struct VarPManager const* varps);
/* May the player say where the boat goes? Not from one that another boat carries. */
bool
SailingHelm_CanSteer(
    struct SailingHelm const* h,
    struct VarPManager const* varps,
    struct Wev const* boat);

/* Where the world is on the canvas, and from where it is seen. */
struct SailingHelmView
{
    struct ToriDraw_Camera const* camera;
    struct ToriDraw_Position const* eye;
    int x;
    int y;
    int width;
    int height;
    int corner_x; /* the map's, in fine units of the world */
    int corner_z;
};

/* The heading from the boat to that point of the canvas. False: none. Only if
 * SailingHelm_CanSteer. */
bool
SailingHelm_FindHeading(
    struct Wev const* boat,
    struct SailingHelmView const* view,
    int x,
    int y,
    int* heading);

/* It is shown for a while from this step on. */
void
SailingHelm_SetSelectedHeading(
    struct SailingHelm* h,
    int heading,
    uint64_t step);
/* -1: the pointer is on none. True: it was on another. */
bool
SailingHelm_SetHoveredHeading(
    struct SailingHelm* h,
    int heading);

struct SailingArrow
{
    int which; /* RS_SAILING_HUD_ARROW_ */
    int model; /* the cache's */
    int x;     /* in fine units of the world */
    int y;
    int z;
    int yaw;
    int level;
};
/* How many: the pointer's first. */
int
SailingHelm_ListArrows(
    struct SailingHelm const* h,
    struct VarPManager const* varps,
    struct Wev const* boat,
    struct ToriDraw_Camera const* camera,
    int view_height,
    uint64_t step,
    struct SailingArrow arrows[RS_SAILING_HUD_ARROWS]);

#endif
