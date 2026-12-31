/*
 * How large the canvas is: all that is laid out and drawn is counted in its pixels. On a desktop
 * and in a browser canvas/ says it, by the window and the player's settings; on a phone it has the
 * rows that the mobile toplevel is made for, over the whole glass (phone/).
 */
#include "canvas/canvas.h"

#include "cs2vm2/cs2vm2_host.h"
#include "game/core.h"
#include "game/interface_changes.h"
#include "game/rs_cs2_host.h"
#include "interface/interface.h"
#include "net/net_out.h"
#include "revision/revision.h"
#include "session/session.h"

#include <assert.h>
#include <string.h>

/* A script chose the frame's layout. The server lays the interfaces out by it. */
static void
send_window_mode(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;

    if( !host->client_layout_dirty )
        return;
    host->client_layout_dirty = false;
    SESSION_SEND(
        core->session,
        net_out_window_status(
            net->rev,
            net->opcode_cipher,
            buf,
            sizeof(buf),
            host->client_layout_mode,
            core->config.canvas_width,
            core->config.canvas_height));
}

/* A desktop's, by the player's settings (v3: App_ClientScaleSettings). `core->cs2` NULL: they are
 * not read yet, and nothing is laid out but the loading bar. */
static struct Canvas
calculate_desktop_canvas(struct GameCore* core)
{
    struct RS_CS2Host const* const host = core->cs2;
    struct RevConfigFrameItem const* const frame = &core->revision->profile.frame;
    struct CanvasConstraints ask = {
        .window_width = core->window_width,
        .window_height = core->window_height,
        .density_percent =
            core->features.density_percent > 0 ? core->features.density_percent : 100,
        .frame_width = 1,
        .frame_height = 1,
        .percent = 100,
        .percent_of_points = core->features.percent_of_points,
    };
    int high_dpi;
    int filter;

    if( !host || !core->interface )
        return Canvas_CalculateSize(&ask);
    high_dpi = RS_CS2Host_GetOption(host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_HIGH_DPI);
    filter = RS_CS2Host_GetOption(host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_OUTPUT_FILTER);
    ask.frame_width = frame->canvas_w;
    ask.frame_height = frame->canvas_h;
    ask.strip_width = core->strip_width;
    ask.fixed = host->window_mode == CS2VM_WINDOW_MODE_FIXED;
    ask.percent = RS_CS2Host_UiScalePercent(host);
    if( high_dpi != RS_CS2_HIGH_DPI_AUTO )
        ask.percent_of_points = high_dpi == RS_CS2_HIGH_DPI_WINDOW_POINTS;
    ask.fit = (enum ClientScaleFit)RS_CS2Host_GetOption(
        host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_CLIENT_FIT);
    ask.filter = (enum ClientScaleFilter)(
        filter == RS_CS2_OUTPUT_FILTER_SAME_AS_INTERFACE ? RS_CS2Host_UiScaleMode(host)
                                                         : filter - 1);
    ask.max_width =
        RS_CS2Host_GetOption(host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MAX_PIXEL_WIDTH);
    ask.max_height =
        RS_CS2Host_GetOption(host, RS_CS2_OPTION_DEVICE, RS_CS2_DEVICEOPTION_MAX_PIXEL_HEIGHT);
    return Canvas_CalculateSize(&ask);
}

/* The renderer and the window are told with the next picture. */
static void
set_picture_canvas(
    struct GameCore* core,
    struct Canvas const* canvas,
    int interface_filter)
{
    struct Picture* const picture = &core->picture;

    core->canvas = *canvas;
    if( memcmp(&picture->scaling, &canvas->scaling, sizeof(picture->scaling)) == 0 &&
        picture->window_width == canvas->window_width &&
        picture->window_height == canvas->window_height &&
        picture->interface_filter == interface_filter )
        return;
    picture->scaling = canvas->scaling;
    picture->window_width = canvas->window_width;
    picture->window_height = canvas->window_height;
    picture->interface_filter = interface_filter;
    core->picture_dirty = true;
}

void
GameCore_UpdateCanvas(struct GameCore* core)
{
    /* A phone's picture fills the glass, and no setting changes that. */
    struct Canvas canvas = { 0 };

    assert(core);
    if( !core->interface )
        return;
    core->picture.window_is_fixed = core->cs2->window_mode == CS2VM_WINDOW_MODE_FIXED;
    if( core->phone.mobile && !core->picture.window_is_fixed )
        Phone_ComputeCanvasSize(
            core->window_width,
            core->window_height,
            core->features.density_percent,
            core->revision->profile.frame.canvas_h,
            &canvas.width,
            &canvas.height);
    else
        canvas = calculate_desktop_canvas(core);
    set_picture_canvas(core, &canvas, RS_CS2Host_UiScaleMode(core->cs2));
    if( canvas.width != core->config.canvas_width || canvas.height != core->config.canvas_height )
    {
        core->config.canvas_width = canvas.width;
        core->config.canvas_height = canvas.height;
        GameCore_ResizeInterface(core);
        core->picture_dirty = true;
    }
    send_window_mode(core);
}

void
GameCore_SetWindowSize(
    struct GameCore* core,
    int width,
    int height)
{
    assert(core);
    assert(width > 0);
    assert(height > 0);
    core->window_width = width;
    core->window_height = height;
    if( !core->interface ) /* the loading bar */
    {
        struct Canvas canvas = { .width = width, .height = height };

        if( !core->features.is_phone )
            canvas = calculate_desktop_canvas(core);
        canvas.window_width = canvas.window_height = 0;
        set_picture_canvas(core, &canvas, 0);
        core->config.canvas_width = canvas.width;
        core->config.canvas_height = canvas.height;
        core->picture_dirty = true;
    }
    GameCore_UpdateCanvas(core);
}
