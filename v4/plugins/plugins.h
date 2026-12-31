#ifndef V4_PLUGINS_H
#define V4_PLUGINS_H

/*
 * The plugins: v3's host (plugin/torirs_plugin_host.h), unchanged, and what it
 * needs kept for it.
 *
 * A PLUGIN IS TOLD, AND IT ASKS. GameCore tells the host what has happened
 * (PluginHost_NpcSpawn and the like; game/plugin_changes.c), and answers what a
 * plugin asks or wants done: v3's table struct ToriRS_PluginEngine
 * (game/plugin_exec*.c). That table and the one a plugin is given, struct
 * ToriRS_Api, are the contract with plugins, players' own among them, and stay
 * v3's.
 *
 * NO PLUGINS, NO struct Plugins: whoever tells one asks for that first.
 *
 * A plugin's call ends before the next one begins. What takes time (a file) is
 * a Task; its answer is told on the main strand.
 */
#include "game/rs_save_debounce.h"
#include "plugin/torirs_plugin_host.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_entity_overlay.h"

#include <stdbool.h>
#include <stdint.h>

struct PanelOverlayStage;

/* What plugins draw in one place, in order: v3's entries. */
struct PluginDrawing
{
    struct UITreeEntityOverlay* items;
    int count;
    int cap;
    struct PanelOverlayStage*
        panel_stage; /* not NULL: all goes there. A page's has a box, and a scale */
};

/* The latest animations that the server gave locs, the oldest first: a plugin
 * may ask for them when it likes. */
enum
{
    PLUGIN_MAX_LOC_ANIMS = 64,
    PLUGIN_MAX_SCREENSHOTS = 4,   /* in one picture, as in v3 */
    PLUGIN_LOC_LOOKUP_SIZE = 1024 /* a power of two */
};

/* A tile that is marked as part of the ground: what stands on it is drawn over
 * it. */
struct PluginGroundMark
{
    int x; /* of the map in use, and its level */
    int z;
    int level;
    int y;                /* the height of its south-west corner */
    uint32_t fill_colour; /* 0xAARRGGBB */
    uint32_t line_colour;
    int line_width; /* pixels; 0: none */
    int first_item; /* on the canvas: Plugins::drawn_on_ground's, so many */
    int item_count;
};

/* What scripts have marked in the world, as it is to look
 * (game/plugin_exec_highlights.c). */
struct PluginHighlights
{
    struct ToriRS_HighlightItem* items;
    int count;
    int cap;
};

struct Plugins
{
    struct ToriRS_PluginHost* host;
    char settings[256]; /* the file; "": nothing is kept */
    struct RS_SaveDebounce save;

    /* For the next picture (struct Picture has them). */
    struct PluginShot* screenshots; /* NULL: none was ever wanted */
    int screenshot_count;
    char open_url[512]; /* "": none */

    /* The pictures of plugins, by the host's number for them: Scene's ids. 0:
     * none. */
    int images[TORIRS_PLUGIN_IMAGES_MAX];

    struct ToriRS_LocAnimSnapshot loc_anims[PLUGIN_MAX_LOC_ANIMS];
    int loc_anim_count;
    struct ToriRS_GroundItemSnapshot*
        ground_items; /* GameCore_SnapshotItemsForPlugins. NULL: none */
    int ground_item_count;
    struct ToriTelemetrySnapshot* telemetry; /* when one asked last. NULL: none has */
    uint64_t telemetry_at_us;
    uint64_t telemetry_requests; /* so often */

    struct PluginHighlights highlights;
    struct PluginHighlights highlighted_locs;
    int highlighted_locs_version; /* the count of changes to the marks that these are of.
                           -1: another loc is there now */

    struct PluginDrawing drawn_over_world; /* behind the interface */
    struct PluginDrawing drawn_over_all;   /* behind the menu alone */
    struct PluginDrawing drawn_on_panel;   /* a page of a plugin; its own pixels */
    struct PluginDrawing* active_drawing;  /* the one that is drawn into now; NULL: none */
    struct PluginDrawing drawn_on_ground;  /* the marks as they are on the canvas, for a painter */
    struct PluginGroundMark* ground_marks;
    int ground_mark_count;
    int ground_mark_capacity;
    struct PictureGroundMark* visible_marks; /* those that are seen, for the picture */
    struct UITreeEmitDesc*
        over_all_entry; /* drawn_over_all's in the interface's list. NULL: it has none */
    /* The marks, for a renderer that tests depth: their insides, then their
     * lines. NULL: none. */
    struct ToriRS_WorldOverlayVertex* mark_triangles;

    /* Where a loc is in World's pool, by its EntityId: plugins ask for the same
     * few in every picture, and the pool has thousands. An id that is not there
     * never will be. */
    struct
    {
        int entity;
        int pool_index; /* -1: nowhere */
    } loc_lookup[PLUGIN_LOC_LOOKUP_SIZE];
};

/* Whether these settings switch on one of the player's plugins, or change how the client behaves
 * (v3's plugin feature-flags). */
bool
Plugins_HasSavedSettings(char const* text);

/* `all`: the player's plugins too; else only those that the client's own settings switch on
 * (nxt_highlight and the like). None starts before CreateTask_PluginBoot has ended. `settings`
 * NULL: nothing is saved. */
struct Plugins*
Plugins_New(
    struct ToriRS_PluginEngine const* answers,
    char const* settings);
void
Plugins_Free(struct Plugins* p); /* NULL is fine */

/* The settings were changed some time ago and have to be saved now. */
bool
Plugins_TakeSaveDue(
    struct Plugins* p,
    uint64_t now);
/* The path of a plugin's own file with this name, beside the settings. False: nothing is saved. */
bool
Plugins_FilePath(
    struct Plugins const* p,
    char const* plugin,
    char const* name,
    char* out,
    int size);

/* A packet has animated a loc: plugins may ask for the latest ones. */
void
Plugins_AddLocAnim(
    struct Plugins* p,
    struct ToriRS_LocAnimSnapshot const* anim);

/* ---- drawing (drawing.c): pixels of the canvas, colours 0xRRGGBB. Each
 * returns how many entries it took ---- */

void
Plugins_AddGroundMark(
    struct Plugins* p,
    struct PluginGroundMark const* mark);

int
PluginDrawing_AddItem(
    struct PluginDrawing* d,
    struct UITreeEntityOverlay const* item);
int
PluginDrawing_AddLine(
    struct PluginDrawing* d,
    int x0,
    int y0,
    int x1,
    int y1,
    uint32_t rgb,
    int width);
/* A filled rectangle; with `alpha` 0 only its border. */
int
PluginDrawing_AddRect(
    struct PluginDrawing* d,
    int x,
    int y,
    int w,
    int h,
    uint32_t rgb,
    int alpha);
/* A polygon with a fill (even-odd rule) and a border, each if its number is not 0. */
int
PluginDrawing_AddPolygon(
    struct PluginDrawing* d,
    int const* xs,
    int const* ys,
    int count,
    uint32_t fill_rgb,
    int fill_alpha,
    uint32_t outline_rgb,
    int outline_width);
void
PluginDrawing_Free(struct PluginDrawing* d); /* its parts */

#endif
