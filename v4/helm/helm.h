#ifndef V4_HELM_H
#define V4_HELM_H

/*
 * THE HELM of a boat: may the player say where it goes, which way a point of the picture is, and
 * the arrows round the boat for what he has chosen and what the pointer is on. v3's rules
 * (game/rs_sailing_hud.h, app_wev.c). It reads the boats of World and the varps of the server, and
 * sends nothing: that is GameCore's (game/helm_changes.c).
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
struct Wevs;

struct Helm
{
    struct RS_SailingHud chosen; /* v3's: its numbers in the cache, and what was chosen last */
    int pointed;                 /* the heading under the pointer. -1: none */
};

void
Helm_Reset(
    struct Helm* h,
    struct RevConfigRefs const* refs);

/* He holds it himself, and not one of his crew. */
bool
Helm_IsHeld(
    struct Helm const* h,
    struct VarPManager const* varps);
/* May he say where the boat goes? Not from one that another boat carries. */
bool
Helm_CanSteer(
    struct Helm const* h,
    struct VarPManager const* varps,
    struct Wevs* boats);

/* Where the world is on the canvas, and from where it is seen. */
struct HelmView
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

/* Which way from his boat that point of the canvas is. False: none. He has to be able to steer. */
bool
Helm_FindHeading(
    struct Wevs* boats,
    struct HelmView const* view,
    int x,
    int y,
    int* heading);

/* It is shown for a while from this step on. */
void
Helm_Choose(
    struct Helm* h,
    int heading,
    uint64_t step);
/* -1: the pointer is on none. True: it was on another. */
bool
Helm_PointAt(
    struct Helm* h,
    int heading);

struct HelmArrow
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
Helm_ListArrows(
    struct Helm const* h,
    struct VarPManager const* varps,
    struct Wevs* boats,
    struct ToriDraw_Camera const* camera,
    int view_height,
    uint64_t step,
    struct HelmArrow arrows[RS_SAILING_HUD_ARROWS]);

#endif
