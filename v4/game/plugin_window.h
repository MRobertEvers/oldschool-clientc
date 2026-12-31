#ifndef V4_GAME_PLUGIN_WINDOW_H
#define V4_GAME_PLUGIN_WINDOW_H

/*
 * Where the game and the window of the plugins meet. The window is the platform's
 * (platform/plugin_window.h): where it stands, how a page looks, and what the hands do on it. What
 * there is to show it asks the plugins themselves (plugin/torirs_plugin_host.h); the game says
 * which plugins those are, and when to look.
 */
#include <stdbool.h>
#include <stdint.h>

struct GameCore;
struct LibToriRS_Input;
struct PanelOverlayStage;
struct ToriRS_PluginHost;

/* In GameHost. NULL: this run has no such window. */
struct PluginWindowDoor
{
    void* user;
    /* These are the plugins from now on, and `drawn` is what one of them draws on its page. They
     * stay until the next call. NULL: there are none; then it is a button, and who presses it wants
     * GameCore_LoadAllPlugins. */
    void (*show)(
        void* user,
        struct GameCore* core,
        struct ToriRS_PluginHost* plugins,
        struct PanelOverlayStage* drawn);
    /* In each GameCore_Step, before the game has the hands' input. `step`: of 20 ms. */
    void (*frame)(
        void* user,
        struct LibToriRS_Input* input,
        uint64_t step);
    /* A field of it is typed into: the keyboard is not the game's. */
    bool (*has_keys)(void* user);
};

/* ---- asked by the window ---- */

/* A host with all plugins, from now on. */
void
GameCore_LoadAllPlugins(struct GameCore* core);
/* A picture that a plugin shows, by its number in what is drawn. False: it is not there yet. */
bool
GameCore_PluginPicture(
    struct GameCore const* core,
    int id,
    uint32_t const** argb,
    int* width,
    int* height);

#endif
