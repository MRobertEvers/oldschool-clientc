#ifndef TORIRS_PLUGIN_HOST_H
#define TORIRS_PLUGIN_HOST_H

/*
 * The host: the bus, the api implementation, the config store, and the entry
 * points the engine calls at each seam.
 *
 * The engine is reached through a vtable it fills in (ToriRS_PluginEngine)
 * rather than by including app.h, for three reasons: app.c's overlay and
 * projection helpers stay static, the host compiles and tests standalone
 * against a fake engine, and the direction of the dependency matches every
 * other injection seam in this tree (UITreeHost, EditorHost, World_SeqSource).
 */

#include "plugin/torirs_plugin_types.h"
#include "plugin/torirs_plugin_host_types.h"
#include "plugin/torirs_plugin_api.h"

#include <stdbool.h>
#include <stdint.h>

#define TORIRS_PLUGIN_MAX 32
/**
 * Config slots one plugin's store may hold: its whole declared schema, PLUS
 * any key an ini carried that the schema does not claim (a setting renamed
 * between versions, or a section whose plugin has not loaded yet -- see
 * PluginConfigSlot.schema_index). So this is deliberately LARGER than the
 * schema ceiling a plugin is held to, and the difference is the headroom for
 * those strays.
 *
 * The schema half of that pair is PLUGIN_LUA_MAX_CONFIG (64) for a script;
 * PluginHost_Register refuses any def, C or Lua, whose schema does not fit
 * here. Sized against the plugin this tree ports from -- RuneLite's Ground
 * Items carries 33 settings -- rather than against the plugins that exist
 * today, since it was the smaller of these two numbers that a real port hit
 * first.
 *
 * The cost is fixed and paid whether or not a plugin uses it:
 * sizeof(struct PluginConfigSlot) is 260, so the store is 72 * 260 = ~18 KB
 * per plugin and ~600 KB across TORIRS_PLUGIN_MAX. Raised from 40 for the
 * Quest Helper port, whose RuneLite config carries 39 settings.
 */
#define TORIRS_PLUGIN_CONFIG_MAX 72
#define TORIRS_PLUGIN_CONFIG_VALUE_MAX 192
#define TORIRS_PLUGIN_SUBS_MAX 32
/* Rows one menu build may carry routes for. Bounded by the menu itself. */
#define TORIRS_PLUGIN_MENU_ROUTES_MAX 24
/* Overlay items one plugin may push per frame, before the host clips it and
 * says so. The pool it draws from is shared with health bars and chat. */
#define TORIRS_PLUGIN_DRAW_BUDGET 512
/* Chat types a plugin's client-side line may carry (engine.chat_add): the
 * client's message store files one ring per type, RS_CHAT_TYPE_MAX of them,
 * and the bridge static_asserts the two still agree. */
#define TORIRS_PLUGIN_CHAT_TYPE_MAX 128
/* Vertices one engine draw_polygon may carry: a plugin's
 * TORIRS_DRAW_POLYGON_POINTS_MAX after the runtime has clipped them to the
 * callback's box. Each of the four clip edges emits at most 1.5x its input,
 * and 1.5^4 < 6. */
#define TORIRS_PLUGIN_ENGINE_POLYGON_POINTS_MAX (TORIRS_DRAW_POLYGON_POINTS_MAX * 6 + 8)
/** World objects one plugin may hold at once. A loot beam per lit tile is the
 *  shape this is sized for; past it object_create refuses and says so. */
#define TORIRS_PLUGIN_OBJECT_BUDGET 64
/** Authored meshes one plugin may hold at once. Far smaller than the object
 *  budget on purpose: a mesh is a SHAPE and the objects standing on it are the
 *  copies, so a plugin needs one per distinct thing it draws (a beam per
 *  style, a marker, a plinth) and not one per place it draws it. */
#define TORIRS_PLUGIN_MESH_BUDGET 8
/**
 * Resident assets, across every plugin.
 *
 * Raised from 32 with the image ceiling below, and for the same reason: an
 * image is READ through the asset sandbox, so every picture a plugin ships
 * occupies a slot here as well as one there, and a gameframe is seventy
 * pictures. At 32 the layout plugin's tab icons loaded as handles with no
 * pixels behind them -- a frame drawn with half its art missing and one line
 * on stderr to say why.
 *
 * The cost is honest and known: the PNG bytes of an image stay resident after
 * the decode that only needed them once, so ~70 KB of this table is bytes
 * nothing will read again. Dropping them would mean the host deciding that a
 * file loaded as an image is not also wanted as bytes, which is not something
 * it can know -- a plugin may legitimately hold both. Slots are cheap; the
 * guess would not be.
 */
#define TORIRS_PLUGIN_ASSETS_MAX 256
/** Resident shipped MODELS, across every plugin. Each holds decoded geometry
 *  the host keeps for as long as the plugin runs, so the ceiling is what stops
 *  a plugin from loading a folder of art nothing stands on. */
#define TORIRS_PLUGIN_MODELS_MAX 32
/**
 * Resident IMAGES, across every plugin. Each holds a decoded ARGB sprite in
 * the scene, so the ceiling is what keeps a plugin from filling the scene's
 * sprite table with art nothing draws.
 *
 * Raised from 64 when the gameframe layouts landed. 64 was sized against the
 * plugins that existed -- an orb set is ten pictures and an xp drop is two --
 * and a whole GAMEFRAME is a different order of thing: two families of stone
 * surround, twenty-seven tab icons and nine mirrored redstones is seventy-odd
 * on its own, and it has to share the table with whatever else is switched on.
 * At ~40 bytes a slot the whole table is under 8 KB either way, so the number
 * is bounded by what is reasonable to draw rather than by what it costs.
 */
#define TORIRS_PLUGIN_IMAGES_MAX 255 /* the encoded resource slot is 8 bits: 255 is the ceiling without widening it */
/**
 * Item icons the host keeps rasterised, across every plugin.
 *
 * A CACHE and not a budget: nothing refuses past this, the least recently
 * asked-for entry is dropped instead. @see obj_image.
 *
 * Sized against what a page of them costs rather than against a plugin's
 * appetite, because the appetite is unbounded -- a loot tracker's history
 * names every item it has ever seen, and a bank's is the whole game. Each
 * entry occupies one of the IMAGES_MAX slots above and about 4.6 KB of scene
 * sprite (36x32 ARGB), so 48 is a quarter of the image table and ~220 KB, and
 * it comfortably holds every distinct icon on one visible page with room for
 * the one being scrolled towards.
 */
#define TORIRS_PLUGIN_OBJ_ICONS_MAX 48
/** Longest screenshot destination a plugin may name, including separators. */
#define TORIRS_PLUGIN_SCREENSHOT_DIR_MAX 192
/** Longest capture path the files service hands back: a destination, a
 *  player, a category and a file name. */
#define TORIRS_PLUGIN_CAPTURE_PATH_MAX 512
/**
 * Captures browser: files-service requests in flight or landed and unread
 * (capture_list / capture_open / pick_folder, read with capture_answer), and
 * gallery thumbnails resident at once (capture_image).
 *
 * Thumbnails are an LRU like the obj icon cache, for the same reason: a
 * gallery's appetite is every picture ever taken, and a page shows a dozen.
 * 24 is two screens of a two-column gallery; each costs one image slot and
 * ~25 KB of sprite at 128x72.
 */
#define TORIRS_PLUGIN_FILES_TICKETS_MAX 8
#define TORIRS_PLUGIN_CAPTURE_THUMBS_MAX 24

/** Where a plugin's captures live (ToriRS_PluginEngine::capture_root). */
enum PluginCaptureStore
{
    /** Persistence is off for this run: nowhere to keep a picture. */
    PLUGIN_CAPTURE_STORE_NONE = 0,
    /** A folder on this machine, named by an absolute path. */
    PLUGIN_CAPTURE_STORE_FOLDER,
    /** Records in this browser's database, named by their key prefix. */
    PLUGIN_CAPTURE_STORE_BROWSER,
};

struct ToriRS_PluginHost;

/** Engine draw_select_canvas modes. */
#define TORIRS_PLUGIN_ENGINE_DRAW_WORLD 0
#define TORIRS_PLUGIN_ENGINE_DRAW_CANVAS 1
#define TORIRS_PLUGIN_ENGINE_DRAW_PANEL 2

/* ------------------------------------------------------------------------ */
/* The engine seam. app.c implements every one of these.                     */
/* ------------------------------------------------------------------------ */

enum PluginWidgetRequestKind
{
    PLUGIN_WIDGET_FIND, PLUGIN_WIDGET_FIND_ALL, PLUGIN_WIDGET_GET, PLUGIN_WIDGET_CHILDREN,
    PLUGIN_WIDGET_BOUNDS, PLUGIN_WIDGET_LOCAL_BOUNDS, PLUGIN_WIDGET_TEXT, PLUGIN_WIDGET_PARENT, PLUGIN_WIDGET_ACTIONS, PLUGIN_WIDGET_VISIBLE,
    /* A read: it must stay BELOW PLUGIN_WIDGET_POSITION, which is where the
     * adapter starts refusing another owner's widget. */
    PLUGIN_WIDGET_STATE,
    /* A read, same rule as PLUGIN_WIDGET_STATE just above: the raw identity
     * an IF_SETNPCHEAD/IF_SETOBJECT/IF_SETMODEL bound to this component --
     * struct App::if_models.heads[], never the composite scene model id. @see
     * struct ToriRS_WidgetModel. */
    PLUGIN_WIDGET_MODEL,
    /* Reads, same rule: ToriRS_WidgetDetail, the three RuneLite child lists,
     * and a native CS2 listener's arguments. */
    PLUGIN_WIDGET_DETAIL, PLUGIN_WIDGET_DYNAMIC_CHILDREN, PLUGIN_WIDGET_STATIC_CHILDREN,
    PLUGIN_WIDGET_NESTED_CHILDREN, PLUGIN_WIDGET_LISTENER,
    PLUGIN_WIDGET_POSITION, PLUGIN_WIDGET_SIZE,
    PLUGIN_WIDGET_REVALIDATE, PLUGIN_WIDGET_RESET, PLUGIN_WIDGET_RESET_OWNER,
    PLUGIN_WIDGET_CREATE_TEXT, PLUGIN_WIDGET_SET_TEXT, PLUGIN_WIDGET_TEXT_COLOR, PLUGIN_WIDGET_TEXT_ALIGN, PLUGIN_WIDGET_REMOVE,
    PLUGIN_WIDGET_HIDDEN, PLUGIN_WIDGET_PROJECTION_HEIGHT, PLUGIN_WIDGET_TEXT_OUTLINE, PLUGIN_WIDGET_INVOKE, PLUGIN_WIDGET_SET_ON_OP,
    PLUGIN_WIDGET_CREATE_IMAGE, PLUGIN_WIDGET_SET_IMAGE, PLUGIN_WIDGET_OPACITY, PLUGIN_WIDGET_ANCHOR, PLUGIN_WIDGET_SET_MASK,
    PLUGIN_WIDGET_CANVAS_POSITION, PLUGIN_WIDGET_MOVE_AFTER,
    /* Native text edits, the owned item control, a cache sprite. */
    PLUGIN_WIDGET_NATIVE_TEXT, PLUGIN_WIDGET_NATIVE_TEXT_COLOR,
    PLUGIN_WIDGET_CREATE_ITEM, PLUGIN_WIDGET_SET_ITEM, PLUGIN_WIDGET_SET_SPRITE,
    /* Owned RECTANGLE and MODEL controls. */
    PLUGIN_WIDGET_CREATE_RECT, PLUGIN_WIDGET_SET_RECT,
    PLUGIN_WIDGET_CREATE_MODEL, PLUGIN_WIDGET_SET_MODEL, PLUGIN_WIDGET_SET_MODEL_POSE,
    PLUGIN_WIDGET_SET_MODEL_ANIM, PLUGIN_WIDGET_SCROLL_SIZE, PLUGIN_WIDGET_NATIVE_HIDDEN
};
struct PluginWidgetRequest
{
    enum PluginWidgetRequestKind kind;
    struct ToriRS_WidgetRef ref;
    struct ToriRS_WidgetRef target; /* ANCHOR: the widget related to */
    char const* name;
    int id, a, b;
    struct ToriRS_WidgetRef* refs;
    struct ToriRS_WidgetBounds* bounds;
    struct ToriRS_WidgetState* state; /* STATE: filled by the adapter. */
    struct ToriRS_WidgetModel* model; /* MODEL: filled by the adapter. */
    struct ToriRS_WidgetDetail* detail; /* DETAIL: filled by the adapter. */
    /* LISTENER: `name` is the RuneLite listener name; `capacity` and `count`
     * bound these as they bound `refs` for CHILDREN. */
    struct ToriRS_WidgetListenerArg* listener_args;
    bool* flag;
    struct ToriRS_WidgetAction* actions;
    struct ToriRS_WidgetActionRef action;
    uint64_t registration;
    /* SET_ON_OP: which of the control's menu operations this request arms or
     * clears, 1-based and numbered as the cache numbers a component's. A
     * cleared slot carries an empty `name` and leaves the others armed. */
    int op;
    char* text;
    size_t capacity;
    size_t* count;
};

/* Called after native frame bindings are available at the pre-input/paint
 * publication fence. A zero instance means no ready native tree. */
/* `op` is the operation the player chose, 1-based and numbered as set_on_op
 * armed them -- the row's own slot, which the native menu carries back as its
 * action index. An op this owner never armed on this widget is refused. */
bool PluginHost_WidgetOperation(struct ToriRS_PluginHost*,uint64_t owner,struct ToriRS_WidgetRef,uint64_t registration,int op);
void PluginHost_WidgetsChanged(struct ToriRS_PluginHost*, uint64_t instance, uint64_t generation);
/* Stamp every bound watch's ToriRS_WidgetState and raise
 * TORIRS_WIDGET_STATE_CHANGED where it moved. Called every layout tick right
 * after PluginHost_WidgetsChanged, UNCONDITIONALLY: a hide, a move, a re-skin
 * or a retype bumps no tree generation, so an early-out on (instance,
 * generation) is exactly the bug this pass exists to fix. */
void PluginHost_WidgetStates(struct ToriRS_PluginHost*);

/*
 * Install the Porcelain verb table, which every api this host mints then
 * carries as `api->porcelain`.
 *
 * The host does not LINK Porcelain. Porcelain is a plugin-side library -- a
 * client of struct ToriRS_Api and nothing else -- so a host that referenced
 * ToriRS_PorcelainApiTable() directly would drag the library into every one
 * of the eight test binaries that compile torirs_plugin_host.c, for a layer
 * none of them uses. The client installs it once at startup; a host that
 * never does answers NULL, and a plugin that needs the layer checks once.
 *
 * NULL clears it.
 */
void PluginHost_SetPorcelain(struct ToriRS_PorcelainApi const* table);

/* Internal native adapter. No VM pointer or borrowed stack slot reaches a
 * plugin. The adapter and its strings live only through this dispatch. */
struct PluginScriptStack
{
    void* user;
    size_t int_count,string_count;
    uint64_t writable_ints,writable_strings;
    struct ToriRS_WidgetRef widget;
    int32_t (*get_int)(void*,size_t);
    void (*set_int)(void*,size_t,int32_t);
    char const* (*get_string)(void*,size_t);
    bool (*set_string)(void*,size_t,char const*);
};
void PluginHost_ScriptCallback(struct ToriRS_PluginHost*,char const* name,int script_id,
    struct PluginScriptStack const*);

struct ToriRS_PluginEngine
{
    /** struct App*. */
    void* user;
    /* Checked live-widget bridge. Requests are synchronous and borrowed. */
    enum ToriRS_ContractResult (*widget_request)(void* user, uint64_t owner,
                                                struct PluginWidgetRequest* request);

    /** enum AppScreen, as a TORIRS_SCREEN_* value.
     *  @see screen. */
    int (*screen)(void* user);

    int (*world_cycle)(void* user);
    uint64_t (*frame_ms)(void* user);
    uint64_t (*frame_work_us)(void* user);
    /** Named runtime/platform capability. Unknown names return zero. Optional
     * for focused harnesses; absence means no advertised capabilities. */
    int (*capability)(void* user, char const* name);
    bool (*script_invalidate)(void* user,char const* callback_name);
    /** False: not measured (and *out_bytes 0). Optional: a host without it
     *  measures nothing. */
    bool (*memory_bytes)(void* user, uint64_t* out_bytes);
    /* The client monitor (perf/client_monitor.h): arm or disarm it for one
     * more or one fewer reader, take a sample, copy the frame history.
     * Optional: a host without them answers UNSUPPORTED to monitor_arm, and a
     * plugin that was refused never asks for the other two. */
    void (*client_monitor_arm)(void* user, bool on);
    void (*client_monitor)(void* user, struct ToriRS_ClientMonitor* out);
    int (*client_frame_history)(void* user, uint32_t* out_work_us, uint32_t* out_interval_us, int capacity);
    /* The client's telemetry (telemetry/telemetry.h): a reading rated since
     * the previous one, and the master or one source set. Optional: a host
     * without them answers a reading that says not compiled, and UNSUPPORTED. */
    void (*client_telemetry)(void* user, struct ToriRS_Telemetry* out);
    int (*client_telemetry_set)(void* user, int source, bool on);

    bool (*scene_origin)(void* user, int* tile_x, int* tile_z);
    /** @see ToriRS_WorldApi::instance_zone. Optional: absent answers false. */
    bool (*instance_zone)(
        void* user,
        int level,
        int zone_x,
        int zone_z,
        struct ToriRS_InstanceZone* out);
    int (*local_player)(
        void* user,
        struct ToriRS_PlayerSnapshot* out);
    int (*npc_next)(
        void* user,
        int iter,
        struct ToriRS_NpcSnapshot* out);
    int (*npc_by_slot)(
        void* user,
        int server_slot,
        struct ToriRS_NpcSnapshot* out);
    int (*player_next)(
        void* user,
        int iter,
        struct ToriRS_PlayerSnapshot* out);
    int (*obj_next)(
        void* user,
        int iter,
        struct ToriRS_GroundItemSnapshot* out);
    int (*loc_next)(
        void* user,
        int iter,
        struct ToriRS_ScenerySnapshot* out);
    /** Optional (NULL: no rows). */
    int (*loc_anim_next)(
        void* user,
        int iter,
        struct ToriRS_LocAnimSnapshot* out);
    int (*highlight_next)(
        void* user,
        int iter,
        struct ToriRS_HighlightItem* out);

    /** One game line into the chatbox. @see notify. */
    void (*notify)(
        void* user,
        char const* text);

    int (*key_held)(
        void* user,
        int keycode);
    int (*hover_tile)(
        void* user,
        int* out_tile_x,
        int* out_tile_z,
        int* out_level);
    int (*hover_entity)(
        void* user,
        struct ToriRS_HoverTarget* out);
    int (*element_height)(
        void* user,
        int element_id);

    /** The pointer, in canvas coords. @see mouse_pos. */
    int (*mouse_pos)(
        void* user,
        int* out_x,
        int* out_y);

    /** One component's box, by id. @see component_rect. */
    int (*component_rect)(
        void* user,
        int component_id,
        int* out_x,
        int* out_y,
        int* out_w,
        int* out_h);

    /** One skill's boosted and base level. @see stat. */
    int (*stat)(
        void* user,
        int skill,
        int* out_current,
        int* out_base);
    /** One skill's xp and the thresholds either side of it.
     *  @see stat_xp. */
    int (*stat_xp)(
        void* user,
        int skill,
        int* out_xp,
        int* out_level_xp,
        int* out_next_xp);
    /** The skill's name, or NULL past the stat table.
     *  @see skill_name. */
    char const* (*skill_name)(
        void* user,
        int skill);
    /** Run energy, 0..100. */
    int (*run_energy)(void* user);

    /**
     * The client-only feature flags. @see feature_next.
     *
     * The ENGINE decides what is on this list, and that is the whole of the
     * rule keeping a server-agreed flag away from a plugin: there is no key
     * for one, so no plugin can name it and none can be added by a plugin
     * shipping its own idea of the list.
     */
    int (*feature_next)(
        void* user,
        int iter,
        struct ToriRS_FeatureInfo* out);
    int (*feature_get)(
        void* user,
        char const* key);
    int (*feature_set)(
        void* user,
        char const* key,
        int value);
    /** One client-wide display preference and its range, and the setter for
     *  it. @see display_setting. */
    int (*display_setting)(
        void* user,
        int setting,
        int* out_value,
        int* out_min,
        int* out_max);
    int (*display_setting_set)(
        void* user,
        int setting,
        int value);

    /** The client's live var state, read-only. @see varbit. */
    int (*varbit)(
        void* user,
        int varbit_id);
    int (*varp)(
        void* user,
        int varp_id);

    /** The boot profile's `[<kind>:<name>] id=` table. @see cache_id. */
    int (*cache_id)(
        void* user,
        char const* kind,
        char const* name);
    /** What `[cache:boot]` stated. OPTIONAL -- a NULL here answers every
     *  plugin UNKNOWN, which is the one answer nothing decides on.
     *  @see lane. */
    int (*lane)(
        void* user,
        struct ToriRS_LaneInfo* out);
    /** One objtype, resident-only. @see obj_info. */
    int (*obj_info)(
        void* user,
        int obj_id,
        struct ToriRS_ItemInfo* out);

    /*
     * The Quest Helper port's cache, game and script seams. ALL OPTIONAL: a
     * NULL here is a client without that facility, and the plugin is told
     * UNSUPPORTED / nil rather than a made-up value. The host has done the
     * context checks (never a draw callback for a writer) and the range checks
     * a plugin's numbers need before any of these is called.
     *
     * varc_str answers the store's own string (never NULL, "" when unset),
     * borrowed until the next varc write. @see ToriRS_CacheApi::varc_int.
     */
    int (*varc_int)(
        void* user,
        int id);
    char const* (*varc_str)(
        void* user,
        int id);
    void (*set_varc_int)(
        void* user,
        int id,
        int value);
    void (*set_varc_str)(
        void* user,
        int id,
        char const* value);
    /** enum ToriRS_AssetState; may queue the record's load. @see enum_def. */
    int (*enum_def)(
        void* user,
        int id,
        struct ToriRS_EnumDef* out,
        struct ToriRS_EnumEntry* entries,
        int capacity);
    int (*npc_def)(
        void* user,
        int id,
        struct ToriRS_NpcDef* out);
    int (*loc_def)(
        void* user,
        int id,
        struct ToriRS_LocDef* out);
    /** Frame `frame` of cache sprite `sprite_id`: 1 with `*out_argb` at
     *  w*h ARGB pixels (valid until the engine next runs), 0 not yet (the
     *  sprite is bound and loading), -1 never (no such sprite or frame).
     *  @see cache.sprite_image. */
    int (*sprite_pixels)(
        void* user,
        int sprite_id,
        int frame,
        uint32_t const** out_argb,
        int* out_w,
        int* out_h);
    /** A client-side chat line; `type` is 0..127. @see chat_add. */
    void (*chat_add)(
        void* user,
        int type,
        char const* sender,
        char const* text);
    /** Point the hint arrow: `kind` TORIRS_HINT_ARROW_TILE (a = tile x,
     *  b = tile z), _NPC (a = server slot; 0 when no live npc holds it) or
     *  _NONE (clear). Returns 1 when set. */
    int (*hint_arrow_set)(
        void* user,
        int kind,
        int a,
        int b);
    int (*hint_arrow_get)(
        void* user,
        struct ToriRS_HintArrowInfo* out);
    void (*sound)(
        void* user,
        int sound_id,
        int loops,
        int delay);
    int (*weight)(void* user);
    int (*world_types)(void* user);
    int (*tick)(void* user);
    /** The client's live int varp values, borrowed: `*out` holds the count
     *  this returns, valid until the next engine call. OPTIONAL: NULL means
     *  this engine raises no on_var_changed. Asked once per server tick, and
     *  only while some running plugin has on_var_changed. */
    int (*varp_values)(
        void* user,
        int32_t const** out);
    /** enum ToriRS_ContractResult. The host has checked the context, the
     *  argument count bound and `out`. @see ToriRS_ScriptApi::run. */
    int (*script_run)(
        void* user,
        int script_id,
        struct ToriRS_ScriptArg const* args,
        int arg_count,
        struct ToriRS_ScriptResult* out);
    /** Watch / unwatch one clientscript id for the script hooks: the host
     *  calls it once per change of the UNION of every running plugin's
     *  watches (an id two plugins watch is watched once). OPTIONAL: NULL
     *  means this engine raises no on_script_pre / on_script_post. */
    bool (*script_watch)(
        void* user,
        int script_id,
        bool on);
    /** A client-side varbit write (a script's own): 1 written, 0 for a
     *  varbit the client does not know. OPTIONAL. @see cache.set_varbit. */
    int (*set_varbit)(
        void* user,
        int varbit_id,
        int value);
    /** enum ToriRS_AssetState; may queue the seq's load. OPTIONAL.
     *  @see cache.seq_def. */
    int (*seq_def)(
        void* user,
        int seq_id,
        struct ToriRS_SeqDef* out);
    /** enum ToriRS_Result: hand `url` (checked: http(s), printable, <= 500
     *  bytes) to the platform. OPTIONAL: NULL is a client with no browser.
     *  @see client.open_url. */
    int (*open_url)(
        void* user,
        char const* url);
    /** enum ToriRS_Result: glide the open world map to an absolute tile.
     *  OPTIONAL. @see client.worldmap_jump. */
    int (*worldmap_jump)(
        void* user,
        int tile_x,
        int tile_z,
        int level);
    /** One container slot. `inv` is enum ToriRS_InventoryKind.
     *  @see inv_slot. */
    int (*inv_slot)(
        void* user,
        int inv,
        int slot,
        int* out_obj_id,
        int* out_count);
    /** That container's slot count. @see inv_size. */
    int (*inv_size)(
        void* user,
        int inv);
    /** One slot of ANY container the client holds, by the container id
     *  on_inventory_changed reports (93, 516, 659, ...): 1 with -1 for an
     *  empty slot, 0 when the client holds no such container or the slot is
     *  past its end. OPTIONAL (absent: every container reads as not held).
     *  @see game.container_slot. */
    int (*container_slot)(
        void* user,
        int container_id,
        int slot,
        int* out_obj_id,
        int* out_count);
    /** That container's slot count; 0 when it is not held. OPTIONAL.
     *  @see game.container_size. */
    int (*container_size)(
        void* user,
        int container_id);
    /** Walk the live world entities (sailing boats). Iterator protocol of
     *  npc_next (-1 starts; a negative answer ends). OPTIONAL (absent: none).
     *  @see game.world_entity_next. */
    int (*world_entity_next)(
        void* user,
        int iter,
        struct ToriRS_WorldEntitySnapshot* out);
    /** A point of entity `id`'s own world (fine units relative to its staging
     *  base) -> where it is now in the root: ABSOLUTE fine. 0 when `id` is not
     *  a live entity. OPTIONAL. @see game.world_entity_to_main. */
    int (*world_entity_to_main)(
        void* user,
        int id,
        int deck_fine_x,
        int deck_fine_z,
        int* out_fine_x,
        int* out_fine_z);
    /** Walk the locs of entity `id`'s OWN world (its deck and hull), iterator
     *  protocol of loc_next; tiles ABSOLUTE in its staging rectangle, level
     *  its own plane. OPTIONAL (absent: none). @see game.world_entity_loc_next. */
    int (*world_entity_loc_next)(
        void* user,
        int id,
        int iter,
        struct ToriRS_ScenerySnapshot* out);

    int (*project)(
        void* user,
        int fine_x,
        int fine_z,
        int height_above_ground,
        int* out_x,
        int* out_y);

    /* Drawing. Each returns the number of overlay items it pushed, so the host
     * can hold a plugin to its per-frame budget. */

    /**
     * Which list the draw calls below append to: 0 the world overlay, 1 the
     * canvas overlay. Set by the host around each draw dispatch and never by a
     * plugin.
     *
     * A mode rather than a second set of draw entry points, because a rect is
     * a rect: only the list it lands in and the clip that list carries differ,
     * and duplicating five builders to say so would leave five chances for the
     * two to drift apart.
     */
    void (*draw_select_canvas)(
        void* user,
        int canvas);

    /**
     * Decode `data` as an image and publish it at `slot`, returning 1 on
     * success. The engine owns the decode and the scene entry; the host owns
     * which plugin may see which slot.
     */
    int (*image_publish)(
        void* user,
        int slot,
        void const* data,
        int size,
        int* out_w,
        int* out_h);
    /**
     * Publish `w`x`h` ARGB pixels at `slot`, returning 1 on success.
     *
     * image_publish's sibling with the decode taken out, because the caller
     * already has pixels. @see image_compose.
     */
    int (*image_publish_argb)(
        void* user,
        int slot,
        int w,
        int h,
        uint32_t const* argb);
    /**
     * Copy a published image's pixels back into `out`, which holds `max` of
     * them. @return how many were copied, 0 if it will not fit or the slot
     * holds nothing. @see image_pixels.
     */
    int (*image_read)(
        void* user,
        int slot,
        uint32_t* out,
        int max);
    /** Drop a published image. Idempotent. */
    void (*image_release)(
        void* user,
        int slot);

    /**
     * Rasterise the client's inventory icon for `obj_id` at `count` and
     * publish it at plugin image `slot`.
     *
     * `style` is enum ToriRS_ItemIconStyle. Three answers, and the third one
     * is why this is not a bool:
     *
     *   1  the slot now holds the icon.
     *   0  NOT YET -- the objtype or its inventory model is still coming, the
     *      engine has asked for what is missing, and the plugin asks again.
     *   -1 NOT EVER -- nothing is left to load and the icon still will not
     *      build. A caller that cannot tell this from 0 retries for the rest
     *      of the session over a picture that is not coming.
     *
     * An engine that only ever answers 1 or 0 is still correct; -1 is a
     * refinement of 0, not a new obligation.
     *
     * The engine end owns the build because an icon is a scene render: the
     * interface emitter already asks the scene bridge for exactly these three
     * variants and the bridge already caches them, so this reuses that work
     * and copies the finished pixels into the plugin's slot.
     * @see obj_image.
     */
    /** Walk the client's recorded loot. Iterator protocol of npc_next.
     *  @see loot_source_next. */
    int (*loot_source_next)(
        void* user,
        int iter,
        struct ToriRS_LootSource* out);
    int (*loot_row_next)(
        void* user,
        int source_id,
        int iter,
        struct ToriRS_LootRow* out);
    uint64_t (*loot_revision)(void* user);
    int (*loot_source_clear)(void* user, int source_id);

    int (*obj_image)(
        void* user,
        int slot,
        int obj_id,
        int count,
        int style,
        int* out_w,
        int* out_h);

    /** Press an interface button. @see if_click. */
    int (*if_click)(
        void* user,
        int component_id,
        int op);
    /** @see text_input. */
    void (*text_input)(
        void* user,
        int on);
    /** @see chat_focus. */
    void (*chat_focus)(
        void* user,
        int on);
    /** Blit a published image. @see draw_image. */
    int (*draw_image)(
        void* user,
        int slot,
        int x,
        int y,
        int w,
        int h,
        int clip_x,
        int clip_y,
        int clip_w,
        int clip_h,
        int trans);
    /** `rgb` is the border's colour and `outline_width` its thickness in
     *  pixels; a width of 0 draws no border at all, which is the shape the
     *  cache's hovered-tile group asks for. `depth` is an
     *  enum ToriRS_TileDepth and decides whether the marker is composited over
     *  the finished scene or drawn with the tile's own ground -- the host is
     *  the only layer that can honour the second, because only it knows the
     *  order the painter put this frame down in.
     *  @see ToriRS_Graphics::world_tile. */
    int (*draw_tile)(
        void* user,
        int tile_x,
        int tile_z,
        int level,
        uint32_t rgb,
        int outline_width,
        uint32_t fill_rgb,
        int fill_alpha,
        int depth);
    int (*draw_hull)(
        void* user,
        int element_id,
        uint32_t rgb,
        int fill_alpha,
        int shape);
    int (*draw_line)(
        void* user,
        int x0,
        int y0,
        int x1,
        int y1,
        uint32_t rgb);
    int (*draw_text)(
        void* user,
        int x,
        int y,
        char const* text,
        uint32_t rgb);
    int (*draw_rect)(
        void* user,
        int x,
        int y,
        int w,
        int h,
        uint32_t rgb,
        int fill_alpha);
    /** A polygon in canvas pixels, already translated and clipped by the
     *  runtime: an even-odd wash when `fill_alpha` > 0 (split into convex runs
     *  by the engine when it is not one) and a closed border when
     *  `outline_width` > 0. 1 <= count <= TORIRS_PLUGIN_ENGINE_POLYGON_POINTS_MAX.
     *  @see ToriRS_Graphics::polygon. */
    int (*draw_polygon)(
        void* user,
        int const* xs,
        int const* ys,
        int count,
        uint32_t fill_rgb,
        int fill_alpha,
        uint32_t outline_rgb,
        int outline_width);
    /** Pixel width of `text`, and the line height, in the font draw_text
     *  draws with; -1 while that font is not resident. */
    int (*text_width)(
        void* user,
        char const* text);
    int (*text_height)(
        void* user);
    /** Scene-local fine point -> canvas pixel on the drawn minimap; 0 when the
     *  map is not drawn or the client would draw no dot there.
     *  @see ToriRS_Graphics::minimap_project. */
    int (*minimap_project)(
        void* user,
        int fine_x,
        int fine_z,
        int* out_x,
        int* out_y);
    /** The drawn minimap's box, centre and dot ring; 0 when it is not drawn. */
    int (*minimap_bounds)(
        void* user,
        struct ToriRS_MinimapBounds* out);
    /** Absolute world tile -> canvas pixel of its centre on the open world
     *  map; 0 when the map is closed or its area does not cover the tile.
     *  @see ToriRS_Graphics::worldmap_project. */
    int (*worldmap_project)(
        void* user,
        int tile_x,
        int tile_z,
        int level,
        int* out_x,
        int* out_y);
    /** The open world map's view rectangle; 0 when it is closed. */
    int (*worldmap_bounds)(
        void* user,
        struct ToriRS_Rect* out);

    /** Append a row carrying `action_id` to the menu build in progress.
     *  Returns 1 on success, 0 when the menu is full. */
    int (*menu_add)(
        void* user,
        void* cursor,
        char const* text,
        int action_id);
    /**
     * Remove one row from the menu being built, by the index it had in the
     * on_menu_build payload. Rows above it shift down, so a caller dropping
     * several walks from the highest index to the lowest.
     *
     * For the entity tier: a HITBOX holder that REPLACES the game's rows for
     * an npc needs the game's rows gone, and appending cannot say that.
     * @see entity_ops.
     */
    int (*menu_drop)(
        void* user,
        void* cursor,
        int index);
    /** Rows in the menu being built, every row included. OPTIONAL with the
     *  four below: without them menu.set_order / set_text answer UNSUPPORTED
     *  and a later plugin is handed the payload the build started with. */
    int (*menu_count)(
        void* user,
        void* cursor);
    /** Replace row `index`'s drawn text (cut at the menu's own row size). */
    void (*menu_set_text)(
        void* user,
        void* cursor,
        int index,
        char const* text);
    /** Rebuild the menu as rows order[0..count): each a CURRENT index,
     *  listed at most once; a row not listed is gone. */
    void (*menu_permute)(
        void* user,
        void* cursor,
        int const* order,
        int count);
    /** Row `index` of the menu being built as a payload row (the bridge's
     *  on_menu_build conversion), so the host can hand the next plugin the
     *  menu as an earlier one left it. `out->text` points into the menu. */
    void (*menu_row)(
        void* user,
        void* cursor,
        int index,
        struct ToriRS_MenuRow* out);
    /** The right-click menu's box when it is up. OPTIONAL. */
    int (*menu_shown)(
        void* user,
        struct ToriRS_Rect* out);

    /* Assets. The engine owns the paths and the IO queue; the host owns the
     * resident bytes and who is allowed to see them, which is why `plugin` is
     * a name and not an index -- it is a directory component. */

    /** Queue a read. The engine calls PluginHost_AssetDeliver when it lands,
     *  with the bytes or with NULL. Returns 1 when the read was queued. */
    int (*asset_read)(
        void* user,
        char const* plugin,
        char const* name);
    /** Queue a read of a SCRIPT item -- resolved the way plugins/plugins.ini
     *  is, so the browser lane serves it too -- for a Lua plugin's module.
     *  `deliver` runs when it lands with the bytes (ToriMem NET group, handed
     *  over) or NULL. Returns 1 when queued. May be NULL in a test engine. */
    int (*script_read)(
        void* user,
        char const* path,
        int serial,
        void (*deliver)(void* deliver_user, int serial, char const* path, void* data, int size),
        void* deliver_user);
    /** Queue a write. `data` is COPIED by the engine; the host may replace its
     * resident copy as soon as the call returns. */
    int (*asset_write)(
        void* user,
        char const* plugin,
        char const* name,
        void const* data,
        int size);

    /** Record a deferred frame capture. `dir` is NULL or "" for the plugin's
     *  own saved-asset directory. Returns 1 when the request was accepted; the
     *  engine takes it at the end of the frame and writes the PNG itself.
     *  `out_path` is filled with the file the capture will land in -- the
     *  engine owns the folders, so it is the only side that can say -- and is
     *  left empty when there is nowhere to write it. */
    int (*screenshot)(
        void* user,
        char const* plugin,
        char const* dir,
        char const* name,
        char* out_path,
        int out_path_size);

    /** Where this plugin's captures under `dir` are kept, the way the files
     *  service names them -- a desktop's absolute folder, a browser's record
     *  prefix -- written to `out`. Returns an enum PluginCaptureStore; `out`
     *  is empty for PLUGIN_CAPTURE_STORE_NONE. `dir` is the destination
     *  screenshot was given ("" for the plugin's own folder). */
    int (*capture_root)(
        void* user,
        char const* plugin,
        char const* dir,
        char* out,
        int out_size);
    /** Queue one files-service request (task_plugin_io.h
     *  CreateTask_PluginFiles); `body` is COPIED. Its answer reaches
     *  PluginHost_FilesDeliver with `serial`. Returns 1 when queued. */
    int (*files_request)(
        void* user,
        int serial,
        char const* verb,
        char const* body,
        int size);
    /** Queue a read of one client file, the way a capture was written. The
     *  bytes reach PluginHost_CaptureDeliver with `serial`. Returns 1 when
     *  queued. */
    int (*capture_read)(
        void* user,
        int serial,
        char const* path);
    /** image_publish, scaled down to fit `max_w` x `max_h` (never up), for a
     *  picture far bigger than where it is drawn. */
    int (*image_publish_fit)(
        void* user,
        int slot,
        void const* data,
        int size,
        int max_w,
        int max_h,
        int* out_w,
        int* out_h);

    /* World objects. Handles are the engine's; the host records who owns each
     * one so a stopped plugin's objects leave the scene with it. */

    /* Authored meshes. Storage is the engine's, for the same reason objects'
     * is: only it can turn one into a drawable model. */

    /** Decode `data` as a model and hold it at slot `model`. Returns 0 when
     *  the bytes are not a model this client reads -- which is an answer, not
     *  an error: the plugin named the file. */
    int (*model_publish)(
        void* user,
        int model,
        void const* data,
        int size);
    void (*model_release)(
        void* user,
        int model);

    int (*mesh_create)(void* user);
    void (*mesh_destroy)(
        void* user,
        int mesh);
    int (*mesh_vertex)(
        void* user,
        int mesh,
        int x,
        int y,
        int z);
    int (*mesh_face)(
        void* user,
        int mesh,
        int a,
        int b,
        int c,
        int hsl,
        int alpha);

    int (*object_create)(void* user);
    void (*object_destroy)(
        void* user,
        int object);
    void (*object_set_model)(
        void* user,
        int object,
        int source,
        int id);
    void (*object_recolor)(
        void* user,
        int object,
        int hsl_from,
        int hsl_to);
    void (*object_clear_recolors)(
        void* user,
        int object);
    void (*object_set_anim)(
        void* user,
        int object,
        int seq_id,
        int loop);
    void (*object_set_light)(
        void* user,
        int object,
        int ambient,
        int contrast);
    void (*object_set_position)(
        void* user,
        int object,
        int tile_x,
        int tile_z,
        int level,
        int height,
        int yaw);
    void (*object_set_active)(
        void* user,
        int object,
        int active);
    int (*object_ready)(
        void* user,
        int object);
    /* OPTIONAL (absent = UNSUPPORTED, -1, false): a sub-tile placement in
     * ABSOLUTE fine units (tile * 128 + 0..127), the scene element the object
     * is drawn as (-1 while it is not), and whether the pointer is on its
     * model in the frame's per-triangle pick. */
    void (*object_set_fine_position)(
        void* user,
        int object,
        int fine_x,
        int fine_z,
        int level,
        int height,
        int yaw);
    int (*object_element)(
        void* user,
        int object);
    int (*object_hit)(
        void* user,
        int object);

    int (*hsl_from_rgb)(
        void* user,
        uint32_t rgb);
    uint32_t (*hsl_to_rgb)(
        void* user,
        int hsl);
};

/* ------------------------------------------------------------------------ */
/* Lifecycle                                                                 */
/* ------------------------------------------------------------------------ */

/** Allocates and registers every statically linked plugin. `engine` is copied.
 *  Plugins are not started here -- PluginHost_Start does that, once the config
 *  store has been loaded. */
struct ToriRS_PluginHost*
PluginHost_New(struct ToriRS_PluginEngine const* engine);

/** Calls on_stop for everything still running, in reverse start order. */
void
PluginHost_Free(struct ToriRS_PluginHost* host);

/**
 * Register one callback-table v2 plugin. The definition and everything it
 * references must outlive the host. Per-instance state is host-owned, zeroed
 * before each start, and released after on_stop.
 */
int
PluginHost_Register(
    struct ToriRS_PluginHost* host,
    struct ToriRS_PluginDef const* def);

/** Calls on_start for each newly enabled plugin. Idempotent, so a dynamically
 * registered script can call this after registration. */
void
PluginHost_Start(struct ToriRS_PluginHost* host);

/** Enable or disable at runtime, including deterministic retained teardown. */
void
PluginHost_SetEnabled(
    struct ToriRS_PluginHost* host,
    int plugin_index,
    bool enabled);

/**
 * Stop a plugin, rebuild it from its source, and start it again.
 *
 * What "Save" in the plugin window does after it writes the settings, and the
 * reason it does: a plugin reads its config in on_start and caches what it
 * found, so writing a key underneath a running plugin leaves it running on the
 * old value with the panel showing the new one.
 *
 * Saved config values SURVIVE -- that is the whole point -- while keys the
 * reloaded source newly declares arrive with their defaults. Subscriptions,
 * world objects, resident assets and the window tab are all released and
 * rebuilt, so nothing from the previous run outlives it.
 *
 * A disabled plugin is left alone: it is already torn down, and restarting it
 * here would switch it on behind the user's back.
 */
void
PluginHost_Reload(
    struct ToriRS_PluginHost* host,
    int plugin_index);

/** Internal runtime-host hook for rebuilding source between teardown and
 * restart. It is not part of the public plugin API. */
void
PluginHost_SetReloadHandler(
    struct ToriRS_PluginHost* host,
    int plugin_index,
    void (*handler)(struct ToriRS_PluginHost*, int, void*),
    void* user);
/**
 * Is this plugin switched on RIGHT NOW -- the user's switch, minus any lane
 * that refused it. What the roster's checkbox and the boot line both want.
 *
 * Deliberately not the saved state. A plugin that called `disable_self` is
 * off, and reporting it on because the ini still says so would draw a ticked
 * box over a plugin that is torn down. The saved line is the config encoder's
 * business and nobody else's. @see disable_self.
 */
bool
PluginHost_IsEnabled(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
bool PluginHost_IsRunning(struct ToriRS_PluginHost const* host, int plugin_index);

int
PluginHost_Count(struct ToriRS_PluginHost const* host);
/** The plugin's identity: the ini section, the manifest entry, the key
 *  PluginHost_IndexOf answers to. Never what a person is shown -- use
 *  PluginHost_Title for that. */
char const*
PluginHost_Name(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
/** The plugin last told its page is shown (on_panel_shown), or -1. */
int
PluginHost_PanelShownPlugin(struct ToriRS_PluginHost const* host);
/**
 * The plugin's human name: "Entity Highlighter", for the roster and the page
 * header.
 *
 * Never empty and never NULL: a def that declared no title gets one derived
 * from its name, so no caller has to carry a fallback of its own and no panel
 * can end up printing a slug. It is a LABEL -- nothing may key off it, and it
 * may change between two runs of the same plugin.
 */
char const*
PluginHost_Title(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
/** Last error text for a plugin, or NULL. Shown in the settings panel. */
char const*
PluginHost_Error(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
/** Does this plugin exist only to host other plugin instances? */
bool
PluginHost_IsRuntimeHost(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
/** Is this a builtin whose switch lives in the cache's All Settings panel? */
bool
PluginHost_IsHidden(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
/** Is this plugin non-optional and therefore sorted first without a switch? */
bool
PluginHost_IsEssential(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
void
PluginHost_SetError(
    struct ToriRS_PluginHost* host,
    int plugin_index,
    char const* text);
int
PluginHost_IndexOf(
    struct ToriRS_PluginHost const* host,
    char const* name);

/* ------------------------------------------------------------------------ */
/* Seam entry points. Each is a no-op when nothing subscribed.               */
/* ------------------------------------------------------------------------ */

/** True once PluginHost_Start has run: the boot task has loaded every
 *  plugin and both preference stores. */
bool
PluginHost_Started(struct ToriRS_PluginHost const* host);

/** `drawn_frames` is the client's cumulative rendered-frame count; see
 *  ToriRS_FrameEvent. */
void
PluginHost_FrameStart(
    struct ToriRS_PluginHost* host,
    uint64_t now_ms,
    uint64_t drawn_frames);
void
PluginHost_LogicTick(
    struct ToriRS_PluginHost* host,
    int logic_cycle);
void
PluginHost_ServerTick(
    struct ToriRS_PluginHost* host,
    int world_cycle);
void
PluginHost_WorldLoaded(
    struct ToriRS_PluginHost* host,
    int base_tile_x,
    int base_tile_z);

void
PluginHost_NpcSpawn(
    struct ToriRS_PluginHost* host,
    struct ToriRS_NpcSnapshot const* npc);
void
PluginHost_NpcRetype(
    struct ToriRS_PluginHost* host,
    struct ToriRS_NpcSnapshot const* npc);
void
PluginHost_NpcDespawn(
    struct ToriRS_PluginHost* host,
    struct ToriRS_NpcSnapshot const* npc);

/** A chat line landed. `sender` may be NULL for a system message. */
void
PluginHost_ChatMessage(
    struct ToriRS_PluginHost* host,
    int type,
    char const* sender,
    char const* text);

/**
 * An interface GROUP was mounted (`open`) or unmounted, from the engine's
 * mount seam (UITree::mount_listener), never a scan. Queued and delivered as
 * on_interface at the next PluginHost_FrameStart, before on_frame_start, in
 * the order the mounts happened. Nothing is queued while no running plugin has
 * on_interface. At most PLUGIN_HOST_INTERFACE_QUEUE_MAX per frame; past that
 * the oldest are dropped (logged once).
 */
#define PLUGIN_HOST_INTERFACE_QUEUE_MAX 128
void
PluginHost_InterfaceChanged(
    struct ToriRS_PluginHost* host,
    int group_id,
    bool open);

/**
 * Inventory container `inv` changed (any slot, any source). Coalesced per
 * container and delivered as on_inventory_changed at the next
 * PluginHost_FrameStart, after the frame's on_interface events. Nothing is
 * queued while no running plugin has on_inventory_changed.
 */
#define PLUGIN_HOST_INVENTORY_QUEUE_MAX 32
/**
 * A root-scene loc changed after the scene was built (the loc lane landed a
 * LOC_ADD_CHANGE / LOC_DEL / zone-reset restore). Queued and delivered as
 * on_loc_changed at the next PluginHost_FrameStart, after that frame's
 * inventories, in the order they landed. Nothing is queued while no running
 * plugin has on_loc_changed. At most PLUGIN_HOST_LOC_QUEUE_MAX per frame; past
 * that the oldest are dropped (logged once).
 */
#define PLUGIN_HOST_LOC_QUEUE_MAX 256
void
PluginHost_LocChanged(
    struct ToriRS_PluginHost* host,
    struct ToriRS_LocChangedEvent const* event);
/**
 * A MAP_ANIM graphic on a root-scene tile, delivered as on_map_anim at the
 * next frame start after the loc changes; the same queue rules, at most
 * PLUGIN_HOST_MAP_ANIM_QUEUE_MAX per frame.
 */
#define PLUGIN_HOST_MAP_ANIM_QUEUE_MAX 128
void
PluginHost_MapAnim(
    struct ToriRS_PluginHost* host,
    struct ToriRS_MapAnimEvent const* event);
/**
 * A "::" command the player entered, `text` the body after the "::", before
 * the client sends it as a cheat: raises on_command for every running plugin
 * with the handler, in event order, until one consumes it. 1 when consumed
 * (the caller then sends nothing and runs no client cheat), 0 otherwise --
 * always 0, at the cost of one test, while no running plugin has the handler.
 */
int
PluginHost_Command(
    struct ToriRS_PluginHost* host,
    char const* text);
/**
 * The GE item search for `query` is about to scan the cache. Asks the running
 * plugins with on_item_search, in event order, until one consumes it: then up
 * to `cap` of its ids are written to `out` and their count returned. -1 when
 * nobody answered (the client searches as usual) -- always -1, at the cost of
 * one test, while no running plugin has the handler.
 */
int
PluginHost_ItemSearch(
    struct ToriRS_PluginHost* host,
    char const* query,
    bool tradeable_only,
    int* out,
    int cap);
/**
 * A watched clientscript's PRE (`post` false) or POST hook, from inside the
 * VM: raises on_script_pre / on_script_post for every running plugin that
 * watches `script_id` and has the handler, each with a script ref over
 * `stack` (valid for that dispatch only). One test while nobody watches.
 */
void
PluginHost_ScriptHook(
    struct ToriRS_PluginHost* host,
    bool post,
    int script_id,
    bool invoked,
    struct PluginScriptStack const* stack);
void
PluginHost_InventoryChanged(
    struct ToriRS_PluginHost* host,
    int inv);

/** A recognised notable moment. `kind` is the recogniser's stable name and
 *  must not be NULL; `subject` and `text` may be. */
void
PluginHost_GameEvent(
    struct ToriRS_PluginHost* host,
    char const* kind,
    char const* subject,
    int value,
    char const* text);

void
PluginHost_ObjSpawn(
    struct ToriRS_PluginHost* host,
    struct ToriRS_GroundItemSnapshot const* obj);
void
PluginHost_ObjCount(
    struct ToriRS_PluginHost* host,
    struct ToriRS_GroundItemSnapshot const* obj);
void
PluginHost_ObjDespawn(
    struct ToriRS_PluginHost* host,
    struct ToriRS_GroundItemSnapshot const* obj);

/** Queue a script-item read through the engine (engine.script_read). Returns
 *  false when the engine has no IO for it; `deliver` is then never called. */
bool
PluginHost_ScriptRead(
    struct ToriRS_PluginHost* host,
    char const* path,
    int serial,
    void (*deliver)(void* deliver_user, int serial, char const* path, void* data, int size),
    void* deliver_user);

/** An engine-side asset read finished. `data` is HANDED OVER on success (the
 *  host frees it); NULL means the read failed, and the plugin is told so. Both
 *  outcomes raise on_asset, so a plugin never has to time a load out. */
void
PluginHost_AssetDeliver(
    struct ToriRS_PluginHost* host,
    char const* plugin_name,
    char const* asset_name,
    void* data,
    int size);

/** A files-service answer (ToriRS_PluginEngine::files_request). `data` is
 *  OWNED by the host from here; NULL when no executor answered. */
void
PluginHost_FilesDeliver(
    struct ToriRS_PluginHost* host,
    int serial,
    void* data,
    int size);

/** A capture's bytes (ToriRS_PluginEngine::capture_read), OWNED by the host
 *  from here; NULL when there is no such file. */
void
PluginHost_CaptureDeliver(
    struct ToriRS_PluginHost* host,
    int serial,
    void* data,
    int size);

/** Returns 1 when a plugin consumed the key. */
int
PluginHost_Key(
    struct ToriRS_PluginHost* host,
    int key,
    int ch,
    bool down);

/** Opens the draw window, dispatches on_draw_world, closes it. */
void
PluginHost_DrawWorld(struct ToriRS_PluginHost* host, int width, int height);

/** The same, for on_draw_canvas: a different surface token, a different
 *  overlay list, and the canvas rather than the world viewport as the clip. */
void
PluginHost_DrawCanvas(
    struct ToriRS_PluginHost* host,
    int width,
    int height);

/** Dispatches on_menu_build, plugin by plugin in event order, each handed
 *  the menu as the ones before it left it (@see ToriRS_MenuApi::set_order).
 *  `cursor` is handed to engine->menu_add. `menu->row_count` is every row of
 *  the menu (at most TORIRS_PLUGIN_MENU_ROWS_MAX). True when a plugin set the
 *  build's order (menu.set_order): the caller must then NOT re-sort the menu,
 *  the order stands as the plugins gave it. */
bool
PluginHost_MenuBuild(
    struct ToriRS_PluginHost* host,
    void* cursor,
    struct ToriRS_MenuBuildEvent* menu,
    bool hover_pass);

/** True when `action` is a live plugin-owned menu action. */
bool
PluginHost_OwnsMenuAction(
    struct ToriRS_PluginHost const* host,
    int action);

/** Dispatches on_menu_select. Returns 1 when the engine's own dispatch should
 *  be suppressed -- always so for a plugin-owned row, and for a native row a
 *  subscriber consumed. */
int
PluginHost_MenuSelect(
    struct ToriRS_PluginHost* host,
    struct ToriRS_MenuRow const* row,
    int click_x,
    int click_y);

/* ------------------------------------------------------------------------ */
/* Config store                                                              */
/* ------------------------------------------------------------------------ */

/** Apply one parsed ini entry. Unknown plugins and keys are remembered so a
 *  script that has not finished loading yet still gets its saved values, and
 *  so a round-trip never drops a section it did not understand. */
void
PluginHost_ConfigApply(
    struct ToriRS_PluginHost* host,
    char const* plugin_name,
    char const* key,
    char const* value);

/** Decode a whole plugin_prefs.ini image. */
void
PluginHost_ConfigDecode(
    struct ToriRS_PluginHost* host,
    void const* data,
    int size);

/** Encode the store. Keys at their declared default are omitted, matching
 *  RS_Prefs. Caller frees *out_data with ToriMem_Free(ToriMem_Plugins(), ...).
 *  Returns 1 on success. */
int
PluginHost_ConfigEncode(
    struct ToriRS_PluginHost const* host,
    void** out_data,
    int* out_size);

/** True when anything has changed since the last encode. */
bool
PluginHost_ConfigDirty(struct ToriRS_PluginHost const* host);
void
PluginHost_ConfigClearDirty(struct ToriRS_PluginHost* host);

/* Direct config access for the settings panel and runtime hosts. */
char const*
PluginHost_ConfigGet(
    struct ToriRS_PluginHost const* host,
    int plugin_index,
    char const* key);
/** Returns false when the key or single-line value cannot be persisted. */
bool
PluginHost_ConfigSet(
    struct ToriRS_PluginHost* host,
    int plugin_index,
    char const* key,
    char const* value);
int
PluginHost_ConfigCount(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
struct ToriRS_ConfigItem const*
PluginHost_ConfigItem(
    struct ToriRS_PluginHost const* host,
    int plugin_index,
    int item_index);

/* ---- retained application plugin panel model ---------------------------- */

/** Structured select rows retained for the one active page. */
#define TORIRS_PLUGIN_SELECT_OPTIONS_MAX 128
#define TORIRS_PLUGIN_SELECT_VALUE_MAX TORIRS_PLUGIN_CONFIG_VALUE_MAX
#define TORIRS_PLUGIN_SELECT_LABEL_MAX TORIRS_PLUGIN_CONFIG_VALUE_MAX
#define TORIRS_PLUGIN_SELECT_DETAIL_MAX TORIRS_PLUGIN_CONFIG_VALUE_MAX

struct ToriRS_PluginSelectOption
{
    char value[TORIRS_PLUGIN_SELECT_VALUE_MAX];
    char label[TORIRS_PLUGIN_SELECT_LABEL_MAX];
    char detail[TORIRS_PLUGIN_SELECT_DETAIL_MAX];
    bool enabled;
};

/** One control in the active plugin page, as the host holds it. */
struct ToriRS_PanelWidget
{
    /** enum ToriRS_PanelWidgetKind. */
    int kind;
    char id[TORIRS_PLUGIN_WIDGET_ID_MAX];
    char label[64];
    char text[TORIRS_PLUGIN_CONFIG_VALUE_MAX];
    int checked;
    int selected;
    /** "a|b|c" for a dropdown; empty otherwise. */
    char choices[TORIRS_PLUGIN_CONFIG_VALUE_MAX];
    /**
     * Lossless V2 select state. `select_options` points into host-owned copied
     * storage and remains valid for this panel selection generation.
     */
    bool structured_select;
    struct ToriRS_PluginSelectOption* select_options;
    int select_option_count;
    char selected_value[TORIRS_PLUGIN_SELECT_VALUE_MAX];
    /** Generic result state for toggle, select, progress, and list rows. */
    int value;
    /** CUSTOM only: preferred logical content height. */
    int preferred_height;
    /** Never reused within one host lifetime. Lets a queued intent distinguish
     *  a removed node from a later declaration with the same string id. */
    uint32_t serial;
};

/* ---- the shared application plugin panel --------------------------------
 *
 * This is the platform-neutral authority boundary. PluginHost owns inert rail
 * registrations, exactly one active plugin model, and the generation checks
 * around work entering that model. A platform/application shell owns where
 * the rail and page are placed and drives these entry points from user
 * selection and queued presenter intents.
 */

/** Rail metadata. Entries exist only for running plugins which called
 *  panel_request from on_start. */
bool
PluginHost_PanelHasPage(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
char const*
PluginHost_PanelTitle(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
char const*
PluginHost_PanelIconAsset(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
int
PluginHost_PanelPreferredWidth(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
/** Whether the entry has asked to be noticed. A flag, never a caption -- the
 *  rail is a column of icons. @see panel_set_attention. */
bool
PluginHost_PanelWantsAttention(
    struct ToriRS_PluginHost const* host,
    int plugin_index);

/** Revisioned, host-owned icon pixels for the registered rail entry. The
 * accessor never crosses plugin namespaces: `plugin_index` must own both the
 * registration and its automatically loaded image. Source icons are capped
 * at 64x64; 0 means pending, missing, malformed, or intentionally absent and
 * presenters use the baked wrench fallback. */
uint32_t
PluginHost_PanelIconRevision(
    struct ToriRS_PluginHost const* host,
    int plugin_index);
int
PluginHost_PanelIconPixels(
    struct ToriRS_PluginHost const* host,
    int plugin_index,
    uint32_t* out_argb,
    int max_pixels,
    int* out_width,
    int* out_height);

/** Changes whenever an entry is added, removed, renamed, rebadged, or changes
 *  attention state. Presenters use it to avoid rebuilding an idle rail. */
uint32_t
PluginHost_PanelRegistryRevision(struct ToriRS_PluginHost const* host);

/** The only plugin whose page is mounted, or -1. */
int
PluginHost_PanelActive(struct ToriRS_PluginHost const* host);
/** Most recently selected registered entry. Unlike PanelActive this survives
 *  an ordinary collapse, so the same icon can expand again. */
int
PluginHost_PanelLastSelected(struct ToriRS_PluginHost const* host);
/** Nonzero and advanced for every active-selection transition. */
uint32_t
PluginHost_PanelSelectionGeneration(struct ToriRS_PluginHost const* host);

/**
 * Handle a rail selection and synchronously build one registered page.
 * Selecting the mounted entry collapses it; selecting while collapsed expands
 * it; selecting another entry replaces it. Returns 1 when the action was
 * accepted and 0 for an absent/stopped entry.
 */
int
PluginHost_PanelSelect(
    struct ToriRS_PluginHost* host,
    int plugin_index);
/**
 * PanelSelect naming which FACE to mount. `view` is enum
 * ToriRS_PanelView; PanelSelect is this with VIEW_PAGE.
 *
 * Asking for the face already mounted collapses, exactly as reselecting the
 * entry does. Asking for the OTHER face of the mounted plugin is a
 * REPLACEMENT and advances the selection generation, because the two faces are
 * two page models and nothing may survive between them.
 */
int
PluginHost_PanelSelectView(
    struct ToriRS_PluginHost* host,
    int plugin_index,
    int view);
/** Which face the mounted page is showing, VIEW_PAGE when nothing is. */
int
PluginHost_PanelView(struct ToriRS_PluginHost const* host);
/** Collapse the page, notifying the old plugin that it became invisible and
 *  retaining PanelLastSelected. Returns 1 when a page was closed. */
int
PluginHost_PanelClose(struct ToriRS_PluginHost* host);

/** Build the active page if it was explicitly cleared. A presenter resync
 *  must read the retained model instead; it does not call this. */
int
PluginHost_PanelEnsureBuilt(
    struct ToriRS_PluginHost* host,
    uint32_t selection_generation);

/** Active model reads are generation checked so a sync cannot accidentally
 *  finish against a page which replaced the one it started reading. */
int
PluginHost_PanelWidgetCount(
    struct ToriRS_PluginHost const* host,
    uint32_t selection_generation);
struct ToriRS_PanelWidget const*
PluginHost_PanelWidgetAt(
    struct ToriRS_PluginHost const* host,
    uint32_t selection_generation,
    int widget_index);

/** Exact retained properties changed on one mounted panel node. */
enum ToriRS_PluginPanelChangeFlags
{
    TORIRS_PLUGIN_PANEL_CHANGE_TEXT = 1u << 0,
    TORIRS_PLUGIN_PANEL_CHANGE_VALUE = 1u << 1,
    TORIRS_PLUGIN_PANEL_CHANGE_HEIGHT = 1u << 2,
    TORIRS_PLUGIN_PANEL_CHANGE_OPTIONS = 1u << 3,
    /**
     * This one row's IDENTITY was reminted; every other row kept its own.
     *
     * Not a property at all, which is why it does not sit beside the four
     * above: a presenter cannot patch it, it has to replace that row's
     * presentation node and fence the intents that named the old serial. What
     * it deliberately is NOT is a structural change -- the page's row
     * sequence, its scroll position and every retained run belonging to the
     * other rows all survive. @see ToriRS_PanelApi::reidentify.
     */
    TORIRS_PLUGIN_PANEL_CHANGE_IDENTITY = 1u << 4,
    /**
     * The row's LABEL moved -- its name, not its value.
     *
     * Its own flag and not TEXT, because on four kinds the two are different
     * strings on the same row: a KEY_VALUE has a name and a value, a SELECT a
     * caption and a chosen entry, and a TOGGLE and an ACTION_ROW a name beside
     * their state. Folding them together would make renaming a key/value row
     * overwrite its reading.
     *
     * KEY_VALUE, CHECKBOX/TOGGLE, DROPDOWN and ACTION_ROW are built from
     * `label` and had no patch arm at all before this, so renaming one cost a
     * page rebuild -- the last unnecessary rebuild left in the row model, and
     * a rebuild is a flash with the scroll thrown away and every retained
     * custom run retired.
     */
    TORIRS_PLUGIN_PANEL_CHANGE_LABEL = 1u << 5,
};

/**
 * One coalesced active-page mutation. `widget_index` is stable for the current
 * selection generation and `widget_serial` fences a structural redeclaration.
 * Values stay in the authoritative widget and are read with PanelWidgetAt.
 */
struct ToriRS_PluginPanelChange
{
    int widget_index;
    uint32_t widget_serial;
    uint32_t flags;
    uint32_t model_revision;
};

/**
 * Pop one exact retained mutation for the active page.
 *
 * Returns 1 for a row, 0 when caught up, and -1 when the generation is stale or
 * a structural declaration requires the caller to rebuild the page. Repeated
 * setters for one node coalesce through a direct per-slot index; this never
 * searches the pending queue.
 */
int
PluginHost_PanelChangeNext(
    struct ToriRS_PluginHost* host,
    uint32_t selection_generation,
    struct ToriRS_PluginPanelChange* out);

/** A full page build/recovery consumed all earlier row mutations. */
void
PluginHost_PanelChangesAcknowledge(
    struct ToriRS_PluginHost* host,
    uint32_t selection_generation);

/** Instrumentation: exact journal rows popped since host creation. */
uint32_t
PluginHost_PanelChangeVisits(struct ToriRS_PluginHost const* host);
/** Changes on every active model mutation, including result-state changes. */
uint32_t
PluginHost_PanelModelRevision(struct ToriRS_PluginHost const* host);

/**
 * Publish where the active page is scrolled to, in logical pixels.
 *
 * Separate from PanelLayout because it moves on frames where no layout fact
 * does, and because it raises no callback: where a page is scrolled is
 * something a plugin asks for, not something it is woken about.
 */
void
PluginHost_PanelSetScroll(
    struct ToriRS_PluginHost* host,
    uint32_t selection_generation,
    int scroll);

/** Take a plugin's pending scroll_to, if it made one for THIS selection.
 *  Returns 1 and writes `out_scroll`; a stale request is dropped, not kept. */
int
PluginHost_PanelTakeScrollRequest(
    struct ToriRS_PluginHost* host,
    uint32_t selection_generation,
    int* out_scroll);

/** Publish neutral layout facts for the current selection. Returns 0 for a
 *  stale generation or invalid allocation. */
int
PluginHost_PanelLayout(
    struct ToriRS_PluginHost* host,
    uint32_t selection_generation,
    int width,
    int height,
    int scale_milli,
    int size_class,
    bool visible,
    bool game_visible);

/** Deliver a copied result-state intent. Both generation and serial must name
 *  the active node; duplicate/stale presenter work therefore cannot reach a
 *  newly selected or redeclared page. */
int
PluginHost_PanelDispatch(
    struct ToriRS_PluginHost* host,
    uint32_t selection_generation,
    uint32_t widget_serial,
    uint64_t intent_sequence,
    char const* widget_id,
    int action,
    int value,
    char const* text,
    int x,
    int y);

/** Whether a selected custom node is dirty, followed by its scoped draw pass.
 *  The caller prepares `surface` as a panel-local target before dispatch and
 *  restores its renderer afterwards. Draw returns 0 for hidden, clean, stale,
 *  or non-custom nodes. */
bool
PluginHost_PanelNeedsDraw(
    struct ToriRS_PluginHost const* host,
    uint32_t selection_generation,
    uint32_t widget_serial);
/** Mark an active custom node dirty because presenter geometry changed. */
int
PluginHost_PanelInvalidate(
    struct ToriRS_PluginHost* host,
    uint32_t selection_generation,
    uint32_t widget_serial);
int
PluginHost_PanelDraw(
    struct ToriRS_PluginHost* host,
    uint32_t selection_generation,
    uint32_t widget_serial,
    void* surface,
    int x,
    int y,
    int width,
    int height);

#endif /* TORIRS_PLUGIN_HOST_H */
