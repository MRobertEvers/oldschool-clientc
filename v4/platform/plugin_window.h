#ifndef V4_PLATFORM_PLUGIN_WINDOW_H
#define V4_PLATFORM_PLUGIN_WINDOW_H

/*
 * The window of the plugins beside the game: where it stands, and how it is drawn. What is in it
 * the game says as data (pluginwindow/plugin_window.h), and what is done in it goes onto the
 * command bus. Made only when one is wanted (PlatformConfig::plugin_window).
 */
struct Picture;
struct PlatformWindow;
struct PluginWindow;
struct PluginWindowContent;
struct ToriRS_CmdBus;
struct ToriRSChromeExec;

/* `surfaces`: what it is drawn on, v3's (ui/torirs_chrome_exec.h). */
struct PluginWindow*
PluginWindow_New(struct ToriRSChromeExec const* surfaces);
/* The one in this process, on surfaces of the client's own window. NULL: this build has none. */
struct PluginWindow*
PluginWindow_OpenSurfaces(struct PlatformWindow* window);
/* That one, and its surfaces: before the client's window is freed. NULL is fine. */
void
PluginWindow_CloseSurfaces(struct PluginWindow* w);
void
PluginWindow_Free(struct PluginWindow* w); /* NULL is fine */

/* Before GameCore_Step. */
void
PluginWindow_CollectInput(
    struct PluginWindow* w,
    struct ToriRS_CmdBus* bus);
/* With each picture: its handle, where it has one, keeps clear of the interface in it. */
void
PluginWindow_KeepHandleClear(
    struct PluginWindow* w,
    struct Picture const* picture);
/* After the picture. */
void
PluginWindow_DrawContent(
    struct PluginWindow* w,
    struct ToriRS_CmdBus* bus,
    struct PluginWindowContent const* shown);

#endif
