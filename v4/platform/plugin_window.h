#ifndef V4_PLATFORM_PLUGIN_WINDOW_H
#define V4_PLATFORM_PLUGIN_WINDOW_H

/*
 * The window of the plugins beside the game: which there are, their settings, and the pages of
 * those that have one. Made only when one is wanted (PlatformConfig::plugin_window); while there
 * are no plugins it is a button.
 */
struct PlatformWindow;
struct PluginWindow;
struct PluginWindowDoor;
struct ToriRSChromeExec;

/* `surfaces`: what it is drawn on, v3's (ui/torirs_chrome_exec.h). */
struct PluginWindow*
PluginWindow_New(struct ToriRSChromeExec const* surfaces);
/* The one in this process, on surfaces of the client's own window. NULL: this build has none. */
struct PluginWindow*
PluginWindow_OpenSurfaces(struct PlatformWindow* window);
/* After GameCore. NULL is fine. */
void
PluginWindow_Free(struct PluginWindow* w);
/* What GameHost has of it. */
struct PluginWindowDoor const*
PluginWindow_Callbacks(struct PluginWindow const* w);

#endif
