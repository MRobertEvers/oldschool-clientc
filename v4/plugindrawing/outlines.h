#ifndef V4_PLUGINDRAWING_OUTLINES_H
#define V4_PLUGINDRAWING_OUTLINES_H

/*
 * Where on the canvas something of the world is, for what plugins draw round it: a point, the
 * corners of a tile, and the outline of a model. Calculations only; they keep nothing.
 */
#include "toridraw.h"

#include <stdbool.h>

/* How the picture shows the world. */
struct PluginProjection
{
    struct ToriDraw_Camera camera;
    struct ToriDraw_Position eye;
    int x; /* the box of the world on the canvas */
    int y;
    int width;
    int height;
};

enum
{
    PLUGIN_OUTLINE_POINTS = 32 /* no outline has more */
};

/* Fine units of the big map; `y` as ToriDraw has it, down. False: it is behind the camera, or on
 * the outermost tiles, which have no ground. */
bool
PluginProjection_FindPoint(
    struct PluginProjection const* p,
    int x,
    int z,
    int y,
    int* canvas_x,
    int* canvas_y);

/* The outline round these points of the canvas. Returns how many corners it has. */
int
PluginOutline_FindRoundPoints(
    int const* point_xs,
    int const* point_ys,
    int count,
    int xs[PLUGIN_OUTLINE_POINTS],
    int ys[PLUGIN_OUTLINE_POINTS]);
/* The outline of the box round a model that stands at `place`; 0: nothing of it is seen. */
int
PluginOutline_FindRoundBox(
    struct PluginProjection const* p,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    int xs[PLUGIN_OUTLINE_POINTS],
    int ys[PLUGIN_OUTLINE_POINTS]);
/* The outline of the model itself, as far as an outline without dents can follow it. */
int
PluginOutline_FindRoundModel(
    struct PluginProjection const* p,
    struct ToriDraw_ModelHandle model,
    struct ToriDraw_Position const* place,
    int xs[PLUGIN_OUTLINE_POINTS],
    int ys[PLUGIN_OUTLINE_POINTS]);

/* How high its highest vertex is over where it stands. 0: it has none above. */
int
PluginOutline_MeasureHeight(struct ToriDraw_ModelHandle model);

#endif
