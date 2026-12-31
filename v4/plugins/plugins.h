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
#include "plugin/plugin_boot_config.h"
#include "plugin/plugin_geometry.h"
#include "plugin/torirs_plugin_host.h"
#include "ui/uitree_emit.h"
#include "ui/uitree_entity_overlay.h"
#include "ui/uitree_role.h"

#include <stdbool.h>
#include <stdint.h>

struct PanelOverlayStage;

/* What plugins draw in one place, in order: v3's entries. */
struct PluginDrawing
{
    struct UITreeEntityOverlay* items;
    int count;
    int cap;
    struct PanelOverlayStage* wells; /* not NULL: all goes there. A page's has a box, and a scale */
};

/* The latest animations that the server gave locs, the oldest first: a plugin
 * may ask for them when it likes. */
enum
{
    PLUGIN_LOC_ANIMS = 64,
    PLUGIN_SHOTS = 4,        /* in one picture, as in v3 */
    PLUGIN_LOCS_KNOWN = 1024 /* a power of two */
};

/* A tile that is marked as part of the ground: what stands on it is drawn over
 * it. */
struct PluginMark
{
    int x; /* of the map in use, and its level */
    int z;
    int level;
    int y;         /* the height of its south-west corner */
    uint32_t fill; /* 0xAARRGGBB */
    uint32_t line;
    int line_width; /* pixels; 0: none */
    int first;      /* on the canvas: Plugins::on_ground's, so many */
    int count;
};

/* What scripts have marked in the world, as it is to look
 * (game/plugin_exec_marked.c). */
struct PluginMarked
{
    struct ToriRS_HighlightItem* items;
    int count;
    int cap;
};

/* What plugins have put into the world, by v3's handles. Large, so only once
 * one has. */
struct PluginShapes
{
    struct PluginGeometry of; /* an object's `element_id` is its EntityId; -1: it has none yet */
    /* By the object: what of it is shown. */
    struct
    {
        int asset;      /* Scene's id, that is locked by its look */
        uint64_t since; /* World's cycle in which its sequence began */
    } shown[PLUGIN_GEOMETRY_OBJECTS_MAX];
    /* EntityIds that are to go with the next picture: the last one still names
     * them, and the pointer is held against that. */
    int* gone;
    int gone_count;
    int gone_cap;
};

struct Plugins
{
    struct ToriRS_PluginHost* host;
    char settings[256]; /* the file; "": nothing is kept */
    struct RS_SaveDebounce save;

    /* For the next picture (struct Picture has them). */
    struct PluginShot* shots; /* NULL: none was ever wanted */
    int shot_count;
    char open_url[512]; /* "": none */

    /* The pictures of plugins, by the host's number for them: Scene's ids. 0:
     * none. */
    int images[TORIRS_PLUGIN_IMAGES_MAX];
    struct PluginShapes* shapes; /* NULL: nothing yet */

    struct ToriRS_LocAnimSnapshot loc_anims[PLUGIN_LOC_ANIMS];
    int loc_anim_count;
    struct ToriRS_GroundItemSnapshot* items; /* GameCore_SnapshotItemsForPlugins. NULL: none */
    int item_count;
    struct PluginBootConfig said; /* what the revision said of the features that plugins change */
    struct ToriTelemetrySnapshot* telemetry; /* when one asked last. NULL: none has */
    uint64_t telemetry_at_us;
    uint64_t telemetry_asked;     /* so often */
    struct UITreeRoleTable roles; /* the parts of the interface by name (game/plugin_roles.c) */

    struct PluginMarked marked;
    struct PluginMarked marked_locs;
    int marked_locs_of; /* the count of changes to the marks that these are of.
                           -1: another loc is there now */

    struct PluginDrawing over_world; /* behind the interface */
    struct PluginDrawing over_all;   /* behind the menu alone */
    struct PluginDrawing on_panel;   /* a page of a plugin; its own pixels */
    struct PluginDrawing* drawing;   /* the one that is drawn into now; NULL: none */
    struct PluginDrawing on_ground;  /* the marks as they are on the canvas, for a painter */
    struct PluginMark* marks;
    int mark_count;
    int mark_cap;
    struct PictureMark* placed;   /* those that are seen, for the picture */
    struct UITreeEmitDesc* entry; /* over_all's in the interface's list. NULL: it has none */
    /* The marks, for a renderer that tests depth: their insides, then their
     * lines. NULL: none. */
    struct ToriRS_WorldOverlayVertex* triangles;

    /* Where a loc is in World's pool, by its EntityId: plugins ask for the same
     * few in every picture, and the pool has thousands. An id that is not there
     * never will be. */
    struct
    {
        int entity;
        int at; /* -1: nowhere */
    } locs[PLUGIN_LOCS_KNOWN];
};

/* Does the file switch one of the player's plugins on, or set how the client is to behave (v3's
 * feature-flags, which is one of them)? False too if there is no such file. */
bool
Plugins_HasSavedSettings(char const* path);

/* `all`: the player's own as well; else only those that the client's settings
 * switch (nxt_highlight and the like). None is started before the Task of the
 * settings has ended: CreateTask_PluginBoot. `settings` NULL: nothing is kept.
 */
struct Plugins*
Plugins_New(
    struct ToriRS_PluginEngine const* answers,
    bool all,
    char const* settings);
void
Plugins_Free(struct Plugins* p); /* NULL is fine */

/* Is there anything new to be written, and has it been so for a while? `now`:
 * cycles. */
bool
Plugins_SaveDue(
    struct Plugins* p,
    uint64_t now);
/* The file that a plugin keeps under this name, beside the settings. False:
 * nothing is kept. */
bool
Plugins_FilePath(
    struct Plugins const* p,
    char const* plugin,
    char const* name,
    char* out,
    int size);

void
Plugins_NoteLocAnim(
    struct Plugins* p,
    struct ToriRS_LocAnimSnapshot const* anim);

/* ---- drawing (drawing.c): pixels of the canvas, colours 0xRRGGBB. Each
 * returns how many entries it took ---- */

void
Plugins_AddMark(
    struct Plugins* p,
    struct PluginMark const* mark);

int
PluginDrawing_Add(
    struct PluginDrawing* d,
    struct UITreeEntityOverlay const* item);
int
PluginDrawing_Line(
    struct PluginDrawing* d,
    int x0,
    int y0,
    int x1,
    int y1,
    uint32_t rgb,
    int width);
/* `alpha` 0: its border alone. */
int
PluginDrawing_Rect(
    struct PluginDrawing* d,
    int x,
    int y,
    int w,
    int h,
    uint32_t rgb,
    int alpha);
/* Any polygon, filled as by the even-odd rule, and its border: each if its own
 * number is not 0. */
int
PluginDrawing_Polygon(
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
