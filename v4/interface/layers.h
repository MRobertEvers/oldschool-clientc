#ifndef V4_INTERFACE_LAYERS_H
#define V4_INTERFACE_LAYERS_H

/*
 * A part of Interface: the layers that scripts hang over somebody or some place in the world. They
 * lie in one box, which is as large as the view of the world and right over it; what is in them is
 * cut at its edges. Where each one is in a picture GameCore says.
 */
#include <stdbool.h>
#include <stdint.h>

struct Interface;

/* The box over the world, behind the gameframe, in which scripts and plugins put layers that
 * follow entities. Once for each new tree. */
void
Interface_AddWorldLayer(struct Interface* ui);
/* The world is drawn at this place of the canvas. False: the box is empty. */
bool
Interface_SetWorldLayerBox(
    struct Interface* ui,
    int x,
    int y,
    int width,
    int height);

struct EntityLayer
{
    int32_t node; /* -1: there is none */
    bool is_filled;
    int width;
    int height;
    int extra_height; /* a plugin wants it so much higher in the world */
};

/* A layer in that box: its size, and whether it has something in it. */
struct EntityLayer
Interface_GetEntityLayer(
    struct Interface const* ui,
    int component);
/* Its corner in the box. */
void
Interface_MoveEntityLayer(
    struct Interface* ui,
    int32_t layer,
    int x,
    int y);
/* It is not on the canvas. */
void
Interface_HideEntityLayer(
    struct Interface* ui,
    int32_t layer);
/* Goes over the labels of items on the ground: the one after `label` (-1: the first). -1: no
 * more. They are recognized by the width that their script gives them. */
int32_t
Interface_NextGroundItemLabel(
    struct Interface const* ui,
    int32_t layer,
    int32_t label);

#endif
