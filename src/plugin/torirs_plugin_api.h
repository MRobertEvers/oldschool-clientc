#ifndef TORIRS_PLUGIN_API_H
#define TORIRS_PLUGIN_API_H

/* Public plugin API major 3. One existing host/runtime serves all plugins.
 * Live UI is authored through the widget API (torirs_plugin_contract.h) and
 * the application panel. The lane's own chrome is never replaced by a plugin.
 * No previous binary ABI is accepted or preserved by this aggregate. */

#include "plugin/torirs_plugin_contract.h"
#include "plugin/torirs_plugin_types.h"

#include <stddef.h>
#include <stdint.h>

#define TORIRS_PLUGIN_API_MAJOR 3u
#define TORIRS_PLUGIN_API_MINOR 0u

/* Bytes of a semantic role / widget name and of a caption, terminator
 * included. Shared by the host's watch table and the roster labels. */
#define TORIRS_UI_NAME_MAX 128
#define TORIRS_UI_LABEL_MAX 128
/*
 * Spare function slots every module carries.
 *
 * Twelve and not eight. The panel module grew three verbs this round --
 * set_label, scroll and scroll_to -- and at eight the subtraction that spends
 * this budget went negative, which the compiler reports as "array with a
 * negative size" on the reserved member and not as "you are out of slots".
 * Raising it once is cheaper than having the next module to grow read that
 * message and think the struct is corrupt.
 *
 * Sixteen since the cache module's twelfth verb (loc_def) left it no spare
 * and sprite_image needed a thirteenth (2026-11-19).
 */
#define TORIRS_API_V2_MODULE_RESERVED_SLOTS 16
#define TORIRS_DESCRIPTOR_V2_RESERVED_WORDS 8

/* Existing module padding remains during the coordinated source migration.
 * Major 3 does not preserve the previous aggregate layout or binary ABI. */
#define TORIRS_API_V2_MODULE_RESERVED void (*reserved_v2[TORIRS_API_V2_MODULE_RESERVED_SLOTS])(void)

struct ToriRS_Api;
struct ToriRS_Graphics;
struct ToriRS_DrawContext;
struct ToriRS_PanelBuilder;
struct ToriRS_ClientApi;
struct ToriRS_GameApi;
struct ToriRS_PluginDef;

/* ------------------------------------------------------------------------ */
/* Small value types                                                        */
/* ------------------------------------------------------------------------ */

struct ToriRS_Rect
{
    int x;
    int y;
    int width;
    int height;
};

/* Resource references are uniformly zero-invalid, positive opaque tokens. A
 * zeroed state or descriptor therefore owns no accidental resource. Slot,
 * plugin-instance and incarnation encoding is a host detail and
 * never leaks into plugin code. */
/* struct ToriRS_ImageRef lives in torirs_plugin_contract.h beside the widget API that takes it. */

struct ToriRS_ModelRef
{
    int value;
};

struct ToriRS_MeshRef
{
    int value;
};

struct ToriRS_SceneInstanceRef
{
    int value;
};

/* Common operation outcomes. APIs with domain-specific state, such as frame
 * provision and asynchronous assets, use their narrower enums below. */
enum ToriRS_Result
{
    TORIRS_RESULT_OK = 0,
    TORIRS_RESULT_NOT_FOUND,
    TORIRS_RESULT_PENDING,
    TORIRS_RESULT_UNSUPPORTED,
    TORIRS_RESULT_CONFLICT,
    TORIRS_RESULT_BUDGET,
    TORIRS_RESULT_INVALID,
    TORIRS_RESULT_ERROR,
};

enum ToriRS_CallbackResult
{
    TORIRS_CALLBACK_CONTINUE = 0,
    TORIRS_CALLBACK_CONSUME,
};

/* Stable values are stored and returned; labels are only presentation. */
struct ToriRS_SelectOption
{
    uint32_t struct_size;
    char const* value;
    char const* label;
    bool enabled;
    char const* detail;
    uintptr_t reserved_v2[TORIRS_DESCRIPTOR_V2_RESERVED_WORDS];
};

#define TORIRS_SELECT_OPTION_REQUIRED_SIZE                                                         \
    ((uint32_t)(offsetof(struct ToriRS_SelectOption, detail) +                                     \
                sizeof(((struct ToriRS_SelectOption*)0)->detail)))

/* A definition points at one immutable, language-neutral schema. */
struct ToriRS_ConfigSchema
{
    uint32_t struct_size;
    struct ToriRS_ConfigItem const* items;
};

/** One complete player-skill snapshot, including progress-bar thresholds. */
struct ToriRS_SkillSnapshot
{
    uint32_t struct_size;
    int index;
    char name[32];
    int current_level;
    int base_level;
    int xp;
    int level_xp;
    /** Zero when this client has no further level threshold. */
    int next_level_xp;
    /**
     * True when the server has STATED this skill: every number above is a
     * reading it sent. False means there is no reading yet -- the pre-login
     * table is a fresh account's, not an empty one, so a tracker that seeded
     * itself from it would take the login burst for one enormous gain.
     *
     * `skill()` still answers false for an unstated skill, as it always has.
     * The two false answers are told apart by this snapshot: an unstated
     * skill comes back with its own `index` and `name` and `stated` false,
     * while a skill index this client does not have comes back zeroed with
     * `index` -1.
     */
    bool stated;
};

#define TORIRS_SKILL_SNAPSHOT_REQUIRED_SIZE ((uint32_t)sizeof(uint32_t))

/** Callback-scoped drawing coordinates. Bounds are local to the callback;
 * builders translate them to the underlying canvas/panel surface. */
struct ToriRS_DrawContext
{
    uint32_t struct_size;
    struct ToriRS_Rect bounds;
    struct ToriRS_Rect clip;
};

/**
 * The border thickness a caller that does not state one gets.
 *
 * Two, because that is the width every tile border was drawn at for as long
 * as the thickness was not a parameter: a script that names no width is
 * unchanged by the width existing. A caller that HAS a thickness -- a cache
 * highlight group states one, and 0 is one of the three this cache sends --
 * passes it and never this.
 */
#define TORIRS_TILE_OUTLINE_WIDTH_DEFAULT 2

/** Vertices one ToriRS_Graphics::polygon call may carry. A zone outline is
 *  one vertex per edge tile, so a 60x60 area is ~240. */
#define TORIRS_DRAW_POLYGON_POINTS_MAX 256

/** The minimap as drawn this frame, in the callback's pixels. */
struct ToriRS_MinimapBounds
{
    /** The map widget's box: the scissor every minimap dot is drawn inside. */
    struct ToriRS_Rect box;
    /** The pixel the local player sits on (the box centre). */
    int centre_x;
    int centre_y;
    /** The dot ring: the client draws no dot whose distance from the centre
     *  exceeds this (MINIMAP_DOT_RADIUS_PIXELS, RuneLite's 6400 squared). */
    int radius;
};

/* Callback-scoped graphics context, like Overlay.render(Graphics2D). It draws
 * primitives only; live UI is authored through widgets. Never retain it. */
struct ToriRS_Graphics
{
    uint32_t struct_size;
    void* implementation;

    void (*rect)(
        struct ToriRS_Graphics* draw,
        struct ToriRS_Rect rect,
        uint32_t rgb,
        int alpha);
    void (*line)(
        struct ToriRS_Graphics* draw,
        int x0,
        int y0,
        int x1,
        int y1,
        uint32_t rgb,
        int alpha);
    void (*text)(
        struct ToriRS_Graphics* draw,
        int x,
        int y,
        char const* text,
        uint32_t rgb);
    void (*image)(
        struct ToriRS_Graphics* draw,
        struct ToriRS_ImageRef image,
        int x,
        int y,
        int alpha);
    /**
     * A marker on one absolute tile: a wash, a border, or both.
     *
     * `alpha` is the WASH and `outline_width` is the BORDER, and each is
     * drawn only when its own number is non-zero. That is not a convenience:
     * the cache's highlight groups describe two families that exist only
     * because the two are independent -- a mouseover outline runs at opacity
     * 0 (a border with no wash) and clientscript 5198's hovered tile at
     * thickness 0 (a wash with no border). Before `outline_width` was a
     * parameter the border was drawn unconditionally at two pixels, so the
     * hovered tile wore a hard opaque rim the cache had switched off and
     * every thickness the cache sent rendered the same.
     *
     * `depth` says whether the marker is composited over the finished scene
     * or drawn with the tile's own ground. It is a separate argument and not a
     * bit stolen from a colour or a width because it decides ORDER and nothing
     * else: a marker is the same quad, the same wash and the same border
     * either way, and the only difference is whether the player standing on
     * the tile is over it or under it. @see enum ToriRS_TileDepth.
     *
     * @param outline_width border thickness in pixels; 0 draws no border.
     * @param depth enum ToriRS_TileDepth.
     */
    enum ToriRS_Result (*world_tile)(
        struct ToriRS_Graphics* draw,
        int tile_x,
        int tile_z,
        int level,
        uint32_t fill_rgb,
        uint32_t outline_rgb,
        int outline_width,
        int alpha,
        int depth);
    enum ToriRS_Result (*world_hull)(
        struct ToriRS_Graphics* draw,
        int element_id,
        uint32_t rgb,
        int alpha,
        int shape);
    /** Blit at native size while intersecting with a canvas-space clip. */
    void (*image_clip)(
        struct ToriRS_Graphics* draw,
        struct ToriRS_ImageRef image,
        int x,
        int y,
        struct ToriRS_Rect clip,
        int alpha);
    /** Current callback's local drawable bounds and clip. */
    bool (*context)(
        struct ToriRS_Graphics* draw,
        struct ToriRS_DrawContext* out);
    /**
     * A polygon in this callback's local pixels: a wash, a border, or both
     * (Graphics2D.fill / draw of a java.awt.Polygon).
     *
     * `xs`/`ys` hold `count` vertices, 1..TORIRS_DRAW_POLYGON_POINTS_MAX; the
     * last joins the first. The wash fills by the EVEN-ODD rule, the one
     * java.awt.Polygon fills by, so a concave or self-crossing outline fills the
     * way it does under Graphics2D -- the overlay layer's own fill is convex
     * only, so the host splits anything else into convex pieces first. Each
     * part is drawn only when its own number is non-zero: `fill_alpha` 0 is no
     * wash, `outline_width` 0 no border. Under three points there is no wash;
     * two points are one segment.
     *
     * Clipped to the callback's clip like every other primitive. The answer is
     * the host's: BUDGET when the frame's draw allotment is spent.
     */
    enum ToriRS_Result (*polygon)(
        struct ToriRS_Graphics* draw,
        int const* xs,
        int const* ys,
        int count,
        uint32_t fill_rgb,
        int fill_alpha,
        uint32_t outline_rgb,
        int outline_width);
    /**
     * Width in pixels of `text` in the font `text` draws with (FontMetrics
     * .stringWidth). -1 while that font is not resident yet -- the same frames
     * on which `text` draws nothing.
     *
     * `text` draws CENTRED on its x with y as the baseline, so a caller laying
     * text out from a left edge adds half of this. In a panel well's draw
     * (on_ui_draw) it STARTS at x instead, on every presenter (the in-canvas
     * and surface pages draw a chrome TEXT prim; the browser pages' raster
     * moves the centred world text by half this width to match).
     */
    int (*text_width)(
        struct ToriRS_Graphics* draw,
        char const* text);
    /** That font's line height in pixels (FontMetrics.getHeight), or -1 while
     *  it is not resident. */
    int (*text_height)(
        struct ToriRS_Graphics* draw);
    /** The callback-local pixel a scene-local fine point projects to at
     *  `height` above the ground; api.draw.project in this callback's
     *  coordinates. False when it is behind the camera or no scene is drawn. */
    bool (*project)(
        struct ToriRS_Graphics* draw,
        int fine_x,
        int fine_z,
        int height,
        int* out_x,
        int* out_y);
    /**
     * Where a scene-local fine point lands on the minimap as the client drew
     * it this frame (Perspective.localToMinimap): offset from the local
     * player, four pixels a tile, turned by the angle the map was blitted at.
     *
     * False when the minimap is not drawn (closed, hidden by MINIMAP_TOGGLE,
     * no local player) or the point is where the client would not draw a dot
     * either: past the dot ring (@see ToriRS_MinimapBounds::radius) or outside
     * the map's box.
     */
    bool (*minimap_project)(
        struct ToriRS_Graphics* draw,
        int fine_x,
        int fine_z,
        int* out_x,
        int* out_y);
    /** The drawn minimap, in this callback's pixels. False when it is not drawn. */
    bool (*minimap_bounds)(
        struct ToriRS_Graphics* draw,
        struct ToriRS_MinimapBounds* out);
    /**
     * Where an absolute world tile's CENTRE lands on the open world map
     * (WorldMapOverlay.mapWorldPointToGraphicsPoint): through the shown area's
     * sections onto the map surface, then the view's centre and live zoom.
     *
     * False when the world map is closed or the shown area does not cover the
     * tile at that level. A covered tile that is merely scrolled out of the
     * view still answers, so a line to it can be clipped to
     * worldmap_bounds rather than vanish.
     */
    bool (*worldmap_project)(
        struct ToriRS_Graphics* draw,
        int tile_x,
        int tile_z,
        int level,
        int* out_x,
        int* out_y);
    /** The open world map's view rectangle in this callback's pixels. False
     *  when it is closed. */
    bool (*worldmap_bounds)(
        struct ToriRS_Graphics* draw,
        struct ToriRS_Rect* out);
};

/* ------------------------------------------------------------------------ */
/* Panel builder                                                            */
/* ------------------------------------------------------------------------ */

enum ToriRS_PanelNodeKind
{
    TORIRS_PANEL_HEADING = 0,
    TORIRS_PANEL_PARAGRAPH,
    TORIRS_PANEL_LABEL,
    TORIRS_PANEL_KEY_VALUE,
    TORIRS_PANEL_TOGGLE,
    TORIRS_PANEL_INPUT,
    TORIRS_PANEL_TEXTAREA,
    TORIRS_PANEL_SELECT,
    TORIRS_PANEL_BUTTON,
    TORIRS_PANEL_SEPARATOR,
    TORIRS_PANEL_PROGRESS,
    TORIRS_PANEL_ERROR,
    TORIRS_PANEL_LIST_ROW,
    TORIRS_PANEL_CUSTOM,
    /**
     * A full-width navigation row with no checkbox.
     *
     * `label` is its primary text and optional `text` is a concise live
     * summary. Activating any part of the row reports
     * TORIRS_PANEL_ACTION_ACTIVATE. Use this for a retained list that drills
     * into details; LIST_ROW is the distinct name-plus-switch control used by
     * management screens.
     */
    TORIRS_PANEL_ACTION_ROW,
};

/** General retained panel declaration for uncommon node kinds. */
struct ToriRS_PanelNode
{
    uint32_t struct_size;
    int kind;
    char const* id;
    char const* label;
    char const* text;
    int value;
    int preferred_height;
    struct ToriRS_SelectOption const* options;
    int option_count;
    uintptr_t reserved_v2[TORIRS_DESCRIPTOR_V2_RESERVED_WORDS];
};

#define TORIRS_PANEL_NODE_REQUIRED_SIZE                                                            \
    ((uint32_t)(offsetof(struct ToriRS_PanelNode, value) +                                         \
                sizeof(((struct ToriRS_PanelNode*)0)->value)))

struct ToriRS_PanelBuilder
{
    uint32_t struct_size;
    void* implementation;

    void (*heading)(
        struct ToriRS_PanelBuilder* panel,
        char const* text);
    void (*paragraph)(
        struct ToriRS_PanelBuilder* panel,
        char const* text);
    void (*toggle)(
        struct ToriRS_PanelBuilder* panel,
        char const* id,
        char const* label,
        bool value);
    void (*select)(
        struct ToriRS_PanelBuilder* panel,
        char const* id,
        char const* label,
        char const* value,
        struct ToriRS_SelectOption const* options,
        int option_count);
    void (*button)(
        struct ToriRS_PanelBuilder* panel,
        char const* id,
        char const* label,
        bool enabled);
    void (*custom)(
        struct ToriRS_PanelBuilder* panel,
        char const* id,
        int preferred_height);
    void (*label)(
        struct ToriRS_PanelBuilder* panel,
        char const* id,
        char const* text);
    void (*key_value)(
        struct ToriRS_PanelBuilder* panel,
        char const* id,
        char const* label,
        char const* value);
    enum ToriRS_Result (*node)(
        struct ToriRS_PanelBuilder* panel,
        struct ToriRS_PanelNode const* node);
    /**
     * Since API 2.2. A full-width retained navigation row with no checkbox.
     * Check struct_size against TORIRS_PANEL_BUILDER_ACTION_ROW_SIZE before
     * calling when a plugin may run on an older 2.x host.
     */
    void (*action_row)(
        struct ToriRS_PanelBuilder* panel,
        char const* id,
        char const* label,
        char const* text);
};

#define TORIRS_PANEL_BUILDER_ACTION_ROW_SIZE                                                       \
    ((uint32_t)(offsetof(struct ToriRS_PanelBuilder, action_row) +                                 \
                sizeof(((struct ToriRS_PanelBuilder*)0)->action_row)))

/* ------------------------------------------------------------------------ */
/* Embedded API modules                                                     */
/* ------------------------------------------------------------------------ */

struct ToriRS_CoreApi
{
    uint32_t struct_size;
    void (*log)(
        struct ToriRS_Api* api,
        char const* format,
        ...);
    void (*notify)(
        struct ToriRS_Api* api,
        char const* text);
    int (*screen)(struct ToriRS_Api* api);
    uint64_t (*frame_ms)(struct ToriRS_Api* api);
    uint64_t (*frame_work_us)(struct ToriRS_Api* api);
    bool (*lane)(
        struct ToriRS_Api* api,
        struct ToriRS_LaneInfo* out);
    /**
     * Query a host/platform/engine fact by stable name. Defined names are:
     *
     * - `touch`: the application is currently using touch UI/input policy;
     * - `input.screen_keyboard`: this DEVICE can raise and lower an on-screen
     *   keyboard. Distinct from `touch`, and a chrome that offers a keyboard
     *   switch wants this one: `touch` is a policy the login clienttype and
     *   TORIRS_TOUCH_UI can both move, so a desk can be running it, and a desk
     *   has no keys to summon. Answered by the platform backend
     *   (SDL_HasScreenKeyboardSupport, yes on Android, no on win32gdi) and
     *   constant for the life of the window, so it may be read once at
     *   on_start;
     * - `web`: this is the Emscripten web lane;
     * - `browser`: this build supports the embedded BROWSER chrome transport;
     * - `widgets.geometry`: the widget API reports live geometry;
     * - `scripts.callbacks`, `cs2_scripts`: this client runs CS2 UI logic;
     * - `script_callback:<name>`: this client has a hook site that can raise
     *   the plugin callback `<name>`. NOT the same fact as `cs2_scripts`: the
     *   hook is a patched opcode in the CACHE, so a CS2 lane on a stock cache
     *   runs the script and raises nothing. Ask this before installing
     *   anything that waits for that callback;
     * - `highlight_groups`: CS2 UI logic AND the profile declares the
     *   hover-tile highlight script;
     * - `varbit:<name>`, `varp:<name>`: this revision declares that var;
     * - `server_tick`: on_server_tick is raised (every lane);
     * - `server_tick.fenced`: the wire carries an end-of-tick packet, so the
     *   tick is a real fence rather than the player-info edge;
     * - `item_bonuses`: the loaded item records carry equipment-bonus params;
     * - `if_settab`: the wire carries the server's set-tab packet.
     *
     * Every answer is one expression over an ENGINE FACT -- a packet the wire
     * table carries, a ref the profile declares, a role the tree resolves, a
     * param the loaded cache carries -- never a revision or lane name.
     *
     * Unknown names and unavailable capabilities return false. Plugins do not
     * infer these answers from platform preprocessor symbols.
     */
    bool (*capability)(
        struct ToriRS_Api* api,
        char const* name);
    char const* (*plugin_id)(struct ToriRS_Api* api);
    void (*reserved_v2[TORIRS_API_V2_MODULE_RESERVED_SLOTS - 1])(void);
};

struct ToriRS_ConfigApi
{
    uint32_t struct_size;
    bool (*has)(
        struct ToriRS_Api* api,
        char const* key);
    bool (*get_bool)(
        struct ToriRS_Api* api,
        char const* key,
        bool* out);
    bool (*get_int)(
        struct ToriRS_Api* api,
        char const* key,
        int* out);
    bool (*get_color)(
        struct ToriRS_Api* api,
        char const* key,
        uint32_t* out_rgb);
    bool (*get_string)(
        struct ToriRS_Api* api,
        char const* key,
        char const** out_value);
    enum ToriRS_Result (*set)(
        struct ToriRS_Api* api,
        char const* key,
        char const* value);
    TORIRS_API_V2_MODULE_RESERVED;
};

/** One zone of an instanced scene, as the dynamic rebuild names it. */
struct ToriRS_InstanceZone
{
    /** The template zone's south-west tile, absolute. */
    int template_tile_x;
    int template_tile_z;
    int template_level;
    /** Clockwise quarter-turns, 0..3. */
    int rotation;
};

struct ToriRS_WorldApi
{
    uint32_t struct_size;
    /** Current scene southwest corner in absolute tiles. Available immediately
     * when enabling in a loaded world; false while no world exists. */
    bool (*scene_origin)(
        struct ToriRS_Api* api,
        int* tile_x,
        int* tile_z);
    bool (*local_player)(
        struct ToriRS_Api* api,
        struct ToriRS_PlayerSnapshot* out);
    int (*npc_next)(
        struct ToriRS_Api* api,
        int iterator,
        struct ToriRS_NpcSnapshot* out);
    bool (*npc_by_slot)(
        struct ToriRS_Api* api,
        int slot,
        struct ToriRS_NpcSnapshot* out);
    int (*player_next)(
        struct ToriRS_Api* api,
        int iterator,
        struct ToriRS_PlayerSnapshot* out);
    int (*item_next)(
        struct ToriRS_Api* api,
        int iterator,
        struct ToriRS_GroundItemSnapshot* out);
    int (*scenery_next)(
        struct ToriRS_Api* api,
        int iterator,
        struct ToriRS_ScenerySnapshot* out);
    /** What one zone of the current INSTANCED scene was copied from: the
     *  dynamic rebuild's template for (level, zone_x, zone_z), zones being
     *  absolute tiles / 8. False on a normal scene, for a zone outside the
     *  scene and for a void zone. This is all a client is told about an
     *  instance's layout -- what a raid's room list is derived from. */
    bool (*instance_zone)(
        struct ToriRS_Api* api,
        int level,
        int zone_x,
        int zone_z,
        struct ToriRS_InstanceZone* out);
    /** The recent LOC_ANIMs, oldest first (@see ToriRS_LocAnimSnapshot):
     *  iterator -1 starts, the return is the next iterator or -1 at the end. */
    int (*loc_anim_next)(
        struct ToriRS_Api* api,
        int iterator,
        struct ToriRS_LocAnimSnapshot* out);
    void (*reserved_v2[TORIRS_API_V2_MODULE_RESERVED_SLOTS - 2])(void);
};

struct ToriRS_InputApi
{
    uint32_t struct_size;
    bool (*key_held)(
        struct ToriRS_Api* api,
        int key);
    bool (*pointer)(
        struct ToriRS_Api* api,
        int* out_x,
        int* out_y);
    bool (*hover_tile)(
        struct ToriRS_Api* api,
        int* out_x,
        int* out_z,
        int* out_level);
    bool (*hover_entity)(
        struct ToriRS_Api* api,
        struct ToriRS_HoverTarget* out);
    void (*text_input)(
        struct ToriRS_Api* api,
        bool enabled);
    void (*chat_focus)(
        struct ToriRS_Api* api,
        bool focused);
    void (*reserved_v2[TORIRS_API_V2_MODULE_RESERVED_SLOTS - 1])(void);
};

/** Menu additions belong to the current on_menu_build dispatch. Text and the
 * plugin-defined action ID are retained by the host. Disable revokes them.
 * IDs describe the plugin's intended operation; a recycled native slot is
 * not a stable identity. Native operations require checked action references. */
struct ToriRS_MenuApi
{
    uint32_t struct_size;
    bool (*add)(
        struct ToriRS_Api* api,
        struct ToriRS_MenuBuildEvent* menu,
        char const* text,
        uint32_t action_id);
    /**
     * The whole menu of this build, bottom row first as the payload lists it
     * (RuneLite's Menu.setMenuEntries / removeMenuEntry / createMenuEntry's
     * index): each entry a payload row or one of this plugin's own rows from
     * this handler (@see ToriRS_MenuRowRef). The payload is the WHOLE menu as
     * it stands when this plugin's handler runs -- the native rows and every
     * row an earlier plugin added, in the order it left them -- so the list
     * names every row, and one NOT listed is removed. Applied when this
     * plugin's on_menu_build returns; plugins run in event order (higher
     * `event_priority` first), so a later plugin orders the menu an earlier
     * one ordered, as RuneLite's subscribers compose by priority. Within one
     * handler the last call wins. The menu is then NOT re-sorted. A
     * deprioritized row keeps its place in the list and sinks below every
     * row not deprioritized once the build is done (each half in order); the
     * mark stays with the row for the rest of the build. The entity holders'
     * rows come after every plugin. INVALID for an index outside the payload,
     * a tag this plugin did not add in this handler, a row listed twice, or
     * more than TORIRS_PLUGIN_MENU_ROWS_MAX + TORIRS_PLUGIN_MENU_ROUTES_MAX
     * entries. Only inside on_menu_build.
     */
    enum ToriRS_Result (*set_order)(
        struct ToriRS_Api* api,
        struct ToriRS_MenuBuildEvent* menu,
        struct ToriRS_MenuRowRef const* rows,
        int count);
    /**
     * Replace the drawn text of payload row `row` (MenuEntry.setOption /
     * setTarget on a native row): the option, a space and the target, with
     * the client's @tag@ colours. The row keeps its action, so a click still
     * does what the game row does. Applied when this plugin's handler returns
     * (a later plugin's payload shows it); the last text set for a row wins. BUDGET past 127 bytes, INVALID for an index outside
     * the payload. Only inside on_menu_build.
     */
    enum ToriRS_Result (*set_text)(
        struct ToriRS_Api* api,
        struct ToriRS_MenuBuildEvent* menu,
        int row,
        char const* text);
    /**
     * Whether the right-click menu is up (Client.isMenuOpen), and its box in
     * canvas pixels (Menu.getMenuX/Y/Width/Height). False when it is not.
     * A read: any callback.
     */
    bool (*shown)(
        struct ToriRS_Api* api,
        struct ToriRS_Rect* out);
};

/* The pixels themselves are emitted through ToriRS_Graphics. This module
 * contains stable helpers that are meaningful outside one draw callback. */
struct ToriRS_DrawApi
{
    uint32_t struct_size;
    bool (*project)(
        struct ToriRS_Api* api,
        int fine_x,
        int fine_z,
        int height,
        int* out_x,
        int* out_y);
    int (*element_height)(
        struct ToriRS_Api* api,
        int element_id);
    int (*hsl_from_rgb)(
        struct ToriRS_Api* api,
        uint32_t rgb);
    uint32_t (*hsl_to_rgb)(
        struct ToriRS_Api* api,
        int hsl);
    TORIRS_API_V2_MODULE_RESERVED;
};

/**
 * Authoritative state of one host-owned asynchronous request.
 *
 * PENDING means a later on_asset callback may change the answer. READY means
 * bytes or the decoded resource are usable now. MISSING and ERROR are cached
 * terminal results (file absent versus bytes present but IO/decode failed).
 * INVALID rejects the name before IO; BUDGET means the relevant bounded host
 * table has no slot. Only PENDING/READY image/model results return a nonzero
 * typed reference.
 */
enum ToriRS_AssetState
{
    TORIRS_ASSET_PENDING = 0,
    TORIRS_ASSET_READY,
    TORIRS_ASSET_MISSING,
    TORIRS_ASSET_INVALID,
    TORIRS_ASSET_BUDGET,
    TORIRS_ASSET_ERROR,
};

/** Where a plugin's captures are kept (assets.capture_root). */
enum ToriRS_CaptureStore
{
    /** Persistence is off for this run: nowhere to keep a picture. */
    TORIRS_CAPTURE_STORE_NONE = 0,
    /** A folder on this machine; capture_open shows it. */
    TORIRS_CAPTURE_STORE_FOLDER,
    /** Records in this browser's storage; capture_open downloads them. */
    TORIRS_CAPTURE_STORE_BROWSER,
};

struct ToriRS_AssetsApi
{
    uint32_t struct_size;
    /** Start or join a byte request and return its current authoritative state. */
    enum ToriRS_AssetState (*request)(
        struct ToriRS_Api* api,
        char const* name);
    bool (*bytes)(
        struct ToriRS_Api* api,
        char const* name,
        void const** out_data,
        size_t* out_size);
    enum ToriRS_Result (*save)(
        struct ToriRS_Api* api,
        char const* name,
        void const* data,
        size_t size);
    void (*release)(
        struct ToriRS_Api* api,
        char const* name);
    /** Start/join and decode an image. `out` is zero on terminal failure. */
    enum ToriRS_AssetState (*image)(
        struct ToriRS_Api* api,
        char const* name,
        struct ToriRS_ImageRef* out);
    bool (*image_size)(
        struct ToriRS_Api* api,
        struct ToriRS_ImageRef image,
        int* out_width,
        int* out_height);
    void (*image_release)(
        struct ToriRS_Api* api,
        struct ToriRS_ImageRef image);
    /** Start/join and decode a model. `out` is zero on terminal failure. */
    enum ToriRS_AssetState (*model)(
        struct ToriRS_Api* api,
        char const* name,
        struct ToriRS_ModelRef* out);
    void (*model_release)(
        struct ToriRS_Api* api,
        struct ToriRS_ModelRef model);
    enum ToriRS_Result (*screenshot)(
        struct ToriRS_Api* api,
        char const* destination,
        char const* name,
        char* out_path,
        size_t out_path_size);
    bool (*image_pixels)(
        struct ToriRS_Api* api,
        struct ToriRS_ImageRef image,
        uint32_t* out_argb,
        size_t capacity,
        size_t* out_count);
    enum ToriRS_AssetState (*image_compose)(
        struct ToriRS_Api* api,
        char const* name,
        int width,
        int height,
        uint32_t const* argb,
        struct ToriRS_ImageRef* out);
    /**
     * Where captures under `destination` (screenshot's, "" for the plugin's
     * own) are kept: the store, and in `out_root` the folder's absolute path
     * or the browser's record prefix -- something to SHOW the player.
     */
    enum ToriRS_CaptureStore (*capture_root)(
        struct ToriRS_Api* api,
        char const* destination,
        char* out_root,
        size_t out_root_size);
    /** Ask for every .png under `destination`; read the ticket with
     *  capture_answer: `ok`, then `<path>\t<mtime s>\t<bytes>` lines (0 where
     *  the store cannot say). */
    enum ToriRS_Result (*capture_list)(
        struct ToriRS_Api* api,
        char const* destination,
        uint32_t* out_ticket);
    /** Hand the captures to the player the way this platform can: a folder
     *  shown, or a browser download. `path` (from capture_list, or NULL) for
     *  one picture instead of all of them. */
    enum ToriRS_Result (*capture_open)(
        struct ToriRS_Api* api,
        char const* destination,
        char const* path,
        uint32_t* out_ticket);
    /** The platform's folder chooser, opened at `start`. The answer is `ok`
     *  and the folder on the next line, `cancelled`, or `unsupported: ...`. */
    enum ToriRS_Result (*pick_folder)(
        struct ToriRS_Api* api,
        char const* start,
        uint32_t* out_ticket);
    /** A ticket's answer, once: PENDING until it lands, then READY with the
     *  text (valid until the next capture_answer); INVALID for a ticket that
     *  is not this plugin's or was read already. */
    enum ToriRS_AssetState (*capture_answer)(
        struct ToriRS_Api* api,
        uint32_t ticket,
        char const** out_text,
        size_t* out_size);
    /** One capture fitted inside `max_width` x `max_height`, read the first
     *  time it is asked for and cached after. PENDING is the ordinary first
     *  answer: ask again when next drawing. Never release the handle; the
     *  cache retires it. */
    enum ToriRS_AssetState (*capture_image)(
        struct ToriRS_Api* api,
        char const* destination,
        char const* path,
        int max_width,
        int max_height,
        struct ToriRS_ImageRef* out);
    void (*reserved_v2[TORIRS_API_V2_MODULE_RESERVED_SLOTS - 8])(void);
};

enum ToriRS_SceneModelKind
{
    TORIRS_SCENE_MODEL_CACHE = 0,
    TORIRS_SCENE_MODEL_SPOTANIM,
};

struct ToriRS_SceneApi
{
    uint32_t struct_size;
    enum ToriRS_Result (*mesh_create)(
        struct ToriRS_Api* api,
        struct ToriRS_MeshRef* out);
    void (*mesh_destroy)(
        struct ToriRS_Api* api,
        struct ToriRS_MeshRef mesh);
    enum ToriRS_Result (*mesh_vertex)(
        struct ToriRS_Api* api,
        struct ToriRS_MeshRef mesh,
        int x,
        int y,
        int z);
    enum ToriRS_Result (*mesh_face)(
        struct ToriRS_Api* api,
        struct ToriRS_MeshRef mesh,
        int a,
        int b,
        int c,
        int hsl,
        int alpha);
    enum ToriRS_Result (*instance_create)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef* out);
    void (*instance_destroy)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance);
    enum ToriRS_Result (*instance_model)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance,
        struct ToriRS_ModelRef model);
    enum ToriRS_Result (*instance_position)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance,
        int tile_x,
        int tile_z,
        int level,
        int height,
        int yaw);
    void (*instance_active)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance,
        bool active);
    enum ToriRS_Result (*instance_mesh)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance,
        struct ToriRS_MeshRef mesh);
    enum ToriRS_Result (*instance_cache_model)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance,
        int kind,
        int id);
    enum ToriRS_Result (*instance_recolor)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance,
        int from_hsl,
        int to_hsl);
    void (*instance_clear_recolors)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance);
    enum ToriRS_Result (*instance_animation)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance,
        int sequence_id,
        bool loop);
    enum ToriRS_Result (*instance_light)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance,
        int ambient,
        int contrast);
    bool (*instance_ready)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance);
    /**
     * instance_position at a SUB-TILE point: `fine_x`/`fine_z` are ABSOLUTE
     * fine units (tile * 128 + 0..127; 64 is a tile's centre, which is where
     * instance_position stands an instance), level 0..3, yaw 0..2047, height
     * up from the ground. RuneLite's RuneLiteObject.setLocation(LocalPoint)
     * at the point's own position (a fake npc walking between tiles).
     * INVALID for a negative coordinate or a level/yaw out of range;
     * UNSUPPORTED on an engine without it.
     */
    enum ToriRS_Result (*instance_place)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance,
        int fine_x,
        int fine_z,
        int level,
        int height,
        int yaw);
    /**
     * The scene element the instance is drawn as (what draw.world_hull and
     * draw.element_height take), -1 while it is not drawn: its model still
     * loading, off the scene, or never placed. An inactive instance keeps
     * its element (it is hidden, not torn down).
     */
    int (*instance_element)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance);
    /**
     * Whether the pointer is on the instance's MODEL: the frame's
     * per-triangle pick (the render pass's hit test the minimenu is built
     * from; a plugin object is never a menu row itself) -- RuneLite's
     * Perspective.getClickbox(...).contains(mouse). false when the instance
     * is inactive or not drawn, or the pointer is off the viewport. A plugin
     * offers its own rows for it from on_menu_build.
     */
    bool (*instance_hit)(
        struct ToriRS_Api* api,
        struct ToriRS_SceneInstanceRef instance);
    void (*reserved_v2[TORIRS_API_V2_MODULE_RESERVED_SLOTS - 10])(void);
};

struct ToriRS_PanelApi
{
    uint32_t struct_size;
    enum ToriRS_Result (*request)(
        struct ToriRS_Api* api,
        struct ToriRS_PanelDescriptor const* description);
    void (*invalidate)(struct ToriRS_Api* api);
    void (*attention)(
        struct ToriRS_Api* api,
        bool wanted);
    enum ToriRS_Result (*set_text)(
        struct ToriRS_Api* api,
        char const* id,
        char const* text);
    /**
     * The row's NAME, not its value.
     *
     * KEY_VALUE, TOGGLE, SELECT and ACTION_ROW are built from a label and
     * carry their value in a second string, so `set_text` cannot restate one:
     * on those four it is the reading, the chosen entry or the summary. Until
     * this existed there was no arm for their label at all, and renaming one
     * cost a whole page rebuild -- which throws the scroll away and retires
     * every retained custom run on the page.
     *
     * On a kind whose single string already travels as `text` this is refused
     * rather than silently aliased: two spellings for one string is how a
     * later set_text reverts a rename nobody can see happen.
     */
    enum ToriRS_Result (*set_label)(
        struct ToriRS_Api* api,
        char const* id,
        char const* label);
    enum ToriRS_Result (*set_value)(
        struct ToriRS_Api* api,
        char const* id,
        int value);
    /** A CUSTOM well's logical height: 0 the default, under
     *  TORIRS_PANEL_CUSTOM_HEIGHT_MIN raised to it, except
     *  TORIRS_PANEL_CUSTOM_HEIGHT_COLLAPSED, which hides the well on every
     *  presenter until a later height shows it again (no page rebuild). */
    enum ToriRS_Result (*set_height)(
        struct ToriRS_Api* api,
        char const* id,
        int preferred_height);
    enum ToriRS_Result (*set_options)(
        struct ToriRS_Api* api,
        char const* id,
        char const* value,
        struct ToriRS_SelectOption const* options,
        int option_count);
    void (*redraw)(
        struct ToriRS_Api* api,
        char const* id);
    /**
     * Give ONE row a new identity without re-declaring the page.
     *
     * For when a row's input identity changed but the page's row sequence did
     * not: a custom well whose y-to-item mapping moved, a row that now means
     * a different thing. The host mints that row a fresh serial, so a click
     * authored against the old picture is refused, and every other row keeps
     * its identity, the page keeps its scroll, and every other retained
     * custom run survives.
     *
     * Do NOT call this after changing only a caption or a value -- set_text
     * and set_value already state those in place, and reminting an identity
     * costs the row's presentation node for nothing. Use `invalidate` when
     * the page's SET of rows changed; that is what a rebuild is for.
     */
    enum ToriRS_Result (*reidentify)(
        struct ToriRS_Api* api,
        char const* id);
    /**
     * The reader's place, in logical pixels of page scrolled past the top.
     *
     * Readable as well as writable, and that is the point: the number is the
     * PRESENTER's and nothing else knows it, so a plugin that has to
     * re-declare its page -- the one legitimate rebuild the row model still
     * has -- could not put the reader back where they were. The host now
     * carries it across a rebuild of the same page by itself; these two are
     * for the plugin that wants to MOVE it, which is a different intent.
     *
     * Negative when there is no page of this plugin's up.
     */
    int (*scroll)(struct ToriRS_Api* api);
    /** Clamped by the next layout, never here: the content to clamp against
     *  may be a page that has not been laid out yet. */
    enum ToriRS_Result (*scroll_to)(
        struct ToriRS_Api* api,
        int scroll);
    /**
     * Open this plugin's registered page in the side panel, as the player's
     * own rail click would (RuneLite's ClientToolbar.openPanel). Taken at the
     * NEXT frame start, never inside the callback that asked; a page that is
     * already up stays up (this never collapses it, unlike a second click).
     * Ignored for a plugin with no registered page. @see panel.attention for
     * asking to be noticed instead.
     */
    void (*show)(struct ToriRS_Api* api);
    void (*reserved_v2[TORIRS_API_V2_MODULE_RESERVED_SLOTS - 10])(void);
};

/* ---- config records, as the cache states them (cache.enum_def / npc_def /
 * loc_def). Fixed-size strings are COPIES: a record may be evicted after the
 * call returns, and a plugin must never hold a pointer into the cache. ---- */

#define TORIRS_DEF_NAME_MAX 64
#define TORIRS_DEF_ACTIONS 5
#define TORIRS_DEF_ACTION_MAX 64
#define TORIRS_DEF_STRING_MAX 256

/**
 * A caller-owned list a def call fills: `values` holds `capacity` ints (NULL
 * with capacity 0 asks only how many there are), and the callee writes the
 * TRUE `count` and the first min(count, capacity) values. A caller that sees
 * count > capacity asks again with room for all of them -- nothing is cut.
 */
struct ToriRS_DefList
{
    int* values;
    int capacity;
    int count;
};

/** One enum (EnumComposition). Types are the cache's type characters: 'i'
 *  int, 's' string, 'o' obj, ... `value_is_string` is what selects which of
 *  the entry's two values is meant. */
struct ToriRS_EnumDef
{
    int id;
    int key_type;
    int value_type;
    bool value_is_string;
    int default_int;
    char default_string[TORIRS_DEF_STRING_MAX];
    /** Entries the enum carries; enum_def fills up to `capacity` of them. */
    int count;
};

struct ToriRS_EnumEntry
{
    int key;
    int int_value;
    /** "" for an int enum. */
    char string_value[TORIRS_DEF_STRING_MAX];
};

/**
 * One npc type (NPCComposition). `impostor` is the multinpc child the
 * client's own varps select now (getTransformedComposition), -1 when the
 * selection is "none" or the type is not a shell -- the same resolution the
 * world and the chathead path use.
 */
struct ToriRS_NpcDef
{
    int id;
    char name[TORIRS_DEF_NAME_MAX];
    char actions[TORIRS_DEF_ACTIONS][TORIRS_DEF_ACTION_MAX];
    int size;
    int combat_level;
    int transform_varbit;
    int transform_varp;
    int impostor;
    struct ToriRS_DefList transforms;
    struct ToriRS_DefList models;
    struct ToriRS_DefList recolor_from;
    struct ToriRS_DefList recolor_to;
};

/** One loc type (ObjectComposition). `impostor` as for ToriRS_NpcDef. */
struct ToriRS_LocDef
{
    int id;
    char name[TORIRS_DEF_NAME_MAX];
    char actions[TORIRS_DEF_ACTIONS][TORIRS_DEF_ACTION_MAX];
    int size_x;
    int size_z;
    int transform_varbit;
    int transform_varp;
    int impostor;
    /** The mapscene and the map icon (mapfunction: RuneLite getMapIconId), -1 for none. */
    int map_scene;
    int map_icon;
    struct ToriRS_DefList transforms;
};

/**
 * One sequence (RuneLite's Animation): its frame count and each frame's
 * length in client cycles (frame_lengths is the caller's list, @see
 * ToriRS_DefList), `duration` their sum, `frame_step` the loop-back offset
 * (-1 none), `skeletal` true for an Animaya seq (whose frames each read 1).
 */
struct ToriRS_SeqDef
{
    int id;
    int frame_count;
    int duration;
    int frame_step;
    bool skeletal;
    struct ToriRS_DefList frame_lengths;
};

/** What the hint arrow points at (game.hint_arrow). */
enum ToriRS_HintArrowKind
{
    TORIRS_HINT_ARROW_NONE = 0,
    TORIRS_HINT_ARROW_NPC,
    TORIRS_HINT_ARROW_TILE,
    TORIRS_HINT_ARROW_PLAYER,
};

struct ToriRS_HintArrowInfo
{
    enum ToriRS_HintArrowKind kind;
    /** Absolute world tile, for TORIRS_HINT_ARROW_TILE. */
    int tile_x;
    int tile_z;
    /** Server slot, for TORIRS_HINT_ARROW_NPC; -1 otherwise. */
    int npc_slot;
    /** Server pid, for TORIRS_HINT_ARROW_PLAYER; -1 otherwise. */
    int player_pid;
};

/* Explicit escape hatch for lane-specific plugins. Nothing in the widget
 * module exposes cache component ids or numeric cache ops. */
struct ToriRS_CacheApi
{
    uint32_t struct_size;
    int (*varbit)(
        struct ToriRS_Api* api,
        int id);
    int (*varp)(
        struct ToriRS_Api* api,
        int id);
    bool (*component_rect)(
        struct ToriRS_Api* api,
        int component_id,
        struct ToriRS_Rect* out);
    bool (*invoke)(
        struct ToriRS_Api* api,
        int component_id,
        int op);
    bool (*named_id)(
        struct ToriRS_Api* api,
        char const* kind,
        char const* name,
        int* out_id);
    /**
     * Client variables (varcint / varcstr), the store the cache's scripts
     * read and write (getVarcIntValue / getVarcStrValue). An int never set
     * reads -1 and a string "" -- the client's own Varcs semantics, which is
     * what a script reading the same id sees.
     *
     * `varc_str` copies into `out` (NUL-terminated, cut at capacity) and
     * states the size it needs in `*required`, terminator included; with
     * capacity 0 it only measures. False for an id outside the store.
     */
    int (*varc_int)(
        struct ToriRS_Api* api,
        int id);
    bool (*varc_str)(
        struct ToriRS_Api* api,
        int id,
        char* out,
        size_t capacity,
        size_t* required);
    /** Write a varc (setVarcIntValue / setVarcStrValue): the same store a
     *  script's own write lands in, so a script that reads it next sees it.
     *  INVALID for an id outside 0..TORIRS_VARC_ID_MAX-1; UNSUPPORTED inside
     *  a draw callback, which may not mutate client state. */
    enum ToriRS_Result (*set_varc_int)(
        struct ToriRS_Api* api,
        int id,
        int value);
    enum ToriRS_Result (*set_varc_str)(
        struct ToriRS_Api* api,
        int id,
        char const* value);
    /**
     * One enum (getEnum), and up to `capacity` of its entries in the cache's
     * order. READY fills `out` (out->count is the true entry count) and
     * entries[0 .. min(count, capacity)); PENDING means the record was not
     * resident and this call queued its load -- ask again; MISSING that the
     * load ran and there is no such record.
     */
    enum ToriRS_AssetState (*enum_def)(
        struct ToriRS_Api* api,
        int id,
        struct ToriRS_EnumDef* out,
        struct ToriRS_EnumEntry* entries,
        int capacity);
    /** One npc / loc type (getNpcDefinition / getObjectDefinition), with the
     *  same READY / PENDING / MISSING answers as enum_def. The lists in `out`
     *  are the caller's: @see ToriRS_DefList. */
    enum ToriRS_AssetState (*npc_def)(
        struct ToriRS_Api* api,
        int id,
        struct ToriRS_NpcDef* out);
    enum ToriRS_AssetState (*loc_def)(
        struct ToriRS_Api* api,
        int id,
        struct ToriRS_LocDef* out);
    /**
     * One frame of a CACHE sprite as one of this plugin's images
     * (SpriteManager.getSprite): READY with `out` set; PENDING while the
     * sprite group loads (this call bound it, the bridge fills it when it
     * lands -- ask again later); MISSING for a sprite the cache does not
     * list or a frame past its last. The image is composed under the name
     * `cache-sprite-<id>-<frame>`, so asking again reuses its slot -- but
     * re-copies the pixels: keep the ref once READY.
     */
    enum ToriRS_AssetState (*sprite_image)(
        struct ToriRS_Api* api,
        int sprite_id,
        int frame,
        struct ToriRS_ImageRef* out);
    /**
     * A CLIENT-SIDE varbit write (RuneLite's Client.setVarbit /
     * setVarbitValue): the same optimistic write a clientscript's own
     * `%varbit = v` makes -- the bits land in the client's copy of the base
     * varp and that varp's transmit listeners run -- and never a packet: the
     * server's next VARP for that varp replaces it. INVALID for a varbit the
     * client does not know; UNSUPPORTED inside a draw callback.
     */
    enum ToriRS_Result (*set_varbit)(
        struct ToriRS_Api* api,
        int varbit_id,
        int value);
    /**
     * One sequence (Client.loadAnimation / Animation.getNumFrames), READY /
     * PENDING / MISSING as enum_def: a seq not resident is loaded (PENDING),
     * one the cache lacks is MISSING.
     */
    enum ToriRS_AssetState (*seq_def)(
        struct ToriRS_Api* api,
        int seq_id,
        struct ToriRS_SeqDef* out);
    void (*reserved_v2[TORIRS_API_V2_MODULE_RESERVED_SLOTS - 15])(void);
};

/** Varc ids a plugin may write: the client's store grows to the id written,
 *  so an unbounded id would be an unbounded allocation. The cache's own
 *  varcs sit far below this. */
#define TORIRS_VARC_ID_MAX 32768

/*
 * The client monitor: what the Client Settings Status section reads.
 *
 * One sample of the client, taken only when a plugin asks
 * (ToriRS_ClientApi::monitor) and only while it has the monitor ARMED
 * (::monitor_arm). Arming swaps in the measuring versions of the few figures
 * that have no free source (the network transport's counting twin); disarming
 * swaps the plain ones back. A client whose page is closed runs none of it.
 *
 * Every figure carries a state, and a figure that was not measured says WHY
 * rather than reading 0: a 0 in place of "not measured" is a lie a person
 * acts on. @see enum ToriRS_MonitorFigure.
 *
 * Versioned by struct_size: a host fills what it knows of a caller's size.
 */
enum ToriRS_MonitorFigure
{
    /** No such figure on this platform at all: the row is left off. */
    TORIRS_MONITOR_ABSENT = 0,
    TORIRS_MONITOR_KNOWN,
    /** "n/a on this renderer": Soft3D has no GPU, a renderer keeps no size. */
    TORIRS_MONITOR_NOT_ON_RENDERER,
    /** "n/a in this browser": performance.memory outside Chromium. */
    TORIRS_MONITOR_NOT_IN_BROWSER,
    /** "n/a on this platform": no thread clock in a browser. */
    TORIRS_MONITOR_NOT_ON_PLATFORM,
    /** Not yet: a rate needs two samples, and this is the first since arming. */
    TORIRS_MONITOR_NOT_YET,
};

/** What the renderer's context is doing. */
enum ToriRS_MonitorContext
{
    /** A software renderer that was asked for: there is no context. */
    TORIRS_MONITOR_CONTEXT_NONE = 0,
    TORIRS_MONITOR_CONTEXT_LIVE,
    TORIRS_MONITOR_CONTEXT_LOST,
    /** Software drawing because the GPU renderer asked for could not start. */
    TORIRS_MONITOR_CONTEXT_FELL_BACK,
};

/** The platform's worker thread, as the monitor sees it. */
enum ToriRS_MonitorWorker
{
    /** This device gives no worker thread (its budget is 0): no rows. */
    TORIRS_MONITOR_WORKER_NONE = 0,
    /** None has been needed yet this session. Opening the page never starts one. */
    TORIRS_MONITOR_WORKER_NOT_STARTED,
    /** Starting (a browser loading the worker module). */
    TORIRS_MONITOR_WORKER_STARTING,
    TORIRS_MONITOR_WORKER_RUNNING,
    /** It died; lost for the session. The figures are its last (worker_stale). */
    TORIRS_MONITOR_WORKER_LOST,
};

#define TORIRS_MONITOR_TEXT_MAX 64
/** ToriMem subsystems reported, largest first. */
#define TORIRS_MONITOR_GROUPS 6
#define TORIRS_MONITOR_GROUP_NAME_MAX 16

struct ToriRS_MonitorGroup
{
    char name[TORIRS_MONITOR_GROUP_NAME_MAX];
    /** Live bytes of the group and everything under it. */
    uint64_t live_bytes;
};

struct ToriRS_ClientMonitor
{
    uint32_t struct_size;
    /** Samples taken since boot: what a chart keys its repaint on. */
    uint64_t sample_serial;

    /* ---- frames: the frame history, summarised at the sample */
    /** Frames drawn in the last whole second. */
    int fps;
    /** The pacer's period: the frame budget the chart rules its line at. */
    uint32_t budget_us;
    /** Complete frames summarised for the four figures below. */
    int frames;
    uint32_t work_mean_us;
    uint32_t work_p99_us;
    uint32_t work_max_us;
    uint32_t interval_mean_us;

    /* ---- the renderer */
    /** enum ToriRS_RendererKind drawing now. */
    int renderer;
    /** enum ToriRS_MonitorContext. */
    int context;
    /** The GPU and its driver, read once per renderer; KNOWN or
     *  NOT_ON_RENDERER. */
    int gpu_state;
    char gpu[TORIRS_MONITOR_TEXT_MAX];
    char gpu_version[TORIRS_MONITOR_TEXT_MAX];
    /** Bytes of the renderer's own buffers, textures and atlases. */
    int gpu_bytes_state;
    uint64_t gpu_bytes;

    /* ---- the main thread */
    /** Frame work over frame interval since the last sample, in thousandths. */
    int busy_state;
    uint32_t busy_permille;
    /** The thread's CPU time over the wall time since the last sample. */
    int cpu_state;
    uint32_t cpu_permille;

    /* ---- memory */
    /** ToriMem's live bytes, every group. */
    uint64_t heap_in_use_bytes;
    /** The heap those come out of: the wasm heap in a browser, what the C
     *  allocator holds natively. NOT_ON_PLATFORM where no honest size
     *  exists, and the in-use figure is shown with no bar. */
    int heap_size_state;
    uint64_t heap_size_bytes;
    int group_count;
    struct ToriRS_MonitorGroup groups[TORIRS_MONITOR_GROUPS];
    /** Resident memory of the process (natively), the wasm heap (browser). */
    int process_state;
    uint64_t process_bytes;
    /** The page's JavaScript heap: a browser only, and Chromium only. */
    int js_heap_state;
    uint64_t js_heap_bytes;

    /* ---- network: the counting twin's bytes over the time since the last
     * sample. NOT_YET on the first sample after arming. ABSENT with no
     * transport. */
    int net_state;
    uint32_t net_in_bytes_per_s;
    uint32_t net_out_bytes_per_s;

    /* ---- audio */
    /** KNOWN with a device open, NOT_ON_PLATFORM without one. */
    int audio_state;
    int audio_voices;
    int audio_dropped_frames;
    int audio_stolen_voices;

    /* ---- the worker thread: its own answer to the loop's STATS command (a
     * sample behind: asked at one sample, read at the next), and what the
     * game thread's senders count. Every state NOT_YET until an answer. */
    /** enum ToriRS_MonitorWorker. */
    int worker_state;
    /** The figures are the last a worker that has since been lost gave. */
    bool worker_stale;
    /** Worker halves the task subsystem hosts now. */
    int worker_jobs_state;
    int worker_jobs;
    /** Its turns' time over its clock's, since the last answer. */
    int worker_busy_state;
    uint32_t worker_busy_permille;
    /** Its thread's CPU time over its clock's: NOT_ON_PLATFORM in a browser. */
    int worker_cpu_state;
    uint32_t worker_cpu_permille;
    /** ToriMem's count of what the thread holds (the worker cap). */
    int worker_heap_state;
    uint64_t worker_heap_in_use_bytes;
    /** The heap it is a share of: a browser's worker module's own; natively
     *  the process's heap, which has no honest size (NOT_ON_PLATFORM). */
    int worker_heap_size_state;
    uint64_t worker_heap_size_bytes;
    /** The task subsystem's store reads a second since the last answer, and
     *  those found not resident since the thread started. */
    int worker_store_state;
    uint32_t worker_store_reads_per_s;
    uint32_t worker_store_misses;
    /** The TaskWorker service: conversations opened on the thread and
     *  inline, restarts and workers lost. */
    int worker_tasks_state;
    int worker_opens_thread;
    int worker_opens_inline;
    int worker_restarts;
    int worker_lost;
    /** The IO subsystem: decompress commands sent and answered; held back
     *  for a store write that had not landed (a browser only). */
    int worker_decode_state;
    uint32_t worker_decode_sent;
    uint32_t worker_decode_answered;
    int worker_decode_held_state;
    uint32_t worker_decode_held;
};

/*
 * The client's telemetry (src/telemetry/telemetry.h): what the Client Settings
 * Status page's Telemetry rows read. The rates are since the host's previous
 * reading -- the page reads it with its 500 ms sample -- and the times are the
 * module's own ESTIMATE (its counts priced at costs calibrated on this
 * machine), not a measurement of their own. Versioned by struct_size.
 */
#define TORIRS_TELEMETRY_SOURCES_MAX 64
#define TORIRS_TELEMETRY_NAME_MAX 24
#define TORIRS_TELEMETRY_TEXT_MAX 64

struct ToriRS_TelemetrySource
{
    char name[TORIRS_TELEMETRY_NAME_MAX];
    /** On now (wanted, and the master on). */
    bool on;
    double us_per_frame;
    double hooks_per_frame;
    double events_per_min;
};

struct ToriRS_Telemetry
{
    uint32_t struct_size;
    /** False in a build without the module (make TELEMETRY=0). */
    bool compiled;
    /** The runtime master. */
    bool on;
    /** Readings since boot: what a row keys its change on. */
    uint64_t sample_serial;
    /** False on the first reading, which has no earlier one to rate against. */
    bool rated;
    double us_per_frame;
    double hooks_per_frame;
    double events_per_min;
    double bytes_per_min;
    double upload_bytes_per_min;
    /** The Status rows as the module words them: the cost summary and the
     *  heaviest sources. */
    char cost[TORIRS_TELEMETRY_TEXT_MAX];
    char heaviest[TORIRS_TELEMETRY_TEXT_MAX];
    /** Every source compiled on this platform, in id order. */
    int source_count;
    struct ToriRS_TelemetrySource sources[TORIRS_TELEMETRY_SOURCES_MAX];
};

/** Client-owned settings and process facts, separate from plugin config. */
struct ToriRS_ClientApi
{
    uint32_t struct_size;
    bool (*display_get)(
        struct ToriRS_Api* api,
        int setting,
        int* out_value,
        int* out_min,
        int* out_max);
    enum ToriRS_Result (*display_set)(
        struct ToriRS_Api* api,
        int setting,
        int value);
    int (*feature_next)(
        struct ToriRS_Api* api,
        int iterator,
        struct ToriRS_FeatureInfo* out);
    bool (*feature_get)(
        struct ToriRS_Api* api,
        char const* key,
        int* out_value);
    enum ToriRS_Result (*feature_set)(
        struct ToriRS_Api* api,
        char const* key,
        int value);
    int (*world_cycle)(struct ToriRS_Api* api);
    bool (*datestamp)(
        struct ToriRS_Api* api,
        char* out,
        size_t out_size);
    uint32_t (*setting_color)(
        struct ToriRS_Api* api,
        int varp_id,
        uint32_t fallback);
    /** The client process's memory footprint into `out_bytes`. False when it
     *  was not measured -- the platform has no figure, or the read failed --
     *  and `out_bytes` is then 0, which is not an answer to show. */
    bool (*memory_bytes)(
        struct ToriRS_Api* api,
        uint64_t* out_bytes);
    void (*disable_self)(
        struct ToriRS_Api* api,
        char const* reason);
    /**
     * Open `url` in the player's browser (RuneLite's LinkBrowser.browse):
     * the desktop's default browser, the browser lane's window.open, an
     * Android intent -- through the platform, at the next frame end. Only an
     * http:// or https:// url of at most 500 printable bytes (INVALID
     * otherwise). UNSUPPORTED on a lane that has no browser to hand it to (a
     * headless or replay run) and inside a draw callback; CONFLICT while an
     * earlier url of this frame is still waiting to go out.
     */
    enum ToriRS_Result (*open_url)(
        struct ToriRS_Api* api,
        char const* url);
    /**
     * Glide the open world map to an ABSOLUTE tile (RuneLite's
     * WorldMap.setWorldMapPositionTarget; the map's own jumptosourcecoord).
     * UNSUPPORTED while the world map is closed or inside a draw callback;
     * NOT_FOUND when the map area shown does not cover the tile at `level`.
     */
    enum ToriRS_Result (*worldmap_jump)(
        struct ToriRS_Api* api,
        int tile_x,
        int tile_z,
        int level);
    /**
     * Arm or disarm the client monitor. Armed swaps in the measuring
     * versions of the figures with no free source; disarmed puts the plain
     * ones back. Arm on a page shown (on_panel_shown), disarm on hidden and
     * at stop. UNSUPPORTED in a build without the monitor
     * (TORIRS_CLIENT_MONITOR=0), which is how a page knows to say so.
     */
    enum ToriRS_Result (*monitor_arm)(
        struct ToriRS_Api* api,
        bool on);
    /** One sample into `out` (its struct_size set by the caller). Asserts
     *  that the monitor is armed: a sample of an unarmed client would read
     *  the plain transport and report its rates as nothing. */
    void (*monitor)(
        struct ToriRS_Api* api,
        struct ToriRS_ClientMonitor* out);
    /** The newest `capacity` complete frames, oldest first: work and
     *  interval in microseconds. Returns how many were written. */
    int (*frame_history)(
        struct ToriRS_Api* api,
        uint32_t* out_work_us,
        uint32_t* out_interval_us,
        int capacity);
    /** The client's telemetry now, rated since the previous reading. */
    void (*telemetry)(
        struct ToriRS_Api* api,
        struct ToriRS_Telemetry* out);
    /** Turn the telemetry master (`source` -1) or one source (its index in
     *  ToriRS_Telemetry::sources) on or off. UNSUPPORTED in a build without
     *  the module, INVALID for a source that is not one. */
    enum ToriRS_Result (*telemetry_set)(
        struct ToriRS_Api* api,
        int source,
        bool on);
    void (*reserved_v2[TORIRS_API_V2_MODULE_RESERVED_SLOTS - 9])(void);
};

/** Player/game data that is neither raw cache state nor scene ownership. */
struct ToriRS_GameApi
{
    uint32_t struct_size;
    bool (*skill)(
        struct ToriRS_Api* api,
        int index,
        struct ToriRS_SkillSnapshot* out);
    int (*run_energy)(struct ToriRS_Api* api);
    int (*inventory_size)(
        struct ToriRS_Api* api,
        int inventory);
    bool (*inventory_slot)(
        struct ToriRS_Api* api,
        int inventory,
        int slot,
        int* out_obj_id,
        int* out_count);
    bool (*item_info)(
        struct ToriRS_Api* api,
        int obj_id,
        struct ToriRS_ItemInfo* out);
    /**
     * The client's own inventory icon for one obj at one stack count.
     *
     * PENDING is "not yet": the objtype and its inventory model are being
     * fetched because this call asked for them, and asking again is what
     * finishes the job. MISSING is "not ever": there is nothing left to fetch
     * and the icon still will not build. A caller that treats the second as
     * the first asks for a picture that is not coming, on its own cadence, for
     * the rest of the session.
     *
     * The picture carries the stack VARIANT -- a pile of coins rather than a
     * coin -- and NOT the stack digits. Every stack count on screen in this
     * client is a separate text pass over the icon, so a caller drawing into
     * its own bitmap draws the number itself.
     */
    enum ToriRS_AssetState (*item_image)(
        struct ToriRS_Api* api,
        int obj_id,
        int count,
        int style,
        struct ToriRS_ImageRef* out);
    int (*highlight_next)(
        struct ToriRS_Api* api,
        int iterator,
        struct ToriRS_HighlightItem* out);
    int (*loot_source_next)(
        struct ToriRS_Api* api,
        int iterator,
        struct ToriRS_LootSource* out);
    int (*loot_row_next)(
        struct ToriRS_Api* api,
        int source_id,
        int iterator,
        struct ToriRS_LootRow* out);
    char const* (*entity_part)(
        struct ToriRS_Api* api,
        int kind,
        int a,
        int b,
        int c,
        int d,
        char* buffer,
        size_t capacity);
    enum ToriRS_Result (*entity_look)(
        struct ToriRS_Api* api,
        char const* part,
        struct ToriRS_EntityAppearance const* look);
    enum ToriRS_Result (*entity_ops)(
        struct ToriRS_Api* api,
        char const* part,
        int mode,
        char const* const* operations,
        int operation_count,
        uint32_t action_id);
    uint64_t (*loot_revision)(struct ToriRS_Api* api);
    bool (*loot_source_clear)(
        struct ToriRS_Api* api,
        int source_id);
    /**
     * A chatbox line made on THIS client (Client.addChatMessage): it goes
     * into the client's own message store and the cache's chatbox draws it
     * like any other. Never a packet -- nothing leaves the client -- and it
     * raises no on_chat_message and feeds no game-event recogniser, because a
     * plugin's text is not the server speaking.
     *
     * `type` is the chat type the wire uses (RuneLite's ChatMessageType
     * value: 0 game, 2 public, ...), 0..127; INVALID outside it. `sender`
     * may be "" for a line with no speaker. UNSUPPORTED in a draw callback.
     */
    enum ToriRS_Result (*chat_add)(
        struct ToriRS_Api* api,
        int type,
        char const* sender,
        char const* text);
    /**
     * The hint arrow (Client.setHintArrow / clearHintArrow / getHintArrow*):
     * the ONE arrow the HINT_ARROW packet also sets, so a plugin's arrow and
     * the server's replace each other exactly as they do in the reference.
     *
     * A tile arrow floats over the centre of an absolute tile on the plane the
     * player is on -- the client's arrow carries no level, the packet's does
     * not either, and `level` is accepted for the caller's symmetry only. An
     * npc arrow names a server slot that must be a live npc (NOT_FOUND
     * otherwise). The setters are UNSUPPORTED in a draw callback.
     */
    enum ToriRS_Result (*hint_arrow_tile)(
        struct ToriRS_Api* api,
        int tile_x,
        int tile_z,
        int level);
    enum ToriRS_Result (*hint_arrow_npc)(
        struct ToriRS_Api* api,
        int server_slot);
    enum ToriRS_Result (*hint_arrow_clear)(struct ToriRS_Api* api);
    /** False when no arrow is up. */
    bool (*hint_arrow)(
        struct ToriRS_Api* api,
        struct ToriRS_HintArrowInfo* out);
    /** Play a sound effect on this client (Client.playSoundEffect): the queue
     *  SYNTH_SOUND feeds, `loops` plays (1 = once), after `delay` client
     *  ticks. INVALID for a negative id or loops outside 1..255. */
    enum ToriRS_Result (*sound)(
        struct ToriRS_Api* api,
        int sound_id,
        int loops,
        int delay);
    /** The weight UPDATE_RUNWEIGHT last stated, in kg (Client.getWeight). */
    int (*weight)(struct ToriRS_Api* api);
    /** The world's flag mask as the WORLDFLAGS script command reads it
     *  (Client.getWorldType's mask: bit 0 members, ...). */
    int (*world_types)(struct ToriRS_Api* api);
    /** Server ticks this client has executed (Client.getTickCount). */
    int (*tick)(struct ToriRS_Api* api);
    /**
     * Client.getItemContainer(id) for ANY container: the id is the one
     * on_inventory_changed reports (the wire's inventory id -- 93 the
     * backpack, 516 a shop, 659 group storage, ...), so a plugin that heard
     * the event can read what changed. Answers 0 for a container this client
     * has never been sent. inventory_size/inventory_slot stay the way to name
     * the client's OWN three without carrying their numbers.
     */
    int (*container_size)(
        struct ToriRS_Api* api,
        int container_id);
    /** One slot of that container: false when it is not held or `slot` is
     *  outside it; an empty slot is true with obj id -1. */
    bool (*container_slot)(
        struct ToriRS_Api* api,
        int container_id,
        int slot,
        int* out_obj_id,
        int* out_count);
    /**
     * WorldView.worldEntities(): walk the live world entities (sailing
     * boats). -1 starts; the answer is the next iterator, negative at the
     * end. @see struct ToriRS_WorldEntitySnapshot for the coordinates.
     */
    int (*world_entity_next)(
        struct ToriRS_Api* api,
        int iterator,
        struct ToriRS_WorldEntitySnapshot* out);
    /**
     * WorldEntity.transformToMainWorld: a point of entity `id`'s own world, in
     * fine units relative to its staging base (a deck tile t is t*128+64),
     * through the hull's live transform (interpolated position and yaw) to
     * ABSOLUTE root fine units. false when `id` is not a live entity.
     */
    bool (*world_entity_to_main)(
        struct ToriRS_Api* api,
        int id,
        int deck_fine_x,
        int deck_fine_z,
        int* out_fine_x,
        int* out_fine_z);
    /**
     * WorldEntity.getWorldView().getScene(): the locs of entity `id`'s OWN
     * world -- its deck and hull pieces -- by the iterator protocol of
     * world.scenery_next (-1 starts; a negative answer ends, also for an id
     * that is not live). tile_x/tile_z are ABSOLUTE tiles of its staging
     * rectangle (relative to base_x/base_z they are the deck-local tile a
     * point carries through world_entity_to_main), level its own plane,
     * element_id the drawn model (draw.world_hull outlines it where the
     * descent draws it). Scene-scoped like scenery_next.
     */
    int (*world_entity_loc_next)(
        struct ToriRS_Api* api,
        int id,
        int iterator,
        struct ToriRS_ScenerySnapshot* out);
    void (*reserved_v2[TORIRS_API_V2_MODULE_RESERVED_SLOTS - 10])(void);
};

/* ------------------------------------------------------------------------ */
/* Porcelain: the retained, reconciling plugin layer                         */
/* ------------------------------------------------------------------------ */

/*
 * Porcelain is a LIBRARY, not an engine. It is a client of this API and of
 * nothing else: it holds no host state, owns no authority, and every verb
 * below expands into the same `api->widgets.*`, `api->assets.*` and
 * `api->config.*` calls a raw plugin would write by hand. It exists because
 * the record says every plugin that wrote those calls by hand got the
 * readiness convergence, the reconcile and the refusal reporting wrong in its
 * own way.
 *
 * It is reached through this function-pointer table so that C and Lua call
 * the same entry points and the Lua inventory test sees it the way it sees
 * every other namespace. `api->porcelain` is NULL in a host that did not
 * install the layer (see PluginHost_SetPorcelain); a plugin that needs it
 * checks once at start.
 *
 * Three rules the whole table obeys:
 *   - Steady state costs nothing. An unchanged description makes zero engine
 *     calls, zero allocations and one hash compare per key.
 *   - Motion does not go through describe. Animated properties take the
 *     direct path (`set`), and one revalidate is issued per frame for all of
 *     it.
 *   - Nothing is silent. Every result that is not OK or PENDING is a finding
 *     with a detail.
 */

struct Porcelain;
struct ToriRS_PorcelainDescribe;
/* Defined by the layer's own header, plugin/porcelain/torirs_porcelain.h. The
 * vtable carries a pointer to it, so the shape belongs there and only the name
 * has to be known here. */
struct PorcelainCounters;

/*
 * The portable element vocabulary. A plugin names what it wants to sit
 * beside, over or in place of; Porcelain resolves the name to whatever role
 * the current lane binds, and answers BOUND, ABSENT or PENDING. There is no
 * lane name anywhere in the resolution: an element a lane does not have
 * answers ABSENT by data.
 *
 * PORCELAIN_EL_NONE is first so that a zeroed struct PorcelainItem means "no
 * `visible_with`, no explicit depth target" rather than "the viewport". The
 * plan's sketch started the enum at VIEWPORT and had no way to say
 * "unstated"; every optional element field in this file needs one.
 */
enum PorcelainElementKind
{
    PORCELAIN_EL_NONE = 0,
    PORCELAIN_EL_VIEWPORT,
    PORCELAIN_EL_MINIMAP,
    PORCELAIN_EL_COMPASS,
    PORCELAIN_EL_ORBS,
    PORCELAIN_EL_ORB,
    PORCELAIN_EL_CHAT,
    PORCELAIN_EL_CHAT_BAR,
    PORCELAIN_EL_CHAT_BACKING,
    PORCELAIN_EL_CHAT_INPUT,
    PORCELAIN_EL_CHAT_FILTER,
    PORCELAIN_EL_REPORT_BUTTON,
    PORCELAIN_EL_PUBLIC_CHAT_BUTTON,
    PORCELAIN_EL_SIDEBAR,
    PORCELAIN_EL_TAB,
    PORCELAIN_EL_PANEL,
    PORCELAIN_EL_MODAL,
    PORCELAIN_EL_LANE_CHROME,
    /** The clipping root the adapter already knows; implicit parent of AT_*. */
    PORCELAIN_EL_FRAME_ROOT,
    PORCELAIN_EL_CANVAS,
    PORCELAIN_EL_SAFE,
    PORCELAIN_EL_USABLE,
    /** The escape hatch: a role name this lane declares, spelled by hand. */
    PORCELAIN_EL_ROLE,
    /**
     * The LAST piece of the frame's map assembly -- the housing plate the
     * lane paints over the map. Anything hung beside the map sits on top of
     * it, so this, not the map surface, is where such a control goes in the
     * tree. Only a frame that draws its own housing declares it.
     */
    PORCELAIN_EL_MINIMAP_EDGE,
    PORCELAIN_EL_KIND_COUNT
};

/** ORB members, in the order the profiles declare their roles. */
enum PorcelainOrb
{
    PORCELAIN_ORB_HITPOINTS = 0,
    PORCELAIN_ORB_PRAYER,
    PORCELAIN_ORB_RUN,
    PORCELAIN_ORB_SPEC,
    PORCELAIN_ORB_COUNT
};

/*
 * One element. `member` numbers the families that have members (ORB,
 * CHAT_FILTER, LANE_CHROME); `role` is the tab NAME for TAB, the panel NAME
 * for PANEL, and the literal role name for ROLE. Everything else leaves both
 * zero.
 */
struct PorcelainElement
{
    enum PorcelainElementKind kind;
    int member;
    char const* role;
};

#define PORCELAIN_EL(kind_suffix) ((struct PorcelainElement){ PORCELAIN_EL_##kind_suffix, 0, NULL })
#define PORCELAIN_ORB_EL(member_index)                                                             \
    ((struct PorcelainElement){ PORCELAIN_EL_ORB, (member_index), NULL })
#define PORCELAIN_CHAT_FILTER_EL(member_index)                                                     \
    ((struct PorcelainElement){ PORCELAIN_EL_CHAT_FILTER, (member_index), NULL })
#define PORCELAIN_TAB_EL(tab_name) ((struct PorcelainElement){ PORCELAIN_EL_TAB, 0, (tab_name) })
#define PORCELAIN_PANEL_EL(panel_name)                                                             \
    ((struct PorcelainElement){ PORCELAIN_EL_PANEL, 0, (panel_name) })
#define PORCELAIN_ROLE_EL(role_name)                                                               \
    ((struct PorcelainElement){ PORCELAIN_EL_ROLE, 0, (role_name) })
#define PORCELAIN_CHROME_EL(member_index)                                                          \
    ((struct PorcelainElement){ PORCELAIN_EL_LANE_CHROME, (member_index), NULL })

enum PorcelainBind
{
    /** Expected, not resolved yet. Retried automatically; never a finding. */
    PORCELAIN_PENDING = 0,
    PORCELAIN_BOUND,
    /** A fact about this lane. One finding, then silence. */
    PORCELAIN_ABSENT
};

/*
 * A copy of the host's per-watch state buffer, stamped at the fence. Every
 * field but `bind` and `stamp` is ToriRS_WidgetState's, restated here so a
 * Porcelain plugin never has to hold a widget reference to read one.
 */
struct PorcelainElementState
{
    enum PorcelainBind bind;
    struct ToriRS_WidgetRef ref;
    uint64_t incarnation;
    /** Drawn canvas space. */
    struct ToriRS_WidgetBounds box;
    /** Native-parent-local, unscrolled. */
    struct ToriRS_WidgetBounds local;
    /** Paints this frame: every veto folded in. */
    bool presented;
    /** The node's own hide bit (a CS2 if_sethide or a dat1 IF_SETTAB). */
    bool own_hidden;
    /** The engine's native suppression. */
    bool native_hidden;
    /** @see ToriRS_WidgetState::input_present -- the LANE's answer, with the
     * plugin layer's own hiding left out of it. */
    bool input_present;
    /** A CHANGE token, never an identity. */
    uint32_t graphic_token;
    /** @see ToriRS_WidgetState::paints_own_art -- this element or something
     * below it paints a picture, which is what a REPLACE of it consumes. */
    bool paints_own_art;
    uint64_t text_hash;
    /** Lane-derived facets. Zero from every adapter that has not filled them. */
    uint32_t facets;
    /** Porcelain's fence counter when this state last changed. */
    uint32_t stamp;
};

/** @see PorcelainElementState::facets. */
enum PorcelainFacet
{
    PORCELAIN_FACET_GIVEN = 1u << 0,
    PORCELAIN_FACET_SELECTED = 1u << 1,
    PORCELAIN_FACET_FLASHING = 1u << 2,
    PORCELAIN_FACET_DRAWN = 1u << 3,
    PORCELAIN_FACET_ORIENTED = 1u << 4,
    PORCELAIN_FACET_WALKABLE = 1u << 5,
    PORCELAIN_FACET_ACTIVE = 1u << 6,
    PORCELAIN_FACET_HIDDEN_BY_CUTSCENE = 1u << 7
};

/*
 * Where an item goes. Porcelain OWNS the box for every one of these: the
 * engine's anchor carries ordering and visibility and NO geometry, so
 * REPLACE, INSIDE and BESIDE all copy the target's parent-local box (plus the
 * centring offset) onto the control at every fence the target's box moved.
 * Controls are created as SIBLINGS under the target's parent, because a
 * REPLACE from a child of the target is ANCHOR_INVALID.
 *
 * There is deliberately no placement by parenting.
 */
enum PorcelainPlacementKind
{
    PORCELAIN_REPLACE = 0,
    PORCELAIN_INSIDE,
    PORCELAIN_BESIDE,
    PORCELAIN_AT_ELEMENT,
    PORCELAIN_AT_CANVAS,
    PORCELAIN_AT_USABLE,
    /*
     * A CHILD of the element, in the element's own coordinates, with NO
     * anchor.
     *
     * INSIDE makes a sibling under the target's parent and anchors it OVER,
     * which REPLACE needs and a corner ornament does not. One live anchor is
     * what makes UITree_FrameHasDepth true, so a mode that cost no anchor
     * before the layer existed should still cost none through it. Corner and
     * offsets are read exactly as INSIDE reads them.
     *
     * THE 13.5 ms FIGURE THIS USED TO QUOTE DOES NOT REPRODUCE, and it should
     * stop being quoted. It is in uitree_frame.c, where it is attributed --
     * correctly -- to the FIRST anchor implementation, the one that was
     * O(records x nodes) and allocated eight times a call. That was replaced
     * by UITreeAnchorPlan plus a per-call pass that allocates nothing, and
     * with it the price of one anchor.
     *
     * MEASURED, on the classic548 gate lane with the shipped screenshot
     * camera in a corner, same binary, `--uncapped` so wall clock is frame
     * work and not the 20 ms pacer, five repetitions at 620 and at 3620
     * frames so boot cancels in the slope:
     *
     *     no camera   21.00 ms/frame marginal
     *     WITHIN      20.65
     *     INSIDE      20.97      -> INSIDE - WITHIN = +0.32 ms/frame
     *
     * The spread across all fifteen long runs was 2.19 s over 3000 marginal
     * frames, which is 0.73 ms/frame of noise: the anchor's cost is under the
     * noise floor. 13.5 ms would have shown as 40 seconds.
     *
     * WITHIN is still right, and for the reason it always was -- an ornament
     * that needs no ordering should not state one -- but not for a frame time
     * nobody can measure.
     */
    PORCELAIN_WITHIN
};

/** INSIDE corners. Carried in PorcelainPlacement::corner_or_side. */
enum PorcelainCorner
{
    PORCELAIN_TOP_LEFT = 0,
    PORCELAIN_TOP_RIGHT,
    PORCELAIN_BOTTOM_LEFT,
    PORCELAIN_BOTTOM_RIGHT,
    PORCELAIN_CENTRE
};

/** BESIDE sides. Carried in PorcelainPlacement::corner_or_side. */
enum PorcelainSide
{
    PORCELAIN_LEFT = 0,
    PORCELAIN_RIGHT,
    PORCELAIN_ABOVE,
    PORCELAIN_BELOW
};

struct PorcelainPlacement
{
    enum PorcelainPlacementKind kind;
    /** The element the item belongs to. AT_CANVAS/AT_USABLE use FRAME_ROOT. */
    struct PorcelainElement on;
    /** INSIDE: a PorcelainCorner. BESIDE: a PorcelainSide. Else unread. */
    int corner_or_side;
    int dx, dy;
    /** Optional: sit over (or behind) THIS element instead of `on`. */
    struct PorcelainElement depth;
    bool behind;
    /**
     * AT_CANVAS / AT_USABLE only, optional: WHERE IN THE TREE the control
     * lives. It is created under this element's parent, after that parent's
     * own children, and its box stays the canvas box the placement states
     * (the engine's set_canvas_position).
     *
     * Without it a canvas control is a child of the frame root, which puts it
     * after every subtree the lane has -- the minimenu and the mouseover line
     * included. A cover for a native element belongs where that element is:
     * under the same parent, clipped like it, and under everything the lane
     * draws over it. Deferred while the element is not bound.
     */
    struct PorcelainElement sibling_of;
};

enum PorcelainItemKind
{
    PORCELAIN_ITEM_CONTROL = 0,
    PORCELAIN_ITEM_PIECE,
    PORCELAIN_ITEM_TEXT,
    PORCELAIN_ITEM_BLOCKER
};

typedef void (*PorcelainOpFn)(
    struct ToriRS_Api* api,
    void* user,
    char const* key);

/*
 * One described item. The kind picks the fields that are read; everything
 * else is ignored, so a zeroed struct plus three fields is a legal item.
 */
struct PorcelainItem
{
    /** Stable identity. A key not re-described is removed. */
    char const* key;
    /** Asset name or derived key. NULL means "exists, draws nothing" -- on a
     *  Control and a Blocker that is an invisible hit box, which is what the
     *  two frame providers ship a 1x1 transparent PNG to fake today. */
    char const* image;
    struct PorcelainPlacement place;
    /** 0 = natural (the target's size). MANDATORY on Text: no verb measures a
     *  string in the widget's face, so a text box cannot be derived. */
    int w, h;
    /** 255 opaque .. 1 barely there. NOT 0: a zeroed struct is the layer's
     *  idiom for "this item does not state that field", so 0 here is UNSET
     *  and means opaque. Say PORCELAIN_OPACITY_INVISIBLE when you mean
     *  invisible. @see PORCELAIN_OPACITY_DEFAULT */
    int opacity;
    char const* text;
    uint32_t rgb;
    /** 0 left, 1 centre, 2 right. Centre is the default the shipped
     *  performance readout is pinned to. */
    int align;
    bool outline;
    char const* op_label;
    PorcelainOpFn on_op;
    void* user;
    /** A hit box at all. False = paint only, no menu row, no click. */
    bool hit;
    /** Op armed AND hit box live. False = drawn, inert, no menu row. */
    bool enabled;
    /** An extra presented-gate. OVER inherits nothing, so a plate over the
     *  compass says visible_with = COMPASS and is hidden in step with it. */
    struct PorcelainElement visible_with;
};

/**
 * `opacity` 0 in a zeroed item means opaque, not invisible.
 *
 * Which is the trap, and it is why there is a second constant. A fade written
 * the obvious way -- `item.opacity = alpha` with alpha counting down --
 * SNAPS BACK TO FULLY PAINTED on the step that reaches zero, silently,
 * because the layer cannot tell that zero from the zero of a struct that
 * never mentioned opacity at all. xp-drop-orbs fences its fade at 1 with a
 * note rather than hit it.
 *
 * So: zero is unset, invisible has a name of its own, and a described opacity
 * that FALLS to zero from something else is reported rather than silently
 * inverted. @see porcelain_apply_properties.
 */
#define PORCELAIN_OPACITY_DEFAULT 0
/** Invisible, said so it cannot be confused with an unset field. */
#define PORCELAIN_OPACITY_INVISIBLE (-1)

/** A member keeps its block-relative offset when the block moves. */
#define PORCELAIN_KEEP_RELATIVE INT32_MIN

/** The direct per-frame path's field selector. @see ToriRS_PorcelainApi::set */
enum PorcelainMotionMask
{
    PORCELAIN_MOTION_X = 1u << 0,
    PORCELAIN_MOTION_Y = 1u << 1,
    PORCELAIN_MOTION_OPACITY = 1u << 2,
    PORCELAIN_MOTION_IMAGE = 1u << 3,
    /** A per-frame readout is a STRING that changes every frame. Without
     *  this the direct path could not carry one, and a frame counter had to
     *  re-describe and invalidate to move a number. */
    PORCELAIN_MOTION_TEXT = 1u << 4,
    PORCELAIN_MOTION_RGB = 1u << 5
};

struct PorcelainMotion
{
    int32_t x, y;
    int opacity;
    char const* image;
    char const* text;
    uint32_t rgb;
    /** Which fields above to read. @see PorcelainMotionMask */
    unsigned mask;
};

/*
 * Findings. Every refused operation, absent element, terminal asset state,
 * unsupported capability and lost arbitration is recorded here, coalesced on
 * (verb, element, result), and traced once at birth under
 * TORIRS_TRACE_NATIVE_UI as
 *
 *   PORCELAIN_FINDING plugin= verb= element= result= detail= expected=
 *                     [why=] first_frame= count=
 *
 * and under TORIRS_PLUGIN_LOG too, because a finding is a PLUGIN diagnostic
 * and every capture already asks for that log; gating it on the widget-tree
 * trace alone made a plugin whose only output is a finding invisible in a
 * shot. `why=` is written only where a declaration gave one.
 *
 * Silence is the class the record says hurt most: a plugin that ignores a
 * return value has no consequence until a screenshot is zoomed.
 */
enum PorcelainFindingResult
{
    PORCELAIN_FINDING_OK = 0,
    /** A described element this lane does not have. */
    PORCELAIN_FINDING_ABSENT,
    /** Declared absent through expect_absent, and absent. Ignored by the gate. */
    PORCELAIN_FINDING_ABSENT_EXPECTED,
    /** Declared absent through expect_absent, and it BOUND. A failure: a stale
     *  declaration must fail loudly in both directions. */
    PORCELAIN_FINDING_ABSENT_UNEXPECTEDLY_PRESENT,
    /**
     * An engine setter answered something that was not OK or PENDING.
     *
     * A refusal is reported only where the PLUGIN could have done otherwise.
     * A refusal that is structurally not the plugin's fault is the LAYER's to
     * absorb, and the rule is not a courtesy: a plugin cannot declare one of
     * those away, because it has no element to key an absence on, the refusal
     * is transient rather than a lane fact, and declaring it unconditionally
     * would be a stale declaration on every lane where it never happens.
     * Reporting it anyway makes the findings channel say "your plugin has a
     * problem" about something the plugin did exactly right.
     *
     * The one absorbed today: a control the engine freed under a frame root
     * that survived. The layer re-creates it rather than writing to the dead
     * handle and reporting what comes back. @see PorcelainCounters::recreates.
     */
    PORCELAIN_FINDING_REFUSED,
    /** Another plugin owns this aspect of this element. `detail` names it. */
    PORCELAIN_FINDING_ARBITRATION_LOST,
    PORCELAIN_FINDING_ASSET_MISSING,
    PORCELAIN_FINDING_ASSET_ERROR,
    PORCELAIN_FINDING_DERIVED_FAILED,
    /** A per-plugin budget: items, findings, images, config value length. */
    PORCELAIN_FINDING_BUDGET,
    /** A capability this lane does not answer. `detail` names the feature. */
    PORCELAIN_FINDING_UNSUPPORTED
};

struct PorcelainFinding
{
    char const* verb;
    struct PorcelainElement element;
    /** A PorcelainFindingResult. */
    int result;
    /** The winner of an arbitration, the asset name, the refused route label. */
    char const* detail;
    /** Declared through expect_absent: ignored by the clean gate. */
    bool expected;
    /**
     * WHY the declaration said this was expected, or "" when nothing declared
     * it.
     *
     * The reason a plugin passes to `expect_absent` / `expect_unsupported`,
     * carried onto every finding that declaration covers. It used to be stored
     * and never read by anything -- no accessor, no field, no trace line -- so
     * an UNSUPPORTED finding said the feature name as its element and again as
     * its detail and never once said the cause, and three builtins wrote a
     * sentence expressly for the log that the log threw away.
     *
     * Never NULL: the empty string is "nobody declared this", which is the
     * ordinary case for a finding that is a plain failure.
     */
    char const* why;
    uint32_t first_frame, count;
};

/** The aspects arbitration hands out, one owner per element per aspect. */
enum PorcelainAspect
{
    PORCELAIN_ASPECT_REPLACE = 0,
    PORCELAIN_ASPECT_MOVE_POSITION,
    PORCELAIN_ASPECT_MOVE_SIZE,
    PORCELAIN_ASPECT_HIDE,
    PORCELAIN_ASPECT_SKIN_ART,
    PORCELAIN_ASPECT_SKIN_MASK,
    PORCELAIN_ASPECT_OPACITY,
    /** Where an element sits in the draw order. @see ToriRS_PorcelainApi::raise */
    PORCELAIN_ASPECT_DEPTH,
    PORCELAIN_ASPECT_COUNT
};

/*
 * The six inputs a description depends on. Describe re-runs when one of them
 * moved and NEVER per frame. ELEMENT and ASSET move by themselves, from the
 * watch-state callback and from an asset state transition Porcelain observes
 * at the fence; the other four are the plugin forwarding its own host events,
 * because a library cannot install callbacks into a definition the host
 * already registered.
 */
enum PorcelainInput
{
    PORCELAIN_INPUT_ELEMENT = 0,
    PORCELAIN_INPUT_ASSET,
    PORCELAIN_INPUT_CONFIG,
    PORCELAIN_INPUT_SCREEN,
    PORCELAIN_INPUT_CANVAS,
    PORCELAIN_INPUT_EXPLICIT,
    PORCELAIN_INPUT_COUNT
};

enum PorcelainCadence
{
    PORCELAIN_LOGIC_TICK = 0,
    PORCELAIN_SERVER_TICK,
    PORCELAIN_FRAME,
    PORCELAIN_CADENCE_COUNT
};

/** @see ToriRS_PorcelainApi::when_ready. A bit set. */
enum PorcelainReady
{
    PORCELAIN_READY_GAME = 1u << 0,
    PORCELAIN_READY_WORLD = 1u << 1,
    /** A skill has been STATED. Not "the table is populated". */
    PORCELAIN_READY_STATS = 1u << 2,
    PORCELAIN_READY_PLAYER = 1u << 3,
    /** Every derived image this plugin asked for exists. */
    PORCELAIN_READY_DERIVED = 1u << 4
};

enum PorcelainAssetState
{
    PORCELAIN_ASSET_READY = 0,
    /** Web: fetched on demand. Retried; never a finding. */
    PORCELAIN_ASSET_PENDING,
    /** Terminal, remembered, one finding. */
    PORCELAIN_ASSET_MISSING,
    /** Terminal, remembered, one finding. */
    PORCELAIN_ASSET_ERROR
};

enum PorcelainDerivedState
{
    PORCELAIN_DERIVED_READY = 0,
    PORCELAIN_DERIVED_PENDING,
    /** Terminal and one finding. A Skin whose image is FAILED is not emitted:
     *  the masks that never built left a square minimap in a round window. */
    PORCELAIN_DERIVED_FAILED
};

/** RuneLite's four thresholds. @see ToriRS_PorcelainApi::tier */
struct PorcelainTiers
{
    int64_t low, medium, high, insane;
};

enum PorcelainTier
{
    PORCELAIN_TIER_NONE = 0,
    PORCELAIN_TIER_LOW,
    PORCELAIN_TIER_MEDIUM,
    PORCELAIN_TIER_HIGH,
    PORCELAIN_TIER_INSANE
};

/** @see ToriRS_PorcelainApi::setting */
enum PorcelainSettingFlags
{
    /** The row's checkbox is drawn as 1 - varbit: a varbit of 0 is ticked. */
    PORCELAIN_SETTING_INVERTED = 1u << 0
};

/* ------------------------------------------------------------------------ */
/* The overlay verbs                                                        */
/* ------------------------------------------------------------------------ */

/*
 * What one draw callback may draw on, and where an element sits on it.
 *
 * `bounds` and `clip` are the callback's own, pass-local: the engine sets a
 * draw region for all three passes (DRAW_WORLD, DRAW_CANVAS, PANEL_DRAW), and
 * a builder coordinate is relative to it.
 *
 * `element` is a CANVAS-space answer, and it is only in the pass's own
 * coordinates when the pass IS the canvas -- which the world and canvas
 * passes are, at origin zero, and a panel well is not. `canvas_space` says
 * which, rather than leaving a caller to clamp a canvas rectangle against a
 * well's local one and flip its tooltip over the minimap.
 *
 * There is deliberately NO `usable` here, and there was for one release.
 *
 * Nothing read it. Every caller of this verb is an overlay clamping a drawing
 * to the pass it was handed, and the usable canvas is a PLACEMENT area -- the
 * frame root less a docked lane strip -- which is a frame provider's
 * question, asked with Porcelain_Usable. Deriving it here charged that
 * question to every caller of a verb they took for `bounds`: subtracting a
 * strip means asking whether there IS one, which means four lane-chrome
 * watches this caller never mentioned, on a lane that mostly has none.
 */
struct PorcelainDrawContext
{
    struct ToriRS_Rect bounds;
    struct ToriRS_Rect clip;
    /** The stated element's box. Zero when none was stated, it is not bound,
     *  or this pass is not in canvas space. */
    struct ToriRS_Rect element;
    bool element_bound;
    bool canvas_space;
};

/*
 * Which container a hovered cell belongs to.
 *
 * An inventory cell, a worn slot and a bank cell are three different hovers,
 * and a key built from the obj alone makes a bank tooltip out of an inventory
 * one. The three named rungs are the ones the portable vocabulary can answer
 * -- PANEL("inventory"), PANEL("equipment"), PANEL("bank") -- and a lane
 * whose profile declares no such panel answers OTHER, carrying
 * `container_id`, so two containers this vocabulary cannot name are still two
 * keys.
 */
enum PorcelainContainer
{
    /** The row is not about a container cell at all. */
    PORCELAIN_CONTAINER_NONE = 0,
    PORCELAIN_CONTAINER_INV,
    PORCELAIN_CONTAINER_WORN,
    PORCELAIN_CONTAINER_BANK,
    PORCELAIN_CONTAINER_OTHER
};

/** The hovered cell, as the menu build answered it. @see PorcelainContainer */
struct PorcelainHover
{
    int obj;
    enum PorcelainContainer container;
    /** The cell's own `(interface << 16) | component`. Part of every key. */
    int container_id;
    int slot;
    /** The Porcelain frame this was stamped in. */
    uint32_t frame;
};

/*
 * The CS2 caption hook's three states.
 *
 * SUPPRESSING: the lane has the hook, the cache's own label widgets are being
 * hidden, and the plugin's own captions stand in for them.
 * FORMATTING: the hook has fired once, so the natives carry the plugin's
 * fields and the suppression is handed back.
 * ABSENT: this lane has no such hook. ONE finding, and the callback never
 * fires -- an overlay that quietly did nothing is the class this replaces.
 */
enum PorcelainNativeOverlayState
{
    PORCELAIN_NATIVE_OVERLAY_ABSENT = 0,
    PORCELAIN_NATIVE_OVERLAY_SUPPRESSING,
    PORCELAIN_NATIVE_OVERLAY_FORMATTING
};

/* ------------------------------------------------------------------------ */
/* Panels: the row model                                                    */
/* ------------------------------------------------------------------------ */

/*
 * Which of a plugin's two faces one description covers.
 *
 * The page and the settings form are two destinations, and the host clears
 * and re-declares when it changes which one it is showing. A description that
 * covers a face is emitted there; a face it does not cover is left to the
 * host, which presents the form generated from the plugin's config schema --
 * exactly what a plugin with no settings handler has always got.
 */
enum PorcelainFace
{
    PORCELAIN_FACE_PAGE = 1u << 0,
    PORCELAIN_FACE_SETTINGS = 1u << 1
};
#define PORCELAIN_FACE_BOTH (PORCELAIN_FACE_PAGE | PORCELAIN_FACE_SETTINGS)

/*
 * A row kind. This is the panel vocabulary every executor presents natively,
 * named once here so a Porcelain plugin never reaches for the host's widget
 * enum and never picks between `builder->node` and the eight shorthands.
 */
enum PorcelainRowKind
{
    PORCELAIN_ROW_HEADING = 0,
    PORCELAIN_ROW_PARAGRAPH,
    PORCELAIN_ROW_LABEL,
    PORCELAIN_ROW_KEY_VALUE,
    PORCELAIN_ROW_TOGGLE,
    PORCELAIN_ROW_SELECT,
    PORCELAIN_ROW_BUTTON,
    PORCELAIN_ROW_ACTION_ROW,
    PORCELAIN_ROW_SEPARATOR,
    PORCELAIN_ROW_PROGRESS,
    PORCELAIN_ROW_CUSTOM,
    PORCELAIN_ROW_KIND_COUNT
};

/** What a person did to one row. `kind` is a ToriRS_PanelActionKind. */
struct PorcelainRowAction
{
    char const* key;
    int kind;
    int value;
    /** Never NULL. For a SELECT pick this is the stable VALUE, not a label. */
    char const* text;
    /** CUSTOM-well-local logical coordinates; 0 for an ordinary row. */
    int x, y;
};

typedef void (*PorcelainRowActionFn)(
    struct ToriRS_Api* api,
    void* user,
    struct PorcelainRowAction const* action);
/** One CUSTOM well's paint pass, routed by key from the plugin's on_ui_draw. */
typedef void (*PorcelainRowPaintFn)(
    struct ToriRS_Api* api,
    void* user,
    char const* key,
    struct ToriRS_Graphics* draw);

/*
 * One described row.
 *
 * A zeroed PorcelainRow is a legal, live HEADING with no text -- which is why
 * the inert spelling is `disabled` and not the plan's `enabled`. A row model
 * whose zero value is an inert button would have reproduced, in the verb that
 * replaces it, exactly the silent no-op the host fix H2 had to remove.
 *
 * `label` is DECLARATION IDENTITY for KEY_VALUE, TOGGLE, SELECT and
 * ACTION_ROW, because the host builds those from `label` and its patch path
 * cannot restate one; changing it is a rebuild and Porcelain says so. For
 * HEADING, PARAGRAPH, LABEL and BUTTON the string travels as the row's text,
 * which IS patched, so either spelling works and neither costs a rebuild.
 */
struct PorcelainRow
{
    /** Stable identity, and the id every action and setter names. */
    char const* key;
    enum PorcelainRowKind kind;
    char const* label;
    char const* text;
    /** TOGGLE: the checked state. PROGRESS: the bar. Unread elsewhere. */
    int value;
    /** SELECT. Copied: the caller's array may be a stack local. */
    struct ToriRS_SelectOption const* options;
    int option_count;
    /** CUSTOM: the well's logical height. */
    int height;
    /** BUTTON: drawn dim, and the HOST refuses the activation -- which is
     *  the half that holds for every presenter rather than only the one that
     *  draws, so Porcelain states the flag and does not gate the route. */
    bool disabled;
    /**
     * CUSTOM: the y-to-item identity.
     *
     * The strip is ONE control, so a click is arithmetic on the order that
     * was PAINTED. When that order changes, the row takes a new input
     * identity and a click queued against the old picture is refused --
     * without the page, the scroll, or any other row's retained run moving.
     * A value change must NOT be in this hash, or every readout costs an
     * identity.
     */
    uint64_t hit_key;
    /**
     * CUSTOM: what the next paint will draw.
     *
     * A well is one control and its picture is retained, so a readout that
     * changed inside it moves no property the host can see: the height is the
     * same, the identity is the same, and nothing repaints. This is the hash
     * of whatever the paint reads, and a change to it is one panel.redraw on
     * that row -- which is how a tracker restates six figures twice a second
     * without touching the page.
     */
    uint64_t paint_key;
    PorcelainRowActionFn on_action;
    /**
     * CUSTOM: a SECONDARY click in the well, at `action->x`/`y`.
     *
     * Its own slot and not a kind `on_action` has to switch on, because the
     * two are different questions about the same control and a row that wants
     * only clicks must not silently treat a right click as one -- which is
     * exactly what folding MENU into on_action would do to every row already
     * written. A row with no on_menu declines the click; the host swallows it
     * either way, so nothing underneath the page sees it.
     *
     * This is the channel the loot tracker's band operations (collapse,
     * expand, clear, ignore) and cell operations (check, ignore) had no home
     * for: a well is ONE control, so without a button in the event they had
     * to be buttons standing under a selected row.
     */
    PorcelainRowActionFn on_menu;
    PorcelainRowPaintFn paint;
    void* user;
};

typedef void (*PorcelainDescribeFn)(
    struct ToriRS_PorcelainDescribe* describe,
    void* user);
/*
 * `elapsed_ms` is the REAL time since this timer last fired, not the interval
 * it asked for. A frames-per-second figure is drawn_delta * 1000 / elapsed,
 * and a clock that assumed its nominal interval printed a number that was
 * wrong by however much the frame budget slipped.
 */
typedef void (*PorcelainTickFn)(
    struct ToriRS_Api* api,
    void* user,
    uint64_t elapsed_ms);
typedef void (*PorcelainReadyFn)(
    struct ToriRS_Api* api,
    void* user,
    unsigned what);
typedef void (*PorcelainEdgeFn)(
    struct ToriRS_Api* api,
    void* user,
    bool down);
/** Fill `argb` (w*h pixels) and return true. False is a terminal FAILED. */
typedef bool (*PorcelainPaintFn)(
    struct ToriRS_Api* api,
    void* user,
    uint32_t* argb,
    int w,
    int h);
/** The lane's own caption script, once the latch has handed the natives back.
 *  False is a parse refusal: one finding, the latch unchanged. */
typedef bool (*PorcelainScriptFn)(
    struct ToriRS_Api* api,
    void* user,
    struct ToriRS_ScriptEvent const* event);
/** Parse a shipped data file. False is one finding; the bytes are released
 *  either way, because a table is read once and lives in the plugin. */
typedef bool (*PorcelainParseFn)(
    struct ToriRS_Api* api,
    void* user,
    void const* data,
    size_t size);

/*
 * The describe builder. Handed to the describe function and legal only inside
 * it; every verb on it asserts that. Items are applied in DESCRIPTION ORDER
 * and a later item is over an earlier one by default -- which is the linear
 * anchor chain both frame providers build by hand today and the sketch's
 * "OVER or BEHIND one element" could not state.
 */
struct ToriRS_PorcelainDescribe
{
    uint32_t struct_size;
    void* implementation;
    /** The handle this run belongs to, for the element and helper verbs. */
    struct Porcelain* porcelain;

    /** image + op + hit box. */
    void (*control)(
        struct ToriRS_PorcelainDescribe* describe,
        struct PorcelainItem const* item);
    /** image, no op, no hit box. */
    void (*piece)(
        struct ToriRS_PorcelainDescribe* describe,
        struct PorcelainItem const* item);
    /** text in an explicit box. */
    void (*text)(
        struct ToriRS_PorcelainDescribe* describe,
        struct PorcelainItem const* item);
    /** an invisible, armed hit box. */
    void (*blocker)(
        struct ToriRS_PorcelainDescribe* describe,
        char const* key,
        char const* label,
        struct PorcelainPlacement place,
        int w,
        int h,
        PorcelainOpFn on_op,
        void* user);

    /* Element edits. Retained while described, released when not
     * re-described -- moves included: there is no pre-claim snapshot in the
     * engine, so the diff is the only thing that undoes a move. */
    void (*move)(
        struct ToriRS_PorcelainDescribe* describe,
        struct PorcelainElement element,
        struct ToriRS_WidgetBounds box,
        int anchor_modes);
    /** A presentation hide. Never an unhide: native hide is authoritative. */
    void (*hide)(
        struct ToriRS_PorcelainDescribe* describe,
        struct PorcelainElement element);
    /**
     * Where a NATIVE element sits in the draw order.
     *
     * `move` states a box and nothing else, and for an overlay that is the
     * whole of what it needs. A frame PROVIDER needs the other half and had
     * no way to say it: it draws its own surround at canvas coordinates under
     * the clipping root, so every piece of that surround is after the lane's
     * own subtree, and the chat, the map, the panels and the orb block have
     * to come back above it. That is one `set_anchor` per surface and the old
     * providers each wrote it by hand.
     *
     * `over` of kind NONE means "above everything this plugin owns", which is
     * the frame provider's actual sentence and the only one it can say: a
     * depth target is an ELEMENT and an owned control is not in the element
     * vocabulary, so "over the last piece of my chrome" is otherwise
     * unstateable. Any other `over` is an ordinary element, and -- as with an
     * item's `place.depth` -- it must PAINT and not merely bind, or the
     * anchor falls back and the provider is told it lost.
     *
     * Undone by the diff like every other edit: an element no longer raised
     * goes back to its native order.
     */
    void (*raise)(
        struct ToriRS_PorcelainDescribe* describe,
        struct PorcelainElement element,
        struct PorcelainElement over,
        bool behind);
    /** Independent halves: either may be NULL to leave that half alone. */
    void (*skin)(
        struct ToriRS_PorcelainDescribe* describe,
        struct PorcelainElement element,
        char const* image,
        char const* mask);
    void (*opacity)(
        struct ToriRS_PorcelainDescribe* describe,
        struct PorcelainElement element,
        int opacity);
    /** This plugin's feature cannot run on this lane. One finding, no items. */
    void (*unsupported)(
        struct ToriRS_PorcelainDescribe* describe,
        char const* reason);

    /* Panel rows. Described in order; the ordered (key, kind, identity label)
     * sequence IS the page's declaration, and a change to it is the one
     * legitimate rebuild. Everything else is a setter on the row it names. */
    void (*row)(
        struct ToriRS_PorcelainDescribe* describe,
        struct PorcelainRow const* row);
    /** Mint ONE row a new serial: growth without a page rebuild. Legal only
     *  for a key described in this same run. */
    void (*reidentify)(
        struct ToriRS_PorcelainDescribe* describe,
        char const* key);
};

/*
 * The namespace. Every verb takes the plugin's Porcelain handle, so one
 * process may hold many and arbitration between them is by open order, which
 * is the host's event order.
 */
struct ToriRS_PorcelainApi
{
    uint32_t struct_size;

    /* ---------------------------------------------------------- lifecycle */
    struct Porcelain* (*open)(
        struct ToriRS_Api* api,
        struct ToriRS_PluginDef const* def,
        void* state);
    /** Removes every owned control, releases every image, resets every edit,
     *  and relinquishes every claim. NULL is accepted: this is a deallocator. */
    void (*close)(struct Porcelain* porcelain);
    /** One describe function per plugin. Replacing it invalidates. */
    void (*describe)(
        struct Porcelain* porcelain,
        PorcelainDescribeFn fn,
        void* user);
    /**
     * Re-run describe at the NEXT fence. == note(PORCELAIN_INPUT_EXPLICIT).
     *
     * Legal from inside a describe, and it means there exactly what it means
     * outside one: the description being written is still the description
     * this fence reconciles, and the re-run happens at the next fence. It
     * used to re-run the describe inside the SAME fence and reconcile that
     * second pass instead, which discarded the description that asked.
     */
    void (*invalidate)(struct Porcelain* porcelain);
    /** One of this plugin's inputs moved. @see PorcelainInput */
    void (*note)(
        struct Porcelain* porcelain,
        enum PorcelainInput input);
    /** Reconcile this plugin: re-describe if an input moved, diff, stage the
     *  setters. Called once per frame, from on_frame_start. */
    void (*fence)(struct Porcelain* porcelain);
    /** Flush every fenced plugin with EXACTLY ONE widgets.revalidate. Called
     *  once per frame after the last plugin has fenced; a `fence` that finds
     *  an unflushed epoch flushes it first and records a budget finding. */
    void (*commit)(struct ToriRS_Api* api);
    /** Drop every claim this plugin holds, at the fence, before arbitration
     *  runs again. A frame provider whose offer is released calls this, or a
     *  provider switch hands the outgoing provider all eight surfaces. */
    void (*relinquish)(struct Porcelain* porcelain);

    /* ----------------------------------------------- elements and counting */
    /** True when BOUND. Legal inside describe, where it also registers the
     *  watch dependency that makes the describe re-run when the element
     *  changes. `out` is filled whatever the bind state. */
    bool (*element)(
        struct Porcelain* porcelain,
        struct PorcelainElement element,
        struct PorcelainElementState* out);
    /** How many members this lane has: CHAT_FILTER 8 or 4, TAB 14 or 13,
     *  LANE_CHROME 0..2, ORB 4 or 0. Lane DATA, never a lineage guess. */
    int (*count)(
        struct Porcelain* porcelain,
        enum PorcelainElementKind family);

    /* --------------------------------------------- the direct motion path */
    /** From on_frame_start. The key must be in the applied description. Each
     *  field is compare-then-set; the single revalidate is `commit`'s. */
    enum ToriRS_Result (*set)(
        struct Porcelain* porcelain,
        char const* key,
        struct PorcelainMotion const* motion);

    /* ------------------------------------------------------------ findings */
    int (*findings)(
        struct Porcelain* porcelain,
        struct PorcelainFinding* out,
        int capacity);
    /** Declare that this lane does not have `element`. Legal at any time --
     *  the honest source is the element STATE, which is PENDING at on_start,
     *  so a plugin that only wants to excuse a REAL absence must be able to
     *  say so at the fence where the absence is first reported. Still
     *  bidirectional: a declared-absent element that BINDS is a failure. */
    void (*expect_absent)(
        struct Porcelain* porcelain,
        struct PorcelainElement element,
        char const* why);
    /** Declare that `feature` cannot run on this lane. One expected finding,
     *  and every later UNSUPPORTED finding naming that feature is expected
     *  too -- which is what makes "declare rather than go quiet" reachable
     *  for a limitation that is not an element absence known at on_start. */
    void (*expect_unsupported)(
        struct Porcelain* porcelain,
        char const* feature,
        char const* why);
    bool (*has)(
        struct Porcelain* porcelain,
        char const* capability);
    /** False turns the feature off and records ONE finding naming it. */
    bool (*require)(
        struct Porcelain* porcelain,
        char const* capability,
        char const* feature);

    /* ------------------------------------------------------------- helpers */
    /** Pure. Strictly greater at every threshold; a threshold at or below zero
     *  disables its tier. Both shipped plugins disagreed with the reference
     *  and with each other on exactly these two rules. */
    int (*tier)(
        struct PorcelainTiers const* tiers,
        int64_t value);
    /** The CALLER's own four keys. No cross-plugin config read exists. */
    bool (*tiers_from_config)(
        struct Porcelain* porcelain,
        struct PorcelainTiers* out);
    /** Measure before joining. Over the value ceiling: refuse, leave the
     *  stored list unchanged, one finding. Never truncate -- a tag list cut
     *  mid-id stores a wrong species and reads back as one. */
    bool (*config_list_add)(
        struct Porcelain* porcelain,
        char const* key,
        char const* item);
    /** Subject and intended operation both frozen into the retained menu row,
     *  so a recycled slot cannot retarget or invert it. */
    uint32_t (*menu_tag)(
        int subject,
        int op);
    /** A named varbit read as a setting. Absent is OFF with ONE finding
     *  across many reads. @see PorcelainSettingFlags */
    bool (*setting)(
        struct Porcelain* porcelain,
        char const* varbit_name,
        unsigned flags);
    /** The same named row read as a NUMBER -- a slider, a count, a coord --
     *  spelled `varbit:<name>`, `varp:<name>` or a bare name for a varbit.
     *  `absent` is the CALLER's answer for a row this profile does not
     *  declare, and it is always that feature's OFF answer: a value read off
     *  a var that does not exist would be a silent zero. The resolved id is
     *  memoised for the handle's life -- what a profile declares cannot
     *  change under it, and the shipped builtins were re-asking per spawn. */
    int (*setting_value)(
        struct Porcelain* porcelain,
        char const* name,
        int absent);
    /** A key edge named by a config key, whose value may be a name, a decimal
     *  key code or a single character. ABSENT on a touch lane, with one
     *  finding: the feature reports itself off instead of appearing to work.
     *  The edge comes from note_key, not from a fence poll -- a poll cannot
     *  see a press that opens and closes inside one frame. */
    bool (*key_edge)(
        struct Porcelain* porcelain,
        char const* config_key,
        PorcelainEdgeFn fn,
        void* user);
    /** The plugin forwarding its own on_key. */
    void (*note_key)(
        struct Porcelain* porcelain,
        int key,
        bool down);
    /** Requested on first use, released after several unused describe runs.
     *  Terminal states are remembered and are one finding. */
    struct ToriRS_ImageRef (*image)(
        struct Porcelain* porcelain,
        char const* name,
        enum PorcelainAssetState* out_state);
    /** The picture's own size, so an item can ask for it instead of reaching
     *  past the layer to api->assets for the handle the layer just gave it.
     *  False while the asset is not READY. */
    bool (*image_size)(
        struct Porcelain* porcelain,
        char const* name,
        int* out_width,
        int* out_height);
    struct ToriRS_ModelRef (*model)(
        struct Porcelain* porcelain,
        char const* name,
        enum PorcelainAssetState* out_state);
    /** Painted at most once per (key, hash of inputs). Keys never include a
     *  host revision: an icon_revision that bumps on every miss never settles. */
    struct ToriRS_ImageRef (*derived)(
        struct Porcelain* porcelain,
        char const* key,
        void const* inputs,
        size_t inputs_len,
        int w,
        int h,
        PorcelainPaintFn paint,
        void* user,
        enum PorcelainDerivedState* out_state);
    /** Fires once when every named bit holds, and again after a re-login. */
    void (*when_ready)(
        struct Porcelain* porcelain,
        unsigned what,
        PorcelainReadyFn fn,
        void* user);
    void (*every)(
        struct Porcelain* porcelain,
        enum PorcelainCadence cadence,
        PorcelainTickFn fn,
        void* user);
    /** == every(PORCELAIN_SERVER_TICK, ...). The server tick fires on every
     *  lane; there is no synthesised cadence. */
    void (*every_server_tick)(
        struct Porcelain* porcelain,
        PorcelainTickFn fn,
        void* user);
    /** Re-registering the same (fn, user) RE-INTERVALS in place; it does not
     *  append. A user dragging a refresh slider leaked a timer slot per
     *  change and then hit the budget. */
    void (*every_ms)(
        struct Porcelain* porcelain,
        int ms,
        PorcelainTickFn fn,
        void* user);
    /** Drop the timer registered for this (fn, user). */
    void (*cancel_every)(
        struct Porcelain* porcelain,
        PorcelainTickFn fn,
        void* user);
    /** The plugin forwarding its own tick callback. FRAME fires from `fence`
     *  and needs no forwarding. */
    void (*tick)(
        struct Porcelain* porcelain,
        enum PorcelainCadence cadence);

    /* ------------------------------------------------------- the overlays */
    /** The drawable rect of the pass now running, plus one element's box in
     *  the pass's own coordinates. False when the pass set no region. */
    bool (*draw_context)(
        struct Porcelain* porcelain,
        struct ToriRS_Graphics* draw,
        struct PorcelainElement element,
        struct PorcelainDrawContext* out);
    /** menu.add, with the refusal turned into a finding. The bool is still
     *  returned, because a caller that must stop adding rows still may. */
    bool (*menu_add)(
        struct Porcelain* porcelain,
        struct ToriRS_MenuBuildEvent* menu,
        char const* text,
        uint32_t action_id);
    /** From on_menu_build. Stamps the hovered cell on the hover pass, and
     *  arms the menu budget. A right-click pass is not a hover. */
    void (*note_menu)(
        struct Porcelain* porcelain,
        struct ToriRS_MenuBuildEvent const* menu);
    /** The hovered cell, if the last menu build was this frame or the last.
     *  The one-frame liveness window, written once. */
    bool (*hover)(
        struct Porcelain* porcelain,
        struct PorcelainHover* out);
    /** The suppress-then-format latch over a lane's own caption script. */
    void (*native_overlay)(
        struct Porcelain* porcelain,
        char const* labels_role,
        char const* callback,
        PorcelainScriptFn fn,
        void* user);
    /** From on_script_callback. Drives the latch and routes to the plugin. */
    void (*note_script)(
        struct Porcelain* porcelain,
        struct ToriRS_ScriptEvent const* event);
    /** Read, parse and release a shipped data file, once. One finding when it
     *  is absent, errored, or the parse refuses it. */
    bool (*table)(
        struct Porcelain* porcelain,
        char const* asset,
        PorcelainParseFn parse,
        void* user);
    /** One announcement per (kind, subject) per frame: a stack of twelve
     *  bones spawning is one line, not twelve. */
    void (*notify)(
        struct Porcelain* porcelain,
        char const* kind,
        int subject,
        char const* text);
    /* --------------------------------------------------------------- panels */
    /** on_start ONLY: register the shared pane and say which faces this
     *  plugin's description covers. A refused registration is a finding. */
    void (*panel)(
        struct Porcelain* porcelain,
        char const* icon_asset,
        int width,
        unsigned faces);
    /** The plugin forwarding on_ui_build. Emits the described rows for this
     *  face, or nothing at all where the face is not one it covers. */
    void (*panel_build)(
        struct Porcelain* porcelain,
        struct ToriRS_PanelBuilder* builder,
        int view);
    /** The plugin forwarding on_ui_action. True when a described row took it. */
    bool (*panel_action)(
        struct Porcelain* porcelain,
        struct ToriRS_PanelActionEvent const* event);
    /** The plugin forwarding on_ui_draw. True when a described CUSTOM row
     *  painted it. */
    bool (*panel_draw)(
        struct Porcelain* porcelain,
        char const* node,
        struct ToriRS_Graphics* draw);
    /** The HOST's copy of ONE row drifted from the description -- a refused
     *  pick, which the host committed before it dispatched. That row's
     *  setters, and nothing else: no page, no serial, no scroll. */
    void (*panel_restate)(
        struct Porcelain* porcelain,
        char const* key);
    /** The reader's place. -1 when no page of this plugin's is up, which is
     *  distinct from 0 -- the top of one that is. */
    int (*panel_scroll)(struct Porcelain* porcelain);
    void (*panel_scroll_to)(
        struct Porcelain* porcelain,
        int scroll);

    /* ------------------------------------- the refusals and the partners */
    /** draw->world_hull with both of its refusals made loud. The engine's
     *  world_hull was declared to answer a result and answered OK
     *  unconditionally; what that cost was half the outlines in a mass of
     *  tagged npcs, gone, with the plugin still reporting itself armed.
     *  False means nothing was drawn and a finding says which refusal. */
    bool (*hull)(
        struct Porcelain* porcelain,
        struct ToriRS_Graphics* draw,
        int element_id,
        uint32_t rgb,
        int alpha,
        int shape);
    /** draw->world_tile with its budget refusal made loud. A tile marker is
     *  drawn per tile of a footprint, so the 512-item frame allotment is
     *  reached by multiplication and not by accident; the host has logged
     *  that for a while and nothing could read it. */
    bool (*tile)(
        struct Porcelain* porcelain,
        struct ToriRS_Graphics* draw,
        int tile_x,
        int tile_z,
        int level,
        uint32_t fill_rgb,
        uint32_t outline_rgb,
        int outline_width,
        int alpha,
        int depth);
    /** A plugin's OWN finding, coalesced on (verb, element, result) like
     *  every other. `result` is a PorcelainFindingResult and may not be OK. */
    void (*finding)(
        struct Porcelain* porcelain,
        char const* verb,
        struct PorcelainElement element,
        int result,
        char const* detail);
    /** The inverse of menu_tag. Without it every consumer spells the 16 by
     *  hand, and raising it would silently re-target every retained row. */
    void (*menu_untag)(
        uint32_t tag,
        int* out_subject,
        int* out_op);
    /** Is this key held NOW, asked where the question is asked. `key` is the
     *  edge form's VALUE vocabulary -- a name, a decimal code, or a single
     *  character -- not a config key. */
    bool (*key_down)(
        struct Porcelain* porcelain,
        char const* key);
    /** Take one item out of a stored list. Absent is true and costs no
     *  write. */
    bool (*config_list_remove)(
        struct Porcelain* porcelain,
        char const* key,
        char const* item);
    /** State the whole list: sorted, deduplicated, refused rather than
     *  truncated. */
    bool (*config_list_set)(
        struct Porcelain* porcelain,
        char const* key,
        char const* const* items,
        int count);
    /** The canvas a frame may lay out in: the frame root's box, less a
     *  LANE_CHROME strip that is PRESENTED and spans a full edge. False
     *  before anything of this lane has bound. */
    bool (*usable)(
        struct Porcelain* porcelain,
        struct ToriRS_WidgetBounds* out);

    /* ------------------------------------------------------------ counters */
    /**
     * Engine calls and allocations this handle has made since the last reset.
     * @see struct PorcelainCounters in plugin/porcelain/torirs_porcelain.h.
     *
     * On the vtable and not only as a direct symbol because a plugin that
     * cannot READ these cannot pin its own steady state: without them the
     * best a port's test can do is assert against a stand-in reconciler it
     * wrote itself, which pins the stand-in and not the layer.
     */
    void (*counters_read)(
        struct Porcelain* porcelain,
        struct PorcelainCounters* out);
    void (*counters_reset)(struct Porcelain* porcelain);

    void (*reserved_v2[TORIRS_API_V2_MODULE_RESERVED_SLOTS - 1])(void);
};

/* The coordinated major-3 migration may change this aggregate. */
struct ToriRS_Api
{
    uint32_t struct_size;
    uint32_t major_version;
    uint32_t minor_version;
    void* instance;

    struct ToriRS_WidgetApi widgets;
    struct ToriRS_ScriptApi scripts;

    struct ToriRS_CoreApi core;
    struct ToriRS_ConfigApi config;
    struct ToriRS_WorldApi world;
    struct ToriRS_InputApi input;
    struct ToriRS_MenuApi menu;
    struct ToriRS_DrawApi draw;
    struct ToriRS_AssetsApi assets;
    struct ToriRS_SceneApi scene;
    struct ToriRS_PanelApi panel;
    struct ToriRS_CacheApi cache;
    /* Minor-1 modules consume two pointer-sized reserved words without moving
     * any field known to 2.0. Check minor_version before requiring either. */
    struct ToriRS_ClientApi const* client;
    struct ToriRS_GameApi const* game;
    /* The Porcelain layer, or NULL in a host that did not install it. A
     * pointer and not an embedded namespace for the same reason `client` and
     * `game` are: the table is a static const belonging to a LIBRARY, not to
     * the runtime, so the host only has to know where it is. */
    struct ToriRS_PorcelainApi const* porcelain;
    uintptr_t reserved_v2[TORIRS_DESCRIPTOR_V2_RESERVED_WORDS - 3];
};

/* ------------------------------------------------------------------------ */
/* Callback table and definition                                            */
/* ------------------------------------------------------------------------ */

struct ToriRS_PluginCallbacks
{
    uint32_t struct_size;

    void (*on_start)(
        struct ToriRS_Api* api,
        void* state);
    void (*on_stop)(
        struct ToriRS_Api* api,
        void* state);
    void (*on_frame_start)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_FrameEvent const* event);
    void (*on_logic_tick)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_TickEvent const* event);
    void (*on_server_tick)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_TickEvent const* event);
    void (*on_world_loaded)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_WorldLoadedEvent const* event);
    void (*on_script_callback)(
        struct ToriRS_Api*,
        void* state,
        struct ToriRS_ScriptEvent const*);
    void (*on_screen_changed)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_ScreenChangedEvent const* event);
    void (*on_npc_spawn)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_NpcSnapshot const* npc);
    void (*on_npc_retype)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_NpcSnapshot const* npc);
    void (*on_npc_despawn)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_NpcSnapshot const* npc);
    void (*on_item_spawn)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_GroundItemSnapshot const* item);
    void (*on_item_changed)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_GroundItemSnapshot const* item);
    void (*on_item_despawn)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_GroundItemSnapshot const* item);
    void (*on_config_changed)(
        struct ToriRS_Api* api,
        void* state,
        char const* key);
    void (*on_asset)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_AssetEvent const* event);
    void (*on_chat_message)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_ChatMessageEvent const* event);
    void (*on_game_event)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_GameEvent const* event);
    enum ToriRS_CallbackResult (*on_key)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_KeyEvent const* event);
    enum ToriRS_CallbackResult (*on_menu_build)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_MenuBuildEvent* event);
    enum ToriRS_CallbackResult (*on_menu_select)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_MenuSelectEvent const* event);
    void (*on_draw_world)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_Graphics* draw);
    void (*on_draw_canvas)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_Graphics* draw);
    void (*on_ui_build)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_PanelBuilder* panel,
        int view);
    void (*on_ui_action)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_PanelActionEvent const* event);
    void (*on_ui_draw)(
        struct ToriRS_Api* api,
        void* state,
        char const* node,
        struct ToriRS_Graphics* draw);
    void (*on_ui_layout)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_PanelLayoutEvent const* event);
    /* The three below cost NOTHING while no running plugin has them: the host
     * asks for varp values, queues mounts and coalesces inventories only for a
     * subscriber. @see PluginHost_InterfaceChanged / PluginHost_InventoryChanged
     * and ToriRS_PluginEngine::varp_values. */
    /** Once per changed varp per server tick, before on_server_tick. The first
     *  tick after a subscriber appears only records the values. */
    void (*on_var_changed)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_VarChangedEvent const* event);
    /** An interface group mounted or unmounted, at the next frame start. */
    void (*on_interface)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_InterfaceEvent const* event);
    /** An inventory container changed, coalesced per frame. */
    void (*on_inventory_changed)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_InventoryChangedEvent const* event);
    /* The two below are queued only while a running plugin has them, and
     * delivered at the next frame start after on_inventory_changed.
     * @see PluginHost_LocChanged / PluginHost_MapAnim. */
    /** A root-scene loc changed after the scene was built, as it lands. */
    void (*on_loc_changed)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_LocChangedEvent const* event);
    /** A MAP_ANIM graphic started on a root-scene tile. */
    void (*on_map_anim)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_MapAnimEvent const* event);
    /** The GE item search, synchronously from inside its script: answer it
     *  by setting consumed/ids/count. Only raised while a running plugin has
     *  it. @see PluginHost_ItemSearch. */
    void (*on_item_search)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_ItemSearchEvent* event);
    /** A WATCHED clientscript is about to run / has returned (scripts.watch),
     *  synchronously from inside the VM: read and write its arguments /
     *  return values through event->ref. No script may be run from here.
     *  @see ToriRS_ScriptHookEvent, PluginHost_ScriptHook. */
    void (*on_script_pre)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_ScriptHookEvent const* event);
    void (*on_script_post)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_ScriptHookEvent const* event);
    /** A "::" command, before it is sent: CONSUME keeps it from the server.
     *  @see ToriRS_CommandEvent, PluginHost_Command. */
    enum ToriRS_CallbackResult (*on_command)(
        struct ToriRS_Api* api,
        void* state,
        struct ToriRS_CommandEvent const* event);
    /**
     * This plugin's page was shown (true) or hidden (false): opened, closed,
     * replaced by another page, or its window collapsed. Paired: every
     * shown is followed by one hidden, the last before on_stop at the latest.
     * Fired at the host's own page transitions and never polled, so a page
     * that arms a timer here costs nothing while it is closed.
     */
    void (*on_panel_shown)(
        struct ToriRS_Api* api,
        void* state,
        bool shown);
};

#define TORIRS_PLUGIN_CALLBACKS_REQUIRED_SIZE ((uint32_t)sizeof(uint32_t))

enum ToriRS_PluginDefFlags
{
    TORIRS_PLUGIN_DISABLED_BY_DEFAULT = 1u << 0,
    TORIRS_PLUGIN_ESSENTIAL = 1u << 1,
    TORIRS_PLUGIN_RUNTIME_HOST = 1u << 2,
    TORIRS_PLUGIN_HIDDEN = 1u << 3,
};

struct ToriRS_PluginDef
{
    uint32_t struct_size;
    char const* id;
    char const* title;
    char const* version;
    size_t state_size;
    struct ToriRS_ConfigSchema const* config;

    /* Optional policy/ordering fields. Zero is the ordinary default. */
    uint32_t flags;
    int event_priority;
    int draw_order;

    /* Must remain last: this independently sized table may grow in a minor
     * version without moving any definition field known to older binaries. */
    struct ToriRS_PluginCallbacks callbacks;
};

/* A prefix-only definition can end inside its final embedded callback table.
 * The table's own struct_size says exactly how many callback bytes exist; the
 * unread tail is absent/defaulted. */
#define TORIRS_PLUGIN_DEF_REQUIRED_SIZE                                                            \
    ((uint32_t)(offsetof(struct ToriRS_PluginDef, callbacks) +                                     \
                TORIRS_PLUGIN_CALLBACKS_REQUIRED_SIZE))

#endif
