#ifndef V4_CANVAS_H
#define V4_CANVAS_H

/*
 * HOW LARGE THE CANVAS IS on a desktop and in a browser, and how its picture is put into the
 * window. (A phone's is game/phone.c's.) A calculation, by v3's rules, which are written down at
 * the top of platform/client_scale.h:
 *
 *     the canvas    what is laid out, clicked and drawn in 2D is counted in its pixels. In a window
 *                   that can be resized it is the window divided by "interface scaling", but never
 *                   smaller than the gameframe; in a fixed one the gameframe, and it is the window
 *                   that grows
 *     the buffer    what the renderer fills: the world in all its pixels, and the interface scaled
 *     the output    where the buffer is put in the window: "stretch mode" and its filter
 *
 * Who draws and who maps the mouse make the last two of the same `scaling`, so a click is where
 * the picture is.
 */
#include "platform/client_scale.h"

#include <stdbool.h>

struct CanvasAsk
{
    int window_width; /* the game's part of the window, in pixels of the display */
    int window_height;
    int density_percent; /* those pixels for one point of the window: 200 on a Retina display */
    /* The gameframe is made for so much, and scripts lay a strip beside it. */
    int frame_width;
    int frame_height;
    int strip_width;
    bool fixed;
    /* ---- the player's settings ---- */
    int percent;        /* interface scaling: 100 and up */
    bool counts_points; /* what that is of: 100 is a point of the window, and not a pixel */
    enum ClientScaleFit fit;
    enum ClientScaleFilter filter; /* of the finished picture */
    int most_width;                /* of the buffer. 0: no limit */
    int most_height;
};

struct Canvas
{
    int width;
    int height;
    struct ClientScaleSettings scaling;
    /* In points: a fixed window is to be so large, another one at least. The display may be too
     * small for it. */
    int window_width;
    int window_height;
    int shown_percent; /* the interface scaling that this is */
    /* It is not the one that was chosen, because ... */
    bool lowered_to_fit; /* the window has no room for the gameframe */
    bool limited;        /* the buffer may not be larger */
    bool rounded;        /* only whole multiples are wanted */
};

struct Canvas
Canvas_Fit(struct CanvasAsk const* ask);
/* Where such a window has the picture, and how many pixels the renderer fills. */
struct ClientScalePresent
Canvas_PlaceInWindow(
    struct Canvas const* canvas,
    int window_width,
    int window_height);

#endif
