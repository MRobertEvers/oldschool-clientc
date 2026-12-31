#include "canvas/canvas.h"

#include <assert.h>

static int
in_points(
    int pixels,
    int density_percent)
{
    return (int)(((long long)pixels * 100 + density_percent - 1) / density_percent);
}

/* The window is as large as the frame at that percent (v3: App_FixedWindowWidth,
 * App_SetClientScalePresent). */
static void
fit_fixed(
    struct CanvasAsk const* ask,
    struct Canvas* out)
{
    int const percent = ClientScale_RoundPercent(&out->scaling, ask->percent);

    out->width = ask->frame_width + ask->strip_width;
    out->height = ask->frame_height;
    out->window_width = out->width * percent / 100;
    out->window_height = out->height * percent / 100;
    out->shown_percent = percent;
    out->rounded = percent != ask->percent;
    /* Its points are counted in pixels here. */
    out->scaling.unstretched_percent = percent * ask->density_percent / 100;
}

/* v3: App_ApplyWindowLayout, App_ResizableWindowFloor. */
static void
fit_resizable(
    struct CanvasAsk const* ask,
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
    out->shown_percent = layout.shown_percent;
    out->lowered_to_fit = layout.lowered_to_fit != 0;
    out->limited = layout.raised_by_limit != 0;
    out->rounded = layout.rounded_by_integer != 0;
    out->scaling.unstretched_percent = layout.percent;
    least_percent =
        ClientScale_WindowFloorPercent(&out->scaling, ask->percent, least_width, least_height);
    out->window_width =
        in_points((int)((long long)least_width * least_percent / 100), ask->density_percent);
    out->window_height =
        in_points((int)((long long)least_height * least_percent / 100), ask->density_percent);
}

struct Canvas
Canvas_Fit(struct CanvasAsk const* ask)
{
    struct Canvas out = { 0 };

    assert(ask);
    assert(ask->density_percent > 0);
    assert(ask->percent > 0);
    out.scaling = (struct ClientScaleSettings){
        .fit = ask->fit,
        .max_pixel_width = ask->most_width,
        .max_pixel_height = ask->most_height,
        .output_filter = ask->filter,
        .high_dpi = ask->counts_points ? CLIENT_SCALE_HIGH_DPI_WINDOW_POINTS
                                       : CLIENT_SCALE_HIGH_DPI_DEVICE_PIXELS,
        .density_percent = ask->density_percent,
    };
    if( ask->fixed )
        fit_fixed(ask, &out);
    else
        fit_resizable(ask, &out);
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
