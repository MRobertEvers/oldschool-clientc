#ifndef V4_GAME_PLATFORM_FEATURES_H
#define V4_GAME_PLATFORM_FEATURES_H

/*
 * What this platform has, and what it is good for: facts, no functions. Handed over with GameHost
 * at the start, and again (GameCore_SetFeatures) when one of them has changed: the background
 * thread runs from now on or has died, the renderer is another one, the display is.
 *
 * Only startup (platform/) and GameCore read it. GameCore tells each module what concerns it: no
 * module asks for the platform, and none has an #ifdef.
 */

#include <stdbool.h>

struct WorkerFeatures
{
    bool runs_sealed_tasks; /* it takes sealed tasks: messages that change owner, nothing shared */
    bool helps_renderer; /* it comes at once and works in the game's own memory: for the renderer */
    int heap_mb;         /* the most it may hold */
    /* There is none because the player has switched it off, and another start may have one. */
    bool is_switched_off;
};

struct RendererFeatures
{
    bool has_depth_test;        /* what is seen is listed in no order */
    bool keeps_static_vertices; /* what stands still is baked once and stays with it */
    bool scrolls_textures;      /* by itself: water and fire */
    /* Sprites, fonts, textures and zones have to be brought onto a GPU. False: an asset is ready
     * when it is in memory. */
    bool needs_uploads;
    /* The maker of the vertices of what stands still (worker/vertex_maker.h). 0: it wants none. */
    int vertex_maker;
    /* ---- which one, for the settings; enum ToriRS_RendererKind ---- */
    unsigned available; /* a bit for each kind. 0: there is none to choose */
    int kind;
    int default_kind;    /* "Default" */
    int rejected_choice; /* the choice that could not be had: its kind + 1. 0: none */
    bool is_forced;      /* on the command line: a saved choice is not followed */
};

struct PlatformFeatures
{
    struct WorkerFeatures worker; /* the one background thread. All 0: this run has none now */
    struct RendererFeatures renderer;
    bool has_sound;
    bool has_cache_download; /* what the cache has not can come over the network */
    bool has_plugin_window;  /* there is room for one beside the game: for all of the run */
    bool downloads_files; /* the player's own files lie in no folder that they could open: who wants
                             one downloads it */

    /* ---- what it is held and seen by ---- */
    bool is_phone;  /* what this client is, unless a manifest or a recording says otherwise */
    bool has_touch; /* the pointer is a finger, and no mouse */
    bool has_screen_keyboard; /* it can raise one */
    /* F1 to F12 are its own, and the game never hears of them: the digits stand for them, and the
     * chat's line has to be opened (chat/enter_to_chat.h). */
    bool keeps_function_keys;
    int density_percent; /* of the display's pixels for one point: 100 on an ordinary one */
    /* What the setting "High DPI: automatic" means here: 100 % of interface scaling is a point of
     * the window, and not a pixel. */
    bool percent_of_points;
};

#endif
