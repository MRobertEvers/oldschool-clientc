/*
 * How large the canvas is: all that is laid out and drawn is counted in its pixels.
 *
 * In window mode "fixed" it is the old frame and the strip that scripts lay beside it, and the
 * window follows it. Else it is as large as the window, but never smaller than the frame. On a
 * phone it has the rows that the mobile toplevel is made for, and is shown over the whole glass
 * (phone.c). (v3 has "interface scaling" on a desktop, too: step 8.)
 */
#include "cs2vm2/cs2vm2_host.h"
#include "game/core.h"
#include "game/interface_part.h"
#include "game/rs_cs2_host.h"
#include "interface/interface.h"
#include "net/net.h"
#include "net/net_out.h"
#include "revision/revision.h"
#include "session/session.h"
#include "ui/uitree_canvas_floor.h"

#include <assert.h>

/* A script chose the frame's layout. The server lays the interfaces out by it. */
static void
tell_layout(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;

    if( !host->client_layout_dirty )
        return;
    host->client_layout_dirty = false;
    SESSION_SEND(
        core->session,
        net_out_window_status(
            net->rev,
            net->random_out,
            buf,
            sizeof(buf),
            host->client_layout_mode,
            core->config.canvas_width,
            core->config.canvas_height));
}

void
GameCore_FitCanvas(struct GameCore* core)
{
    int width;
    int height;

    assert(core);
    if( !core->interface )
        return;
    width = core->revision->profile.frame.canvas_w;
    height = core->revision->profile.frame.canvas_h;
    core->picture.fixed = core->cs2->window_mode == CS2VM_WINDOW_MODE_FIXED;
    if( core->picture.fixed )
        width += UITree_MeasureRightChromeStripWidth(Interface_Tree(core->interface));
    else if( core->phone.mobile )
        GameCore_ChoosePhoneCanvasSize(core, &width, &height);
    else
    {
        width = core->window_width > width ? core->window_width : width;
        height = core->window_height > height ? core->window_height : height;
    }
    if( width != core->config.canvas_width || height != core->config.canvas_height )
    {
        core->config.canvas_width = width;
        core->config.canvas_height = height;
        GameCore_ResizeInterface(core);
        core->seen_changed = true;
    }
    tell_layout(core);
}

void
GameCore_SetWindow(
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
        core->config.canvas_width = width;
        core->config.canvas_height = height;
        core->seen_changed = true;
    }
    GameCore_FitCanvas(core);
}
