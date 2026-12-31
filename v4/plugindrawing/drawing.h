#ifndef V4_PLUGINDRAWING_DRAWING_H
#define V4_PLUGINDRAWING_DRAWING_H

/*
 * What plugins draw in one place, in order: v3's entries (ui/uitree_entity_overlay.h). All in
 * pixels of the canvas, and colours 0xRRGGBB.
 */
#include "ui/uitree_entity_overlay.h"

#include <stdint.h>

struct PanelOverlayStage;

struct PluginDrawing
{
    struct UITreeEntityOverlay* items;
    int count;
    int cap;
    struct PanelOverlayStage*
        panel_stage; /* not NULL: all goes there. A page's has a box, and a scale */
};

/* Each returns how many entries it took. */

int
PluginDrawing_AddItem(
    struct PluginDrawing* d,
    struct UITreeEntityOverlay const* item);
int
PluginDrawing_AddLine(
    struct PluginDrawing* d,
    int x0,
    int y0,
    int x1,
    int y1,
    uint32_t rgb,
    int width);
/* A filled rectangle; with `alpha` 0 only its border. */
int
PluginDrawing_AddRect(
    struct PluginDrawing* d,
    int x,
    int y,
    int w,
    int h,
    uint32_t rgb,
    int alpha);
/* A polygon with a fill (even-odd rule) and a border, each if its number is not 0. */
int
PluginDrawing_AddPolygon(
    struct PluginDrawing* d,
    int const* xs,
    int const* ys,
    int count,
    uint32_t fill_rgb,
    int fill_alpha,
    uint32_t outline_rgb,
    int outline_width);
void
PluginDrawing_Free(struct PluginDrawing* d); /* its parts */

#endif
