/*
 * How large the canvas is: all that is laid out and drawn is counted in its pixels. On a desktop
 * and in a browser canvas/ says it, by the window and the player's settings; on a phone it has the
 * rows that the mobile toplevel is made for, over the whole glass (phone/).
 */
#include "canvas/canvas.h"

#include "game/core.h"
#include "game/interface_changes.h"
#include "interface/interface.h"
#include "net/net_out.h"
#include "revision/revision.h"
#include "session/session.h"
#include "settings/settings.h"

#include <assert.h>
#include <string.h>

/* A script chose the frame's layout. The server lays the interfaces out by it. */
static void
send_window_mode(struct GameCore* core)
{
    int layout;

    if( !Settings_TakeLayoutChoice(core->settings, &layout) )
        return;
    SESSION_SEND(
        core->session,
        net_out_window_status(
            net->rev,
            net->opcode_cipher,
            buf,
            sizeof(buf),
            layout,
            core->config.canvas_width,
            core->config.canvas_height));
}

/* A desktop's, by the player's settings (v3: App_ClientScaleSettings). Before they are in use
 * nothing is laid out but the loading bar. */
static struct Canvas
calculate_desktop_canvas(struct GameCore* core)
{
    struct Settings const* const settings = core->settings;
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

    if( !Settings_AreInUse(settings) || !core->interface )
        return Canvas_CalculateSize(&ask);
    ask.frame_width = frame->canvas_w;
    ask.frame_height = frame->canvas_h;
    ask.strip_width = core->strip_width;
    ask.fixed = Settings_IsWindowFixed(settings);
    ask.percent = Settings_GetDisplayOption(settings, DISPLAY_INTERFACE_PERCENT);
    ask.percent_of_points = Settings_IsPercentOfPoints(settings, ask.percent_of_points);
    ask.fit = (enum ClientScaleFit)Settings_GetDisplayOption(settings, DISPLAY_FIT);
    ask.filter = (enum ClientScaleFilter)Settings_GetPictureFilter(settings);
    ask.max_width = Settings_GetDisplayOption(settings, DISPLAY_MAX_WIDTH);
    ask.max_height = Settings_GetDisplayOption(settings, DISPLAY_MAX_HEIGHT);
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
    core->picture_dirty = core->login_form_moved = true;
}

void
GameCore_UpdateCanvas(struct GameCore* core)
{
    /* A phone's picture fills the glass, and no setting changes that. */
    struct Canvas canvas = { 0 };

    assert(core);
    if( !core->interface )
        return;
    core->picture.window_is_fixed = Settings_IsWindowFixed(core->settings);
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
    set_picture_canvas(
        core, &canvas, Settings_GetDisplayOption(core->settings, DISPLAY_INTERFACE_FILTER));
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
    core->login_form_moved = true;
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
