#ifndef V4_PLUGINWINDOW_PLUGIN_WINDOW_H
#define V4_PLUGINWINDOW_PLUGIN_WINDOW_H

/*
 * THE WINDOW OF THE PLUGINS BESIDE THE GAME, as data: what is in it (struct PluginWindowContent),
 * and what was done in it (records of the command bus). Neither side calls the other.
 *
 *     the rail   a column of buttons: the list of all plugins, and those that have a page
 *     the page   the list, the settings of one plugin, or what that one shows. Open or not
 *
 * Where the two stand, whether they are a strip of the window, a sheet or a window of their own,
 * and how they are drawn, is the platform's affair (platform/plugin_window.h).
 */
#include "ui/torirs_chrome_rail.h"
#include "ui/uitree_debug_overlay.h"

#include <stdbool.h>
#include <stdint.h>

/* One that is drawn on the page. `argb` NULL: it is not here, and nothing is drawn there. */
struct PluginWindowSprite
{
    int id; /* as the page's list names it (ToriRSChromePrim::sprite_scene_id) */
    uint32_t const* argb;
    int width;
    int height;
};

/* Good until the next GameCore_Step. Whoever draws keeps the two numbers of changes that were
 * drawn: with the same number everything is as it was. */
struct PluginWindowContent
{
    uint32_t rail_change;
    struct ToriRSChromeRailSnapshot rail;
    /* Of the rail's entries: only those that are new now. */
    struct ToriRSChromeRailIcon const* icons;
    int icon_count;

    /* There is to be a page. It has a list as soon as the platform has said how large it is. */
    bool open;
    uint32_t page_change; /* 0: there was none yet */
    /* v3's rectangles, words, lines and pictures, in order; in its pixels. */
    struct ToriRSChromePrim const* page;
    int page_count;
    int page_width; /* for which it was laid out */
    int page_height;
    int page_scale;                            /* TORIRS_CHROME_SCALEQ_ONE and up */
    struct PluginWindowSprite const* pictures; /* filled when the page is another */
    int picture_count;

    /* Once, now. */
    char const* clipboard_text; /* for the clipboard. NULL: nothing */
    bool requests_clipboard;    /* what is in it: PLUGIN_WINDOW_PASTED */
};

/* What was done, on the command bus: behind v3's numbers (cmd/cmdbus.h), which end below 128. */
enum PluginWindowCommand
{
    PLUGIN_WINDOW_RESIZED = 192, /* struct PluginWindowSize: whenever it is another */
    PLUGIN_WINDOW_INPUT,     /* struct ToriRSChromeSurfaceInput: hands and letters, on the page */
    PLUGIN_WINDOW_PRESSED,   /* struct ToriRSChromeRailIntent: an entry of the rail */
    PLUGIN_WINDOW_PASTED,    /* the clipboard's text, without a 0 at its end */
    PLUGIN_WINDOW_LOST_RAIL, /* what was drawn is gone, icons too: all of it once more */
    PLUGIN_WINDOW_LOST_PAGE,
    PLUGIN_WINDOW_COMMANDS_END
};

struct PluginWindowSize
{
    int32_t width; /* of the page, in pixels of the display. 0: it is not there */
    int32_t height;
    int32_t scale; /* as page_scale. 0: it is not known yet */
};

#endif
