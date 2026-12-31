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

/* That box, in every new tree: behind the gameframe. */
void
Interface_MakeWorldLayers(struct Interface* ui);
/* It is there now. False: it is empty. */
bool
Interface_PlaceWorldLayers(
    struct Interface* ui,
    int x,
    int y,
    int width,
    int height);

struct InterfaceLayer
{
    int32_t node; /* -1: there is none */
    bool is_filled;
    int width;
    int height;
    int lift; /* a plugin wants it so much higher in the world */
};
struct InterfaceLayer
Interface_FindLayer(
    struct Interface const* ui,
    int component);
/* Its corner in the box. */
void
Interface_PlaceLayer(
    struct Interface* ui,
    int32_t layer,
    int x,
    int y);
/* It is not on the canvas. */
void
Interface_HideLayer(
    struct Interface* ui,
    int32_t layer);
/* The labels of what lies on the ground: the texts in it of the width that their script gives them.
 * The one behind `label` (-1: the first). -1: no more. */
int32_t
Interface_NextItemLabel(
    struct Interface const* ui,
    int32_t layer,
    int32_t label);

#endif
