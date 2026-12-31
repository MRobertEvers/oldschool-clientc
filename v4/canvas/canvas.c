#include "canvas/canvas.h"

#include <assert.h>

static int
pixels_to_points(
    int pixels,
    int density_percent)
{
    return (int)(((long long)pixels * 100 + density_percent - 1) / density_percent);
}

/* The window is as large as the frame at that percent (v3: App_FixedWindowWidth,
 * App_SetClientScalePresent). */
static void
layout_fixed_window(
    struct CanvasConstraints const* ask,
    struct Canvas* out)
{
    int const percent = ClientScale_RoundPercent(&out->scaling, ask->percent);

    out->width = ask->frame_width + ask->strip_width;
    out->height = ask->frame_height;
    out->window_width = out->width * percent / 100;
    out->window_height = out->height * percent / 100;
    out->actual_percent = percent;
    out->rounded_to_whole = percent != ask->percent;
    /* Its points are counted in pixels here. */
    out->scaling.unstretched_percent = percent * ask->density_percent / 100;
}

/* v3: App_ApplyWindowLayout, App_ResizableWindowFloor. */
static void
layout_resizable_window(
    struct CanvasConstraints const* ask,
    struct Canvas* out)
{
    int const least_width = ask->frame_width + ask->strip_width;
    int const least_height = ask->frame_height;
    struct ClientScaleLayout layout;
    int least_percent;

    ClientScale_WindowLayout(
        &out->scaling, ask->percent, ask->window_width, ask->window_height, &layout);
    ClientScale_LowerToFloor(
        &out->scaling, least_width, least_height, ask->window_width, ask->window_height, &layout);
    out->width = layout.w;
    out->height = layout.h;
    out->actual_percent = layout.shown_percent;
    out->lowered_to_fit = layout.lowered_to_fit != 0;
    out->lowered_to_max_size = layout.raised_by_limit != 0;
    out->rounded_to_whole = layout.rounded_by_integer != 0;
    out->scaling.unstretched_percent = layout.percent;
    least_percent =
        ClientScale_WindowFloorPercent(&out->scaling, ask->percent, least_width, least_height);
    out->window_width =
        pixels_to_points((int)((long long)least_width * least_percent / 100), ask->density_percent);
    out->window_height = pixels_to_points(
        (int)((long long)least_height * least_percent / 100), ask->density_percent);
}

/* The canvas size, the window size it needs, and the interface scaling, for these constraints.
 * No state. */
struct Canvas
Canvas_CalculateSize(struct CanvasConstraints const* ask)
{
    struct Canvas out = { 0 };

    assert(ask);
    assert(ask->density_percent > 0);
    assert(ask->percent > 0);
    out.scaling = (struct ClientScaleSettings){
        .fit = ask->fit,
        .max_pixel_width = ask->max_width,
        .max_pixel_height = ask->max_height,
        .output_filter = ask->filter,
        .high_dpi = ask->percent_of_points ? CLIENT_SCALE_HIGH_DPI_WINDOW_POINTS
                                           : CLIENT_SCALE_HIGH_DPI_DEVICE_PIXELS,
        .density_percent = ask->density_percent,
    };
    if( ask->fixed )
        layout_fixed_window(ask, &out);
    else
        layout_resizable_window(ask, &out);
    return out;
}

struct ClientScalePresent
Canvas_PlaceInWindow(
    struct Canvas const* canvas,
    int window_width,
    int window_height)
{
    struct ClientScalePresent placed;

    assert(canvas);
    ClientScale_Present(
        &canvas->scaling, canvas->width, canvas->height, window_width, window_height, &placed);
    return placed;
}
