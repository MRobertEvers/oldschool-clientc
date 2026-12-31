#ifndef V4_PLUGINWINDOW_PLUGIN_PAGE_H
#define V4_PLUGINWINDOW_PLUGIN_PAGE_H

/*
 * WHAT IS IN THE WINDOW OF THE PLUGINS: v3's panel, unchanged (plugin/torirs_plugin_panel.u.c),
 * which makes the list of all plugins, a plugin's settings and its own page, and does to the
 * plugins what is done there. This module knows no window: it says what is shown (plugin_window.h)
 * and is told what was done.
 *
 *     PluginPage_HandleCommand   for each record of the bus that is its
 *     PluginPage_Update            once a frame, before the game has the keys
 *     PluginPage_GetContent           after that
 *
 * While there are no plugins there is one button. Who presses it wants them: PluginPage_Update says
 * so, and as soon as they have started the page opens.
 */
#include "pluginwindow/plugin_window.h"

#include <stdbool.h>
#include <stdint.h>

struct LibToriRS_Input;
struct PanelOverlayStage;
struct PluginPage;
struct ToriRS_PluginHost;

struct PluginPage*
PluginPage_New(void);
void
PluginPage_Free(struct PluginPage* p); /* NULL is fine */

/* These are the plugins from now on, and `drawn` is what one of them draws on its page: both stay
 * until the next call. Both NULL: there are none. */
void
PluginPage_SetPlugins(
    struct PluginPage* p,
    struct ToriRS_PluginHost* plugins,
    struct PanelOverlayStage* drawn);
/* enum PluginWindowCommand. */
void
PluginPage_HandleCommand(
    struct PluginPage* p,
    int type,
    void const* payload,
    int length);
/* Opens the page with the list of all plugins, or closes the page if it is open. If the plugins
 * have not started, the next PluginPage_Update says that they are wanted, and it opens when they
 * have. */
void
PluginPage_ToggleOpen(struct PluginPage* p);
/* `input`: the game's keys, which are a field's of the page while that is typed into; a press in
 * the game ends that. `step`: of 20 ms. True: all plugins are wanted. */
bool
PluginPage_Update(
    struct PluginPage* p,
    struct LibToriRS_Input* input,
    uint64_t step);
/* A text field of the page has the focus: the keyboard is not the game's. */
bool
PluginPage_HasFocus(struct PluginPage const* p);
struct PluginWindowContent const*
PluginPage_GetContent(struct PluginPage const* p);
/* The sprites of a page that has changed, one after the other: the caller fills in the pixels
 * for the id. NULL: no more. */
struct PluginWindowSprite*
PluginPage_NextMissingSprite(struct PluginPage* p);

#endif
