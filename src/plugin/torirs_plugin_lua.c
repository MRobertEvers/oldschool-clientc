#include "plugin/porcelain/torirs_porcelain.h"
#include "plugin/torirs_plugin_lua.h"

#include "plugin/torirs_plugin_host.h"
#include "plugin/torirs_plugin_api.h"
#include "input/torirs_input.h"
#include "mem/torirs_mem.h"

#include "lauxlib.h"
#include "lua.h"
#include "lualib.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "log/torirs_log.h"

/*
 * Native API-v2 Lua runtime host.
 *
 * A Lua file is registered as an ordinary V2 plugin, not as a subscriber
 * hidden behind a compatibility layer. Every callback resolves its VM from the stable
 * id supplied by api.core.plugin_id().  That matters during reload: host
 * state and configuration survive while the VM, functions, and static Lua
 * descriptors are rebuilt from the retained source bytes.
 *
 * The Lua surface mirrors the C hierarchy exactly.  There are no flat
 * api.log/api.role/api.window aliases.  Callback-scoped builders are separate
 * Lua objects, just as they are separate C objects, so retaining one cannot
 * retain a native pointer past the callback.
 */

#define PLUGIN_LUA_MAX_SCRIPTS TORIRS_PLUGIN_MAX
#define PLUGIN_LUA_MAX_CONFIG 64
#define PLUGIN_LUA_STR_MAX 96
#define PLUGIN_LUA_STEP_BUDGET 400000
/* The most a manifest's `budget=` may ask for. A plugin that builds a large
 * model once (a quest's whole step graph when the player opens it) states
 * its own ceiling; nothing a manifest says runs a callback unbounded. */
#define PLUGIN_LUA_STEP_BUDGET_MAX 20000000
/* api.sandbox modules: source files loaded on demand from the script's own
 * directory (manifest source= minus .lua). */
#define PLUGIN_LUA_MODULE_MAX 512
#define PLUGIN_LUA_MODULE_NAME_MAX 96
#define PLUGIN_LUA_MODULE_ROOT_MAX 128
/* The script heap cap: 16 MiB unless the manifest's memory_mb= says more,
 * never above PLUGIN_LUA_MEM_CAP_MAX_MB. The internal reserve sits on top of
 * whichever cap the script has (lua_hard_cap). */
#define PLUGIN_LUA_MEM_CAP_BYTES (16u * 1024u * 1024u)
#define PLUGIN_LUA_MEM_CAP_MAX_MB 64
#define PLUGIN_LUA_INTERNAL_RESERVE_BYTES (4u * 1024u * 1024u)
#define PLUGIN_LUA_OPTIONS_MAX 128
#define PLUGIN_LUA_LOOKUP_CAPACITY 64
#define PLUGIN_LUA_CALLBACK_DEPTH_MAX 16
_Static_assert(
    PLUGIN_LUA_LOOKUP_CAPACITY >= 2 * PLUGIN_LUA_MAX_SCRIPTS &&
        (PLUGIN_LUA_LOOKUP_CAPACITY & (PLUGIN_LUA_LOOKUP_CAPACITY - 1)) == 0,
    "Lua id lookup must remain a half-full power-of-two table");

enum LuaHandler
{
    LUA_ON_START = 0,
    LUA_ON_STOP,
    LUA_ON_FRAME_START,
    LUA_ON_LOGIC_TICK,
    LUA_ON_SERVER_TICK,
    LUA_ON_WORLD_LOADED,
    LUA_ON_SCRIPT_CALLBACK,
    LUA_ON_SCREEN_CHANGED,
    LUA_ON_NPC_SPAWN,
    LUA_ON_NPC_RETYPE,
    LUA_ON_NPC_DESPAWN,
    LUA_ON_ITEM_SPAWN,
    LUA_ON_ITEM_CHANGED,
    LUA_ON_ITEM_DESPAWN,
    LUA_ON_CONFIG_CHANGED,
    LUA_ON_ASSET,
    LUA_ON_CHAT_MESSAGE,
    LUA_ON_GAME_EVENT,
    LUA_ON_KEY,
    LUA_ON_MENU_BUILD,
    LUA_ON_MENU_SELECT,
    LUA_ON_DRAW_WORLD,
    LUA_ON_DRAW_CANVAS,
    LUA_ON_UI_BUILD,
    LUA_ON_UI_ACTION,
    LUA_ON_UI_DRAW,
    LUA_ON_UI_LAYOUT,
    LUA_ON_VAR_CHANGED,
    LUA_ON_INTERFACE,
    LUA_ON_INVENTORY_CHANGED,
    LUA_ON_LOC_CHANGED,
    LUA_ON_MAP_ANIM,
    LUA_ON_ITEM_SEARCH,
    LUA_ON_SCRIPT_PRE,
    LUA_ON_SCRIPT_POST,
    LUA_ON_COMMAND,
    LUA_ON_PANEL_SHOWN,
    LUA_HANDLER_COUNT
};

static char const* const LUA_HANDLER_NAMES[LUA_HANDLER_COUNT] = {
    "on_start",
    "on_stop",
    "on_frame_start",
    "on_logic_tick",
    "on_server_tick",
    "on_world_loaded",
    "on_script_callback",
    "on_screen_changed",
    "on_npc_spawn",
    "on_npc_retype",
    "on_npc_despawn",
    "on_item_spawn",
    "on_item_changed",
    "on_item_despawn",
    "on_config_changed",
    "on_asset",
    "on_chat_message",
    "on_game_event",
    "on_key",
    "on_menu_build",
    "on_menu_select",
    "on_draw_world",
    "on_draw_canvas",
    "on_ui_build",
    "on_ui_action",
    "on_ui_draw",
    "on_ui_layout",
    "on_var_changed",
    "on_interface",
    "on_inventory_changed",
    "on_loc_changed",
    "on_map_anim",
    "on_item_search",
    "on_script_pre",
    "on_script_post",
    "on_command",
    "on_panel_shown",
};

struct LuaCallbackScope
{
    struct ToriRS_Api* api;
    struct ToriRS_Graphics* draw;
    struct ToriRS_PanelBuilder* panel;
    struct ToriRS_MenuBuildEvent* menu;
    struct ToriRS_ScriptEvent const* script_event;
    size_t memory_limit;
};

#define LUA_WIDGET_WATCH_MAX 32
struct LuaWidgetWatch
{
    struct LuaScript* script;
    char role[TORIRS_UI_NAME_MAX];
    int function_ref;
};
/* One armed owned-control operation. The same per-owner budget as the C
 * runtime, so a Lua plugin is not silently limited to fewer controls. */
#define LUA_WIDGET_OP_MAX 128
struct LuaScript;

#define LUA_PORCELAIN_CALLBACK_MAX 48
#define LUA_PORCELAIN_NAME_RING 16
/* One function a Lua plugin handed to Porcelain. The entry's ADDRESS is the
 * `user` pointer every Porcelain trampoline receives, so no dispatch searches
 * a table -- the table is fixed, so the address is stable. */
struct LuaPorcelainCallback
{
    struct LuaScript* script;
    int ref;
    bool used;
    char key[PORCELAIN_KEY_MAX];
};

enum LuaModuleState
{
    LUA_MODULE_NONE = 0,
    LUA_MODULE_PENDING,
    LUA_MODULE_READY,
    LUA_MODULE_LOADED,
    LUA_MODULE_MISSING,
    LUA_MODULE_INVALID,
};

struct LuaModule
{
    char name[PLUGIN_LUA_MODULE_NAME_MAX];
    int state;
    /* The source, from delivery until module_load compiles it (plugins group). */
    char* data;
    int size;
};

struct LuaWidgetOp
{
    struct LuaScript* script;
    struct ToriRS_WidgetRef widget;
    int function_ref;
    /* Which of the control's op slots hold a label, bit `op - 1`. A mask and
     * not a flag: one Lua callback answers for every row of a control, so the
     * registry reference lives until the LAST of them is cleared. */
    uint32_t armed;
};

struct LuaScript
{
    lua_State* L;
    struct ToriRS_PluginHost* host;
    int plugin_index;
    bool alive;
    bool reload_failed;
    char pending_disable[160];

    int table_ref;
    int api_ref;
    int draw_ref;
    int panel_builder_ref;
    int porcelain_builder_ref;
    int handler_ref[LUA_HANDLER_COUNT];

    char name[TORIRS_PLUGIN_NAME_MAX];
    char title[TORIRS_PLUGIN_TITLE_MAX];
    char version[24];
    struct ToriRS_PluginDef def;
    /* The manifest's switch, as the policy flags every build of `def` carries:
     * a reload rebuilds `def` from nothing and must not turn the default on. */
    uint32_t def_flags;
    struct ToriRS_ConfigSchema config_schema;
    struct ToriRS_ConfigItem config[PLUGIN_LUA_MAX_CONFIG + 1];
    char cfg_str[PLUGIN_LUA_MAX_CONFIG][4][PLUGIN_LUA_STR_MAX];
    int config_count;
    struct LuaWidgetWatch widget_watches[LUA_WIDGET_WATCH_MAX];
    struct LuaWidgetOp widget_ops[LUA_WIDGET_OP_MAX];

    /* The Porcelain layer, or NULL until api.porcelain.open is called. A Lua
     * script is one plugin, so the handle is the script's and never an
     * argument -- the same shortening api.widgets.get already takes. */
    struct Porcelain* porcelain;
    int porcelain_describe_ref;
    struct LuaPorcelainCallback porcelain_callbacks[LUA_PORCELAIN_CALLBACK_MAX];
    /* Element suffixes ("tab:inventory") interned for the length of the call
     * that parsed them; a Lua string's bytes may be collected the moment the
     * stack slot goes. */
    char porcelain_names[LUA_PORCELAIN_NAME_RING][PORCELAIN_NAME_MAX];
    int porcelain_name_next;

    /* Callback-scoped native values. Lua closures only read these while the
     * corresponding callback is armed. */
    struct ToriRS_Api* cur_api;
    struct ToriRS_Graphics* cur_draw;
    struct ToriRS_PanelBuilder* cur_panel;
    struct ToriRS_PorcelainDescribe* cur_describe;
    struct ToriRS_MenuBuildEvent* cur_menu;
    /** The script callback now running, for porcelain.note_script. */
    struct ToriRS_ScriptEvent const* cur_script;
    struct LuaCallbackScope callback_scopes[PLUGIN_LUA_CALLBACK_DEPTH_MAX];
    int callback_depth;

    size_t mem_used;
    size_t memory_limit;
    /* The user heap cap (memory_mb=, else PLUGIN_LUA_MEM_CAP_BYTES). */
    size_t mem_cap;
    char* source;
    int source_len;

    /* Instructions one outermost callback may run (the manifest's budget=,
     * else PLUGIN_LUA_STEP_BUDGET), and whether the hook fired in this one:
     * sandbox.protect re-raises anything after it has. */
    int step_budget;
    bool budget_hit;

    /* The largest outermost callback this script has run, in instructions
     * (the count hook's own counter read back after the call), which handler
     * it was, and the heap's high-water mark. Logged when the script is
     * released, and once when a callback first runs past half its budget --
     * the numbers a plugin's budget= and memory_mb= are chosen from. */
    int step_peak;
    char const* step_peak_where;
    char const* cur_where;
    bool step_half_logged;
    size_t mem_peak;

    /* api.sandbox modules. `modules` is allocated on the first request; the
     * epoch retires reads in flight across a reload. */
    char module_root[PLUGIN_LUA_MODULE_ROOT_MAX];
    struct LuaModule* modules;
    int module_count;
    uint32_t module_epoch;
    int modules_ref;
};

/* struct LuaFn now lives in torirs_plugin_lua.h: the quest driver's six
 * files build their own arrays of it and hand them to PluginLua_AppendModule,
 * and an array type cannot be shared through an opaque tag. */

/* One per registered script, made by its registration and freed by
 * PluginLua_Shutdown (no big statics: a client with plugins off registers
 * none, and the static table was 1.3 MB of every image). A script's address is
 * a Lua upvalue, so each lives on its own and never moves. */
static struct LuaScript* g_scripts[PLUGIN_LUA_MAX_SCRIPTS];
static int g_script_count;
/* Open-addressed id -> script index. Zero is empty, stored values are index+1.
 * With at most 16 scripts in 32 slots, callback lookup stays O(1) without
 * retaining or trusting the opaque V2 callback state. */
static uint8_t g_script_lookup[PLUGIN_LUA_LOOKUP_CAPACITY];

/* --------------------------------------------------------------- plumbing */

static struct LuaScript*
lua_upvalue_script(lua_State* L)
{
    return (struct LuaScript*)lua_touserdata(L, lua_upvalueindex(1));
}

static struct ToriRS_Api*
lua_current_api(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    if( !script || !script->cur_api )
        luaL_error(L, "plugin API used outside a callback");
    return script->cur_api;
}

static struct LuaScript*
lua_script_for_api(struct ToriRS_Api* api)
{
    char const* id;
    uint32_t hash = 2166136261u;
    assert(api);
    if( !api->core.plugin_id )
        return NULL;
    id = api->core.plugin_id(api);
    if( !id )
        return NULL;
    for( char const* at = id; *at; at++ )
    {
        hash ^= (unsigned char)*at;
        hash *= 16777619u;
    }
    for( int probe = 0; probe < PLUGIN_LUA_LOOKUP_CAPACITY; probe++ )
    {
        int const slot = (int)((hash + (uint32_t)probe) &
                               (PLUGIN_LUA_LOOKUP_CAPACITY - 1u));
        int const encoded = g_script_lookup[slot];
        if( encoded == 0 ) return NULL;
        if( strcmp(g_scripts[encoded - 1]->name, id) == 0 )
            return g_scripts[encoded - 1];
    }
    return NULL;
}

static void
lua_script_lookup_insert(int index)
{
    char const* id = g_scripts[index]->name;
    uint32_t hash = 2166136261u;
    assert(index >= 0 && index < PLUGIN_LUA_MAX_SCRIPTS);
    for( char const* at = id; *at; at++ )
    {
        hash ^= (unsigned char)*at;
        hash *= 16777619u;
    }
    for( int probe = 0; probe < PLUGIN_LUA_LOOKUP_CAPACITY; probe++ )
    {
        int const slot = (int)((hash + (uint32_t)probe) &
                               (PLUGIN_LUA_LOOKUP_CAPACITY - 1u));
        if( g_script_lookup[slot] == 0 )
        {
            g_script_lookup[slot] = (uint8_t)(index + 1);
            return;
        }
    }
    assert(!"Lua script lookup table unexpectedly full");
}

static void*
lua_script_alloc(void* userdata, void* pointer, size_t old_size, size_t new_size)
{
    struct LuaScript* script = userdata;
    size_t const was = pointer ? old_size : 0;

    if( new_size == 0 )
    {
        if( pointer )
        {
            assert(script->mem_used >= old_size);
            script->mem_used -= old_size;
        }
        free(pointer); /* torimem-bare: the lua_Alloc hook; the VM's blocks are Lua's, libc here */
        return NULL;
    }
    if( script->mem_used - was + new_size > script->memory_limit )
        return NULL;
    /* torimem-bare: the lua_Alloc hook -- a NULL is Lua's memory-limit error, not an abort */
    pointer = realloc(pointer, new_size);
    if( pointer )
    {
        script->mem_used = script->mem_used - was + new_size;
        if( script->mem_used > script->mem_peak )
            script->mem_peak = script->mem_used;
    }
    return pointer;
}

static size_t
lua_user_cap(struct LuaScript const* script)
{
    return script->mem_cap ? script->mem_cap : PLUGIN_LUA_MEM_CAP_BYTES;
}

static size_t
lua_hard_cap(struct LuaScript const* script)
{
    return lua_user_cap(script) + PLUGIN_LUA_INTERNAL_RESERVE_BYTES;
}

static int
lua_step_budget(struct LuaScript const* script)
{
    return script->step_budget > 0 ? script->step_budget : PLUGIN_LUA_STEP_BUDGET;
}

static void
lua_step_hook(lua_State* L, lua_Debug* debug)
{
    struct LuaScript* script = *(struct LuaScript**)lua_getextraspace(L);
    (void)debug;
    assert(script);
    /* Recorded before the error is raised: a sandbox.protect between here and
     * the callback's own pcall must not be able to swallow it. */
    script->budget_hit = true;
    luaL_error(L, "instruction budget exhausted (%d)", lua_step_budget(script));
}

static void
lua_arm_budget(struct LuaScript* script)
{
    script->budget_hit = false;
    lua_sethook(script->L, lua_step_hook, LUA_MASKCOUNT, lua_step_budget(script));
}

static void
lua_disarm_budget(struct LuaScript* script)
{
    lua_sethook(script->L, NULL, 0, 0);
}

int torirs_lua_hookcount_left(lua_State* L); /* plugin/lua_unity.c */

/* Read before lua_disarm_budget: the counter is the armed hook's. */
static void
lua_note_steps(struct LuaScript* script)
{
    int const budget = lua_step_budget(script);
    int const used = script->budget_hit ? budget : budget - torirs_lua_hookcount_left(script->L);
    char const* where = script->cur_where ? script->cur_where : "callback";
    script->cur_where = NULL;
    if( used <= script->step_peak )
        return;
    script->step_peak = used;
    script->step_peak_where = where;
    if( !script->step_half_logged && used > budget / 2 )
    {
        script->step_half_logged = true;
        if( getenv("TORIRS_PLUGIN_LOG") )
            TORIRS_REPORT("plugin: '%s' %s ran %d instructions, over half its budget of %d\n",
                script->name, where, used, budget);
        else
            TORIRS_LOG("plugin: '%s' %s ran %d instructions, over half its budget of %d\n",
                script->name, where, used, budget);
    }
}

static void lua_script_defer_disable(struct LuaScript* script, char const* message);
static bool lua_script_flush_disable(struct LuaScript* script, struct ToriRS_Api* api);

static bool
lua_callback_scope_push(struct LuaScript* script, struct ToriRS_Api* api)
{
    struct LuaCallbackScope* saved;
    if( script->callback_depth == 0 && script->mem_used > lua_user_cap(script) )
    {
        /* Event marshalling happens before Lua's protected handler call. User
         * allocations stop at 16 MiB; this full collection and 4 MiB reserve
         * guarantee bounded host-built event/context tables cannot hit the
         * script cap on that unprotected path. A script that retained earlier
         * event tables past the user cap is refused before another is built. */
        (void)lua_gc(script->L, LUA_GCCOLLECT);
        if( script->mem_used > lua_user_cap(script) )
        {
            lua_script_defer_disable(script, "retained Lua values exhausted the callback reserve");
            (void)lua_script_flush_disable(script, api);
            return false;
        }
    }
    if( script->callback_depth >= PLUGIN_LUA_CALLBACK_DEPTH_MAX )
        return false;
    saved = &script->callback_scopes[script->callback_depth++];
    saved->api = script->cur_api;
    saved->draw = script->cur_draw;
    saved->panel = script->cur_panel;
    saved->menu = script->cur_menu;
    saved->script_event = script->cur_script;
    saved->memory_limit = script->memory_limit;
    script->memory_limit = lua_hard_cap(script);
    script->cur_api = api;
    script->cur_draw = NULL;
    script->cur_panel = NULL;
    script->cur_menu = NULL;
    script->cur_script = NULL;
    return true;
}

static void
lua_callback_scope_pop(struct LuaScript* script)
{
    struct LuaCallbackScope const* saved;
    assert(script->callback_depth > 0);
    saved = &script->callback_scopes[--script->callback_depth];
    script->cur_api = saved->api;
    script->cur_draw = saved->draw;
    script->cur_panel = saved->panel;
    script->cur_menu = saved->menu;
    script->cur_script = saved->script_event;
    script->memory_limit = saved->memory_limit;
}

static int
lua_callback_pcall(struct LuaScript* script, int arguments, int results)
{
    bool const outermost = script->callback_depth == 1;
    int status;
    assert(script->callback_depth > 0);
    /* One budget covers the complete nested dispatch. A synchronous config
     * notification may enter Lua again, but it cannot reset the counter or
     * disarm the outer handler when it returns. */
    if( outermost ) lua_arm_budget(script);
    script->memory_limit = lua_user_cap(script);
    status = lua_pcall(script->L, arguments, results, 0);
    if( outermost )
    {
        lua_note_steps(script);
        lua_disarm_budget(script);
    }
    lua_callback_scope_pop(script);
    return status;
}

static void
lua_script_defer_disable(struct LuaScript* script, char const* message)
{
    assert(script);
    if( !script->pending_disable[0] )
        snprintf(script->pending_disable, sizeof(script->pending_disable), "%s",
            message ? message : "error");
}

static bool
lua_script_flush_disable(struct LuaScript* script, struct ToriRS_Api* api)
{
    char message[sizeof(script->pending_disable)];
    if( script->callback_depth != 0 || !script->pending_disable[0] ) return false;
    snprintf(message, sizeof(message), "%s", script->pending_disable);
    script->pending_disable[0] = '\0';
    TORIRS_ERR("plugin: Lua script '%s' disabled: %s\n", script->name, message);
    if( api && api->client && api->client->disable_self )
        api->client->disable_self(api, message);
    else if( script->plugin_index >= 0 )
    {
        PluginHost_SetError(script->host, script->plugin_index, message);
        PluginHost_SetEnabled(script->host, script->plugin_index, false);
    }
    return true;
}

static void
lua_script_fault(
    struct LuaScript* script,
    struct ToriRS_Api* api,
    char const* where,
    char const* error)
{
    char message[160];
    snprintf(message, sizeof(message), "%s: %s", where, error ? error : "error");
    lua_script_defer_disable(script, message);
    (void)lua_script_flush_disable(script, api);
}

static void
lua_register_functions(lua_State* L, struct LuaScript* script, struct LuaFn const* fns)
{
    lua_newtable(L);
    for( ; fns->name; fns++ )
    {
        lua_pushlightuserdata(L, script);
        lua_pushcclosure(L, fns->fn, 1);
        lua_setfield(L, -2, fns->name);
    }
}

/*
 * The test-only module installer. NULL in every ordinary build; set once, by
 * the quest driver, before any script compiles. See torirs_plugin_lua.h.
 */
static PluginLua_TestModulesFn g_test_modules;

void
PluginLua_SetTestModules(PluginLua_TestModulesFn installer)
{
    g_test_modules = installer;
}

void
PluginLua_PushModule(struct lua_State* L, void* script, struct LuaFn const* fns)
{
    assert(L);
    assert(script);
    assert(fns);
    lua_register_functions(L, (struct LuaScript*)script, fns);
}

void
PluginLua_AppendModule(struct lua_State* L, void* script, struct LuaFn const* fns)
{
    assert(L);
    assert(script);
    assert(fns);
    for( ; fns->name; fns++ )
    {
        lua_pushlightuserdata(L, script);
        lua_pushcclosure(L, fns->fn, 1);
        lua_setfield(L, -2, fns->name);
    }
}

/*
 * The quest driver's coroutine seam. Owner: core-scheduler
 * (docs/ARCHITECT.md). Nothing in an ordinary build can reach these -- the
 * driver is the only caller and it only registers under TORIRS_CONTENT_TEST.
 *
 * lua_State's LUA_EXTRASPACE (one pointer, 3rd/lua/luaconf.h) is what makes
 * PluginLua_ThreadResume able to find its owning struct LuaScript from just a
 * `lua_State* thread`: lua_newthread copies the MAIN thread's extraspace into
 * a fresh coroutine at creation (3rd/lua/lstate.c:280-284), so writing it once
 * on the coroutine right after lua_newthread is enough -- no registry lookup,
 * no new struct.
 *
 * The registry ref anchors the thread itself against GC; which lua_State the
 * ref lives in is remembered in g_thread_owner_state because
 * PluginLua_ThreadDestroy is handed only the ref, never the thread -- true to
 * the driver's own invariant (torirs_plugin_drive.c: "one client, one quest,
 * one coroutine").
 */
static lua_State* g_thread_owner_state;

static struct LuaScript*
lua_script_by_name(char const* name)
{
    uint32_t hash = 2166136261u;
    for( char const* at = name; *at; at++ )
    {
        hash ^= (unsigned char)*at;
        hash *= 16777619u;
    }
    for( int probe = 0; probe < PLUGIN_LUA_LOOKUP_CAPACITY; probe++ )
    {
        int const slot = (int)((hash + (uint32_t)probe) & (PLUGIN_LUA_LOOKUP_CAPACITY - 1u));
        int const encoded = g_script_lookup[slot];
        if( encoded == 0 ) return NULL;
        if( strcmp(g_scripts[encoded - 1]->name, name) == 0 )
            return g_scripts[encoded - 1];
    }
    return NULL;
}

struct lua_State*
PluginLua_ThreadCreate(
    char const* plugin_name,
    char const* chunk_name,
    char const* source,
    int source_len,
    int* out_registry_ref)
{
    /*
     * A quest test's own chunk (`source`) only ever returns a table -- it is
     * the caller (torirs_plugin_drive.c) that must go on to call `.run(t)`,
     * and that call has to happen INSIDE this same resume chain or a later
     * drive.await's lua_yield would cross a C boundary this thread never
     * resumed through. This tiny fixed bootstrap is what keeps the whole test,
     * load through every await, on the ONE coroutine the design calls for: it
     * is resumed once with (loader, arg) as its two arguments, where `loader`
     * is `source` compiled onto this same thread below and `arg` is the verb
     * table the caller pushes before the first PluginLua_ThreadResume.
     *
     * When `source` fails to compile, `loader` is the syntax-error STRING
     * luaL_loadbuffer left behind instead of a function; the guard below
     * raises it verbatim rather than the generic "attempt to call a string
     * value" a bare lua_resume would produce.
     */
    static char const* const BOOTSTRAP =
        "local loader, arg = ...\n"
        "if type(loader) ~= \"function\" then error(loader, 0) end\n"
        "local quest = loader()\n"
        "return quest.run(arg)\n";
    struct LuaScript* script;
    lua_State* co;

    assert(plugin_name);
    assert(chunk_name);
    assert(source);
    assert(source_len >= 0);
    assert(out_registry_ref);

    script = lua_script_by_name(plugin_name);
    assert(script);

    co = lua_newthread(script->L);
    *out_registry_ref = luaL_ref(script->L, LUA_REGISTRYINDEX);
    g_thread_owner_state = script->L;
    *(struct LuaScript**)lua_getextraspace(co) = script;

    if( luaL_loadstring(co, BOOTSTRAP) != LUA_OK )
        assert(0 && "PluginLua_ThreadCreate: quest_bootstrap must always compile");
    (void)luaL_loadbuffer(co, source, (size_t)source_len, chunk_name);
    return co;
}

/*
 * The Scripts tab's coroutine (torirs_plugin_drive.c, api.drive.play): the
 * same one-coroutine shape as PluginLua_ThreadCreate, for a test file AS IT
 * SITS IN THE TREE rather than run.py's wrapper of it.
 *
 * run.py embeds a test's source in a wrapper that runs the setup list, waits
 * for the login grant and drives a legs table (write_wrapper_script), and the
 * fixed BOOTSTRAP above calls that wrapper's `run`. A watched Play has no
 * wrapper file -- nothing is pre-generated, and the source is read again on
 * every Play -- so the wrapping is the driver's own Lua, QD.core_run_test
 * (quest_driver/core.lua), and this bootstrap hands it the test's compiled
 * chunk instead of calling the chunk's `run`. The chunk is compiled here, in
 * C, because the sandbox has no `load` (the base library's loaders are
 * removed below): Lua cannot turn the bytes into a function itself.
 *
 * Resumed once with (loader, t, options): `t` is QD_ROOT and `options` the
 * table the caller builds (the account, the test id, ...). A source that does
 * not compile leaves the syntax-error STRING as `loader`, raised verbatim.
 */
struct lua_State*
PluginLua_TestThreadCreate(
    char const* plugin_name,
    char const* chunk_name,
    char const* source,
    int source_len,
    int* out_registry_ref)
{
    static char const* const TEST_BOOTSTRAP =
        "local loader, t, options = ...\n"
        "if type(loader) ~= \"function\" then error(loader, 0) end\n"
        "return t.core_run_test(loader, options)\n";
    struct LuaScript* script;
    lua_State* co;

    assert(plugin_name);
    assert(chunk_name);
    assert(source);
    assert(source_len >= 0);
    assert(out_registry_ref);

    script = lua_script_by_name(plugin_name);
    assert(script);

    co = lua_newthread(script->L);
    *out_registry_ref = luaL_ref(script->L, LUA_REGISTRYINDEX);
    g_thread_owner_state = script->L;
    *(struct LuaScript**)lua_getextraspace(co) = script;

    if( luaL_loadstring(co, TEST_BOOTSTRAP) != LUA_OK )
        assert(0 && "PluginLua_TestThreadCreate: test_bootstrap must always compile");
    (void)luaL_loadbuffer(co, source, (size_t)source_len, chunk_name);
    return co;
}

int
PluginLua_ThreadResume(
    struct lua_State* thread,
    int argument_count,
    int* out_result_count,
    char* error,
    int error_cap)
{
    struct LuaScript* script;
    int status;
    int nresults = 0;

    assert(thread);
    assert(argument_count >= 0);
    assert(out_result_count);
    assert(error);
    assert(error_cap > 0);

    script = *(struct LuaScript**)lua_getextraspace(thread);
    assert(script);

    /* lua_newthread copies the parent's hook only at creation
     * (3rd/lua/lstate.c:280-284): a coroutine that sat through several
     * frames of other Lua activity between resumes is running with whatever
     * hook happened to exist back then, not this one. Re-arming here, on the
     * COROUTINE's own state, every resume, is what makes a busy-loop test
     * chunk with no await die instead of running forever. */
    script->budget_hit = false;
    lua_sethook(thread, lua_step_hook, LUA_MASKCOUNT, lua_step_budget(script));
    status = lua_resume(thread, script->L, argument_count, &nresults);
    lua_sethook(thread, NULL, 0, 0);

    error[0] = '\0';
    if( status == LUA_OK || status == LUA_YIELD )
    {
        *out_result_count = nresults;
        return status;
    }

    *out_result_count = 0;
    {
        char const* message = lua_tostring(thread, -1);
        snprintf(error, (size_t)error_cap, "%s", message ? message : "error");
    }
    lua_pop(thread, 1);
    /* Fault routing per docs/QUEST_DRIVER_PLAN.md 5.1: an erroring coroutine
     * disables the quest-driver plugin exactly the way any other handler
     * error would, through the SAME path lua_call_end already uses. */
    lua_script_fault(script, script->cur_api, "quest_script", error);
    return status;
}

void
PluginLua_ThreadDestroy(int registry_ref)
{
    assert(g_thread_owner_state);
    luaL_unref(g_thread_owner_state, LUA_REGISTRYINDEX, registry_ref);
}

static void
lua_raw_getfield(lua_State* L, int index, char const* key)
{
    index = lua_absindex(L, index);
    lua_pushstring(L, key);
    (void)lua_rawget(L, index);
}

static void
lua_push_rect(lua_State* L, struct ToriRS_Rect rect)
{
    lua_createtable(L, 0, 6);
#define RECT_FIELD(name, value)                                                          \
    do                                                                                   \
    {                                                                                    \
        lua_pushinteger(L, (value));                                                     \
        lua_setfield(L, -2, (name));                                                     \
    } while( 0 )
    RECT_FIELD("x", rect.x);
    RECT_FIELD("y", rect.y);
    RECT_FIELD("width", rect.width);
    RECT_FIELD("height", rect.height);
    RECT_FIELD("w", rect.width);
    RECT_FIELD("h", rect.height);
#undef RECT_FIELD
}

static int
lua_table_int(lua_State* L, int index, char const* key, int fallback)
{
    int out;
    index = lua_absindex(L, index);
    lua_raw_getfield(L, index, key);
    out = lua_isnumber(L, -1) ? (int)lua_tointeger(L, -1) : fallback;
    lua_pop(L, 1);
    return out;
}

static bool
lua_table_bool(lua_State* L, int index, char const* key, bool fallback)
{
    bool out;
    index = lua_absindex(L, index);
    lua_raw_getfield(L, index, key);
    out = lua_isboolean(L, -1) ? lua_toboolean(L, -1) != 0 : fallback;
    lua_pop(L, 1);
    return out;
}

static char const*
lua_table_string(lua_State* L, int index, char const* key)
{
    char const* out;
    index = lua_absindex(L, index);
    lua_raw_getfield(L, index, key);
    out = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : NULL;
    lua_pop(L, 1);
    return out;
}

static bool
lua_string_fits(char const* text, size_t capacity)
{
    return !text || strlen(text) < capacity;
}

static bool
lua_config_key_valid(char const* key)
{
    assert(key);
    if( !key[0] ) return false;
    for( ; *key; key++ )
        if( (*key < 'a' || *key > 'z') && (*key < '0' || *key > '9') && *key != '_' )
            return false;
    return true;
}

static struct ToriRS_Rect
lua_check_rect(lua_State* L, int index)
{
    struct ToriRS_Rect out;
    luaL_checktype(L, index, LUA_TTABLE);
    out.x = lua_table_int(L, index, "x", 0);
    out.y = lua_table_int(L, index, "y", 0);
    out.width = lua_table_int(L, index, "width", lua_table_int(L, index, "w", 0));
    out.height = lua_table_int(L, index, "height", lua_table_int(L, index, "h", 0));
    return out;
}

static uint32_t
lua_color_arg(lua_State* L, int index)
{
    if( lua_isinteger(L, index) )
        return (uint32_t)lua_tointeger(L, index);
    char const* text = luaL_checkstring(L, index);
    unsigned value;
    if( text[0] == '#' && strlen(text) == 7 && sscanf(text + 1, "%x", &value) == 1 )
        return (uint32_t)value;
    return (uint32_t)luaL_error(L, "colour must be 0xRRGGBB or '#RRGGBB'");
}

static char const*
lua_result_name(enum ToriRS_Result result)
{
    static char const* const NAMES[] = {
        "ok", "not_found", "pending", "unsupported", "conflict", "budget", "invalid", "error"
    };
    return result >= TORIRS_RESULT_OK && result <= TORIRS_RESULT_ERROR ? NAMES[result] : "error";
}

static char const*
lua_asset_state_name(enum ToriRS_AssetState state)
{
    static char const* const NAMES[] = {
        "pending", "ready", "missing", "invalid", "budget", "error"
    };
    return state >= TORIRS_ASSET_PENDING && state <= TORIRS_ASSET_ERROR ? NAMES[state] : "error";
}

static void
lua_push_result(lua_State* L, enum ToriRS_Result result)
{
    lua_pushboolean(L, result == TORIRS_RESULT_OK);
    lua_pushstring(L, lua_result_name(result));
}

static int
lua_enum_integer(lua_State* L, int index, int minimum, int maximum, char const* what)
{
    int const value = (int)luaL_checkinteger(L, index);
    if( value < minimum || value > maximum )
        return luaL_error(L, "%s must be between %d and %d", what, minimum, maximum);
    return value;
}

static struct ToriRS_ImageRef lua_image_arg(lua_State* L, int index)
{
    struct ToriRS_ImageRef ref = { (int)luaL_checkinteger(L, index) };
    return ref;
}
static struct ToriRS_ModelRef lua_model_arg(lua_State* L, int index)
{
    struct ToriRS_ModelRef ref = { (int)luaL_checkinteger(L, index) };
    return ref;
}
static struct ToriRS_MeshRef lua_mesh_arg(lua_State* L, int index)
{
    struct ToriRS_MeshRef ref = { (int)luaL_checkinteger(L, index) };
    return ref;
}
static struct ToriRS_SceneInstanceRef lua_instance_arg(lua_State* L, int index)
{
    struct ToriRS_SceneInstanceRef ref = { (int)luaL_checkinteger(L, index) };
    return ref;
}


/* ------------------------------------------------------ snapshot -> table */

static void
lua_push_player(lua_State* L, struct ToriRS_PlayerSnapshot const* player)
{
    lua_createtable(L, 0, 17);
#define FIELD(name, value)                                                               \
    do { lua_pushinteger(L, (lua_Integer)(value)); lua_setfield(L, -2, (name)); } while( 0 )
    FIELD("true_x", player->true_x); FIELD("true_z", player->true_z);
    FIELD("level", player->level); FIELD("fine_x", player->fine_x);
    FIELD("fine_z", player->fine_z); FIELD("dest_x", player->dest_x);
    FIELD("dest_z", player->dest_z); FIELD("flag_x", player->flag_x);
    FIELD("flag_z", player->flag_z); FIELD("server_pid", player->server_pid);
    FIELD("element_id", player->element_id); FIELD("combat_level", player->combat_level);
    FIELD("orientation", player->orientation); FIELD("anim_id", player->anim_id);
    FIELD("interacting", player->interacting); FIELD("gender", player->gender);
#undef FIELD
    lua_pushstring(L, player->name); lua_setfield(L, -2, "name");
}

static void
lua_push_npc(lua_State* L, struct ToriRS_NpcSnapshot const* npc)
{
    lua_createtable(L, 0, 18);
#define FIELD(name, value)                                                               \
    do { lua_pushinteger(L, (lua_Integer)(value)); lua_setfield(L, -2, (name)); } while( 0 )
    FIELD("server_slot", npc->server_slot); FIELD("npc_id", npc->npc_id);
    FIELD("base_npc_id", npc->base_npc_id); FIELD("combat_level", npc->combat_level);
    FIELD("size", npc->size); FIELD("true_x", npc->true_x); FIELD("true_z", npc->true_z);
    FIELD("level", npc->level); FIELD("fine_x", npc->fine_x); FIELD("fine_z", npc->fine_z);
    FIELD("element_id", npc->element_id); FIELD("visible_ops", npc->visible_ops);
    FIELD("health_ratio", npc->health_ratio); FIELD("health_scale", npc->health_scale);
    FIELD("orientation", npc->orientation); FIELD("anim_id", npc->anim_id);
    FIELD("interacting", npc->interacting);
#undef FIELD
    lua_pushstring(L, npc->name); lua_setfield(L, -2, "name");
}

static void
lua_push_obj(lua_State* L, struct ToriRS_GroundItemSnapshot const* item)
{
    lua_createtable(L, 0, 9);
#define FIELD(name, value)                                                               \
    do { lua_pushinteger(L, (lua_Integer)(value)); lua_setfield(L, -2, (name)); } while( 0 )
    FIELD("obj_id", item->obj_id); FIELD("count", item->count); FIELD("cost", item->cost);
    FIELD("tile_x", item->tile_x); FIELD("tile_z", item->tile_z); FIELD("level", item->level);
    FIELD("element_id", item->element_id);
    FIELD("value", (int64_t)item->cost * (int64_t)item->count);
#undef FIELD
    lua_pushstring(L, item->name); lua_setfield(L, -2, "name");
}

static void
lua_push_loc(lua_State* L, struct ToriRS_ScenerySnapshot const* loc)
{
    lua_createtable(L, 0, 13);
#define FIELD(name, value)                                                               \
    do { lua_pushinteger(L, (lua_Integer)(value)); lua_setfield(L, -2, (name)); } while( 0 )
    FIELD("loc_id", loc->loc_id); FIELD("tile_x", loc->tile_x); FIELD("tile_z", loc->tile_z);
    FIELD("level", loc->level); FIELD("size_x", loc->size_x); FIELD("size_z", loc->size_z);
    FIELD("shape", loc->shape); FIELD("angle", loc->angle); FIELD("element_id", loc->element_id);
    FIELD("visible_ops", loc->visible_ops);
#undef FIELD
    lua_pushboolean(L, loc->interactive != 0); lua_setfield(L, -2, "interactive");
    lua_pushstring(L, loc->name); lua_setfield(L, -2, "name");
}

/* --------------------------------------------------------------- api.core */

static int lua_core_log(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    struct ToriRS_Api* api = lua_current_api(L);
    char message[512];
    size_t used = 0;
    message[0] = '\0';
    for( int i = 1; i <= lua_gettop(L) && used + 2 < sizeof(message); i++ )
    {
        size_t length;
        char const* text = luaL_tolstring(L, i, &length);
        int const wrote = snprintf(message + used, sizeof(message) - used, "%s%.*s",
            i == 1 ? "" : " ", (int)length, text);
        lua_pop(L, 1);
        if( wrote < 0 ) break;
        used += (size_t)wrote < sizeof(message) - used ? (size_t)wrote : sizeof(message) - used - 1;
    }
    (void)script;
    api->core.log(api, "%s", message);
    return 0;
}
static int lua_core_notify(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); a->core.notify(a,luaL_checkstring(L,1)); return 0; }
static int lua_core_screen(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); lua_pushinteger(L,a->core.screen(a)); return 1; }
static int lua_core_frame_ms(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); lua_pushinteger(L,(lua_Integer)a->core.frame_ms(a)); return 1; }
static int lua_core_frame_work_us(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); lua_pushinteger(L,(lua_Integer)a->core.frame_work_us(a)); return 1; }
static int lua_core_lane(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L); struct ToriRS_LaneInfo lane;
    if( !a->core.lane(a,&lane) ) { lua_pushnil(L); return 1; }
    lua_createtable(L,0,3);
    lua_pushinteger(L,lane.game); lua_setfield(L,-2,"game");
    lua_pushinteger(L,lane.epoch); lua_setfield(L,-2,"epoch");
    lua_pushinteger(L,lane.revision); lua_setfield(L,-2,"revision");
    return 1;
}
static int lua_core_capability(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); lua_pushboolean(L,a->core.capability(a,luaL_checkstring(L,1))); return 1; }
static int lua_core_plugin_id(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); lua_pushstring(L,a->core.plugin_id(a)); return 1; }

/* ------------------------------------------------------------- api.config */

static struct ToriRS_ConfigItem const*
lua_config_item(struct LuaScript const* script, char const* key)
{
    for( int i = 0; i < script->config_count; i++ )
        if( strcmp(script->config[i].key, key) == 0 ) return &script->config[i];
    return NULL;
}

static int lua_config_has(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); lua_pushboolean(L,a->config.has(a,luaL_checkstring(L,1))); return 1; }
static int lua_config_get_bool(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); bool v; if(!a->config.get_bool(a,luaL_checkstring(L,1),&v)){lua_pushnil(L);return 1;} lua_pushboolean(L,v);return 1; }
static int lua_config_get_int(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); int v; if(!a->config.get_int(a,luaL_checkstring(L,1),&v)){lua_pushnil(L);return 1;} lua_pushinteger(L,v);return 1; }
static int lua_config_get_color(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); uint32_t v; if(!a->config.get_color(a,luaL_checkstring(L,1),&v)){lua_pushnil(L);return 1;} lua_pushinteger(L,v);return 1; }
static int lua_config_get_string(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); char const* v; if(!a->config.get_string(a,luaL_checkstring(L,1),&v)){lua_pushnil(L);return 1;} lua_pushstring(L,v);return 1; }
static int lua_config_set(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L); char value[TORIRS_PLUGIN_CONFIG_VALUE_MAX];
    if( lua_isboolean(L,2) ) snprintf(value,sizeof(value),"%d",lua_toboolean(L,2)?1:0);
    else
    {
        /* Refuse a value the store cannot hold instead of truncating it: a
         * cut list of ids validates as a shorter list and stores a wrong
         * entry silently. The caller sees INVALID and keeps the old value. */
        size_t n=0; char const* text=luaL_tolstring(L,2,&n);
        if( n>=sizeof(value) ) { lua_pop(L,1); lua_push_result(L,TORIRS_RESULT_INVALID); return 2; }
        memcpy(value,text,n+1); lua_pop(L,1);
    }
    lua_push_result(L,a->config.set(a,luaL_checkstring(L,1),value)); return 2;
}

static int
lua_config_index(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    struct ToriRS_Api* api = script->cur_api;
    char const* key = luaL_checkstring(L, 2);
    struct ToriRS_ConfigItem const* item = lua_config_item(script, key);
    if( !api ) return luaL_error(L, "plugin config used outside a callback");
    if( !item ) { lua_pushnil(L); return 1; }
    switch( item->type )
    {
    case TORIRS_CONFIG_BOOL: { bool v; if(api->config.get_bool(api,key,&v)){lua_pushboolean(L,v);return 1;} break; }
    case TORIRS_CONFIG_INT: { int v; if(api->config.get_int(api,key,&v)){lua_pushinteger(L,v);return 1;} break; }
    case TORIRS_CONFIG_COLOR: { uint32_t v; if(api->config.get_color(api,key,&v)){lua_pushinteger(L,v);return 1;} break; }
    default: { char const* v; if(api->config.get_string(api,key,&v)){lua_pushstring(L,v);return 1;} break; }
    }
    lua_pushnil(L); return 1;
}

static int lua_config_newindex(lua_State* L)
{
    (void)lua_upvalue_script(L);
    return luaL_error(L,"configuration is read-only; call api.config.set(key, value)");
}

/* -------------------------------------------------------------- api.world */

static int lua_world_local_player(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); struct ToriRS_PlayerSnapshot v; if(!a->world.local_player(a,&v)){lua_pushnil(L);return 1;} lua_push_player(L,&v);return 1; }
static int lua_world_scene_origin(lua_State* L)
{
    struct ToriRS_Api* api=lua_current_api(L);
    int x,z;
    if( !api->world.scene_origin(api,&x,&z) ) { lua_pushnil(L);return 1; }
    lua_pushinteger(L,x);lua_pushinteger(L,z);return 2;
}
static int lua_world_instance_zone(lua_State* L)
{
    struct ToriRS_Api* api = lua_current_api(L);
    struct ToriRS_InstanceZone zone;
    if( !api->world.instance_zone(api, (int)luaL_checkinteger(L, 1), (int)luaL_checkinteger(L, 2),
            (int)luaL_checkinteger(L, 3), &zone) ) { lua_pushnil(L); return 1; }
    lua_pushinteger(L, zone.template_tile_x); lua_pushinteger(L, zone.template_tile_z);
    lua_pushinteger(L, zone.template_level); lua_pushinteger(L, zone.rotation); return 4;
}
static int lua_world_npc_next(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); struct ToriRS_NpcSnapshot v; int n=a->world.npc_next(a,(int)luaL_optinteger(L,1,-1),&v); if(n<0){lua_pushnil(L);return 1;} lua_pushinteger(L,n);lua_push_npc(L,&v);return 2; }
static int lua_world_npc_by_slot(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); struct ToriRS_NpcSnapshot v; if(!a->world.npc_by_slot(a,(int)luaL_checkinteger(L,1),&v)){lua_pushnil(L);return 1;}lua_push_npc(L,&v);return 1; }
static int lua_world_player_next(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); struct ToriRS_PlayerSnapshot v; int n=a->world.player_next(a,(int)luaL_optinteger(L,1,-1),&v);if(n<0){lua_pushnil(L);return 1;}lua_pushinteger(L,n);lua_push_player(L,&v);return 2; }
static int lua_world_item_next(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); struct ToriRS_GroundItemSnapshot v; int n=a->world.item_next(a,(int)luaL_optinteger(L,1,-1),&v);if(n<0){lua_pushnil(L);return 1;}lua_pushinteger(L,n);lua_push_obj(L,&v);return 2; }
static int lua_world_loc_anim_next(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); struct ToriRS_LocAnimSnapshot v; int n=a->world.loc_anim_next(a,(int)luaL_optinteger(L,1,-1),&v);if(n<0){lua_pushnil(L);return 1;}lua_pushinteger(L,n);lua_createtable(L,0,6);lua_pushinteger(L,v.tile_x);lua_setfield(L,-2,"x");lua_pushinteger(L,v.tile_z);lua_setfield(L,-2,"z");lua_pushinteger(L,v.level);lua_setfield(L,-2,"level");lua_pushinteger(L,v.shape);lua_setfield(L,-2,"shape");lua_pushinteger(L,v.seq_id);lua_setfield(L,-2,"seq_id");lua_pushinteger(L,v.cycle);lua_setfield(L,-2,"cycle");return 2; }
static int lua_world_scenery_next(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); struct ToriRS_ScenerySnapshot v; int n=a->world.scenery_next(a,(int)luaL_optinteger(L,1,-1),&v);if(n<0){lua_pushnil(L);return 1;}lua_pushinteger(L,n);lua_push_loc(L,&v);return 2; }

/* -------------------------------------------------------------- api.input */

static int lua_input_key_held(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L); int key=lua_type(L,1)==LUA_TSTRING?PluginLua_KeyCodeFromName(lua_tostring(L,1)):(int)luaL_checkinteger(L,1);lua_pushboolean(L,key>=0&&a->input.key_held(a,key));return 1; }
static int lua_input_pointer(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);int x,y;if(!a->input.pointer(a,&x,&y)){lua_pushnil(L);return 1;}lua_pushinteger(L,x);lua_pushinteger(L,y);return 2; }
static int lua_input_hover_tile(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);int x,z,l;if(!a->input.hover_tile(a,&x,&z,&l)){lua_pushnil(L);return 1;}lua_pushinteger(L,x);lua_pushinteger(L,z);lua_pushinteger(L,l);return 3; }
static int lua_input_hover_entity(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_HoverTarget v;
    if(!a->input.hover_entity(a,&v)){lua_pushnil(L);return 1;}lua_createtable(L,0,5);
#define F(k,x) lua_pushinteger(L,(x));lua_setfield(L,-2,(k))
    F("kind",v.kind);F("element_id",v.element_id);F("tile_x",v.tile_x);F("tile_z",v.tile_z);F("level",v.level);
#undef F
    return 1;
}
static int lua_input_text_input(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->input.text_input(a,lua_toboolean(L,1)!=0);return 0; }
static int lua_input_chat_focus(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->input.chat_focus(a,lua_toboolean(L,1)!=0);return 0; }

/* Scoped native script access; no VM pointer or stack array is exposed. */
#define LUA_SCRIPT_REF_MT "torirs.script_callback"
static struct ToriRS_ScriptRef lua_script_ref(lua_State* L)
{ return *(struct ToriRS_ScriptRef*)luaL_checkudata(L,1,LUA_SCRIPT_REF_MT); }
static size_t lua_script_index(lua_State* L)
{
    lua_Integer index=luaL_checkinteger(L,2);
    if( index<0 || (uint64_t)index>SIZE_MAX ) luaL_argerror(L,2,"stack index is out of range");
    return (size_t)index;
}
static int lua_scripts_available(lua_State* L)
{
    struct ToriRS_ScriptApi* a=&lua_current_api(L)->scripts;
    lua_pushboolean(L,a->available(a->context));return 1;
}
static int lua_scripts_invalidate(lua_State* L)
{
    struct ToriRS_ScriptApi* a=&lua_current_api(L)->scripts;
    enum ToriRS_ContractResult result=a->invalidate(a->context,luaL_checkstring(L,1));
    lua_pushboolean(L,result==TORIRS_CONTRACT_OK);return 1;
}
static int lua_scripts_counts(lua_State* L)
{
    struct ToriRS_ScriptApi* a=&lua_current_api(L)->scripts;size_t ints=0,strings=0;
    if( a->counts(a->context,lua_script_ref(L),&ints,&strings)!=TORIRS_CONTRACT_OK )
        return luaL_error(L,"script callback is no longer active");
    lua_pushinteger(L,(lua_Integer)ints);lua_pushinteger(L,(lua_Integer)strings);return 2;
}
static int lua_scripts_get_int(lua_State* L)
{
    struct ToriRS_ScriptApi* a=&lua_current_api(L)->scripts;int32_t value;
    if( a->get_int(a->context,lua_script_ref(L),lua_script_index(L),&value)!=TORIRS_CONTRACT_OK )
        return luaL_error(L,"script integer is unavailable or callback has ended");
    lua_pushinteger(L,value);return 1;
}
static int lua_scripts_set_int(lua_State* L)
{
    struct ToriRS_ScriptApi* a=&lua_current_api(L)->scripts;
    lua_Integer value=luaL_checkinteger(L,3);
    if( value<INT32_MIN || value>INT32_MAX ) return luaL_argerror(L,3,"integer out of range");
    enum ToriRS_ContractResult result=a->set_int(a->context,lua_script_ref(L),lua_script_index(L),(int32_t)value);
    if( result!=TORIRS_CONTRACT_OK ) return luaL_error(L,"script integer write refused (%d)",result);
    lua_pushboolean(L,1);return 1;
}
static int lua_scripts_get_string(lua_State* L)
{
    struct ToriRS_ScriptApi* a=&lua_current_api(L)->scripts;
    struct ToriRS_ScriptRef ref=lua_script_ref(L);size_t index=lua_script_index(L),required=0;
    enum ToriRS_ContractResult result=a->get_string(a->context,ref,index,NULL,0,&required);
    if( result!=TORIRS_CONTRACT_BUDGET_EXCEEDED || !required )
        return luaL_error(L,"script string is unavailable or callback has ended");
    luaL_Buffer buffer;char* out=luaL_buffinitsize(L,&buffer,required);
    if( a->get_string(a->context,ref,index,out,required,&required)!=TORIRS_CONTRACT_OK )
        return luaL_error(L,"script string changed while reading");
    luaL_pushresultsize(&buffer,required-1);return 1;
}
static int lua_scripts_set_string(lua_State* L)
{
    struct ToriRS_ScriptApi* a=&lua_current_api(L)->scripts;size_t length;
    char const* value=luaL_checklstring(L,3,&length);
    if( strlen(value)!=length || length>16384 ) return luaL_argerror(L,3,"invalid callback string");
    enum ToriRS_ContractResult result=a->set_string(a->context,lua_script_ref(L),lua_script_index(L),value);
    if( result!=TORIRS_CONTRACT_OK ) return luaL_error(L,"script string write refused (%d)",result);
    lua_pushboolean(L,1);return 1;
}
/* scripts.watch(script_id, on) -> true | false, reason: raise on_script_pre /
 * on_script_post for that clientscript id (on = true) or stop (false). */
static int lua_scripts_watch(lua_State* L)
{
    static char const* const names[] = {"ok","unavailable","stale_reference","wrong_context",
        "invalid_argument","unsupported_layout","native_blocked","pending","budget_exceeded","failed"};
    struct ToriRS_ScriptApi* a=&lua_current_api(L)->scripts;
    lua_Integer id=luaL_checkinteger(L,1);
    bool on;
    enum ToriRS_ContractResult result;
    luaL_checktype(L,2,LUA_TBOOLEAN);
    on=lua_toboolean(L,2)!=0;
    if( id<INT32_MIN || id>INT32_MAX ) return luaL_argerror(L,1,"script id is out of range");
    result=a->watch(a->context,(int32_t)id,on);
    if( result!=TORIRS_CONTRACT_OK )
    {
        lua_pushboolean(L,0);
        lua_pushstring(L,result>=0&&result<=TORIRS_CONTRACT_FAILED?names[result]:"failed");
        return 2;
    }
    lua_pushboolean(L,1);return 1;
}
/* scripts.run(script_id, ...) -> ints, strings | nil, reason. Each further
 * argument is an integer (an int argument) or a string (a string argument). */
static int lua_scripts_run(lua_State* L)
{
    static char const* const names[] = {"ok","unavailable","stale_reference","wrong_context",
        "invalid_argument","unsupported_layout","native_blocked","pending","budget_exceeded","failed"};
    struct ToriRS_ScriptApi* a=&lua_current_api(L)->scripts;
    struct ToriRS_ScriptArg args[TORIRS_SCRIPT_RUN_ARGS_MAX];
    struct ToriRS_ScriptResult* out;
    lua_Integer id=luaL_checkinteger(L,1);
    int count=lua_gettop(L)-1;
    if( id<0 || id>INT32_MAX ) return luaL_argerror(L,1,"script id is out of range");
    if( count>TORIRS_SCRIPT_RUN_ARGS_MAX ) return luaL_error(L,"scripts.run takes at most %d arguments",TORIRS_SCRIPT_RUN_ARGS_MAX);
    for( int i=0;i<count;i++ )
    {
        int at=i+2;
        memset(&args[i],0,sizeof(args[i]));
        if( lua_type(L,at)==LUA_TSTRING )
        {
            size_t length;
            args[i].is_string=true;
            args[i].string_value=lua_tolstring(L,at,&length);
            if( strlen(args[i].string_value)!=length ) return luaL_argerror(L,at,"string argument holds a NUL");
        }
        else if( lua_isinteger(L,at) )
        {
            lua_Integer v=lua_tointeger(L,at);
            if( v<INT32_MIN || v>INT32_MAX ) return luaL_argerror(L,at,"integer argument out of range");
            args[i].int_value=(int32_t)v;
        }
        else return luaL_argerror(L,at,"script arguments are integers or strings");
    }
    /* ~8 KB: Lua-owned scratch rather than C stack, collected with the call. */
    out=lua_newuserdatauv(L,sizeof(*out),0);
    enum ToriRS_ContractResult result=a->run(a->context,(int32_t)id,args,(size_t)count,out);
    if( result!=TORIRS_CONTRACT_OK )
    {
        lua_pushnil(L);
        lua_pushstring(L,result>=0&&result<=TORIRS_CONTRACT_FAILED?names[result]:"failed");
        return 2;
    }
    lua_createtable(L,(int)out->int_count,0);
    for( size_t i=0;i<out->int_count;i++ ){lua_pushinteger(L,out->ints[i]);lua_rawseti(L,-2,(lua_Integer)i+1);}
    lua_createtable(L,(int)out->string_count,0);
    for( size_t i=0;i<out->string_count;i++ ){lua_pushstring(L,out->strings[i]);lua_rawseti(L,-2,(lua_Integer)i+1);}
    return 2;
}

/* ---------------------------------------------------------------- api.ui */

#define LUA_WIDGET_MT "torirs.widget"
static struct ToriRS_WidgetRef lua_widget_arg(lua_State* L)
{ return *(struct ToriRS_WidgetRef*)luaL_checkudata(L, 1, LUA_WIDGET_MT); }
static void lua_push_widget(lua_State* L, struct ToriRS_WidgetRef ref)
{
    struct ToriRS_WidgetRef* value = lua_newuserdatauv(L, sizeof(*value), 0);
    *value = ref;
    luaL_setmetatable(L, LUA_WIDGET_MT);
}
static int lua_widget_result(lua_State* L, enum ToriRS_ContractResult result)
{
    static char const* const names[] = {"ok","unavailable","stale_reference","wrong_context",
        "invalid_argument","unsupported_layout","native_blocked","pending","budget_exceeded","failed"};
    lua_pushboolean(L, result == TORIRS_CONTRACT_OK);
    lua_pushstring(L, result >= 0 && result <= TORIRS_CONTRACT_FAILED ? names[result] : "failed");
    return 2;
}
static int lua_widget_find(lua_State* L)
{
    struct ToriRS_WidgetApi* ui = &lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref;
    enum ToriRS_ContractResult result = ui->find(ui->context, luaL_checkstring(L, 1), &ref);
    if( result != TORIRS_CONTRACT_OK ) { lua_pushnil(L); return 1; }
    lua_push_widget(L, ref); return 1;
}
static int lua_widget_get(lua_State* L)
{
    struct ToriRS_WidgetApi* ui = &lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref;
    lua_Integer id = luaL_checkinteger(L, 1);
    if( id < 0 || id > INT32_MAX ) return luaL_argerror(L, 1, "component id out of range");
    enum ToriRS_ContractResult result = ui->get_widget(ui->context, (int32_t)id, &ref);
    if( result != TORIRS_CONTRACT_OK ) { lua_pushnil(L); return 1; }
    lua_push_widget(L, ref); return 1;
}
static int lua_widget_box(lua_State* L, bool local)
{
    struct ToriRS_WidgetApi* ui = &lua_current_api(L)->widgets;
    struct ToriRS_WidgetBounds box;
    enum ToriRS_ContractResult result = local ? ui->position(ui->context, lua_widget_arg(L), &box)
        : ui->bounds(ui->context, lua_widget_arg(L), &box);
    if( result != TORIRS_CONTRACT_OK ) { lua_pushnil(L); return 1; }
    lua_createtable(L, 0, 4);
    lua_pushinteger(L,box.x);lua_setfield(L,-2,"x");
    lua_pushinteger(L,box.y);lua_setfield(L,-2,"y");
    lua_pushinteger(L,box.width);lua_setfield(L,-2,"width");
    lua_pushinteger(L,box.height);lua_setfield(L,-2,"height");
    return 1;
}
/*
 * The bit names behind ToriRS_WidgetState::facets, in one table so that the
 * two places Lua meets them -- the booleans on a state result and the
 * constants under `api.widgets.facet` -- cannot come to differ. A plugin that
 * reads `st.facet.given` and one that masks `st.facets` against
 * `api.widgets.facet.GIVEN` are then asking the same question.
 */
static struct { char const* name; uint32_t bit; } const LUA_WIDGET_FACETS[] = {
    {"given", TORIRS_WIDGET_FACET_GIVEN},
    {"selected", TORIRS_WIDGET_FACET_SELECTED},
    {"flashing", TORIRS_WIDGET_FACET_FLASHING},
    {"drawn", TORIRS_WIDGET_FACET_DRAWN},
    {"oriented", TORIRS_WIDGET_FACET_ORIENTED},
    {"walkable", TORIRS_WIDGET_FACET_WALKABLE},
    {"active", TORIRS_WIDGET_FACET_ACTIVE},
    {"hidden_by_cutscene", TORIRS_WIDGET_FACET_HIDDEN_BY_CUTSCENE},
};

/*
 * The TORIRS_DISPLAY_* setting numbers api.client.display_get takes, by name,
 * and what each TORIRS_RENDERER_* is called -- constants under `api.client`,
 * like the facet bits, so a plugin can name the renderer drawing without
 * spelling a setting number or a label only the C header knows.
 */
static struct { char const* name; int setting; } const LUA_DISPLAY_SETTINGS[] = {
    {"ui_scale", TORIRS_DISPLAY_UI_SCALE},
    {"ui_scale_filter", TORIRS_DISPLAY_UI_SCALE_FILTER},
    {"stretch_mode", TORIRS_DISPLAY_STRETCH_MODE},
    {"max_pixel_height", TORIRS_DISPLAY_MAX_PIXEL_HEIGHT},
    {"frame_filter", TORIRS_DISPLAY_FRAME_FILTER},
    {"max_pixel_width", TORIRS_DISPLAY_MAX_PIXEL_WIDTH},
    {"high_dpi", TORIRS_DISPLAY_HIGH_DPI},
    {"worker_thread", TORIRS_DISPLAY_WORKER_THREAD},
    {"effective_ui_scale", TORIRS_DISPLAY_EFFECTIVE_UI_SCALE},
    {"layout_width", TORIRS_DISPLAY_LAYOUT_WIDTH},
    {"layout_height", TORIRS_DISPLAY_LAYOUT_HEIGHT},
    {"render_width", TORIRS_DISPLAY_RENDER_WIDTH},
    {"render_height", TORIRS_DISPLAY_RENDER_HEIGHT},
    {"output_width", TORIRS_DISPLAY_OUTPUT_WIDTH},
    {"output_height", TORIRS_DISPLAY_OUTPUT_HEIGHT},
    {"scale_adjusted", TORIRS_DISPLAY_SCALE_ADJUSTED},
    {"density", TORIRS_DISPLAY_DENSITY},
    {"high_dpi_in_force", TORIRS_DISPLAY_HIGH_DPI_IN_FORCE},
    {"window_fixed", TORIRS_DISPLAY_WINDOW_FIXED},
    {"renderer", TORIRS_DISPLAY_RENDERER},
    {"renderer_active", TORIRS_DISPLAY_RENDERER_ACTIVE},
    {"renderers_available", TORIRS_DISPLAY_RENDERERS_AVAILABLE},
    {"renderer_refused", TORIRS_DISPLAY_RENDERER_REFUSED},
    {"dual_core", TORIRS_DISPLAY_DUAL_CORE},
    {"renderer_default", TORIRS_DISPLAY_RENDERER_DEFAULT},
};
_Static_assert(sizeof(LUA_DISPLAY_SETTINGS) / sizeof(LUA_DISPLAY_SETTINGS[0]) == TORIRS_DISPLAY_SETTING_COUNT,
    "a TORIRS_DISPLAY_* setting has no Lua name");
static char const* const LUA_RENDERER_LABELS[TORIRS_RENDERER_COUNT] = TORIRS_RENDERER_LABELS;

static int lua_widget_state(lua_State* L)
{
    struct ToriRS_WidgetApi* ui = &lua_current_api(L)->widgets;
    struct ToriRS_WidgetState v;
    memset(&v,0,sizeof(v));
    v.struct_size = (uint32_t)sizeof(v);
    if( ui->state(ui->context, lua_widget_arg(L), &v) != TORIRS_CONTRACT_OK )
    { lua_pushnil(L); return 1; }
    lua_createtable(L,0,16);
#define WS_I(k,x) lua_pushinteger(L,(lua_Integer)(x));lua_setfield(L,-2,(k))
#define WS_B(k,x) lua_pushboolean(L,(x));lua_setfield(L,-2,(k))
    WS_I("x",v.bounds.x); WS_I("y",v.bounds.y);
    WS_I("width",v.bounds.width); WS_I("height",v.bounds.height);
    WS_I("local_x",v.local.x); WS_I("local_y",v.local.y);
    WS_I("local_width",v.local.width); WS_I("local_height",v.local.height);
    WS_B("presented",v.presented); WS_B("own_hidden",v.own_hidden);
    WS_B("native_hidden",v.native_hidden); WS_B("input_present",v.input_present);
    WS_I("graphic_token",v.graphic_token); WS_B("paints_own_art",v.paints_own_art);
    WS_I("text_hash",v.text_hash);
    WS_I("facets",v.facets); WS_I("incarnation",v.incarnation);
    lua_createtable(L,0,(int)(sizeof(LUA_WIDGET_FACETS)/sizeof(LUA_WIDGET_FACETS[0])));
    for(size_t i=0;i<sizeof(LUA_WIDGET_FACETS)/sizeof(LUA_WIDGET_FACETS[0]);i++)
    { WS_B(LUA_WIDGET_FACETS[i].name,(v.facets&LUA_WIDGET_FACETS[i].bit)!=0); }
    lua_setfield(L,-2,"facet");
#undef WS_B
#undef WS_I
    return 1;
}
static int lua_widget_position(lua_State* L) { return lua_widget_box(L, true); }
static int lua_widget_bounds(lua_State* L) { return lua_widget_box(L, false); }
enum LuaWidgetGeometry { LUA_WIDGET_POSITION, LUA_WIDGET_CANVAS_POSITION, LUA_WIDGET_SIZE };
static int lua_widget_set_geometry(lua_State* L, enum LuaWidgetGeometry which)
{
    struct ToriRS_WidgetApi* ui = &lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref = lua_widget_arg(L);
    lua_Integer a = luaL_checkinteger(L, 2), b = luaL_checkinteger(L, 3);
    if( a < INT32_MIN || a > INT32_MAX || b < INT32_MIN || b > INT32_MAX )
        return luaL_error(L, "widget coordinate out of range");
    switch( which )
    {
    case LUA_WIDGET_SIZE:
        return lua_widget_result(L, ui->set_size(ui->context, ref, (int)a, (int)b));
    case LUA_WIDGET_CANVAS_POSITION:
        return lua_widget_result(L, ui->set_canvas_position(ui->context, ref, (int)a, (int)b));
    case LUA_WIDGET_POSITION:
        break;
    }
    return lua_widget_result(L, ui->set_position(ui->context, ref, (int)a, (int)b));
}
static int lua_widget_set_position(lua_State* L) { return lua_widget_set_geometry(L, LUA_WIDGET_POSITION); }
static int lua_widget_set_canvas_position(lua_State* L) { return lua_widget_set_geometry(L, LUA_WIDGET_CANVAS_POSITION); }
static int lua_widget_set_size(lua_State* L) { return lua_widget_set_geometry(L, LUA_WIDGET_SIZE); }
static int lua_widget_revalidate(lua_State* L)
{
    struct ToriRS_WidgetApi* ui = &lua_current_api(L)->widgets;
    return lua_widget_result(L, ui->revalidate(ui->context, lua_widget_arg(L)));
}
static int lua_widget_reset(lua_State* L)
{
    struct ToriRS_WidgetApi* ui = &lua_current_api(L)->widgets;
    return lua_widget_result(L, ui->reset(ui->context, lua_widget_arg(L)));
}

static int lua_widget_collection(lua_State* L, bool all)
{
    struct ToriRS_WidgetApi* ui = &lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref = all ? (struct ToriRS_WidgetRef){{0}} : lua_widget_arg(L);
    char const* role = all ? luaL_checkstring(L,1) : NULL;
    size_t count = 0;
    enum ToriRS_ContractResult result = all ? ui->find_all(ui->context,role,NULL,0,&count)
        : ui->children(ui->context, ref, NULL, 0, &count);
    if( result != TORIRS_CONTRACT_OK && result != TORIRS_CONTRACT_BUDGET_EXCEEDED )
    { lua_pushnil(L); return 1; }
    if( count > INT_MAX || count > SIZE_MAX / sizeof(struct ToriRS_WidgetRef) )
        return luaL_error(L, "widget collection exceeds runtime capacity");
    size_t const capacity_hint = count;
    struct ToriRS_WidgetRef* refs = lua_newuserdatauv(L, count * sizeof(*refs), 0);
    result = all ? ui->find_all(ui->context,role,refs,count,&count)
        : ui->children(ui->context, ref, refs, count, &count);
    /* A collection past the host budget comes back PARTIAL, never nil: the
     * caller gets what fits and a second return value `true` saying it was
     * clipped, so "no captions" and "too many captions" stay distinct. */
    bool const clipped = result == TORIRS_CONTRACT_BUDGET_EXCEEDED;
    if( result != TORIRS_CONTRACT_OK && !clipped ) { lua_pop(L,1); lua_pushnil(L); return 1; }
    if( clipped && count > capacity_hint ) count = capacity_hint;
    /* find_all answers a role in its own numbering: t[m+1] is member m, and a
     * member the frame does not have is `false` there -- a hole would stop
     * ipairs at it and renumber everything after. */
    lua_createtable(L, (int)count, 0);
    for( size_t i = 0; i < count; ++i )
    {
        if( ToriRS_WidgetRefValid(refs[i]) ) lua_push_widget(L, refs[i]); else lua_pushboolean(L, 0);
        lua_rawseti(L,-2,(lua_Integer)i+1);
    }
    lua_remove(L,-2);
    lua_pushboolean(L, clipped);
    return 2;
}
static int lua_widget_children(lua_State* L) { return lua_widget_collection(L,false); }
static int lua_widget_find_all(lua_State* L) { return lua_widget_collection(L,true); }

#define LUA_WIDGET_ACTION_MT "torirs.WidgetActionRef"
static int lua_widget_visible(lua_State* L)
{
    struct ToriRS_WidgetApi* api=&lua_current_api(L)->widgets;bool visible=false;
    if( api->visible(api->context,lua_widget_arg(L),&visible)!=TORIRS_CONTRACT_OK )
    { lua_pushnil(L);return 1; }
    lua_pushboolean(L,visible);return 1;
}
static int lua_widget_actions(lua_State* L)
{
    struct ToriRS_WidgetApi* api=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef widget=lua_widget_arg(L);size_t count=0;
    enum ToriRS_ContractResult result=api->actions(api->context,widget,NULL,0,&count);
    if( result!=TORIRS_CONTRACT_OK && result!=TORIRS_CONTRACT_BUDGET_EXCEEDED )
    { lua_pushnil(L);return 1; }
    if( count>INT_MAX || count>SIZE_MAX/sizeof(struct ToriRS_WidgetAction) )
        return luaL_error(L,"widget actions exceed runtime capacity");
    struct ToriRS_WidgetAction* actions=lua_newuserdatauv(L,count*sizeof(*actions),0);
    result=api->actions(api->context,widget,actions,count,&count);
    if( result!=TORIRS_CONTRACT_OK ) { lua_pop(L,1);lua_pushnil(L);return 1; }
    lua_createtable(L,(int)count,0);
    for( size_t i=0;i<count;++i )
    {
        lua_createtable(L,0,2);
        lua_pushstring(L,actions[i].label);lua_setfield(L,-2,"label");
        struct ToriRS_WidgetActionRef* ref=lua_newuserdatauv(L,sizeof(*ref),0);*ref=actions[i].ref;
        luaL_newmetatable(L,LUA_WIDGET_ACTION_MT);lua_setmetatable(L,-2);lua_setfield(L,-2,"ref");
        lua_rawseti(L,-2,(lua_Integer)i+1);
    }
    lua_remove(L,-2);return 1;
}
static int lua_widget_invoke(lua_State* L)
{
    struct ToriRS_WidgetApi* api=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetActionRef* ref=luaL_checkudata(L,1,LUA_WIDGET_ACTION_MT);
    return lua_widget_result(L,api->invoke(api->context,*ref));
}
static int lua_widget_parent(lua_State* L)
{
    struct ToriRS_WidgetApi* api=&lua_current_api(L)->widgets;struct ToriRS_WidgetRef out;
    if( api->parent(api->context,lua_widget_arg(L),&out)!=TORIRS_CONTRACT_OK ) { lua_pushnil(L);return 1; }
    lua_push_widget(L,out);return 1;
}
static int lua_widget_projection_height(lua_State* L)
{
    struct ToriRS_WidgetApi* api=&lua_current_api(L)->widgets;
    lua_Integer height=luaL_checkinteger(L,2);
    if( height<0 || height>32767 ) return luaL_argerror(L,2,"projection height out of range");
    return lua_widget_result(L,api->set_projection_height(api->context,lua_widget_arg(L),(int32_t)height));
}
static int lua_widget_text_outline(lua_State* L)
{
    struct ToriRS_WidgetApi* api=&lua_current_api(L)->widgets;luaL_checktype(L,2,LUA_TBOOLEAN);
    return lua_widget_result(L,api->set_text_outline(api->context,lua_widget_arg(L),lua_toboolean(L,2)));
}
static int lua_widget_set_hidden(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    luaL_checktype(L,2,LUA_TBOOLEAN);
    return lua_widget_result(L,ui->set_hidden(ui->context,lua_widget_arg(L),lua_toboolean(L,2)));
}
static int lua_widget_text(lua_State* L)
{
    struct ToriRS_WidgetApi* ui = &lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref = lua_widget_arg(L);
    size_t required = 0;
    enum ToriRS_ContractResult result = ui->get_text(ui->context, ref, NULL, 0, &required);
    if( result != TORIRS_CONTRACT_BUDGET_EXCEEDED || !required ) { lua_pushnil(L); return 1; }
    luaL_Buffer buffer;
    char* out = luaL_buffinitsize(L, &buffer, required);
    result = ui->get_text(ui->context, ref, out, required, &required);
    if( result != TORIRS_CONTRACT_OK ) return luaL_error(L, "widget changed while reading text");
    luaL_pushresultsize(&buffer, required - 1);
    return 1;
}

static void lua_widget_binding_callback(struct ToriRS_Api* api, void* user, struct ToriRS_WidgetEvent const* event)
{
    struct LuaWidgetWatch* watch = user;
    struct LuaScript* script = watch->script;
    if( !script || !script->alive || !script->L || !watch->role[0] ) return;
    if( !lua_callback_scope_push(script,api) ) return;
    lua_State* L = script->L;
    lua_rawgeti(L,LUA_REGISTRYINDEX,watch->function_ref);
    if( event->type==TORIRS_WIDGET_TREE_CHANGED ) lua_pushnil(L);
    else lua_push_widget(L,event->widget);
    lua_createtable(L,0,3);
    lua_pushstring(L,event->type==TORIRS_WIDGET_TREE_CHANGED ? "tree_changed"
        : event->type==TORIRS_WIDGET_STATE_CHANGED ? "state_changed"
        : event->type == TORIRS_WIDGET_BOUND ? "bound" : "unbound");lua_setfield(L,-2,"kind");
    lua_pushstring(L,event->role);lua_setfield(L,-2,"role");
    lua_pushinteger(L,(lua_Integer)event->native_revision);lua_setfield(L,-2,"native_revision");
    int result = lua_callback_pcall(script,2,0);
    if( result != LUA_OK )
    {
        char error[128];
        snprintf(error,sizeof(error),"%s",lua_tostring(L,-1) ? lua_tostring(L,-1) : "error");
        lua_pop(L,1);
        lua_script_fault(script,api,"widgets.watch",error);
    }
    (void)lua_script_flush_disable(script,api);
}
static int lua_widget_watch_impl(lua_State* L,bool tree,bool wants_state)
{
    struct LuaScript* script = lua_upvalue_script(L);
    struct ToriRS_WidgetApi* ui = &lua_current_api(L)->widgets;
    int callback_arg=tree ? 1 : 2;
    char const* role = tree ? "@tree" : luaL_checkstring(L,1);
    if( !*role || strlen(role) >= TORIRS_UI_NAME_MAX ) return luaL_argerror(L,1,"invalid widget role");
    bool remove = lua_isnoneornil(L,callback_arg);
    if( !remove ) luaL_checktype(L,callback_arg,LUA_TFUNCTION);
    int at = -1;
    for( int i = 0; i < LUA_WIDGET_WATCH_MAX; ++i )
    {
        if( strcmp(script->widget_watches[i].role,role) == 0 ) { at=i; break; }
        if( at < 0 && !script->widget_watches[i].role[0] ) at=i;
    }
    if( at < 0 ) return lua_widget_result(L, remove ? TORIRS_CONTRACT_OK : TORIRS_CONTRACT_BUDGET_EXCEEDED);
    struct LuaWidgetWatch* watch = &script->widget_watches[at];
    int next_ref = LUA_NOREF;
    if( !remove ) { lua_pushvalue(L,callback_arg); next_ref=luaL_ref(L,LUA_REGISTRYINDEX); }
    enum ToriRS_ContractResult result = tree
        ? ui->watch_tree(ui->context,remove ? NULL : lua_widget_binding_callback,watch)
        : (wants_state ? ui->watch_state : ui->watch)(ui->context,role,remove ? NULL : lua_widget_binding_callback,watch);
    if( result == TORIRS_CONTRACT_OK )
    {
        if( watch->role[0] ) luaL_unref(L,LUA_REGISTRYINDEX,watch->function_ref);
        memset(watch,0,sizeof(*watch));
        if( !remove )
        {
            watch->script=script; watch->function_ref=next_ref;
            snprintf(watch->role,sizeof(watch->role),"%s",role);
        }
    }
    else if( next_ref != LUA_NOREF ) luaL_unref(L,LUA_REGISTRYINDEX,next_ref);
    return lua_widget_result(L,result);
}
static int lua_widget_watch(lua_State* L) { return lua_widget_watch_impl(L,false,false); }
static int lua_widget_watch_state(lua_State* L) { return lua_widget_watch_impl(L,false,true); }
static int lua_widget_watch_tree(lua_State* L) { return lua_widget_watch_impl(L,true,false); }
static void lua_widget_watches_clear(struct LuaScript* script)
{
    assert(script);
    if( !script->L ) return;
    for( int i = 0; i < LUA_WIDGET_WATCH_MAX; ++i )
    {
        if( script->widget_watches[i].role[0] )
            luaL_unref(script->L,LUA_REGISTRYINDEX,script->widget_watches[i].function_ref);
        memset(&script->widget_watches[i],0,sizeof(script->widget_watches[i]));
    }
}

static void lua_widget_operation_callback(struct ToriRS_Api* api, void* user, struct ToriRS_WidgetEvent const* event)
{
    struct LuaWidgetOp* op = user;
    struct LuaScript* script = op->script;
    if( !script || !script->alive || !script->L || !op->armed ) return;
    if( event->type != TORIRS_WIDGET_OPERATION ) return;
    if( !lua_callback_scope_push(script,api) ) return;
    lua_State* L = script->L;
    lua_rawgeti(L,LUA_REGISTRYINDEX,op->function_ref);
    lua_push_widget(L,event->widget);
    lua_createtable(L,0,3);
    lua_pushstring(L,"operation");lua_setfield(L,-2,"kind");
    lua_pushinteger(L,(lua_Integer)event->operation);lua_setfield(L,-2,"operation");
    lua_pushinteger(L,(lua_Integer)event->native_revision);lua_setfield(L,-2,"native_revision");
    int result = lua_callback_pcall(script,2,0);
    if( result != LUA_OK )
    {
        char error[128];
        snprintf(error,sizeof(error),"%s",lua_tostring(L,-1) ? lua_tostring(L,-1) : "error");
        lua_pop(L,1);
        lua_script_fault(script,api,"widget.set_on_op",error);
    }
    (void)lua_script_flush_disable(script,api);
}
static void lua_widget_op_release(struct LuaScript* script, struct LuaWidgetOp* op)
{
    if( op->armed ) luaL_unref(script->L,LUA_REGISTRYINDEX,op->function_ref);
    memset(op,0,sizeof(*op));
}
/* widget:set_on_op(op, label, callback) arms one of the control's numbered
 * menu operations -- 1 is the left-click default, and the rows read down the
 * menu in op order; widget:set_on_op(op) or a nil callback clears that ONE and
 * leaves the others armed. Registrations are keyed by checked widget, and a
 * control has one callback however many rows it offers, exactly as in the C
 * API: the newest callback answers for all of them, carrying `operation`. */
static int lua_widget_set_on_op(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    struct ToriRS_WidgetApi* ui = &lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref = lua_widget_arg(L);
    int op = (int)luaL_checkinteger(L,2);
    bool remove = lua_isnoneornil(L,4);
    char const* label = remove ? NULL : luaL_checkstring(L,3);
    if( op < 1 || op > TORIRS_WIDGET_OP_SLOTS ) return luaL_argerror(L,2,"operation out of range");
    if( !remove )
    {
        luaL_checktype(L,4,LUA_TFUNCTION);
        if( !*label || strlen(label) >= TORIRS_WIDGET_OP_LABEL_MAX ) return luaL_argerror(L,3,"invalid operation label");
    }
    int at = -1;
    for( int i = 0; i < LUA_WIDGET_OP_MAX; ++i )
    {
        if( script->widget_ops[i].armed && ToriRS_WidgetRefEqual(script->widget_ops[i].widget,ref) ) { at=i; break; }
        if( at < 0 && !script->widget_ops[i].armed ) at=i;
    }
    if( at < 0 || !script->widget_ops[at].armed )
    {
        if( remove ) return lua_widget_result(L, TORIRS_CONTRACT_OK);
    }
    if( at < 0 )
    {
        /* Full: reclaim a registration whose widget no longer exists, like the
         * C runtime. Live registrations are never evicted. */
        for( int i = 0; i < LUA_WIDGET_OP_MAX; ++i )
        {
            bool visible;
            if( ui->visible(ui->context,script->widget_ops[i].widget,&visible) != TORIRS_CONTRACT_STALE_REFERENCE ) continue;
            lua_widget_op_release(script,&script->widget_ops[i]);
            at=i; break;
        }
    }
    if( at < 0 ) return lua_widget_result(L, TORIRS_CONTRACT_BUDGET_EXCEEDED);
    struct LuaWidgetOp* op_slot = &script->widget_ops[at];
    uint32_t const bit = 1u << (op - 1);
    uint32_t const next_armed = remove ? (op_slot->armed & ~bit) : (op_slot->armed | bit);
    int next_ref = LUA_NOREF;
    if( !remove ) { lua_pushvalue(L,4); next_ref=luaL_ref(L,LUA_REGISTRYINDEX); }
    enum ToriRS_ContractResult result = ui->set_on_op(ui->context,ref,op,label,
        remove ? NULL : lua_widget_operation_callback,op_slot);
    if( result == TORIRS_CONTRACT_OK )
    {
        /* The registry reference is the CONTROL's, so it is released only when
         * the last of its rows goes; clearing one row of several keeps the
         * callback the remaining rows still dispatch to. */
        if( next_armed == 0 )
            lua_widget_op_release(script,op_slot);
        else if( remove )
            op_slot->armed = next_armed;
        else
        {
            if( op_slot->armed ) luaL_unref(L,LUA_REGISTRYINDEX,op_slot->function_ref);
            op_slot->script=script; op_slot->widget=ref; op_slot->function_ref=next_ref;
            op_slot->armed=next_armed;
        }
    }
    else
    {
        if( next_ref != LUA_NOREF ) luaL_unref(L,LUA_REGISTRYINDEX,next_ref);
        /* The C runtime drops a registration whose widget vanished. */
        if( result == TORIRS_CONTRACT_STALE_REFERENCE ) lua_widget_op_release(script,op_slot);
    }
    return lua_widget_result(L,result);
}
static void lua_widget_ops_clear(struct LuaScript* script)
{
    assert(script);
    if( !script->L ) return;
    for( int i = 0; i < LUA_WIDGET_OP_MAX; ++i )
        lua_widget_op_release(script,&script->widget_ops[i]);
}

static int lua_widget_create_text(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef created;
    enum ToriRS_ContractResult result=ui->create_text(ui->context,lua_widget_arg(L),luaL_checkstring(L,2),&created);
    if( result!=TORIRS_CONTRACT_OK ) { lua_pushnil(L);return 1; }
    lua_push_widget(L,created);return 1;
}
static int lua_widget_create_image(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef created;
    enum ToriRS_ContractResult result=ui->create_image(ui->context,lua_widget_arg(L),luaL_checkstring(L,2),&created);
    if( result!=TORIRS_CONTRACT_OK ) { lua_pushnil(L);return 1; }
    lua_push_widget(L,created);return 1;
}
static int lua_widget_set_image(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    struct ToriRS_ImageRef image=lua_image_arg(L,2);
    lua_Integer w=luaL_checkinteger(L,3),h=luaL_checkinteger(L,4);
    if( w<0 || h<0 || w>4096 || h>4096 ) return luaL_argerror(L,3,"image size out of range");
    return lua_widget_result(L,ui->set_image(ui->context,ref,image,(int)w,(int)h));
}
static int lua_widget_set_opacity(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    int opacity=lua_enum_integer(L,2,0,255,"opacity");
    return lua_widget_result(L,ui->set_opacity(ui->context,lua_widget_arg(L),opacity));
}
static int lua_widget_set_mask(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    struct ToriRS_ImageRef image={0};
    if( !lua_isnoneornil(L,2) ) image=lua_image_arg(L,2);
    return lua_widget_result(L,ui->set_mask(ui->context,ref,image));
}
static int lua_widget_set_anchor(lua_State* L)
{
    static char const* const names[]={"native","over","behind","replace",NULL};
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef self=lua_widget_arg(L), target={{0,0,0}};
    int relation=luaL_checkoption(L,3,NULL,names);
    if( relation!=TORIRS_WIDGET_RELATION_NATIVE || !lua_isnoneornil(L,2) )
        target=*(struct ToriRS_WidgetRef*)luaL_checkudata(L,2,LUA_WIDGET_MT);
    return lua_widget_result(L,ui->set_anchor(ui->context,self,target,(enum ToriRS_WidgetRelation)relation));
}
static int lua_widget_move_after(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef self=lua_widget_arg(L);
    struct ToriRS_WidgetRef sibling=*(struct ToriRS_WidgetRef*)luaL_checkudata(L,2,LUA_WIDGET_MT);
    return lua_widget_result(L,ui->move_after(ui->context,self,sibling));
}
static int lua_widget_set_text(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    return lua_widget_result(L,ui->set_text(ui->context,lua_widget_arg(L),luaL_checkstring(L,2)));
}
static int lua_widget_set_text_color(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    return lua_widget_result(L,ui->set_text_color(ui->context,lua_widget_arg(L),lua_color_arg(L,2)));
}
static int lua_widget_set_text_align(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    int h=lua_enum_integer(L,2,0,2,"horizontal alignment");
    int v=lua_enum_integer(L,3,0,2,"vertical alignment");
    return lua_widget_result(L,ui->set_text_align(ui->context,lua_widget_arg(L),h,v));
}
static int lua_widget_remove(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    return lua_widget_result(L,ui->remove(ui->context,lua_widget_arg(L)));
}
/* widget:detail() -- RuneLite's Widget getters as one table. */
static int lua_widget_detail(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetDetail d;
    memset(&d,0,sizeof(d));
    d.struct_size=(uint32_t)sizeof(d);
    if( ui->detail(ui->context,lua_widget_arg(L),&d)!=TORIRS_CONTRACT_OK ) { lua_pushnil(L);return 1; }
    lua_createtable(L,0,34);
#define WD_I(k,x) lua_pushinteger(L,(lua_Integer)(x));lua_setfield(L,-2,(k))
#define WD_B(k,x) lua_pushboolean(L,(x));lua_setfield(L,-2,(k))
    WD_I("id",d.id); WD_I("index",d.index); WD_I("type",d.type); WD_I("content_type",d.content_type);
    WD_I("item_id",d.item_id); WD_I("item_quantity",d.item_quantity); WD_I("sprite_id",d.sprite_id);
    WD_I("model_id",d.model_id); WD_I("model_type",d.model_type); WD_I("animation_id",d.animation_id);
    WD_I("text_color",d.text_color); WD_I("font_id",d.font_id);
    WD_B("hidden",d.hidden); WD_B("self_hidden",d.self_hidden);
    WD_I("x",d.x); WD_I("y",d.y); WD_I("width",d.width); WD_I("height",d.height);
    WD_I("original_x",d.original_x); WD_I("original_y",d.original_y);
    WD_I("original_width",d.original_width); WD_I("original_height",d.original_height);
    WD_I("relative_x",d.relative_x); WD_I("relative_y",d.relative_y);
    WD_I("scroll_x",d.scroll_x); WD_I("scroll_y",d.scroll_y);
    WD_I("scroll_width",d.scroll_width); WD_I("scroll_height",d.scroll_height);
    WD_I("opacity",d.opacity); WD_I("parent_id",d.parent_id);
#undef WD_B
#undef WD_I
    lua_pushstring(L,d.text);lua_setfield(L,-2,"text");
    lua_pushstring(L,d.name);lua_setfield(L,-2,"name");
    lua_createtable(L,d.action_count,0);
    for( int i=0;i<d.action_count && i<TORIRS_WIDGET_DETAIL_ACTIONS;i++ ){lua_pushstring(L,d.actions[i]);lua_rawseti(L,-2,i+1);}
    lua_setfield(L,-2,"actions");
    return 1;
}
/* The three RuneLite child lists: an array of widgets (empty when there are
 * none), nil for a widget that is gone. */
enum LuaWidgetChildList { LUA_WIDGET_DYNAMIC, LUA_WIDGET_STATIC, LUA_WIDGET_NESTED };
static int lua_widget_child_list(lua_State* L, enum LuaWidgetChildList which)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    enum ToriRS_ContractResult (*list)(void*,struct ToriRS_WidgetRef,struct ToriRS_WidgetRef*,size_t,size_t*)=
        which==LUA_WIDGET_DYNAMIC ? ui->dynamic_children : which==LUA_WIDGET_STATIC ? ui->static_children : ui->nested_children;
    size_t count=0;
    enum ToriRS_ContractResult result=list(ui->context,ref,NULL,0,&count);
    if( result!=TORIRS_CONTRACT_OK && result!=TORIRS_CONTRACT_BUDGET_EXCEEDED ) { lua_pushnil(L);return 1; }
    if( count>INT_MAX || count>SIZE_MAX/sizeof(struct ToriRS_WidgetRef) )
        return luaL_error(L,"widget children exceed runtime capacity");
    struct ToriRS_WidgetRef* refs=lua_newuserdatauv(L,(count ? count : 1)*sizeof(*refs),0);
    size_t const capacity=count;
    result=list(ui->context,ref,refs,capacity,&count);
    if( result!=TORIRS_CONTRACT_OK ) { lua_pop(L,1);lua_pushnil(L);return 1; }
    lua_createtable(L,(int)count,0);
    for( size_t i=0;i<count;i++ ){lua_push_widget(L,refs[i]);lua_rawseti(L,-2,(lua_Integer)i+1);}
    lua_remove(L,-2);
    return 1;
}
static int lua_widget_dynamic_children(lua_State* L) { return lua_widget_child_list(L,LUA_WIDGET_DYNAMIC); }
static int lua_widget_static_children(lua_State* L) { return lua_widget_child_list(L,LUA_WIDGET_STATIC); }
static int lua_widget_nested_children(lua_State* L) { return lua_widget_child_list(L,LUA_WIDGET_NESTED); }
static int lua_widget_set_native_text(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    return lua_widget_result(L,ui->set_native_text(ui->context,lua_widget_arg(L),luaL_checkstring(L,2)));
}
static int lua_widget_set_native_text_color(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    return lua_widget_result(L,ui->set_native_text_color(ui->context,lua_widget_arg(L),lua_color_arg(L,2)));
}
static int lua_widget_create_item(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef created;
    enum ToriRS_ContractResult result=ui->create_item(ui->context,lua_widget_arg(L),luaL_checkstring(L,2),&created);
    if( result!=TORIRS_CONTRACT_OK ) { lua_pushnil(L);return 1; }
    lua_push_widget(L,created);return 1;
}
static int lua_widget_set_item(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    lua_Integer obj=luaL_checkinteger(L,2), quantity=luaL_optinteger(L,3,1), mode=luaL_optinteger(L,4,-1);
    if( obj<-1 || obj>INT32_MAX ) return luaL_argerror(L,2,"obj id out of range");
    if( quantity<0 || quantity>INT32_MAX ) return luaL_argerror(L,3,"quantity out of range");
    if( mode<-1 || mode>2 ) return luaL_argerror(L,4,"quantity mode out of range");
    return lua_widget_result(L,ui->set_item(ui->context,ref,(int32_t)obj,(int32_t)quantity,(int32_t)mode));
}
static int lua_widget_set_sprite(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    lua_Integer sprite=luaL_checkinteger(L,2);
    if( sprite<0 || sprite>INT32_MAX ) return luaL_argerror(L,2,"sprite id out of range");
    return lua_widget_result(L,ui->set_sprite(ui->context,ref,(int32_t)sprite));
}
static int lua_widget_create_rect(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef created;
    enum ToriRS_ContractResult result=ui->create_rect(ui->context,lua_widget_arg(L),luaL_checkstring(L,2),&created);
    if( result!=TORIRS_CONTRACT_OK ) { lua_pushnil(L);return 1; }
    lua_push_widget(L,created);return 1;
}
/* widget:set_rect(rgb, filled?) on an owned rectangle. */
static int lua_widget_set_rect(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    lua_Integer rgb=luaL_checkinteger(L,2);
    if( rgb<0 || rgb>0xffffff ) return luaL_argerror(L,2,"rgb out of range");
    return lua_widget_result(L,ui->set_rect(ui->context,ref,(uint32_t)rgb,lua_toboolean(L,3)!=0));
}
static int lua_widget_create_model(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef created;
    enum ToriRS_ContractResult result=ui->create_model(ui->context,lua_widget_arg(L),luaL_checkstring(L,2),&created);
    if( result!=TORIRS_CONTRACT_OK ) { lua_pushnil(L);return 1; }
    lua_push_widget(L,created);return 1;
}
/* widget:set_model(kind, id?): kind 'none'|'npc'|'obj'|'model'|'player'. */
static int lua_widget_set_model(lua_State* L)
{
    static char const* const kinds[]={"none","npc","obj","model","player",NULL};
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    int kind=luaL_checkoption(L,2,NULL,kinds);
    lua_Integer id=luaL_optinteger(L,3,-1);
    if( id<-1 || id>INT32_MAX ) return luaL_argerror(L,3,"model id out of range");
    if( kind!=TORIRS_WIDGET_MODEL_NONE && kind!=TORIRS_WIDGET_MODEL_PLAYER && id<0 )
        return luaL_argerror(L,3,"this model kind takes an id");
    return lua_widget_result(L,ui->set_model(ui->context,ref,kind,(int32_t)id));
}
/* widget:set_model_pose(x_angle, y_angle, z_angle, zoom?) -- 2048ths of a turn. */
static int lua_widget_set_model_pose(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    lua_Integer xan=luaL_checkinteger(L,2), yan=luaL_checkinteger(L,3), zan=luaL_checkinteger(L,4);
    lua_Integer zoom=luaL_optinteger(L,5,0);
    if( zoom<0 || zoom>INT32_MAX ) return luaL_argerror(L,5,"zoom out of range");
    return lua_widget_result(L,ui->set_model_pose(ui->context,ref,(int32_t)(xan&2047),(int32_t)(yan&2047),
                                                  (int32_t)(zan&2047),(int32_t)zoom));
}
static int lua_widget_set_model_anim(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    lua_Integer seq=luaL_checkinteger(L,2);
    if( seq<-1 || seq>INT32_MAX ) return luaL_argerror(L,2,"sequence out of range");
    return lua_widget_result(L,ui->set_model_anim(ui->context,ref,(int32_t)seq));
}
/* widget:set_native_hidden(hidden) on a native widget. */
static int lua_widget_set_native_hidden(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    luaL_checktype(L,2,LUA_TBOOLEAN);
    return lua_widget_result(L,ui->set_native_hidden(ui->context,ref,lua_toboolean(L,2)!=0));
}
/* widget:set_scroll_size(width, height) on a native layer. */
static int lua_widget_set_scroll_size(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    lua_Integer w=luaL_checkinteger(L,2), h=luaL_checkinteger(L,3);
    if( w<0 || w>65535 ) return luaL_argerror(L,2,"scroll width out of range");
    if( h<0 || h>65535 ) return luaL_argerror(L,3,"scroll height out of range");
    return lua_widget_result(L,ui->set_scroll_size(ui->context,ref,(int32_t)w,(int32_t)h));
}
/* widget:listener(name) -> {script_id, arg1, ...} or nil. */
static int lua_widget_listener(lua_State* L)
{
    struct ToriRS_WidgetApi* ui=&lua_current_api(L)->widgets;
    struct ToriRS_WidgetRef ref=lua_widget_arg(L);
    char const* name=luaL_checkstring(L,2);
    struct ToriRS_WidgetListenerArg* args=lua_newuserdatauv(L,sizeof(*args)*TORIRS_WIDGET_LISTENER_ARGS_MAX,0);
    size_t count=0;
    enum ToriRS_ContractResult result=ui->listener(ui->context,ref,name,args,TORIRS_WIDGET_LISTENER_ARGS_MAX,&count);
    if( result==TORIRS_CONTRACT_INVALID_ARGUMENT ) return luaL_argerror(L,2,"unknown listener name");
    if( result!=TORIRS_CONTRACT_OK ) { lua_pop(L,1);lua_pushnil(L);return 1; }
    lua_createtable(L,(int)count,0);
    for( size_t i=0;i<count;i++ )
    {
        if( args[i].is_string ) lua_pushstring(L,args[i].string_value);
        else lua_pushinteger(L,args[i].int_value);
        lua_rawseti(L,-2,(lua_Integer)i+1);
    }
    lua_remove(L,-2);
    return 1;
}
static struct LuaFn const LUA_WIDGET_FNS[] = {
    {"invoke",lua_widget_invoke},{"find",lua_widget_find},{"find_all",lua_widget_find_all},{"watch_tree",lua_widget_watch_tree},{"get",lua_widget_get},{"watch",lua_widget_watch},{"watch_state",lua_widget_watch_state},{NULL,NULL}
};
static struct LuaFn const LUA_WIDGET_METHOD_FNS[] = {
    {"visible",lua_widget_visible},{"actions",lua_widget_actions},{"position",lua_widget_position},{"bounds",lua_widget_bounds},
    {"state",lua_widget_state},
    {"children",lua_widget_children},{"text",lua_widget_text},
    {"set_text_outline",lua_widget_text_outline},{"parent",lua_widget_parent},{"set_projection_height",lua_widget_projection_height},{"set_hidden",lua_widget_set_hidden},{"set_position",lua_widget_set_position},{"set_canvas_position",lua_widget_set_canvas_position},{"set_size",lua_widget_set_size},
    {"revalidate",lua_widget_revalidate},{"reset",lua_widget_reset},
    {"create_text",lua_widget_create_text},{"set_text",lua_widget_set_text},
    {"create_image",lua_widget_create_image},{"set_image",lua_widget_set_image},{"set_opacity",lua_widget_set_opacity},{"set_anchor",lua_widget_set_anchor},{"move_after",lua_widget_move_after},{"set_mask",lua_widget_set_mask},
    {"set_text_color",lua_widget_set_text_color},{"set_text_align",lua_widget_set_text_align},{"set_on_op",lua_widget_set_on_op},{"remove",lua_widget_remove},
    {"detail",lua_widget_detail},{"dynamic_children",lua_widget_dynamic_children},{"static_children",lua_widget_static_children},
    {"nested_children",lua_widget_nested_children},{"set_native_text",lua_widget_set_native_text},
    {"set_native_text_color",lua_widget_set_native_text_color},{"create_item",lua_widget_create_item},{"set_item",lua_widget_set_item},
    {"set_sprite",lua_widget_set_sprite},{"listener",lua_widget_listener},
    {"create_rect",lua_widget_create_rect},{"set_rect",lua_widget_set_rect},{"create_model",lua_widget_create_model},
    {"set_model",lua_widget_set_model},{"set_model_pose",lua_widget_set_model_pose},{"set_model_anim",lua_widget_set_model_anim},
    {"set_scroll_size",lua_widget_set_scroll_size},{"set_native_hidden",lua_widget_set_native_hidden},
    {NULL,NULL}
};


/* menu.set_order({ {row = i} | {tag = t}, deprioritized = b? ... }) -> ok,
 * reason. `row` is 1-based into this build's rows; `tag` one of this plugin's
 * menu.add tags of this build. */
static int lua_menu_set_order(lua_State* L)
{
    struct LuaScript* s = lua_upvalue_script(L);
    struct ToriRS_Api* a = lua_current_api(L);
    struct ToriRS_MenuRowRef refs[TORIRS_PLUGIN_MENU_ROWS_MAX + TORIRS_PLUGIN_MENU_ROUTES_MAX];
    lua_Integer n;
    if( !s->cur_menu ) return luaL_error(L, "menu.set_order is only valid in on_menu_build");
    luaL_checktype(L, 1, LUA_TTABLE);
    n = (lua_Integer)lua_rawlen(L, 1);
    if( n > (lua_Integer)(sizeof(refs) / sizeof(refs[0])) ) { lua_push_result(L, TORIRS_RESULT_INVALID); return 2; }
    for( lua_Integer i = 1; i <= n; i++ )
    {
        struct ToriRS_MenuRowRef* r = &refs[i - 1];
        lua_rawgeti(L, 1, i);
        if( !lua_istable(L, -1) ) return luaL_error(L, "menu.set_order: entry %d is not a table", (int)i);
        lua_getfield(L, -1, "row");
        lua_getfield(L, -2, "tag");
        lua_getfield(L, -3, "deprioritized");
        r->deprioritized = lua_toboolean(L, -1);
        if( lua_isinteger(L, -3) ) { r->row = (int)lua_tointeger(L, -3) - 1; r->tag = 0; if( r->row < 0 ) r->row = TORIRS_PLUGIN_MENU_ROWS_MAX; }
        else if( lua_isinteger(L, -2) ) { r->row = -1; r->tag = (uint32_t)lua_tointeger(L, -2); }
        else return luaL_error(L, "menu.set_order: entry %d names neither a row nor a tag", (int)i);
        lua_pop(L, 4);
    }
    lua_push_result(L, a->menu.set_order(a, s->cur_menu, refs, (int)n));
    return 2;
}
static int lua_menu_set_text(lua_State* L)
{
    struct LuaScript* s = lua_upvalue_script(L);
    struct ToriRS_Api* a = lua_current_api(L);
    if( !s->cur_menu ) return luaL_error(L, "menu.set_text is only valid in on_menu_build");
    lua_push_result(L, a->menu.set_text(a, s->cur_menu, (int)luaL_checkinteger(L, 1) - 1, luaL_checkstring(L, 2)));
    return 2;
}
static int lua_menu_shown(lua_State* L)
{
    struct ToriRS_Api* a = lua_current_api(L);
    struct ToriRS_Rect r = { 0 };
    if( !a->menu.shown(a, &r) ) { lua_pushnil(L); return 1; }
    lua_createtable(L, 0, 4);
    lua_pushinteger(L, r.x); lua_setfield(L, -2, "x");
    lua_pushinteger(L, r.y); lua_setfield(L, -2, "y");
    lua_pushinteger(L, r.width); lua_setfield(L, -2, "width");
    lua_pushinteger(L, r.height); lua_setfield(L, -2, "height");
    return 1;
}
static int lua_menu_add(lua_State* L) { struct LuaScript* s=lua_upvalue_script(L);struct ToriRS_Api* a=lua_current_api(L);if(!s->cur_menu)return luaL_error(L,"menu.add is only valid in on_menu_build");lua_pushboolean(L,a->menu.add(a,s->cur_menu,luaL_checkstring(L,1),(uint32_t)luaL_checkinteger(L,2)));return 1; }


/* --------------------------------------------------------------- api.draw */

static int lua_draw_project(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);int x,y;if(!a->draw.project(a,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2),(int)luaL_optinteger(L,3,0),&x,&y)){lua_pushnil(L);return 1;}lua_pushinteger(L,x);lua_pushinteger(L,y);return 2; }
static int lua_draw_element_height(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,a->draw.element_height(a,(int)luaL_checkinteger(L,1)));return 1; }
static int lua_draw_hsl_from_rgb(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,a->draw.hsl_from_rgb(a,lua_color_arg(L,1)));return 1; }
static int lua_draw_hsl_to_rgb(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,a->draw.hsl_to_rgb(a,(int)luaL_checkinteger(L,1)));return 1; }

/* ------------------------------------------------------------- api.assets */

static int lua_assets_request(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushstring(L,lua_asset_state_name(a->assets.request(a,luaL_checkstring(L,1))));return 1; }
static int lua_assets_bytes(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);void const* data;size_t size;if(!a->assets.bytes(a,luaL_checkstring(L,1),&data,&size)){lua_pushnil(L);return 1;}lua_pushlstring(L,data,size);return 1; }
static int lua_assets_save(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);size_t n;char const* data=luaL_checklstring(L,2,&n);lua_push_result(L,a->assets.save(a,luaL_checkstring(L,1),data,n));return 2; }
static int lua_assets_release(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->assets.release(a,luaL_checkstring(L,1));return 0; }
static int lua_assets_image(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_ImageRef r={0};enum ToriRS_AssetState s=a->assets.image(a,luaL_checkstring(L,1),&r);if(r.value)lua_pushinteger(L,r.value);else lua_pushnil(L);lua_pushstring(L,lua_asset_state_name(s));return 2; }
static int lua_assets_image_size(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);int w,h;if(!a->assets.image_size(a,lua_image_arg(L,1),&w,&h)){lua_pushnil(L);return 1;}lua_pushinteger(L,w);lua_pushinteger(L,h);return 2; }
static int lua_assets_image_release(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->assets.image_release(a,lua_image_arg(L,1));return 0; }
static int lua_assets_model(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_ModelRef r={0};enum ToriRS_AssetState s=a->assets.model(a,luaL_checkstring(L,1),&r);if(r.value)lua_pushinteger(L,r.value);else lua_pushnil(L);lua_pushstring(L,lua_asset_state_name(s));return 2; }
static int lua_assets_model_release(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->assets.model_release(a,lua_model_arg(L,1));return 0; }
static int lua_assets_screenshot(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);char path[512];enum ToriRS_Result r=a->assets.screenshot(a,luaL_optstring(L,1,""),luaL_checkstring(L,2),path,sizeof(path));lua_pushboolean(L,r==TORIRS_RESULT_OK);if(r==TORIRS_RESULT_OK)lua_pushstring(L,path);else lua_pushstring(L,lua_result_name(r));return 2; }
static int lua_assets_image_pixels(lua_State* L)
{
    struct ToriRS_Api* api = lua_current_api(L);
    struct ToriRS_ImageRef image = lua_image_arg(L, 1);
    int width;
    int height;
    size_t count;
    size_t got = 0;
    uint32_t* pixels;
    if( !api->assets.image_size(api, image, &width, &height) || width <= 0 || height <= 0 ||
        (size_t)width * (size_t)height > 1024u * 1024u )
    {
        lua_pushnil(L);
        return 1;
    }
    count = (size_t)width * (size_t)height;
    /* Lua owns the temporary, so an allocation error while constructing the
     * result table cannot leak untracked host memory past the longjmp. */
    pixels = lua_newuserdatauv(L, count * sizeof(*pixels), 0);
    if( !api->assets.image_pixels(api, image, pixels, count, &got) )
    {
        lua_pop(L, 1);
        lua_pushnil(L);
        return 1;
    }
    lua_createtable(L, (int)got, 0);
    for( size_t i = 0; i < got; i++ )
    {
        lua_pushinteger(L, pixels[i]);
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    lua_remove(L, -2);
    return 1;
}
static int lua_assets_image_compose(lua_State* L)
{
    struct ToriRS_Api* api = lua_current_api(L);
    char const* name = luaL_checkstring(L, 1);
    int const width = (int)luaL_checkinteger(L, 2);
    int const height = (int)luaL_checkinteger(L, 3);
    size_t count;
    uint32_t* pixels;
    struct ToriRS_ImageRef ref = { 0 };
    enum ToriRS_AssetState state;
    luaL_checktype(L, 4, LUA_TTABLE);
    if( width <= 0 || height <= 0 ||
        (size_t)width * (size_t)height > 1024u * 1024u )
        return luaL_error(L, "image_compose dimensions must contain 1..1048576 pixels");
    count = (size_t)width * (size_t)height;
    if( lua_rawlen(L, 4) != count )
        return luaL_error(L, "image_compose needs exactly %d pixels", (int)count);
    if( !lua_checkstack(L, 1) )
        return luaL_error(L, "image_compose cannot grow the Lua stack");
    /* Validate before allocating. A script may catch an argument error by
     * calling this C closure indirectly, and that must not leak a host block. */
    for( size_t i = 0; i < count; i++ )
    {
        lua_rawgeti(L, 4, (lua_Integer)i + 1);
        if( !lua_isinteger(L, -1) )
        {
            lua_pop(L, 1);
            return luaL_error(L, "image_compose pixel %d is not an integer", (int)i + 1);
        }
        lua_pop(L, 1);
    }
    pixels = lua_newuserdatauv(L, count * sizeof(*pixels), 0);
    for( size_t i = 0; i < count; i++ )
    {
        lua_rawgeti(L, 4, (lua_Integer)i + 1);
        pixels[i] = (uint32_t)lua_tointeger(L, -1);
        lua_pop(L, 1);
    }
    state = api->assets.image_compose(api, name, width, height, pixels, &ref);
    lua_pop(L, 1);
    if( ref.value ) lua_pushinteger(L, ref.value);
    else lua_pushnil(L);
    lua_pushstring(L, lua_asset_state_name(state));
    return 2;
}

/*
 * The captures browser. Ticket verbs answer (ticket?, result); capture_answer
 * splits the service's text at its first line, so a script reads the verdict
 * as a word and never parses one:
 *
 *   'pending'                       still in flight
 *   'ready', verdict, rest          verdict is ok|cancelled|unsupported|error;
 *                                  rest is the lines after `ok`, or the
 *                                  reason after the colon
 *   'invalid'                       not this plugin's ticket, or read already
 */
static int
lua_push_ticket(lua_State* L, enum ToriRS_Result result, uint32_t ticket)
{
    if( result == TORIRS_RESULT_OK && ticket )
        lua_pushinteger(L, (lua_Integer)ticket);
    else
        lua_pushnil(L);
    lua_pushstring(L, lua_result_name(result));
    return 2;
}

static int lua_assets_capture_root(lua_State* L)
{
    static char const* const STORES[] = { "none", "folder", "browser" };
    struct ToriRS_Api* api = lua_current_api(L);
    char root[512];
    enum ToriRS_CaptureStore store =
        api->assets.capture_root(api, luaL_optstring(L, 1, ""), root, sizeof(root));

    lua_pushstring(L, store >= TORIRS_CAPTURE_STORE_NONE && store <= TORIRS_CAPTURE_STORE_BROWSER
                          ? STORES[store] : "none");
    lua_pushstring(L, root);
    return 2;
}
static int lua_assets_capture_list(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);uint32_t t=0;enum ToriRS_Result r=a->assets.capture_list(a,luaL_optstring(L,1,""),&t);return lua_push_ticket(L,r,t); }
static int lua_assets_capture_open(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);uint32_t t=0;enum ToriRS_Result r=a->assets.capture_open(a,luaL_optstring(L,1,""),luaL_optstring(L,2,NULL),&t);return lua_push_ticket(L,r,t); }
static int lua_assets_pick_folder(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);uint32_t t=0;enum ToriRS_Result r=a->assets.pick_folder(a,luaL_optstring(L,1,""),&t);return lua_push_ticket(L,r,t); }
static int lua_assets_capture_answer(lua_State* L)
{
    struct ToriRS_Api* api = lua_current_api(L);
    lua_Integer const ticket = luaL_checkinteger(L, 1);
    char const* text = NULL;
    size_t size = 0;
    enum ToriRS_AssetState state;
    char const* eol;
    char const* colon;
    size_t verdict_len;

    if( ticket <= 0 || ticket > (lua_Integer)UINT32_MAX )
    {
        lua_pushstring(L, lua_asset_state_name(TORIRS_ASSET_INVALID));
        return 1;
    }
    state = api->assets.capture_answer(api, (uint32_t)ticket, &text, &size);
    if( state == TORIRS_ASSET_PENDING )
        lua_pushstring(L, "pending");
    else if( state != TORIRS_ASSET_READY || !text )
        lua_pushstring(L, lua_asset_state_name(TORIRS_ASSET_INVALID));
    if( state != TORIRS_ASSET_READY || !text )
        return 1;
    lua_pushstring(L, "ready");
    eol = memchr(text, '\n', size);
    if( !eol )
        eol = text + size;
    colon = memchr(text, ':', (size_t)(eol - text));
    verdict_len = (size_t)((colon ? colon : eol) - text);
    lua_pushlstring(L, text, verdict_len);
    if( colon )
    {
        char const* reason = colon + 1;
        while( reason < eol && *reason == ' ' )
            reason++;
        lua_pushlstring(L, reason, (size_t)(eol - reason));
    }
    else if( eol < text + size )
        lua_pushlstring(L, eol + 1, (size_t)(text + size - (eol + 1)));
    else
        lua_pushliteral(L, "");
    return 3;
}
static int lua_assets_capture_image(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_ImageRef r={0};enum ToriRS_AssetState s=a->assets.capture_image(a,luaL_optstring(L,1,""),luaL_checkstring(L,2),(int)luaL_checkinteger(L,3),(int)luaL_checkinteger(L,4),&r);if(r.value)lua_pushinteger(L,r.value);else lua_pushnil(L);lua_pushstring(L,lua_asset_state_name(s));return 2; }

/* -------------------------------------------------------------- api.scene */

static int lua_scene_mesh_create(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_MeshRef r={0};enum ToriRS_Result s=a->scene.mesh_create(a,&r);if(r.value)lua_pushinteger(L,r.value);else lua_pushnil(L);lua_pushstring(L,lua_result_name(s));return 2; }
static int lua_scene_mesh_destroy(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->scene.mesh_destroy(a,lua_mesh_arg(L,1));return 0; }
static int lua_scene_mesh_vertex(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->scene.mesh_vertex(a,lua_mesh_arg(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),(int)luaL_checkinteger(L,4)));return 2; }
static int lua_scene_mesh_face(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->scene.mesh_face(a,lua_mesh_arg(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),(int)luaL_checkinteger(L,4),(int)luaL_checkinteger(L,5),(int)luaL_optinteger(L,6,0)));return 2; }
static int lua_scene_instance_create(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_SceneInstanceRef r={0};enum ToriRS_Result s=a->scene.instance_create(a,&r);if(r.value)lua_pushinteger(L,r.value);else lua_pushnil(L);lua_pushstring(L,lua_result_name(s));return 2; }
static int lua_scene_instance_destroy(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->scene.instance_destroy(a,lua_instance_arg(L,1));return 0; }
static int lua_scene_instance_model(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->scene.instance_model(a,lua_instance_arg(L,1),lua_model_arg(L,2)));return 2; }
static int lua_scene_instance_position(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->scene.instance_position(a,lua_instance_arg(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),(int)luaL_checkinteger(L,4),(int)luaL_optinteger(L,5,0),(int)luaL_optinteger(L,6,0)));return 2; }
static int lua_scene_instance_active(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->scene.instance_active(a,lua_instance_arg(L,1),lua_toboolean(L,2)!=0);return 0; }
static int lua_scene_instance_mesh(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->scene.instance_mesh(a,lua_instance_arg(L,1),lua_mesh_arg(L,2)));return 2; }
static int lua_scene_instance_cache_model(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->scene.instance_cache_model(a,lua_instance_arg(L,1),lua_enum_integer(L,2,TORIRS_SCENE_MODEL_CACHE,TORIRS_SCENE_MODEL_SPOTANIM,"scene model kind"),(int)luaL_checkinteger(L,3)));return 2; }
static int lua_scene_instance_recolor(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->scene.instance_recolor(a,lua_instance_arg(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3)));return 2; }
static int lua_scene_instance_clear_recolors(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->scene.instance_clear_recolors(a,lua_instance_arg(L,1));return 0; }
static int lua_scene_instance_animation(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->scene.instance_animation(a,lua_instance_arg(L,1),(int)luaL_checkinteger(L,2),lua_toboolean(L,3)!=0));return 2; }
static int lua_scene_instance_light(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->scene.instance_light(a,lua_instance_arg(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3)));return 2; }
static int lua_scene_instance_ready(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushboolean(L,a->scene.instance_ready(a,lua_instance_arg(L,1)));return 1; }
static int lua_scene_instance_place(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->scene.instance_place(a,lua_instance_arg(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),(int)luaL_checkinteger(L,4),(int)luaL_optinteger(L,5,0),(int)luaL_optinteger(L,6,0)));return 2; }
static int lua_scene_instance_element(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);int e=a->scene.instance_element(a,lua_instance_arg(L,1));if(e<0)lua_pushnil(L);else lua_pushinteger(L,e);return 1; }
static int lua_scene_instance_hit(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushboolean(L,a->scene.instance_hit(a,lua_instance_arg(L,1)));return 1; }

/* -------------------------------------------------------------- api.panel */

static int lua_panel_request(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_PanelDescriptor d;memset(&d,0,sizeof(d));luaL_checktype(L,1,LUA_TTABLE);d.icon_asset=lua_table_string(L,1,"icon_asset");d.preferred_width=lua_table_int(L,1,"preferred_width",0);lua_push_result(L,a->panel.request(a,&d));return 2;
}
static int lua_panel_invalidate(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->panel.invalidate(a);return 0; }
static int lua_panel_show(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->panel.show(a);return 0; }
static int lua_panel_attention(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->panel.attention(a,lua_toboolean(L,1)!=0);return 0; }
static int lua_panel_set_text(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->panel.set_text(a,luaL_checkstring(L,1),luaL_tolstring(L,2,NULL)));return 2; }
static int lua_panel_set_value(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);int v=lua_isboolean(L,2)?(lua_toboolean(L,2)?1:0):(int)luaL_checkinteger(L,2);lua_push_result(L,a->panel.set_value(a,luaL_checkstring(L,1),v));return 2; }
static int lua_panel_set_height(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->panel.set_height(a,luaL_checkstring(L,1),(int)luaL_checkinteger(L,2)));return 2; }
/* The row's NAME, on the four kinds that carry one beside their value. */
static int lua_panel_set_label(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->panel.set_label(a,luaL_checkstring(L,1),luaL_tolstring(L,2,NULL)));return 2; }
/* -1 is "no page of mine is up", which is NOT 0 -- the top of one that is. */
static int lua_panel_scroll(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,a->panel.scroll(a));return 1; }
static int lua_panel_scroll_to(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->panel.scroll_to(a,(int)luaL_checkinteger(L,1)));return 2; }

static int
lua_select_options_arg(
    lua_State* L,
    int index,
    struct ToriRS_SelectOption* options,
    int capacity)
{
    int count;
    index=lua_absindex(L,index);luaL_checktype(L,index,LUA_TTABLE);count=(int)lua_rawlen(L,index);
    if(count>capacity)luaL_error(L,"select has %d options; limit is %d",count,capacity);
    for(int i=0;i<count;i++)
    {
        lua_rawgeti(L,index,i+1);luaL_checktype(L,-1,LUA_TTABLE);memset(&options[i],0,sizeof(options[i]));options[i].struct_size=sizeof(options[i]);
        options[i].value=lua_table_string(L,-1,"value");options[i].label=lua_table_string(L,-1,"label");options[i].enabled=lua_table_bool(L,-1,"enabled",true);options[i].detail=lua_table_string(L,-1,"detail");
        if(!options[i].value||!options[i].label)luaL_error(L,"select option %d requires value and label",i+1);
        lua_pop(L,1);
    }
    return count;
}

static int lua_panel_set_options(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_SelectOption options[PLUGIN_LUA_OPTIONS_MAX];int n=lua_select_options_arg(L,3,options,PLUGIN_LUA_OPTIONS_MAX);lua_push_result(L,a->panel.set_options(a,luaL_checkstring(L,1),luaL_checkstring(L,2),options,n));return 2;
}
static int lua_panel_redraw(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);a->panel.redraw(a,luaL_checkstring(L,1));return 0; }
static int lua_panel_reidentify(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,a->panel.reidentify(a,luaL_checkstring(L,1)));return 2; }

/* -------------------------------------------------------------- api.cache */

static int lua_cache_varbit(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,a->cache.varbit(a,(int)luaL_checkinteger(L,1)));return 1; }
static int lua_cache_varp(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,a->cache.varp(a,(int)luaL_checkinteger(L,1)));return 1; }
static int lua_cache_component_rect(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_Rect v;if(!a->cache.component_rect(a,(int)luaL_checkinteger(L,1),&v)){lua_pushnil(L);return 1;}lua_push_rect(L,v);return 1; }
static int lua_cache_invoke(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushboolean(L,a->cache.invoke(a,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2)));return 1; }
static int lua_cache_named_id(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);int id;if(!a->cache.named_id(a,luaL_checkstring(L,1),luaL_checkstring(L,2),&id)){lua_pushnil(L);return 1;}lua_pushinteger(L,id);return 1; }
static int lua_cache_varc_int(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,a->cache.varc_int(a,(int)luaL_checkinteger(L,1)));return 1; }
static int lua_cache_varc_str(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);int id=(int)luaL_checkinteger(L,1);size_t required=0;
    if( !a->cache.varc_str(a,id,NULL,0,&required) || !required ){lua_pushnil(L);return 1;}
    luaL_Buffer buffer;char* out=luaL_buffinitsize(L,&buffer,required);
    if( !a->cache.varc_str(a,id,out,required,&required) ) return luaL_error(L,"varc string changed while reading");
    luaL_pushresultsize(&buffer,strlen(out));return 1;
}
static int lua_cache_set_varc_int(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);lua_Integer v=luaL_checkinteger(L,2);
    if( v<INT32_MIN || v>INT32_MAX ) return luaL_argerror(L,2,"integer out of range");
    lua_push_result(L,a->cache.set_varc_int(a,(int)luaL_checkinteger(L,1),(int)v));return 2;
}
static int lua_cache_set_varc_str(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);size_t length;char const* value=luaL_checklstring(L,2,&length);
    if( strlen(value)!=length ) return luaL_argerror(L,2,"varc string holds a NUL");
    lua_push_result(L,a->cache.set_varc_str(a,(int)luaL_checkinteger(L,1),value));return 2;
}
static void lua_push_type_char(lua_State* L,int c)
{
    char text[2]={(char)c,0};
    lua_pushstring(L,c>0&&c<128?text:"");
}
static int lua_cache_enum_def(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);int id=(int)luaL_checkinteger(L,1);
    struct ToriRS_EnumDef def;struct ToriRS_EnumEntry* entries=NULL;
    enum ToriRS_AssetState s=a->cache.enum_def(a,id,&def,NULL,0);
    if( s==TORIRS_ASSET_READY && def.count>0 )
    {
        entries=lua_newuserdatauv(L,sizeof(*entries)*(size_t)def.count,0);
        int count=def.count;
        s=a->cache.enum_def(a,id,&def,entries,count);
        if( s==TORIRS_ASSET_READY && def.count!=count ) return luaL_error(L,"enum %d changed while reading",id);
    }
    if( s!=TORIRS_ASSET_READY ){lua_pushnil(L);lua_pushstring(L,lua_asset_state_name(s));return 2;}
    lua_createtable(L,0,8);
    lua_pushinteger(L,def.id);lua_setfield(L,-2,"id");
    lua_push_type_char(L,def.key_type);lua_setfield(L,-2,"key_type");
    lua_push_type_char(L,def.value_type);lua_setfield(L,-2,"value_type");
    lua_pushboolean(L,def.value_is_string);lua_setfield(L,-2,"value_is_string");
    if( def.value_is_string ) lua_pushstring(L,def.default_string); else lua_pushinteger(L,def.default_int);
    lua_setfield(L,-2,"default");
    lua_createtable(L,def.count,0);
    for( int i=0;i<def.count;i++ ){lua_pushinteger(L,entries[i].key);lua_rawseti(L,-2,i+1);}
    lua_setfield(L,-2,"keys");
    lua_createtable(L,def.count,0);
    for( int i=0;i<def.count;i++ )
    {
        if( def.value_is_string ) lua_pushstring(L,entries[i].string_value); else lua_pushinteger(L,entries[i].int_value);
        lua_rawseti(L,-2,i+1);
    }
    lua_setfield(L,-2,"values");
    lua_pushstring(L,"ready");
    return 2;
}
/* A def list: the count first (capacity 0), then a Lua-owned buffer of
 * exactly that many, so nothing a record carries is cut. */
static int* lua_def_list_buffer(lua_State* L,struct ToriRS_DefList* list)
{
    int count=list->count;
    list->values=count>0?lua_newuserdatauv(L,sizeof(int)*(size_t)count,0):NULL;
    if( count<=0 ) lua_pushnil(L);
    list->capacity=count;
    return list->values;
}
static void lua_push_def_list(lua_State* L,struct ToriRS_DefList const* list)
{
    lua_createtable(L,list->count,0);
    for( int i=0;i<list->count&&i<list->capacity;i++ ){lua_pushinteger(L,list->values[i]);lua_rawseti(L,-2,i+1);}
}
static void lua_push_def_actions(lua_State* L,char (*actions)[TORIRS_DEF_ACTION_MAX])
{
    lua_createtable(L,TORIRS_DEF_ACTIONS,0);
    for( int i=0;i<TORIRS_DEF_ACTIONS;i++ )
    {
        /* RuneLite's getActions(): a null for an empty slot. A table cannot
         * hold nil, so an empty slot is false and the RuneLite layer reads it
         * back as null. */
        if( actions[i][0] ) lua_pushstring(L,actions[i]); else lua_pushboolean(L,0);
        lua_rawseti(L,-2,i+1);
    }
}
static int lua_cache_npc_def(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);int id=(int)luaL_checkinteger(L,1);struct ToriRS_NpcDef def;
    memset(&def,0,sizeof(def));
    enum ToriRS_AssetState s=a->cache.npc_def(a,id,&def);
    if( s==TORIRS_ASSET_READY )
    {
        lua_def_list_buffer(L,&def.transforms);lua_def_list_buffer(L,&def.models);
        lua_def_list_buffer(L,&def.recolor_from);lua_def_list_buffer(L,&def.recolor_to);
        s=a->cache.npc_def(a,id,&def);
        if( s==TORIRS_ASSET_READY && (def.transforms.count>def.transforms.capacity || def.models.count>def.models.capacity ||
            def.recolor_from.count>def.recolor_from.capacity || def.recolor_to.count>def.recolor_to.capacity) )
            return luaL_error(L,"npc %d changed while reading",id);
    }
    if( s!=TORIRS_ASSET_READY ){lua_pushnil(L);lua_pushstring(L,lua_asset_state_name(s));return 2;}
    lua_createtable(L,0,12);
    lua_pushinteger(L,def.id);lua_setfield(L,-2,"id");
    lua_pushstring(L,def.name);lua_setfield(L,-2,"name");
    lua_push_def_actions(L,def.actions);lua_setfield(L,-2,"actions");
    lua_pushinteger(L,def.size);lua_setfield(L,-2,"size");
    lua_pushinteger(L,def.combat_level);lua_setfield(L,-2,"combat_level");
    lua_pushinteger(L,def.transform_varbit);lua_setfield(L,-2,"transform_varbit");
    lua_pushinteger(L,def.transform_varp);lua_setfield(L,-2,"transform_varp");
    lua_pushinteger(L,def.impostor);lua_setfield(L,-2,"impostor");
    lua_push_def_list(L,&def.transforms);lua_setfield(L,-2,"transforms");
    lua_push_def_list(L,&def.models);lua_setfield(L,-2,"models");
    lua_push_def_list(L,&def.recolor_from);lua_setfield(L,-2,"recolor_from");
    lua_push_def_list(L,&def.recolor_to);lua_setfield(L,-2,"recolor_to");
    lua_pushstring(L,"ready");
    return 2;
}
static int lua_cache_sprite_image(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_ImageRef ref={0};
    enum ToriRS_AssetState s=a->cache.sprite_image(a,(int)luaL_checkinteger(L,1),(int)luaL_optinteger(L,2,0),&ref);
    if(ref.value)lua_pushinteger(L,ref.value);else lua_pushnil(L);
    lua_pushstring(L,lua_asset_state_name(s));
    return 2;
}
/* cache.seq_def(id) -> {id, frame_count, frame_lengths = {...}, duration,
 * frame_step, skeletal}, 'ready' | nil, 'pending'|'missing'. */
static int lua_cache_seq_def(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);int id=(int)luaL_checkinteger(L,1);struct ToriRS_SeqDef def;
    memset(&def,0,sizeof(def));
    enum ToriRS_AssetState s=a->cache.seq_def(a,id,&def);
    if( s==TORIRS_ASSET_READY )
    {
        lua_def_list_buffer(L,&def.frame_lengths);
        s=a->cache.seq_def(a,id,&def);
        if( s==TORIRS_ASSET_READY && def.frame_lengths.count>def.frame_lengths.capacity )
            return luaL_error(L,"seq %d changed while reading",id);
    }
    if( s!=TORIRS_ASSET_READY ){lua_pushnil(L);lua_pushstring(L,lua_asset_state_name(s));return 2;}
    lua_createtable(L,0,6);
    lua_pushinteger(L,def.id);lua_setfield(L,-2,"id");
    lua_pushinteger(L,def.frame_count);lua_setfield(L,-2,"frame_count");
    lua_push_def_list(L,&def.frame_lengths);lua_setfield(L,-2,"frame_lengths");
    lua_pushinteger(L,def.duration);lua_setfield(L,-2,"duration");
    lua_pushinteger(L,def.frame_step);lua_setfield(L,-2,"frame_step");
    lua_pushboolean(L,def.skeletal);lua_setfield(L,-2,"skeletal");
    lua_pushstring(L,"ready");
    return 2;
}
static int lua_cache_set_varbit(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);
    lua_Integer v=luaL_checkinteger(L,2);
    if( v<-2147483647-1||v>2147483647 ) return luaL_error(L,"cache.set_varbit: value out of int range");
    lua_push_result(L,a->cache.set_varbit(a,(int)luaL_checkinteger(L,1),(int)v));return 2;
}
static int lua_client_open_url(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);
    lua_push_result(L,a->client->open_url(a,luaL_checkstring(L,1)));return 2;
}
static int lua_client_worldmap_jump(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);
    lua_push_result(L,a->client->worldmap_jump(a,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2),(int)luaL_optinteger(L,3,0)));return 2;
}
/* The client monitor (ToriRS_ClientApi::monitor_arm / monitor /
 * frame_history): the C struct as a table, its states as their enum numbers. */
static int lua_client_monitor_arm(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);
    luaL_checktype(L,1,LUA_TBOOLEAN);
    lua_push_result(L,a->client->monitor_arm(a,lua_toboolean(L,1)!=0));return 2;
}
static int lua_client_monitor(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);
    struct ToriRS_ClientMonitor m;
    memset(&m,0,sizeof(m));
    m.struct_size=sizeof(m);
    a->client->monitor(a,&m);
    lua_createtable(L,0,36);
#define LUA_MON_INT(field) (lua_pushinteger(L,(lua_Integer)m.field),lua_setfield(L,-2,#field))
    LUA_MON_INT(sample_serial);LUA_MON_INT(fps);LUA_MON_INT(budget_us);LUA_MON_INT(frames);
    LUA_MON_INT(work_mean_us);LUA_MON_INT(work_p99_us);LUA_MON_INT(work_max_us);LUA_MON_INT(interval_mean_us);
    LUA_MON_INT(renderer);LUA_MON_INT(context);LUA_MON_INT(gpu_state);LUA_MON_INT(gpu_bytes_state);LUA_MON_INT(gpu_bytes);
    LUA_MON_INT(busy_state);LUA_MON_INT(busy_permille);LUA_MON_INT(cpu_state);LUA_MON_INT(cpu_permille);
    LUA_MON_INT(heap_in_use_bytes);LUA_MON_INT(heap_size_state);LUA_MON_INT(heap_size_bytes);
    LUA_MON_INT(process_state);LUA_MON_INT(process_bytes);LUA_MON_INT(js_heap_state);LUA_MON_INT(js_heap_bytes);
    LUA_MON_INT(net_state);LUA_MON_INT(net_in_bytes_per_s);LUA_MON_INT(net_out_bytes_per_s);
    LUA_MON_INT(audio_state);LUA_MON_INT(audio_voices);LUA_MON_INT(audio_dropped_frames);LUA_MON_INT(audio_stolen_voices);
    LUA_MON_INT(worker_state);LUA_MON_INT(worker_jobs_state);LUA_MON_INT(worker_jobs);
    LUA_MON_INT(worker_busy_state);LUA_MON_INT(worker_busy_permille);LUA_MON_INT(worker_cpu_state);LUA_MON_INT(worker_cpu_permille);
    LUA_MON_INT(worker_heap_state);LUA_MON_INT(worker_heap_in_use_bytes);LUA_MON_INT(worker_heap_size_state);LUA_MON_INT(worker_heap_size_bytes);
    LUA_MON_INT(worker_store_state);LUA_MON_INT(worker_store_reads_per_s);LUA_MON_INT(worker_store_misses);
    LUA_MON_INT(worker_tasks_state);LUA_MON_INT(worker_opens_thread);LUA_MON_INT(worker_opens_inline);LUA_MON_INT(worker_restarts);LUA_MON_INT(worker_lost);
    LUA_MON_INT(worker_decode_state);LUA_MON_INT(worker_decode_sent);LUA_MON_INT(worker_decode_answered);
    LUA_MON_INT(worker_decode_held_state);LUA_MON_INT(worker_decode_held);
#undef LUA_MON_INT
    lua_pushboolean(L,m.worker_stale);lua_setfield(L,-2,"worker_stale");
    lua_pushstring(L,m.gpu);lua_setfield(L,-2,"gpu");
    lua_pushstring(L,m.gpu_version);lua_setfield(L,-2,"gpu_version");
    lua_createtable(L,m.group_count,0);
    for( int i=0;i<m.group_count;i++ )
    {
        lua_createtable(L,0,2);
        lua_pushstring(L,m.groups[i].name);lua_setfield(L,-2,"name");
        lua_pushinteger(L,(lua_Integer)m.groups[i].live_bytes);lua_setfield(L,-2,"live_bytes");
        lua_rawseti(L,-2,i+1);
    }
    lua_setfield(L,-2,"groups");
    return 1;
}
static int lua_client_frame_history(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);
    uint32_t work[1024];
    uint32_t interval[1024];
    lua_Integer const capacity=luaL_optinteger(L,1,240);
    int n;
    luaL_argcheck(L,capacity>0&&capacity<=1024,1,"capacity is 1..1024");
    n=a->client->frame_history(a,work,interval,(int)capacity);
    lua_createtable(L,n,0);
    for( int i=0;i<n;i++ ){ lua_pushinteger(L,(lua_Integer)work[i]);lua_rawseti(L,-2,i+1); }
    lua_createtable(L,n,0);
    for( int i=0;i<n;i++ ){ lua_pushinteger(L,(lua_Integer)interval[i]);lua_rawseti(L,-2,i+1); }
    return 2;
}
/* The client's telemetry (ToriRS_ClientApi::telemetry / telemetry_set): the
 * reading as a table, its sources as an array of tables. */
static int lua_client_telemetry(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);
    static struct ToriRS_Telemetry t;
    memset(&t,0,sizeof(t));
    t.struct_size=sizeof(t);
    a->client->telemetry(a,&t);
    lua_createtable(L,0,12);
    lua_pushboolean(L,t.compiled);lua_setfield(L,-2,"compiled");
    lua_pushboolean(L,t.on);lua_setfield(L,-2,"on");
    lua_pushboolean(L,t.rated);lua_setfield(L,-2,"rated");
    lua_pushinteger(L,(lua_Integer)t.sample_serial);lua_setfield(L,-2,"sample_serial");
    lua_pushnumber(L,t.us_per_frame);lua_setfield(L,-2,"us_per_frame");
    lua_pushnumber(L,t.hooks_per_frame);lua_setfield(L,-2,"hooks_per_frame");
    lua_pushnumber(L,t.events_per_min);lua_setfield(L,-2,"events_per_min");
    lua_pushnumber(L,t.bytes_per_min);lua_setfield(L,-2,"bytes_per_min");
    lua_pushnumber(L,t.upload_bytes_per_min);lua_setfield(L,-2,"upload_bytes_per_min");
    lua_pushstring(L,t.cost);lua_setfield(L,-2,"cost");
    lua_pushstring(L,t.heaviest);lua_setfield(L,-2,"heaviest");
    lua_createtable(L,t.source_count,0);
    for( int i=0;i<t.source_count&&i<TORIRS_TELEMETRY_SOURCES_MAX;i++ )
    {
        lua_createtable(L,0,5);
        lua_pushstring(L,t.sources[i].name);lua_setfield(L,-2,"name");
        lua_pushboolean(L,t.sources[i].on);lua_setfield(L,-2,"on");
        lua_pushnumber(L,t.sources[i].us_per_frame);lua_setfield(L,-2,"us_per_frame");
        lua_pushnumber(L,t.sources[i].hooks_per_frame);lua_setfield(L,-2,"hooks_per_frame");
        lua_pushnumber(L,t.sources[i].events_per_min);lua_setfield(L,-2,"events_per_min");
        lua_rawseti(L,-2,i+1);
    }
    lua_setfield(L,-2,"sources");
    return 1;
}
static int lua_client_telemetry_set(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);
    lua_Integer const source=luaL_checkinteger(L,1);
    luaL_checktype(L,2,LUA_TBOOLEAN);
    lua_push_result(L,a->client->telemetry_set(a,(int)source,lua_toboolean(L,2)!=0));return 2;
}
static int lua_cache_loc_def(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);int id=(int)luaL_checkinteger(L,1);struct ToriRS_LocDef def;
    memset(&def,0,sizeof(def));
    enum ToriRS_AssetState s=a->cache.loc_def(a,id,&def);
    if( s==TORIRS_ASSET_READY )
    {
        lua_def_list_buffer(L,&def.transforms);
        s=a->cache.loc_def(a,id,&def);
        if( s==TORIRS_ASSET_READY && def.transforms.count>def.transforms.capacity )
            return luaL_error(L,"loc %d changed while reading",id);
    }
    if( s!=TORIRS_ASSET_READY ){lua_pushnil(L);lua_pushstring(L,lua_asset_state_name(s));return 2;}
    lua_createtable(L,0,12);
    lua_pushinteger(L,def.id);lua_setfield(L,-2,"id");
    lua_pushstring(L,def.name);lua_setfield(L,-2,"name");
    lua_push_def_actions(L,def.actions);lua_setfield(L,-2,"actions");
    lua_pushinteger(L,def.size_x);lua_setfield(L,-2,"size_x");
    lua_pushinteger(L,def.size_z);lua_setfield(L,-2,"size_z");
    lua_pushinteger(L,def.transform_varbit);lua_setfield(L,-2,"transform_varbit");
    lua_pushinteger(L,def.transform_varp);lua_setfield(L,-2,"transform_varp");
    lua_pushinteger(L,def.impostor);lua_setfield(L,-2,"impostor");
    lua_pushinteger(L,def.map_scene);lua_setfield(L,-2,"map_scene");
    lua_pushinteger(L,def.map_icon);lua_setfield(L,-2,"map_icon");
    lua_push_def_list(L,&def.transforms);lua_setfield(L,-2,"transforms");
    lua_pushstring(L,"ready");
    return 2;
}

/* ------------------------------------------------------------- api.client */

static struct ToriRS_ClientApi const* lua_client(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);if(!a->client)luaL_error(L,"client module is unavailable on this API minor version");return a->client; }
static int lua_client_display_get(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_ClientApi const* c=lua_client(L);int v,lo,hi;if(!c->display_get(a,(int)luaL_checkinteger(L,1),&v,&lo,&hi)){lua_pushnil(L);return 1;}lua_pushinteger(L,v);lua_pushinteger(L,lo);lua_pushinteger(L,hi);return 3; }
static int lua_client_display_set(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_ClientApi const* c=lua_client(L);lua_push_result(L,c->display_set(a,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2)));return 2; }
static int lua_client_feature_next(lua_State* L)
{
    struct ToriRS_Api* api = lua_current_api(L);
    struct ToriRS_ClientApi const* client = lua_client(L);
    struct ToriRS_FeatureInfo feature;
    int const next = client->feature_next(api, (int)luaL_optinteger(L, 1, -1), &feature);
    if( next < 0 ) { lua_pushnil(L); return 1; }
    lua_pushinteger(L, next);
    lua_createtable(L, 0, 12);
    lua_pushstring(L, feature.key); lua_setfield(L, -2, "key");
    lua_pushstring(L, feature.label); lua_setfield(L, -2, "label");
    lua_pushstring(L, feature.section); lua_setfield(L, -2, "section");
    lua_pushinteger(L, feature.kind); lua_setfield(L, -2, "kind");
    lua_pushinteger(L, feature.value); lua_setfield(L, -2, "value");
    /* What the engine acts on, which for a sentinel field is not `value`.
     * A Lua page that names a value to a person reads this one. */
    lua_pushinteger(L, feature.effective); lua_setfield(L, -2, "effective");
    lua_pushinteger(L, feature.min); lua_setfield(L, -2, "min");
    lua_pushinteger(L, feature.max); lua_setfield(L, -2, "max");
    lua_pushstring(L, feature.choices); lua_setfield(L, -2, "choices");
    lua_createtable(L, feature.value_count, 0);
    for( int i = 0; i < feature.value_count; i++ )
    {
        lua_pushinteger(L, feature.values[i]);
        lua_rawseti(L, -2, i + 1);
    }
    lua_setfield(L, -2, "values");
    lua_pushinteger(L, feature.value_count); lua_setfield(L, -2, "value_count");
    lua_pushboolean(L, feature.is_default != 0); lua_setfield(L, -2, "is_default");
    return 2;
}
static int lua_client_feature_get(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_ClientApi const* c=lua_client(L);int v;if(!c->feature_get(a,luaL_checkstring(L,1),&v)){lua_pushnil(L);return 1;}lua_pushinteger(L,v);return 1; }
static int lua_client_feature_set(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_ClientApi const* c=lua_client(L);lua_push_result(L,c->feature_set(a,luaL_checkstring(L,1),(int)luaL_checkinteger(L,2)));return 2; }
static int lua_client_world_cycle(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,lua_client(L)->world_cycle(a));return 1; }
static int lua_client_datestamp(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);char out[64];if(!lua_client(L)->datestamp(a,out,sizeof(out))){lua_pushnil(L);return 1;}lua_pushstring(L,out);return 1; }
static int lua_client_setting_color(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,lua_client(L)->setting_color(a,(int)luaL_checkinteger(L,1),(uint32_t)luaL_optinteger(L,2,0)));return 1; }
/* nil when not measured: never a 0 standing in for "no figure". */
static int lua_client_memory_bytes(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);uint64_t bytes=0;if(!lua_client(L)->memory_bytes(a,&bytes)){lua_pushnil(L);return 1;}lua_pushinteger(L,(lua_Integer)bytes);return 1; }
static int
lua_client_disable_self(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    (void)lua_current_api(L);
    lua_script_defer_disable(script, luaL_checkstring(L, 1));
    /* Unwind this Lua handler before native teardown resets its API table.
     * Nested dispatch records the request and the outermost callback flushes
     * it after every active Lua frame has returned. */
    return luaL_error(L, "plugin requested disable_self");
}

/* --------------------------------------------------------------- api.game */

static struct ToriRS_GameApi const* lua_game(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);if(!a->game)luaL_error(L,"game module is unavailable on this API minor version");return a->game; }
static int lua_game_skill(lua_State* L)
{
    /* nil for "no reading", exactly as before -- a Lua script that asked for
     * an unstated skill has always seen nil and still does. `stated` rides
     * along on the table so a script reading a snapshot never has to guess
     * whether its numbers are readings. */
    struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_SkillSnapshot v;memset(&v,0,sizeof(v));v.struct_size=sizeof(v);if(!lua_game(L)->skill(a,(int)luaL_checkinteger(L,1),&v)){lua_pushnil(L);return 1;}lua_createtable(L,0,9);lua_pushboolean(L,v.stated);lua_setfield(L,-2,"stated");lua_pushinteger(L,v.index);lua_setfield(L,-2,"index");lua_pushstring(L,v.name);lua_setfield(L,-2,"name");lua_pushinteger(L,v.current_level);lua_setfield(L,-2,"current_level");lua_pushinteger(L,v.base_level);lua_setfield(L,-2,"base_level");lua_pushinteger(L,v.xp);lua_setfield(L,-2,"xp");lua_pushinteger(L,v.level_xp);lua_setfield(L,-2,"level_xp");lua_pushinteger(L,v.next_level_xp);lua_setfield(L,-2,"next_level_xp");return 1;
}
static int lua_game_run_energy(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,lua_game(L)->run_energy(a));return 1; }
static int lua_game_inventory_size(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,lua_game(L)->inventory_size(a,lua_enum_integer(L,1,TORIRS_INVENTORY_BACKPACK,TORIRS_INVENTORY_BANK,"inventory")));return 1; }
static int lua_game_inventory_slot(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);int id,count;if(!lua_game(L)->inventory_slot(a,lua_enum_integer(L,1,TORIRS_INVENTORY_BACKPACK,TORIRS_INVENTORY_BANK,"inventory"),(int)luaL_checkinteger(L,2),&id,&count)){lua_pushnil(L);return 1;}lua_pushinteger(L,id);lua_pushinteger(L,count);return 2; }
static int lua_game_item_info(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_ItemInfo v;if(!lua_game(L)->item_info(a,(int)luaL_checkinteger(L,1),&v)){lua_pushnil(L);return 1;}lua_createtable(L,0,16);lua_pushinteger(L,v.obj_id);lua_setfield(L,-2,"obj_id");lua_pushstring(L,v.name);lua_setfield(L,-2,"name");lua_pushinteger(L,v.cost);lua_setfield(L,-2,"cost");lua_pushboolean(L,v.stackable);lua_setfield(L,-2,"stackable");lua_pushinteger(L,v.cert_link);lua_setfield(L,-2,"cert_link");lua_pushinteger(L,v.wearpos);lua_setfield(L,-2,"wearpos");lua_pushinteger(L,v.wearpos2);lua_setfield(L,-2,"wearpos2");lua_pushinteger(L,v.wearpos3);lua_setfield(L,-2,"wearpos3");lua_pushboolean(L,v.has_bonuses);lua_setfield(L,-2,"has_bonuses");lua_createtable(L,TORIRS_EQUIPMENT_BONUS_COUNT,0);for(int i=0;i<TORIRS_EQUIPMENT_BONUS_COUNT;i++){lua_pushinteger(L,v.bonus[i]);lua_rawseti(L,-2,i+1);}lua_setfield(L,-2,"bonuses");lua_pushinteger(L,v.attack_rate);lua_setfield(L,-2,"attack_rate");lua_pushinteger(L,v.ranged_strength);lua_setfield(L,-2,"ranged_strength");return 1;
}
static int lua_game_item_image(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_ImageRef ref={0};int style=lua_isnoneornil(L,3)?TORIRS_ITEM_ICON_BORDERED:lua_enum_integer(L,3,TORIRS_ITEM_ICON_PLAIN,TORIRS_ITEM_ICON_SELECTED,"item icon style");enum ToriRS_AssetState s=lua_game(L)->item_image(a,(int)luaL_checkinteger(L,1),(int)luaL_optinteger(L,2,1),style,&ref);if(ref.value)lua_pushinteger(L,ref.value);else lua_pushnil(L);lua_pushstring(L,lua_asset_state_name(s));return 2; }
static void lua_push_highlight(lua_State* L,struct ToriRS_HighlightItem const* v)
{
    lua_createtable(L,0,15);
#define HI(k,x) lua_pushinteger(L,(lua_Integer)(x));lua_setfield(L,-2,(k))
    HI("kind",v->kind);HI("element_id",v->element_id);HI("tile_x",v->tile_x);HI("tile_z",v->tile_z);HI("level",v->level);HI("size_x",v->size_x);HI("size_z",v->size_z);HI("rgb",v->rgb);HI("opacity",v->opacity);HI("outline_width",v->outline_width);HI("flags",v->flags);HI("fine_x",v->fine_x);HI("fine_z",v->fine_z);HI("overhead_height",v->overhead_height);
#undef HI
    lua_pushstring(L,v->name);lua_setfield(L,-2,"name");
}
static int lua_game_highlight_next(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_HighlightItem v;int n=lua_game(L)->highlight_next(a,(int)luaL_optinteger(L,1,-1),&v);if(n<0){lua_pushnil(L);return 1;}lua_pushinteger(L,n);lua_push_highlight(L,&v);return 2; }
static int lua_game_loot_source_next(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_LootSource v;int n=lua_game(L)->loot_source_next(a,(int)luaL_optinteger(L,1,-1),&v);if(n<0){lua_pushnil(L);return 1;}lua_pushinteger(L,n);lua_createtable(L,0,4);lua_pushinteger(L,v.id);lua_setfield(L,-2,"id");lua_pushstring(L,v.name);lua_setfield(L,-2,"name");lua_pushinteger(L,v.row_count);lua_setfield(L,-2,"row_count");lua_pushinteger(L,v.kill_count);lua_setfield(L,-2,"kill_count");return 2; }
static int lua_game_loot_row_next(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_LootRow v;int n=lua_game(L)->loot_row_next(a,(int)luaL_checkinteger(L,1),(int)luaL_optinteger(L,2,-1),&v);if(n<0){lua_pushnil(L);return 1;}lua_pushinteger(L,n);lua_createtable(L,0,3);lua_pushinteger(L,v.obj_id);lua_setfield(L,-2,"obj_id");lua_pushinteger(L,v.quantity);lua_setfield(L,-2,"quantity");lua_pushinteger(L,v.value);lua_setfield(L,-2,"value");return 2; }
static int lua_game_entity_part(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);char out[128];int kind=lua_enum_integer(L,1,TORIRS_ENTITY_NPC,TORIRS_ENTITY_OBJ,"entity kind");char const* p=lua_game(L)->entity_part(a,kind,(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),(int)luaL_checkinteger(L,4),(int)luaL_checkinteger(L,5),out,sizeof(out));if(p)lua_pushstring(L,p);else lua_pushnil(L);return 1; }
static int lua_game_entity_look(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_EntityAppearance v;luaL_checktype(L,2,LUA_TTABLE);v.hull=lua_table_bool(L,2,"hull",false);v.rgb=(uint32_t)lua_table_int(L,2,"rgb",0);v.fill_alpha=lua_table_int(L,2,"fill_alpha",0);v.shape=lua_table_int(L,2,"shape",TORIRS_HULL_BOUNDS);if(v.shape<TORIRS_HULL_BOUNDS||v.shape>TORIRS_HULL_MESH)return luaL_error(L,"entity hull shape is invalid");lua_push_result(L,lua_game(L)->entity_look(a,luaL_checkstring(L,1),&v));return 2; }
static int lua_game_entity_ops(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);char const* ops[8];int mode=lua_enum_integer(L,2,TORIRS_ENTITY_OPS_APPEND,TORIRS_ENTITY_OPS_NONE,"entity operation mode");luaL_checktype(L,3,LUA_TTABLE);int n=(int)lua_rawlen(L,3);if(n>8)return luaL_error(L,"too many entity operations");for(int i=0;i<n;i++){lua_rawgeti(L,3,i+1);ops[i]=luaL_checkstring(L,-1);lua_pop(L,1);}lua_push_result(L,lua_game(L)->entity_ops(a,luaL_checkstring(L,1),mode,ops,n,(uint32_t)luaL_optinteger(L,4,0)));return 2;
}
static int lua_game_loot_revision(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,(lua_Integer)lua_game(L)->loot_revision(a));return 1; }
static int lua_game_loot_source_clear(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushboolean(L,lua_game(L)->loot_source_clear(a,(int)luaL_checkinteger(L,1)));return 1; }
static int lua_game_chat_add(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);size_t length;
    lua_Integer type=luaL_checkinteger(L,1);
    char const* sender=luaL_optstring(L,2,"");
    char const* text=luaL_checklstring(L,3,&length);
    if( strlen(text)!=length ) return luaL_argerror(L,3,"chat text holds a NUL");
    lua_push_result(L,lua_game(L)->chat_add(a,type<INT_MIN||type>INT_MAX?-1:(int)type,sender,text));return 2;
}
static int lua_game_hint_arrow_tile(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,lua_game(L)->hint_arrow_tile(a,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2),(int)luaL_optinteger(L,3,0)));return 2; }
static int lua_game_hint_arrow_npc(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,lua_game(L)->hint_arrow_npc(a,(int)luaL_checkinteger(L,1)));return 2; }
static int lua_game_hint_arrow_clear(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,lua_game(L)->hint_arrow_clear(a));return 2; }
static int lua_game_hint_arrow(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_HintArrowInfo v;
    if( !lua_game(L)->hint_arrow(a,&v) ){lua_pushnil(L);return 1;}
    lua_createtable(L,0,5);
    lua_pushstring(L,v.kind==TORIRS_HINT_ARROW_NPC?"npc":v.kind==TORIRS_HINT_ARROW_TILE?"tile":"player");lua_setfield(L,-2,"kind");
    if( v.kind==TORIRS_HINT_ARROW_TILE ){lua_pushinteger(L,v.tile_x);lua_setfield(L,-2,"tile_x");lua_pushinteger(L,v.tile_z);lua_setfield(L,-2,"tile_z");}
    /* Always present, -1 when the arrow is another kind: RuneLite's
     * getHintArrowNpc is null for a tile arrow, and a reader tests one field. */
    lua_pushinteger(L,v.kind==TORIRS_HINT_ARROW_NPC?v.npc_slot:-1);lua_setfield(L,-2,"npc_slot");
    lua_pushinteger(L,v.kind==TORIRS_HINT_ARROW_PLAYER?v.player_pid:-1);lua_setfield(L,-2,"player_pid");
    return 1;
}
static int lua_game_sound(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_push_result(L,lua_game(L)->sound(a,(int)luaL_checkinteger(L,1),(int)luaL_optinteger(L,2,1),(int)luaL_optinteger(L,3,0)));return 2; }
static int lua_game_weight(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,lua_game(L)->weight(a));return 1; }
static int lua_game_world_types(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,lua_game(L)->world_types(a));return 1; }
static int lua_game_tick(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);lua_pushinteger(L,lua_game(L)->tick(a));return 1; }
/* container_size/container_slot: any container by the id on_inventory_changed
 * reported (ItemContainerChanged's getItemContainer). */
static int lua_game_container_size(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);int container=(int)luaL_checkinteger(L,1);lua_pushinteger(L,lua_game(L)->container_size(a,container));return 1; }
static int lua_game_container_slot(lua_State* L) { struct ToriRS_Api* a=lua_current_api(L);int container=(int)luaL_checkinteger(L,1);int slot=(int)luaL_checkinteger(L,2);int id=-1,count=0;if(!lua_game(L)->container_slot(a,container,slot,&id,&count)){lua_pushnil(L);return 1;}lua_pushinteger(L,id);lua_pushinteger(L,count);return 2; }
/* world_entity_next(cursor?) -> cursor, snapshot; world_entity_to_main(id, x, z) -> x, z. */
static int lua_game_world_entity_next(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_WorldEntitySnapshot v;memset(&v,0,sizeof(v));
    int n=lua_game(L)->world_entity_next(a,(int)luaL_optinteger(L,1,-1),&v);
    if(n<0){lua_pushnil(L);return 1;}
    lua_pushinteger(L,n);lua_createtable(L,0,12);
    lua_pushinteger(L,v.id);lua_setfield(L,-2,"id");lua_pushinteger(L,v.parent_view);lua_setfield(L,-2,"parent_view");
    lua_pushinteger(L,v.config_id);lua_setfield(L,-2,"config_id");lua_pushinteger(L,v.fine_x);lua_setfield(L,-2,"fine_x");
    lua_pushinteger(L,v.fine_z);lua_setfield(L,-2,"fine_z");lua_pushinteger(L,v.angle);lua_setfield(L,-2,"angle");
    lua_pushinteger(L,v.level);lua_setfield(L,-2,"level");lua_pushinteger(L,v.deck_level);lua_setfield(L,-2,"deck_level");
    lua_pushinteger(L,v.base_x);lua_setfield(L,-2,"base_x");lua_pushinteger(L,v.base_z);lua_setfield(L,-2,"base_z");
    lua_pushinteger(L,v.size_x);lua_setfield(L,-2,"size_x");lua_pushinteger(L,v.size_z);lua_setfield(L,-2,"size_z");
    return 2;
}
/* world_entity_loc_next(id, cursor?) -> cursor, loc snapshot (scenery_next's shape). */
static int lua_game_world_entity_loc_next(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);struct ToriRS_ScenerySnapshot v;memset(&v,0,sizeof(v));
    int n=lua_game(L)->world_entity_loc_next(a,(int)luaL_checkinteger(L,1),(int)luaL_optinteger(L,2,-1),&v);
    if(n<0){lua_pushnil(L);return 1;}
    lua_pushinteger(L,n);lua_push_loc(L,&v);return 2;
}
static int lua_game_world_entity_to_main(lua_State* L)
{
    struct ToriRS_Api* a=lua_current_api(L);int x=0,z=0;
    if(!lua_game(L)->world_entity_to_main(a,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),&x,&z)){lua_pushnil(L);return 1;}
    lua_pushinteger(L,x);lua_pushinteger(L,z);return 2;
}

/* ----------------------------------------------------- draw builder object */

static struct ToriRS_Graphics* lua_draw_builder(lua_State* L)
{
    struct LuaScript* script=lua_upvalue_script(L);if(!script||!script->cur_draw)return (void*)(intptr_t)luaL_error(L,"draw builder used outside a draw callback");return script->cur_draw;
}
static int lua_builder_rect(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);d->rect(d,(struct ToriRS_Rect){(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),(int)luaL_checkinteger(L,4)},lua_color_arg(L,5),(int)luaL_optinteger(L,6,255));return 0; }
static int lua_builder_line(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);d->line(d,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),(int)luaL_checkinteger(L,4),lua_color_arg(L,5),(int)luaL_optinteger(L,6,255));return 0; }
static int lua_builder_text(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);d->text(d,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2),luaL_checkstring(L,3),lua_isnoneornil(L,4)?0xffffffu:lua_color_arg(L,4));return 0; }
static int lua_builder_image(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);d->image(d,lua_image_arg(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),(int)luaL_optinteger(L,4,255));return 0; }
/* Arg 7 is the border's THICKNESS, and it defaults to the width the overlay
 * drew every border at before it was a parameter -- so a script that never
 * mentions it is byte-for-byte what it was. 0 means no border. */
static int lua_builder_world_tile(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);uint32_t fill=lua_color_arg(L,4);uint32_t outline=lua_isnoneornil(L,5)?fill:lua_color_arg(L,5);lua_push_result(L,d->world_tile(d,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),fill,outline,(int)luaL_optinteger(L,7,TORIRS_TILE_OUTLINE_WIDTH_DEFAULT),(int)luaL_optinteger(L,6,0),(int)luaL_optinteger(L,8,TORIRS_TILE_ON_TOP)));return 2; }
static int lua_builder_world_hull(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);int shape=TORIRS_HULL_BOUNDS;if(lua_type(L,4)==LUA_TSTRING){char const*name=lua_tostring(L,4);if(strcmp(name,"mesh")==0)shape=TORIRS_HULL_MESH;else if(strcmp(name,"bounds")!=0)return luaL_error(L,"unknown hull shape '%s'",name);}else if(!lua_isnoneornil(L,4))shape=lua_enum_integer(L,4,TORIRS_HULL_BOUNDS,TORIRS_HULL_MESH,"hull shape");lua_push_result(L,d->world_hull(d,(int)luaL_checkinteger(L,1),lua_color_arg(L,2),(int)luaL_optinteger(L,3,0),shape));return 2; }
static int lua_builder_image_clip(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);d->image_clip(d,lua_image_arg(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),lua_check_rect(L,4),(int)luaL_optinteger(L,5,255));return 0; }
static int lua_builder_context(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);struct ToriRS_DrawContext v;memset(&v,0,sizeof(v));v.struct_size=sizeof(v);if(!d->context(d,&v)){lua_pushnil(L);return 1;}lua_createtable(L,0,2);lua_push_rect(L,v.bounds);lua_setfield(L,-2,"bounds");lua_push_rect(L,v.clip);lua_setfield(L,-2,"clip");return 1; }
/*
 * draw.polygon(points, fill_rgb, fill_alpha, outline_rgb?, outline_width?)
 *
 * `points` is the flat {x1, y1, x2, y2, ...} array java.awt.Polygon's
 * xpoints/ypoints interleave to. A coordinate may be a float -- awt geometry
 * computes in doubles -- and is truncated toward zero the way Java's (int)
 * cast is. No outline colour means no border; a colour with no width is
 * BasicStroke's default, one pixel.
 */
static int lua_builder_polygon(lua_State* L)
{
    struct ToriRS_Graphics* d = lua_draw_builder(L);
    int xs[TORIRS_DRAW_POLYGON_POINTS_MAX];
    int ys[TORIRS_DRAW_POLYGON_POINTS_MAX];
    lua_Integer len;
    int count;
    uint32_t fill_rgb;
    int fill_alpha;
    uint32_t outline_rgb = 0;
    int outline_width = 0;

    luaL_checktype(L, 1, LUA_TTABLE);
    len = (lua_Integer)lua_rawlen(L, 1);
    if( len < 2 || (len & 1) != 0 )
        return luaL_error(L, "polygon points must be a non-empty {x1, y1, x2, y2, ...} array");
    if( len > 2 * TORIRS_DRAW_POLYGON_POINTS_MAX )
        return luaL_error(L, "polygon has more than %d points", TORIRS_DRAW_POLYGON_POINTS_MAX);
    count = (int)(len / 2);
    for( int i = 0; i < count; i++ )
    {
        for( int axis = 0; axis < 2; axis++ )
        {
            lua_Number v;
            int isnum = 0;
            lua_rawgeti(L, 1, (lua_Integer)i * 2 + axis + 1);
            v = lua_tonumberx(L, -1, &isnum);
            lua_pop(L, 1);
            if( !isnum || v != v || v < -2147483648.0 || v > 2147483647.0 )
                return luaL_error(L, "polygon point %d is not a pixel coordinate", i + 1);
            (axis == 0 ? xs : ys)[i] = (int)v;
        }
    }
    fill_rgb = lua_color_arg(L, 2);
    fill_alpha = (int)luaL_checkinteger(L, 3);
    if( !lua_isnoneornil(L, 4) )
    {
        outline_rgb = lua_color_arg(L, 4);
        outline_width = (int)luaL_optinteger(L, 5, 1);
    }
    lua_push_result(L, d->polygon(d, xs, ys, count, fill_rgb, fill_alpha, outline_rgb, outline_width));
    return 2;
}
static int lua_builder_text_width(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);int w=d->text_width(d,luaL_checkstring(L,1));if(w<0)lua_pushnil(L);else lua_pushinteger(L,w);return 1; }
static int lua_builder_text_height(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);int h=d->text_height(d);if(h<0)lua_pushnil(L);else lua_pushinteger(L,h);return 1; }
static int lua_builder_project(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);int x,y;if(!d->project(d,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2),(int)luaL_optinteger(L,3,0),&x,&y)){lua_pushnil(L);return 1;}lua_pushinteger(L,x);lua_pushinteger(L,y);return 2; }
static int lua_builder_minimap_project(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);int x,y;if(!d->minimap_project(d,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2),&x,&y)){lua_pushnil(L);return 1;}lua_pushinteger(L,x);lua_pushinteger(L,y);return 2; }
static int lua_builder_minimap_bounds(lua_State* L)
{
    struct ToriRS_Graphics* d = lua_draw_builder(L);
    struct ToriRS_MinimapBounds v;
    memset(&v, 0, sizeof(v));
    if( !d->minimap_bounds(d, &v) )
    {
        lua_pushnil(L);
        return 1;
    }
    lua_push_rect(L, v.box);
    lua_pushinteger(L, v.centre_x);
    lua_setfield(L, -2, "cx");
    lua_pushinteger(L, v.centre_y);
    lua_setfield(L, -2, "cy");
    lua_pushinteger(L, v.radius);
    lua_setfield(L, -2, "radius");
    return 1;
}
static int lua_builder_worldmap_project(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);int x,y;if(!d->worldmap_project(d,(int)luaL_checkinteger(L,1),(int)luaL_checkinteger(L,2),(int)luaL_checkinteger(L,3),&x,&y)){lua_pushnil(L);return 1;}lua_pushinteger(L,x);lua_pushinteger(L,y);return 2; }
static int lua_builder_worldmap_bounds(lua_State* L) { struct ToriRS_Graphics* d=lua_draw_builder(L);struct ToriRS_Rect r={0};if(!d->worldmap_bounds(d,&r)){lua_pushnil(L);return 1;}lua_push_rect(L,r);return 1; }

/* ---------------------------------------------------- panel builder object */

static struct ToriRS_PanelBuilder* lua_panel_builder(lua_State* L)
{
    struct LuaScript* script=lua_upvalue_script(L);if(!script||!script->cur_panel)return (void*)(intptr_t)luaL_error(L,"panel builder used outside on_ui_build");return script->cur_panel;
}
static int lua_panel_builder_heading(lua_State* L) { struct ToriRS_PanelBuilder* p=lua_panel_builder(L);p->heading(p,luaL_checkstring(L,1));return 0; }
static int lua_panel_builder_paragraph(lua_State* L) { struct ToriRS_PanelBuilder* p=lua_panel_builder(L);p->paragraph(p,luaL_checkstring(L,1));return 0; }
static int lua_panel_builder_toggle(lua_State* L) { struct ToriRS_PanelBuilder* p=lua_panel_builder(L);p->toggle(p,luaL_checkstring(L,1),luaL_checkstring(L,2),lua_toboolean(L,3)!=0);return 0; }
static int lua_panel_builder_select(lua_State* L) { struct ToriRS_PanelBuilder* p=lua_panel_builder(L);struct ToriRS_SelectOption options[PLUGIN_LUA_OPTIONS_MAX];int n=lua_select_options_arg(L,4,options,PLUGIN_LUA_OPTIONS_MAX);p->select(p,luaL_checkstring(L,1),luaL_checkstring(L,2),luaL_checkstring(L,3),options,n);return 0; }
static int lua_panel_builder_button(lua_State* L) { struct ToriRS_PanelBuilder* p=lua_panel_builder(L);p->button(p,luaL_checkstring(L,1),luaL_checkstring(L,2),lua_isnoneornil(L,3)||lua_toboolean(L,3));return 0; }
static int lua_panel_builder_custom(lua_State* L) { struct ToriRS_PanelBuilder* p=lua_panel_builder(L);p->custom(p,luaL_checkstring(L,1),(int)luaL_optinteger(L,2,TORIRS_PANEL_CUSTOM_HEIGHT_DEFAULT));return 0; }
static int lua_panel_builder_label(lua_State* L) { struct ToriRS_PanelBuilder* p=lua_panel_builder(L);p->label(p,luaL_checkstring(L,1),luaL_checkstring(L,2));return 0; }
static int lua_panel_builder_key_value(lua_State* L) { struct ToriRS_PanelBuilder* p=lua_panel_builder(L);p->key_value(p,luaL_checkstring(L,1),luaL_checkstring(L,2),luaL_checkstring(L,3));return 0; }
static int lua_panel_builder_action_row(lua_State* L) { struct ToriRS_PanelBuilder*p=lua_panel_builder(L);p->action_row(p,luaL_checkstring(L,1),luaL_checkstring(L,2),luaL_optstring(L,3,""));return 0; }
static int lua_panel_builder_node(lua_State* L)
{
    struct ToriRS_PanelBuilder* panel = lua_panel_builder(L);
    struct ToriRS_PanelNode node;
    struct ToriRS_SelectOption options[PLUGIN_LUA_OPTIONS_MAX];
    memset(&node, 0, sizeof(node));
    node.struct_size = sizeof(node);
    luaL_checktype(L, 1, LUA_TTABLE);
    node.kind = lua_table_int(L, 1, "kind", TORIRS_PANEL_LABEL);
    node.id = lua_table_string(L, 1, "id");
    node.label = lua_table_string(L, 1, "label");
    node.text = lua_table_string(L, 1, "text");
    node.value = lua_table_int(L, 1, "value", 0);
    node.preferred_height = lua_table_int(L, 1, "preferred_height", 0);
    lua_raw_getfield(L, 1, "options");
    if( lua_istable(L, -1) )
    {
        node.option_count = lua_select_options_arg(
            L, -1, options, PLUGIN_LUA_OPTIONS_MAX);
        node.options = options;
    }
    else if( !lua_isnil(L, -1) )
        return luaL_error(L, "panel node options must be an array");
    lua_pop(L, 1);
    lua_push_result(L, panel->node(panel, &node));
    return 2;
}

static int64_t
lua_table_int64(lua_State* L, int index, char const* key)
{
    int64_t out;
    index = lua_absindex(L, index);
    lua_raw_getfield(L, index, key);
    out = lua_isnumber(L, -1) ? (int64_t)lua_tointeger(L, -1) : 0;
    lua_pop(L, 1);
    return out;
}

/* ------------------------------------------------------- porcelain layer */

/*
 * api.porcelain.* is the same verb table a C plugin reaches through
 * api->porcelain, with the same names, so the inventory test compares the two
 * field for field. Only the ARITY differs: a Lua script is one plugin, so the
 * handle is the script's and never an argument -- the same shortening
 * api.widgets.get already takes.
 *
 * An element is named by a small grammar rather than a table, because a
 * plugin writes one on nearly every line: "minimap", "orb:run",
 * "chat_filter:3", "tab:inventory", "panel:inventory", "role:my_role".
 */
static struct
{
    char const* name;
    enum PorcelainElementKind kind;
} const LUA_PORCELAIN_ELEMENTS[] = {
    {"viewport", PORCELAIN_EL_VIEWPORT},
    {"minimap", PORCELAIN_EL_MINIMAP},
    {"compass", PORCELAIN_EL_COMPASS},
    {"orbs", PORCELAIN_EL_ORBS},
    {"orb", PORCELAIN_EL_ORB},
    {"chat", PORCELAIN_EL_CHAT},
    {"chat_bar", PORCELAIN_EL_CHAT_BAR},
    {"chat_backing", PORCELAIN_EL_CHAT_BACKING},
    {"chat_input", PORCELAIN_EL_CHAT_INPUT},
    {"chat_filter", PORCELAIN_EL_CHAT_FILTER},
    {"report_button", PORCELAIN_EL_REPORT_BUTTON},
    {"public_chat_button", PORCELAIN_EL_PUBLIC_CHAT_BUTTON},
    {"sidebar", PORCELAIN_EL_SIDEBAR},
    {"tab", PORCELAIN_EL_TAB},
    {"panel", PORCELAIN_EL_PANEL},
    {"modal", PORCELAIN_EL_MODAL},
    {"lane_chrome", PORCELAIN_EL_LANE_CHROME},
    {"frame_root", PORCELAIN_EL_FRAME_ROOT},
    {"canvas", PORCELAIN_EL_CANVAS},
    {"safe", PORCELAIN_EL_SAFE},
    {"usable", PORCELAIN_EL_USABLE},
    {"role", PORCELAIN_EL_ROLE},
    {"minimap_edge", PORCELAIN_EL_MINIMAP_EDGE},
    {NULL, PORCELAIN_EL_NONE}};

static char const* const LUA_PORCELAIN_ORBS[PORCELAIN_ORB_COUNT] = {"hitpoints", "prayer", "run",
                                                                    "spec"};

/* The element's `role` string must outlive the call, so each parsed element
 * keeps its suffix in the script's own scratch ring rather than in the Lua
 * stack slot the collector may reclaim. */
static char const*
lua_porcelain_intern(struct LuaScript* script, char const* text)
{
    char* slot;
    assert(text);
    if( !text[0] ) return NULL;
    slot = script->porcelain_names[script->porcelain_name_next];
    script->porcelain_name_next =
        (script->porcelain_name_next + 1) % LUA_PORCELAIN_NAME_RING;
    snprintf(slot, PORCELAIN_NAME_MAX, "%s", text);
    return slot;
}

static struct PorcelainElement
lua_porcelain_element_arg(lua_State* L, int index)
{
    struct LuaScript* script = lua_upvalue_script(L);
    struct PorcelainElement element;
    char const* spec = luaL_checkstring(L, index);
    char const* colon = strchr(spec, ':');
    char head[PORCELAIN_NAME_MAX];
    size_t head_len = colon ? (size_t)(colon - spec) : strlen(spec);

    memset(&element, 0, sizeof(element));
    if( head_len >= sizeof(head) ) head_len = sizeof(head) - 1;
    memcpy(head, spec, head_len);
    head[head_len] = '\0';
    for( int i = 0; LUA_PORCELAIN_ELEMENTS[i].name; i++ )
    {
        if( strcmp(LUA_PORCELAIN_ELEMENTS[i].name, head) != 0 ) continue;
        element.kind = LUA_PORCELAIN_ELEMENTS[i].kind;
        break;
    }
    if( element.kind == PORCELAIN_EL_NONE )
        luaL_error(L, "unknown porcelain element '%s'", spec);
    if( !colon ) return element;
    switch( element.kind )
    {
    case PORCELAIN_EL_ORB:
        for( int i = 0; i < PORCELAIN_ORB_COUNT; i++ )
            if( strcmp(LUA_PORCELAIN_ORBS[i], colon + 1) == 0 ) element.member = i;
        break;
    case PORCELAIN_EL_CHAT_FILTER:
    case PORCELAIN_EL_LANE_CHROME:
        element.member = atoi(colon + 1);
        break;
    default:
        element.role = lua_porcelain_intern(script, colon + 1);
        break;
    }
    return element;
}

static struct PorcelainElement
lua_porcelain_element_field(lua_State* L, int table, char const* key)
{
    struct PorcelainElement element;
    memset(&element, 0, sizeof(element));
    lua_raw_getfield(L, table, key);
    if( !lua_isnoneornil(L, -1) )
    {
        lua_pushvalue(L, -1);
        element = lua_porcelain_element_arg(L, lua_gettop(L));
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return element;
}

static struct Porcelain*
lua_porcelain(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    if( !script || !script->porcelain )
        return (void*)(intptr_t)luaL_error(L, "api.porcelain.open has not been called");
    return script->porcelain;
}

/* Callbacks the script handed to Porcelain: one fixed table, each entry the
 * `user` pointer the trampoline receives, so no ref is looked up by search. */
static struct LuaPorcelainCallback*
lua_porcelain_callback_alloc(lua_State* L, int index, char const* key)
{
    struct LuaScript* script = lua_upvalue_script(L);
    for( int i = 0; i < LUA_PORCELAIN_CALLBACK_MAX; i++ )
    {
        struct LuaPorcelainCallback* slot = &script->porcelain_callbacks[i];
        if( slot->used && key && slot->key[0] && strcmp(slot->key, key) == 0 )
        {
            luaL_unref(L, LUA_REGISTRYINDEX, slot->ref);
            lua_pushvalue(L, index);
            slot->ref = luaL_ref(L, LUA_REGISTRYINDEX);
            return slot;
        }
    }
    for( int i = 0; i < LUA_PORCELAIN_CALLBACK_MAX; i++ )
    {
        struct LuaPorcelainCallback* slot = &script->porcelain_callbacks[i];
        if( slot->used ) continue;
        memset(slot, 0, sizeof(*slot));
        slot->used = true;
        slot->script = script;
        if( key ) snprintf(slot->key, sizeof(slot->key), "%s", key);
        lua_pushvalue(L, index);
        slot->ref = luaL_ref(L, LUA_REGISTRYINDEX);
        return slot;
    }
    return (void*)(intptr_t)luaL_error(L, "porcelain callback table is full");
}

static void lua_porcelain_callbacks_clear(struct LuaScript* script)
{
    for( int i = 0; i < LUA_PORCELAIN_CALLBACK_MAX; i++ )
    {
        if( !script->porcelain_callbacks[i].used ) continue;
        luaL_unref(script->L, LUA_REGISTRYINDEX, script->porcelain_callbacks[i].ref);
        memset(&script->porcelain_callbacks[i], 0, sizeof(script->porcelain_callbacks[i]));
    }
    script->porcelain_name_next = 0;
}

static bool
lua_porcelain_begin(struct LuaPorcelainCallback* slot, struct ToriRS_Api* api)
{
    assert(slot);
    if( !slot->used || !slot->script || !slot->script->alive || !slot->script->L )
        return false;
    if( !lua_callback_scope_push(slot->script, api) ) return false;
    lua_rawgeti(slot->script->L, LUA_REGISTRYINDEX, slot->ref);
    if( slot->script->callback_depth == 1 )
        slot->script->cur_where = "a porcelain callback";
    return true;
}

static void
lua_porcelain_end(struct LuaPorcelainCallback* slot, struct ToriRS_Api* api, int args,
                  int results, char const* where)
{
    struct LuaScript* script = slot->script;
    int rc = lua_callback_pcall(script, args, results);
    if( rc != LUA_OK )
    {
        char error[128];
        snprintf(error, sizeof(error), "%s", lua_tostring(script->L, -1)
                                                 ? lua_tostring(script->L, -1) : "error");
        lua_pop(script->L, 1);
        lua_script_fault(script, api, where, error);
    }
}

/* A handler whose answer MEANS something: a caption the plugin refused, a
 * table it could not parse. Nothing returned is acceptance, so a handler
 * written without a `return` is not read as a refusal. */
static bool
lua_porcelain_end_bool(struct LuaPorcelainCallback* slot, struct ToriRS_Api* api, int args,
                       char const* where)
{
    struct LuaScript* script = slot->script;
    bool accepted;
    int rc = lua_callback_pcall(script, args, 1);
    if( rc != LUA_OK )
    {
        char error[128];
        snprintf(error, sizeof(error), "%s", lua_tostring(script->L, -1)
                                                 ? lua_tostring(script->L, -1) : "error");
        lua_pop(script->L, 1);
        lua_script_fault(script, api, where, error);
        return false;
    }
    accepted = lua_isnoneornil(script->L, -1) ? true : lua_toboolean(script->L, -1) != 0;
    lua_pop(script->L, 1);
    return accepted;
}

static void
lua_porcelain_op(struct ToriRS_Api* api, void* user, char const* key)
{
    struct LuaPorcelainCallback* slot = user;
    if( !lua_porcelain_begin(slot, api) ) return;
    lua_pushstring(slot->script->L, key);
    lua_porcelain_end(slot, api, 1, 0, "porcelain.control.on_op");
}

static void
lua_porcelain_tick_cb(struct ToriRS_Api* api, void* user, uint64_t elapsed_ms)
{
    struct LuaPorcelainCallback* slot = user;
    if( !lua_porcelain_begin(slot, api) ) return;
    /* The REAL elapsed time, which is what a rate divides by. */
    lua_pushinteger(slot->script->L, (lua_Integer)elapsed_ms);
    lua_porcelain_end(slot, api, 1, 0, "porcelain.every");
}

static void
lua_porcelain_ready_cb(struct ToriRS_Api* api, void* user, unsigned what)
{
    struct LuaPorcelainCallback* slot = user;
    if( !lua_porcelain_begin(slot, api) ) return;
    lua_pushinteger(slot->script->L, (lua_Integer)what);
    lua_porcelain_end(slot, api, 1, 0, "porcelain.when_ready");
}

static void
lua_porcelain_edge_cb(struct ToriRS_Api* api, void* user, bool down)
{
    struct LuaPorcelainCallback* slot = user;
    if( !lua_porcelain_begin(slot, api) ) return;
    lua_pushboolean(slot->script->L, down);
    lua_porcelain_end(slot, api, 1, 0, "porcelain.key_edge");
}

static bool
lua_porcelain_paint_cb(struct ToriRS_Api* api, void* user, uint32_t* argb, int width, int height)
{
    struct LuaPorcelainCallback* slot = user;
    lua_State* L;
    bool painted = false;

    if( !lua_porcelain_begin(slot, api) ) return false;
    L = slot->script->L;
    lua_pushinteger(L, width);
    lua_pushinteger(L, height);
    lua_porcelain_end(slot, api, 2, 1, "porcelain.derived");
    if( lua_type(L, -1) == LUA_TTABLE )
    {
        lua_Integer const cells = (lua_Integer)width * (lua_Integer)height;
        for( lua_Integer i = 0; i < cells; i++ )
        {
            lua_rawgeti(L, -1, i + 1);
            argb[i] = (uint32_t)luaL_optinteger(L, -1, 0);
            lua_pop(L, 1);
        }
        painted = true;
    }
    lua_pop(L, 1);
    return painted;
}

/* The describe builder, handed to the describe function the way the panel
 * builder is handed to on_ui_build. */
static struct ToriRS_PorcelainDescribe*
lua_porcelain_describe_object(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    if( !script || !script->cur_describe )
        return (void*)(intptr_t)luaL_error(L, "porcelain describe builder used outside describe");
    return script->cur_describe;
}

static struct PorcelainPlacement
lua_porcelain_place_field(lua_State* L, int table)
{
    struct PorcelainPlacement place;
    char const* kind;

    memset(&place, 0, sizeof(place));
    lua_raw_getfield(L, table, "place");
    if( lua_type(L, -1) != LUA_TTABLE )
    {
        lua_pop(L, 1);
        luaL_error(L, "a porcelain item needs a place");
        return place;
    }
    {
        int const at = lua_gettop(L);
        lua_raw_getfield(L, at, "kind");
        kind = luaL_optstring(L, -1, "at_element");
        if( strcmp(kind, "replace") == 0 ) place.kind = PORCELAIN_REPLACE;
        else if( strcmp(kind, "inside") == 0 ) place.kind = PORCELAIN_INSIDE;
        /* A child of the element, in the element's own coordinates, with no
         * anchor. INSIDE reads identically and pays an anchor; one live
         * anchor is what makes UITree_FrameHasDepth true. */
        else if( strcmp(kind, "within") == 0 ) place.kind = PORCELAIN_WITHIN;
        else if( strcmp(kind, "beside") == 0 ) place.kind = PORCELAIN_BESIDE;
        else if( strcmp(kind, "at_canvas") == 0 ) place.kind = PORCELAIN_AT_CANVAS;
        else if( strcmp(kind, "at_usable") == 0 ) place.kind = PORCELAIN_AT_USABLE;
        else place.kind = PORCELAIN_AT_ELEMENT;
        lua_pop(L, 1);
        place.on = lua_porcelain_element_field(L, at, "on");
        place.depth = lua_porcelain_element_field(L, at, "depth");
        /* Where in the tree an at_canvas/at_usable control lives. The C layer
         * asserts it on any other kind; a script gets an error instead. */
        place.sibling_of = lua_porcelain_element_field(L, at, "sibling_of");
        if( place.sibling_of.kind > PORCELAIN_EL_NONE && place.kind != PORCELAIN_AT_CANVAS &&
            place.kind != PORCELAIN_AT_USABLE )
            luaL_error(L, "place.sibling_of is only for at_canvas and at_usable");
        place.dx = lua_table_int(L, at, "dx", 0);
        place.dy = lua_table_int(L, at, "dy", 0);
        lua_raw_getfield(L, at, "behind");
        place.behind = lua_toboolean(L, -1) != 0;
        lua_pop(L, 1);
        lua_raw_getfield(L, at, "corner");
        if( !lua_isnoneornil(L, -1) )
        {
            char const* corner = lua_tostring(L, -1);
            if( corner )
            {
                if( strcmp(corner, "top_right") == 0 ) place.corner_or_side = PORCELAIN_TOP_RIGHT;
                else if( strcmp(corner, "bottom_left") == 0 ) place.corner_or_side = PORCELAIN_BOTTOM_LEFT;
                else if( strcmp(corner, "bottom_right") == 0 ) place.corner_or_side = PORCELAIN_BOTTOM_RIGHT;
                else if( strcmp(corner, "centre") == 0 || strcmp(corner, "center") == 0 )
                    place.corner_or_side = PORCELAIN_CENTRE;
                else place.corner_or_side = PORCELAIN_TOP_LEFT;
            }
        }
        lua_pop(L, 1);
        lua_raw_getfield(L, at, "side");
        if( !lua_isnoneornil(L, -1) )
        {
            char const* side = lua_tostring(L, -1);
            if( side )
            {
                if( strcmp(side, "left") == 0 ) place.corner_or_side = PORCELAIN_LEFT;
                else if( strcmp(side, "above") == 0 ) place.corner_or_side = PORCELAIN_ABOVE;
                else if( strcmp(side, "below") == 0 ) place.corner_or_side = PORCELAIN_BELOW;
                else place.corner_or_side = PORCELAIN_RIGHT;
            }
        }
        lua_pop(L, 1);
    }
    lua_pop(L, 1);
    return place;
}

static void
lua_porcelain_item_arg(lua_State* L, int index, struct PorcelainItem* out, char const** out_key)
{
    luaL_checktype(L, index, LUA_TTABLE);
    memset(out, 0, sizeof(*out));
    out->key = lua_table_string(L, index, "key");
    luaL_argcheck(L, out->key != NULL, index, "a porcelain item needs a key");
    out->image = lua_table_string(L, index, "image");
    out->place = lua_porcelain_place_field(L, index);
    out->w = lua_table_int(L, index, "w", 0);
    out->h = lua_table_int(L, index, "h", 0);
    out->opacity = lua_table_int(L, index, "opacity", PORCELAIN_OPACITY_DEFAULT);
    out->text = lua_table_string(L, index, "text");
    out->rgb = (uint32_t)lua_table_int(L, index, "rgb", 0xffffff);
    out->align = lua_table_int(L, index, "align", 1);
    lua_raw_getfield(L, index, "outline");
    out->outline = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    out->op_label = lua_table_string(L, index, "op_label");
    lua_raw_getfield(L, index, "hit");
    out->hit = lua_isnoneornil(L, -1) ? false : lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    lua_raw_getfield(L, index, "enabled");
    out->enabled = lua_isnoneornil(L, -1) ? true : lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    out->visible_with = lua_porcelain_element_field(L, index, "visible_with");
    lua_raw_getfield(L, index, "on_op");
    if( lua_type(L, -1) == LUA_TFUNCTION )
    {
        struct LuaPorcelainCallback* slot =
            lua_porcelain_callback_alloc(L, lua_gettop(L), out->key);
        out->on_op = lua_porcelain_op;
        out->user = slot;
    }
    lua_pop(L, 1);
    *out_key = out->key;
}

static int lua_porcelain_control(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    struct PorcelainItem item; char const* key;
    lua_porcelain_item_arg(L, 1, &item, &key);
    d->control(d, &item);
    return 0;
}
static int lua_porcelain_piece(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    struct PorcelainItem item; char const* key;
    lua_porcelain_item_arg(L, 1, &item, &key);
    d->piece(d, &item);
    return 0;
}
static int lua_porcelain_text(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    struct PorcelainItem item; char const* key;
    lua_porcelain_item_arg(L, 1, &item, &key);
    d->text(d, &item);
    return 0;
}
static int lua_porcelain_blocker(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    struct PorcelainItem item; char const* key;
    lua_porcelain_item_arg(L, 1, &item, &key);
    d->blocker(d, item.key, item.op_label ? item.op_label : "Continue", item.place, item.w,
               item.h, item.on_op, item.user);
    return 0;
}
static int lua_porcelain_move(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    struct PorcelainElement element = lua_porcelain_element_arg(L, 1);
    struct ToriRS_WidgetBounds box;
    luaL_checktype(L, 2, LUA_TTABLE);
    box.x = (int32_t)lua_table_int(L, 2, "x", PORCELAIN_KEEP_RELATIVE);
    box.y = (int32_t)lua_table_int(L, 2, "y", PORCELAIN_KEEP_RELATIVE);
    box.width = (int32_t)lua_table_int(L, 2, "width", 0);
    box.height = (int32_t)lua_table_int(L, 2, "height", 0);
    d->move(d, element, box, (int)luaL_optinteger(L, 3, 0));
    return 0;
}
static int lua_porcelain_hide(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    d->hide(d, lua_porcelain_element_arg(L, 1));
    return 0;
}
static int lua_porcelain_raise(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    struct PorcelainElement element = lua_porcelain_element_arg(L, 1);
    /* An absent second argument is kind NONE: "above everything this plugin
     * owns", which is the form a frame provider wants and the only one it can
     * state. @see ToriRS_PorcelainApi::raise */
    struct PorcelainElement over = lua_isnoneornil(L, 2)
                                       ? (struct PorcelainElement){PORCELAIN_EL_NONE, 0, NULL}
                                       : lua_porcelain_element_arg(L, 2);
    d->raise(d, element, over, lua_toboolean(L, 3) != 0);
    return 0;
}
static int lua_porcelain_skin(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    struct PorcelainElement element = lua_porcelain_element_arg(L, 1);
    d->skin(d, element, luaL_optstring(L, 2, NULL), luaL_optstring(L, 3, NULL));
    return 0;
}
static int lua_porcelain_opacity(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    struct PorcelainElement element = lua_porcelain_element_arg(L, 1);
    d->opacity(d, element, (int)luaL_checkinteger(L, 2));
    return 0;
}
static int lua_porcelain_unsupported(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    d->unsupported(d, luaL_checkstring(L, 1));
    return 0;
}


/** The kind name a row action reports. Same spelling as on_ui_action's. */
static char const*
lua_porcelain_action_name(int action)
{
    static char const* const names[] = {"activate", "toggle", "text", "pick",
                                        "drag",     "scroll", "key",  "menu"};
    return action >= 0 && action < (int)(sizeof(names) / sizeof(names[0]))
               ? names[action]
               : "unknown";
}

/* ------------------------------------------------------------ panel rows */

/*
 * A row is named by its kind, the same way an element is named by a string:
 * a page plugin writes one on nearly every line, and a numeric enum in a Lua
 * table is a number nobody can read back in a diff.
 */
static char const* const LUA_PORCELAIN_ROW_KINDS[PORCELAIN_ROW_KIND_COUNT] = {
    "heading", "paragraph", "label",     "key_value", "toggle", "select",
    "button",  "action_row", "separator", "progress",  "custom"};

static enum PorcelainRowKind
lua_porcelain_row_kind(lua_State* L, int table)
{
    char const* name;
    lua_raw_getfield(L, table, "kind");
    name = lua_tostring(L, -1);
    if( name )
        for( int i = 0; i < PORCELAIN_ROW_KIND_COUNT; i++ )
            if( strcmp(name, LUA_PORCELAIN_ROW_KINDS[i]) == 0 )
            {
                lua_pop(L, 1);
                return (enum PorcelainRowKind)i;
            }
    lua_pop(L, 1);
    /* Guessing a kind would declare a row of the wrong shape under the
     * plugin's own key, which is a page that looks built and is not. */
    return (enum PorcelainRowKind)luaL_error(
        L, "porcelain row needs a kind: heading, paragraph, label, key_value, toggle, "
           "select, button, action_row, separator, progress or custom");
}

static void
lua_porcelain_row_action(struct ToriRS_Api* api, void* user,
                         struct PorcelainRowAction const* action)
{
    struct LuaPorcelainCallback* slot = user;
    if( !lua_porcelain_begin(slot, api) ) return;
    lua_pushstring(slot->script->L, action->key);
    lua_createtable(slot->script->L, 0, 6);
    lua_pushstring(slot->script->L, action->key);
    lua_setfield(slot->script->L, -2, "key");
    lua_pushstring(slot->script->L, lua_porcelain_action_name(action->kind));
    lua_setfield(slot->script->L, -2, "action");
    lua_pushinteger(slot->script->L, action->value);
    lua_setfield(slot->script->L, -2, "value");
    lua_pushboolean(slot->script->L, action->value != 0);
    lua_setfield(slot->script->L, -2, "on");
    lua_pushstring(slot->script->L, action->text);
    lua_setfield(slot->script->L, -2, "text");
    lua_pushinteger(slot->script->L, action->x);
    lua_setfield(slot->script->L, -2, "x");
    lua_pushinteger(slot->script->L, action->y);
    lua_setfield(slot->script->L, -2, "y");
    lua_porcelain_end(slot, api, 2, 0, "porcelain.row.on_action");
}

static void
lua_porcelain_row_paint(struct ToriRS_Api* api, void* user, char const* key,
                        struct ToriRS_Graphics* draw)
{
    struct LuaPorcelainCallback* slot = user;
    if( !lua_porcelain_begin(slot, api) ) return;
    slot->script->cur_draw = draw;
    lua_pushstring(slot->script->L, key);
    lua_rawgeti(slot->script->L, LUA_REGISTRYINDEX, slot->script->draw_ref);
    lua_porcelain_end(slot, api, 2, 0, "porcelain.row.paint");
    slot->script->cur_draw = NULL;
}

static int lua_porcelain_row(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    struct ToriRS_SelectOption options[PLUGIN_LUA_OPTIONS_MAX];
    struct PorcelainRow row;

    luaL_checktype(L, 1, LUA_TTABLE);
    memset(&row, 0, sizeof(row));
    row.key = lua_table_string(L, 1, "key");
    luaL_argcheck(L, row.key != NULL, 1, "a porcelain row needs a key");
    row.kind = lua_porcelain_row_kind(L, 1);
    row.label = lua_table_string(L, 1, "label");
    row.text = lua_table_string(L, 1, "text");
    row.value = lua_table_int(L, 1, "value", 0);
    row.height = lua_table_int(L, 1, "height", 0);
    row.hit_key = (uint64_t)lua_table_int(L, 1, "hit_key", 0);
    row.paint_key = (uint64_t)lua_table_int(L, 1, "paint_key", 0);
    lua_raw_getfield(L, 1, "disabled");
    row.disabled = lua_toboolean(L, -1) != 0;
    lua_pop(L, 1);
    lua_raw_getfield(L, 1, "options");
    if( lua_istable(L, -1) )
    {
        row.option_count = lua_select_options_arg(L, -1, options, PLUGIN_LUA_OPTIONS_MAX);
        row.options = options;
    }
    else if( !lua_isnil(L, -1) )
        return luaL_error(L, "porcelain row options must be an array");
    lua_raw_getfield(L, 1, "on_action");
    if( lua_type(L, -1) == LUA_TFUNCTION )
    {
        struct LuaPorcelainCallback* slot =
            lua_porcelain_callback_alloc(L, lua_gettop(L), row.key);
        row.on_action = lua_porcelain_row_action;
        row.user = slot;
    }
    lua_pop(L, 1);
    /* A SECONDARY click in a CUSTOM well, at the well's own coordinates. Its
     * own field and never a fall-through from on_action: a row written before
     * this channel existed must not be handed a right click as a press. */
    lua_raw_getfield(L, 1, "on_menu");
    if( lua_type(L, -1) == LUA_TFUNCTION )
    {
        struct LuaPorcelainCallback* slot =
            lua_porcelain_callback_alloc(L, lua_gettop(L), row.key);
        row.on_menu = lua_porcelain_row_action;
        row.user = slot;
    }
    lua_pop(L, 1);
    lua_raw_getfield(L, 1, "paint");
    if( lua_type(L, -1) == LUA_TFUNCTION )
    {
        struct LuaPorcelainCallback* slot =
            lua_porcelain_callback_alloc(L, lua_gettop(L), row.key);
        row.paint = lua_porcelain_row_paint;
        /* One `user` for both, so a well that paints AND takes clicks keeps
         * whichever callback it declared second; a row that wants both hands
         * them the same closure. */
        row.user = slot;
    }
    lua_pop(L, 1);
    d->row(d, &row);
    /* The options table stays on the stack until here: the copies Porcelain
     * made are its own, but the strings it copied FROM are these. */
    lua_pop(L, 1);
    return 0;
}

static int lua_porcelain_reidentify(lua_State* L)
{
    struct ToriRS_PorcelainDescribe* d = lua_porcelain_describe_object(L);
    d->reidentify(d, luaL_checkstring(L, 1));
    return 0;
}

static void
lua_porcelain_describe_trampoline(struct ToriRS_PorcelainDescribe* describe, void* user)
{
    struct LuaPorcelainCallback* slot = user;
    struct LuaScript* script;
    struct ToriRS_Api* api;

    if( !slot || !slot->used || !slot->script ) return;
    script = slot->script;
    api = script->cur_api;
    /* A fence that ran outside a callback scope. Silently describing nothing
     * is a blank overlay and two describe runs the counters happily report,
     * which is how the first version of the pump got this wrong; abort at the
     * frame that caused it instead. */
    assert(api);
    if( !lua_porcelain_begin(slot, api) ) return;
    script->cur_describe = describe;
    /* The builder object, the way on_ui_build is handed the panel builder. */
    lua_rawgeti(script->L, LUA_REGISTRYINDEX, script->porcelain_builder_ref);
    lua_porcelain_end(slot, api, 1, 0, "porcelain.describe");
    script->cur_describe = NULL;
}

/* ---------------------------------------------------------- the namespace */

static int lua_porcelain_open(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    struct ToriRS_Api* api = lua_current_api(L);
    if( !script ) return luaL_error(L, "no script");
    if( !api->porcelain ) { lua_pushboolean(L, 0); return 1; }
    if( !script->porcelain )
        script->porcelain = api->porcelain->open(api, &script->def, script);
    lua_pushboolean(L, script->porcelain != NULL);
    return 1;
}
static int lua_porcelain_close(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    struct ToriRS_Api* api = lua_current_api(L);
    if( script && script->porcelain && api->porcelain )
    {
        api->porcelain->close(script->porcelain);
        script->porcelain = NULL;
    }
    return 0;
}
static int lua_porcelain_describe(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    struct ToriRS_Api* api = lua_current_api(L);
    struct LuaPorcelainCallback* slot;
    luaL_checktype(L, 1, LUA_TFUNCTION);
    (void)lua_porcelain(L);
    if( script->porcelain_describe_ref != LUA_NOREF )
        luaL_unref(L, LUA_REGISTRYINDEX, script->porcelain_describe_ref);
    lua_pushvalue(L, 1);
    script->porcelain_describe_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    lua_pushvalue(L, 1);
    slot = lua_porcelain_callback_alloc(L, lua_gettop(L), "@describe");
    lua_pop(L, 1);
    api->porcelain->describe(script->porcelain, lua_porcelain_describe_trampoline, slot);
    return 0;
}
static int lua_porcelain_invalidate(lua_State* L)
{
    lua_current_api(L)->porcelain->invalidate(lua_porcelain(L));
    return 0;
}
static int lua_porcelain_note(lua_State* L)
{
    static char const* const NAMES[PORCELAIN_INPUT_COUNT] = {"element", "asset", "config",
                                                             "screen", "canvas", "explicit"};
    char const* name = luaL_checkstring(L, 1);
    struct Porcelain* porcelain = lua_porcelain(L);
    for( int i = 0; i < PORCELAIN_INPUT_COUNT; i++ )
        if( strcmp(NAMES[i], name) == 0 )
        {
            lua_current_api(L)->porcelain->note(porcelain, (enum PorcelainInput)i);
            return 0;
        }
    return luaL_error(L, "unknown porcelain input '%s'", name);
}
static int lua_porcelain_fence(lua_State* L)
{
    lua_current_api(L)->porcelain->fence(lua_porcelain(L));
    return 0;
}
static int lua_porcelain_commit(lua_State* L)
{
    struct ToriRS_Api* api = lua_current_api(L);
    if( api->porcelain ) api->porcelain->commit(api);
    return 0;
}
static int lua_porcelain_relinquish(lua_State* L)
{
    lua_current_api(L)->porcelain->relinquish(lua_porcelain(L));
    return 0;
}
static int lua_porcelain_element(lua_State* L)
{
    struct PorcelainElementState state;
    struct PorcelainElement element = lua_porcelain_element_arg(L, 1);
    bool bound = lua_current_api(L)->porcelain->element(lua_porcelain(L), element, &state);
    lua_createtable(L, 0, 10);
    lua_pushstring(L, state.bind == PORCELAIN_BOUND ? "bound"
                      : state.bind == PORCELAIN_ABSENT ? "absent" : "pending");
    lua_setfield(L, -2, "bind");
    lua_pushboolean(L, bound); lua_setfield(L, -2, "ok");
    lua_pushboolean(L, state.presented); lua_setfield(L, -2, "presented");
    lua_pushboolean(L, state.own_hidden); lua_setfield(L, -2, "own_hidden");
    lua_pushboolean(L, state.native_hidden); lua_setfield(L, -2, "native_hidden");
    lua_pushboolean(L, state.input_present); lua_setfield(L, -2, "input_present");
    lua_pushinteger(L, (lua_Integer)state.graphic_token); lua_setfield(L, -2, "graphic_token");
    lua_pushboolean(L, state.paints_own_art); lua_setfield(L, -2, "paints_own_art");
    lua_pushinteger(L, (lua_Integer)state.facets); lua_setfield(L, -2, "facets");
    lua_pushinteger(L, (lua_Integer)state.incarnation); lua_setfield(L, -2, "incarnation");
    lua_createtable(L, 0, 4);
    lua_pushinteger(L, state.box.x); lua_setfield(L, -2, "x");
    lua_pushinteger(L, state.box.y); lua_setfield(L, -2, "y");
    lua_pushinteger(L, state.box.width); lua_setfield(L, -2, "width");
    lua_pushinteger(L, state.box.height); lua_setfield(L, -2, "height");
    lua_setfield(L, -2, "box");
    lua_createtable(L, 0, 4);
    lua_pushinteger(L, state.local.x); lua_setfield(L, -2, "x");
    lua_pushinteger(L, state.local.y); lua_setfield(L, -2, "y");
    lua_pushinteger(L, state.local.width); lua_setfield(L, -2, "width");
    lua_pushinteger(L, state.local.height); lua_setfield(L, -2, "height");
    lua_setfield(L, -2, "local_box");
    return 1;
}
static int lua_porcelain_count(lua_State* L)
{
    struct PorcelainElement element = lua_porcelain_element_arg(L, 1);
    lua_pushinteger(L, lua_current_api(L)->porcelain->count(lua_porcelain(L), element.kind));
    return 1;
}
static int lua_porcelain_set(lua_State* L)
{
    struct PorcelainMotion motion;
    char const* key = luaL_checkstring(L, 1);
    luaL_checktype(L, 2, LUA_TTABLE);
    memset(&motion, 0, sizeof(motion));
    lua_raw_getfield(L, 2, "x");
    if( !lua_isnoneornil(L, -1) ) { motion.x = (int32_t)lua_tointeger(L, -1); motion.mask |= PORCELAIN_MOTION_X; }
    lua_pop(L, 1);
    lua_raw_getfield(L, 2, "y");
    if( !lua_isnoneornil(L, -1) ) { motion.y = (int32_t)lua_tointeger(L, -1); motion.mask |= PORCELAIN_MOTION_Y; }
    lua_pop(L, 1);
    lua_raw_getfield(L, 2, "opacity");
    if( !lua_isnoneornil(L, -1) ) { motion.opacity = (int)lua_tointeger(L, -1); motion.mask |= PORCELAIN_MOTION_OPACITY; }
    lua_pop(L, 1);
    /* The image name is borrowed for the call only, so the value stays on the
     * stack until after it. */
    lua_raw_getfield(L, 2, "image");
    if( !lua_isnoneornil(L, -1) ) { motion.image = lua_tostring(L, -1); motion.mask |= PORCELAIN_MOTION_IMAGE; }
    {
        enum ToriRS_Result const result =
            lua_current_api(L)->porcelain->set(lua_porcelain(L), key, &motion);
        lua_pop(L, 1);
        lua_push_result(L, result);
    }
    return 2;
}
static int lua_porcelain_findings(lua_State* L)
{
    struct PorcelainFinding findings[PORCELAIN_FINDINGS_MAX];
    int count = lua_current_api(L)->porcelain->findings(lua_porcelain(L), findings,
                                                        PORCELAIN_FINDINGS_MAX);
    lua_createtable(L, count, 0);
    for( int i = 0; i < count; i++ )
    {
        lua_createtable(L, 0, 7);
        lua_pushstring(L, findings[i].verb); lua_setfield(L, -2, "verb");
        lua_pushinteger(L, findings[i].result); lua_setfield(L, -2, "result");
        lua_pushstring(L, findings[i].detail ? findings[i].detail : ""); lua_setfield(L, -2, "detail");
        lua_pushboolean(L, findings[i].expected); lua_setfield(L, -2, "expected");
        /* The declaration's reason, "" when nothing declared this finding. */
        lua_pushstring(L, findings[i].why ? findings[i].why : ""); lua_setfield(L, -2, "why");
        lua_pushinteger(L, (lua_Integer)findings[i].first_frame); lua_setfield(L, -2, "first_frame");
        lua_pushinteger(L, (lua_Integer)findings[i].count); lua_setfield(L, -2, "count");
        lua_rawseti(L, -2, i + 1);
    }
    return 1;
}
static int lua_porcelain_expect_absent(lua_State* L)
{
    struct PorcelainElement element = lua_porcelain_element_arg(L, 1);
    lua_current_api(L)->porcelain->expect_absent(lua_porcelain(L), element,
                                                 luaL_checkstring(L, 2));
    return 0;
}
static int lua_porcelain_expect_unsupported(lua_State* L)
{
    lua_current_api(L)->porcelain->expect_unsupported(lua_porcelain(L), luaL_checkstring(L, 1),
                                                      luaL_checkstring(L, 2));
    return 0;
}
static int lua_porcelain_note_key(lua_State* L)
{
    lua_current_api(L)->porcelain->note_key(lua_porcelain(L), (int)luaL_checkinteger(L, 1),
                                            lua_toboolean(L, 2) != 0);
    return 0;
}
static int lua_porcelain_has(lua_State* L)
{
    lua_pushboolean(L, lua_current_api(L)->porcelain->has(lua_porcelain(L),
                                                          luaL_checkstring(L, 1)));
    return 1;
}
static int lua_porcelain_require(lua_State* L)
{
    lua_pushboolean(L, lua_current_api(L)->porcelain->require(lua_porcelain(L),
                                                              luaL_checkstring(L, 1),
                                                              luaL_checkstring(L, 2)));
    return 1;
}
static struct PorcelainTiers
lua_porcelain_tiers_arg(lua_State* L, int index)
{
    struct PorcelainTiers tiers;
    luaL_checktype(L, index, LUA_TTABLE);
    /* Read as 64-bit: a RuneLite insane threshold is well past 2^31 on a
     * lane whose prices are in coins. */
    tiers.low = lua_table_int64(L, index, "low");
    tiers.medium = lua_table_int64(L, index, "medium");
    tiers.high = lua_table_int64(L, index, "high");
    tiers.insane = lua_table_int64(L, index, "insane");
    return tiers;
}
static int lua_porcelain_tier(lua_State* L)
{
    struct PorcelainTiers tiers = lua_porcelain_tiers_arg(L, 1);
    struct ToriRS_Api* api = lua_current_api(L);
    lua_pushinteger(L, api->porcelain->tier(&tiers, (int64_t)luaL_checkinteger(L, 2)));
    return 1;
}
static int lua_porcelain_tiers_from_config(lua_State* L)
{
    struct PorcelainTiers tiers;
    memset(&tiers, 0, sizeof(tiers));
    if( !lua_current_api(L)->porcelain->tiers_from_config(lua_porcelain(L), &tiers) )
    { lua_pushnil(L); return 1; }
    lua_createtable(L, 0, 4);
    lua_pushinteger(L, (lua_Integer)tiers.low); lua_setfield(L, -2, "low");
    lua_pushinteger(L, (lua_Integer)tiers.medium); lua_setfield(L, -2, "medium");
    lua_pushinteger(L, (lua_Integer)tiers.high); lua_setfield(L, -2, "high");
    lua_pushinteger(L, (lua_Integer)tiers.insane); lua_setfield(L, -2, "insane");
    return 1;
}
static int lua_porcelain_config_list_add(lua_State* L)
{
    lua_pushboolean(L, lua_current_api(L)->porcelain->config_list_add(
                           lua_porcelain(L), luaL_checkstring(L, 1), luaL_checkstring(L, 2)));
    return 1;
}
static int lua_porcelain_menu_tag(lua_State* L)
{
    struct ToriRS_Api* api = lua_current_api(L);
    lua_pushinteger(L, (lua_Integer)api->porcelain->menu_tag((int)luaL_checkinteger(L, 1),
                                                             (int)luaL_checkinteger(L, 2)));
    return 1;
}
static int lua_porcelain_setting(lua_State* L)
{
    unsigned flags = lua_toboolean(L, 2) ? PORCELAIN_SETTING_INVERTED : 0u;
    lua_pushboolean(L, lua_current_api(L)->porcelain->setting(lua_porcelain(L),
                                                              luaL_checkstring(L, 1), flags));
    return 1;
}
/* `absent` is REQUIRED, not optional with a zero default: a caller that left
 * it out would be stating "this row's off answer is zero" by omission, and for
 * an inverted row that is the answer that switches the feature on. */
static int lua_porcelain_setting_value(lua_State* L)
{
    lua_pushinteger(L, lua_current_api(L)->porcelain->setting_value(
                           lua_porcelain(L), luaL_checkstring(L, 1),
                           (int)luaL_checkinteger(L, 2)));
    return 1;
}
/* ------------------------------------------------------- the overlay verbs */

static int lua_porcelain_draw_context(lua_State* L)
{
    struct ToriRS_Graphics* draw = lua_draw_builder(L);
    struct PorcelainElement element;
    struct PorcelainDrawContext context;
    memset(&element, 0, sizeof(element));
    if( !lua_isnoneornil(L, 1) ) element = lua_porcelain_element_arg(L, 1);
    memset(&context, 0, sizeof(context));
    if( !lua_current_api(L)->porcelain->draw_context(lua_porcelain(L), draw, element, &context) )
    { lua_pushnil(L); return 1; }
    /* Five, and no `usable`: the field is gone from the struct rather than
     * left answering zero. porcelain.usable() is the verb for that question,
     * and it is a frame provider's question. */
    lua_createtable(L, 0, 5);
    lua_push_rect(L, context.bounds); lua_setfield(L, -2, "bounds");
    lua_push_rect(L, context.clip); lua_setfield(L, -2, "clip");
    lua_push_rect(L, context.element); lua_setfield(L, -2, "element");
    lua_pushboolean(L, context.element_bound); lua_setfield(L, -2, "element_bound");
    lua_pushboolean(L, context.canvas_space); lua_setfield(L, -2, "canvas_space");
    return 1;
}
static int lua_porcelain_menu_add(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    if( !script->cur_menu ) return luaL_error(L, "porcelain.menu_add is only valid in on_menu_build");
    lua_pushboolean(L, lua_current_api(L)->porcelain->menu_add(
                           lua_porcelain(L), script->cur_menu, luaL_checkstring(L, 1),
                           (uint32_t)luaL_checkinteger(L, 2)));
    return 1;
}
static int lua_porcelain_note_menu(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    if( !script->cur_menu ) return luaL_error(L, "porcelain.note_menu is only valid in on_menu_build");
    lua_current_api(L)->porcelain->note_menu(lua_porcelain(L), script->cur_menu);
    return 0;
}
static char const*
lua_porcelain_container_name(enum PorcelainContainer container)
{
    switch( container )
    {
    case PORCELAIN_CONTAINER_INV: return "inv";
    case PORCELAIN_CONTAINER_WORN: return "worn";
    case PORCELAIN_CONTAINER_BANK: return "bank";
    case PORCELAIN_CONTAINER_OTHER: return "other";
    default: break;
    }
    return "none";
}
static int lua_porcelain_hover(lua_State* L)
{
    struct PorcelainHover hover;
    if( !lua_current_api(L)->porcelain->hover(lua_porcelain(L), &hover) )
    { lua_pushnil(L); return 1; }
    lua_createtable(L, 0, 5);
    lua_pushinteger(L, hover.obj); lua_setfield(L, -2, "obj");
    lua_pushstring(L, lua_porcelain_container_name(hover.container));
    lua_setfield(L, -2, "container");
    lua_pushinteger(L, hover.container_id); lua_setfield(L, -2, "container_id");
    lua_pushinteger(L, hover.slot); lua_setfield(L, -2, "slot");
    lua_pushinteger(L, (lua_Integer)hover.frame); lua_setfield(L, -2, "frame");
    return 1;
}
static bool
lua_porcelain_script_cb(struct ToriRS_Api* api, void* user, struct ToriRS_ScriptEvent const* event)
{
    struct LuaPorcelainCallback* slot = user;
    if( !lua_porcelain_begin(slot, api) ) return false;
    lua_pushstring(slot->script->L, event->name ? event->name : "");
    return lua_porcelain_end_bool(slot, api, 1, "porcelain.native_overlay");
}
static int lua_porcelain_native_overlay(lua_State* L)
{
    char const* labels_role = luaL_checkstring(L, 1);
    char const* callback = luaL_checkstring(L, 2);
    struct LuaPorcelainCallback* slot;
    luaL_checktype(L, 3, LUA_TFUNCTION);
    slot = lua_porcelain_callback_alloc(L, 3, callback);
    lua_current_api(L)->porcelain->native_overlay(lua_porcelain(L), labels_role, callback,
                                                  lua_porcelain_script_cb, slot);
    return 0;
}
static int lua_porcelain_note_script(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    if( !script->cur_script )
        return luaL_error(L, "porcelain.note_script is only valid in on_script_callback");
    lua_current_api(L)->porcelain->note_script(lua_porcelain(L), script->cur_script);
    return 0;
}
static bool
lua_porcelain_parse_cb(struct ToriRS_Api* api, void* user, void const* data, size_t size)
{
    struct LuaPorcelainCallback* slot = user;
    if( !lua_porcelain_begin(slot, api) ) return false;
    lua_pushlstring(slot->script->L, (char const*)data, size);
    return lua_porcelain_end_bool(slot, api, 1, "porcelain.table");
}
static int lua_porcelain_table(lua_State* L)
{
    char const* asset = luaL_checkstring(L, 1);
    struct LuaPorcelainCallback* slot;
    luaL_checktype(L, 2, LUA_TFUNCTION);
    slot = lua_porcelain_callback_alloc(L, 2, asset);
    lua_pushboolean(L, lua_current_api(L)->porcelain->table(lua_porcelain(L), asset,
                                                            lua_porcelain_parse_cb, slot));
    return 1;
}
static int lua_porcelain_notify(lua_State* L)
{
    lua_current_api(L)->porcelain->notify(lua_porcelain(L), luaL_checkstring(L, 1),
                                          (int)luaL_checkinteger(L, 2), luaL_checkstring(L, 3));
    return 0;
}

static int lua_porcelain_key_edge(lua_State* L)
{
    char const* key = luaL_checkstring(L, 1);
    struct LuaPorcelainCallback* slot;
    luaL_checktype(L, 2, LUA_TFUNCTION);
    slot = lua_porcelain_callback_alloc(L, 2, key);
    lua_pushboolean(L, lua_current_api(L)->porcelain->key_edge(lua_porcelain(L), key,
                                                               lua_porcelain_edge_cb, slot));
    return 1;
}
static char const*
lua_porcelain_asset_state_name(enum PorcelainAssetState state)
{
    return state == PORCELAIN_ASSET_READY ? "ready"
           : state == PORCELAIN_ASSET_PENDING ? "pending"
           : state == PORCELAIN_ASSET_MISSING ? "missing" : "error";
}
static int lua_porcelain_image(lua_State* L)
{
    enum PorcelainAssetState state = PORCELAIN_ASSET_PENDING;
    struct ToriRS_ImageRef ref = lua_current_api(L)->porcelain->image(
        lua_porcelain(L), luaL_checkstring(L, 1), &state);
    if( state == PORCELAIN_ASSET_READY ) lua_pushinteger(L, ref.value); else lua_pushnil(L);
    lua_pushstring(L, lua_porcelain_asset_state_name(state));
    return 2;
}
static int lua_porcelain_image_size(lua_State* L)
{
    int width = 0, height = 0;
    if( !lua_current_api(L)->porcelain->image_size(lua_porcelain(L), luaL_checkstring(L, 1),
                                                   &width, &height) )
    { lua_pushnil(L); return 1; }
    lua_pushinteger(L, width);
    lua_pushinteger(L, height);
    return 2;
}
static int lua_porcelain_model(lua_State* L)
{
    enum PorcelainAssetState state = PORCELAIN_ASSET_PENDING;
    (void)lua_current_api(L)->porcelain->model(lua_porcelain(L), luaL_checkstring(L, 1), &state);
    /* (nil, state): a model handle has no Lua representation, and MISSING
     * must not read to a script as "not asked". */
    lua_pushnil(L);
    lua_pushstring(L, lua_porcelain_asset_state_name(state));
    return 2;
}
static int lua_porcelain_derived(lua_State* L)
{
    char const* key = luaL_checkstring(L, 1);
    size_t inputs_len = 0;
    char const* inputs = luaL_checklstring(L, 2, &inputs_len);
    int width = (int)luaL_checkinteger(L, 3);
    int height = (int)luaL_checkinteger(L, 4);
    enum PorcelainDerivedState state = PORCELAIN_DERIVED_PENDING;
    struct LuaPorcelainCallback* slot;
    struct ToriRS_ImageRef ref;
    luaL_checktype(L, 5, LUA_TFUNCTION);
    slot = lua_porcelain_callback_alloc(L, 5, key);
    ref = lua_current_api(L)->porcelain->derived(lua_porcelain(L), key, inputs, inputs_len, width,
                                                 height, lua_porcelain_paint_cb, slot, &state);
    if( state == PORCELAIN_DERIVED_READY ) lua_pushinteger(L, ref.value); else lua_pushnil(L);
    lua_pushstring(L, state == PORCELAIN_DERIVED_READY ? "ready"
                      : state == PORCELAIN_DERIVED_PENDING ? "pending" : "failed");
    return 2;
}
static unsigned
lua_porcelain_ready_bits(lua_State* L, int index)
{
    static struct { char const* name; unsigned bit; } const BITS[] = {
        {"game", PORCELAIN_READY_GAME},   {"world", PORCELAIN_READY_WORLD},
        {"stats", PORCELAIN_READY_STATS}, {"player", PORCELAIN_READY_PLAYER},
        {"derived", PORCELAIN_READY_DERIVED}, {NULL, 0}};
    unsigned bits = 0;
    char const* name = luaL_checkstring(L, index);
    char const* cursor = name;
    while( cursor && *cursor )
    {
        char const* comma = strchr(cursor, ',');
        size_t span = comma ? (size_t)(comma - cursor) : strlen(cursor);
        for( int i = 0; BITS[i].name; i++ )
            if( strlen(BITS[i].name) == span && strncmp(BITS[i].name, cursor, span) == 0 )
                bits |= BITS[i].bit;
        cursor = comma ? comma + 1 : NULL;
    }
    if( !bits ) luaL_error(L, "unknown porcelain readiness '%s'", name);
    return bits;
}
static int lua_porcelain_when_ready(lua_State* L)
{
    unsigned bits = lua_porcelain_ready_bits(L, 1);
    struct LuaPorcelainCallback* slot;
    luaL_checktype(L, 2, LUA_TFUNCTION);
    slot = lua_porcelain_callback_alloc(L, 2, NULL);
    lua_current_api(L)->porcelain->when_ready(lua_porcelain(L), bits, lua_porcelain_ready_cb,
                                              slot);
    return 0;
}
static enum PorcelainCadence
lua_porcelain_cadence_arg(lua_State* L, int index)
{
    char const* name = luaL_checkstring(L, index);
    if( strcmp(name, "logic_tick") == 0 ) return PORCELAIN_LOGIC_TICK;
    if( strcmp(name, "server_tick") == 0 ) return PORCELAIN_SERVER_TICK;
    if( strcmp(name, "frame") == 0 ) return PORCELAIN_FRAME;
    luaL_error(L, "unknown porcelain cadence '%s'", name);
    return PORCELAIN_FRAME;
}
static int lua_porcelain_cancel_every(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    luaL_checktype(L, 1, LUA_TFUNCTION);
    /* The handler is identified by the slot the registration allocated, so a
     * cancel names the same function the registration named. */
    for( int i = 0; i < LUA_PORCELAIN_CALLBACK_MAX; i++ )
    {
        struct LuaPorcelainCallback* slot = &script->porcelain_callbacks[i];
        if( !slot->used )
            continue;
        lua_rawgeti(L, LUA_REGISTRYINDEX, slot->ref);
        if( lua_rawequal(L, 1, -1) )
            lua_current_api(L)->porcelain->cancel_every(lua_porcelain(L),
                                                        lua_porcelain_tick_cb, slot);
        lua_pop(L, 1);
    }
    return 0;
}
static int lua_porcelain_every(lua_State* L)
{
    enum PorcelainCadence cadence = lua_porcelain_cadence_arg(L, 1);
    struct LuaPorcelainCallback* slot;
    luaL_checktype(L, 2, LUA_TFUNCTION);
    slot = lua_porcelain_callback_alloc(L, 2, NULL);
    lua_current_api(L)->porcelain->every(lua_porcelain(L), cadence, lua_porcelain_tick_cb, slot);
    return 0;
}
static int lua_porcelain_every_server_tick(lua_State* L)
{
    struct LuaPorcelainCallback* slot;
    luaL_checktype(L, 1, LUA_TFUNCTION);
    slot = lua_porcelain_callback_alloc(L, 1, NULL);
    lua_current_api(L)->porcelain->every_server_tick(lua_porcelain(L), lua_porcelain_tick_cb,
                                                     slot);
    return 0;
}
static int lua_porcelain_every_ms(lua_State* L)
{
    int ms = (int)luaL_checkinteger(L, 1);
    struct LuaPorcelainCallback* slot;
    luaL_checktype(L, 2, LUA_TFUNCTION);
    slot = lua_porcelain_callback_alloc(L, 2, NULL);
    lua_current_api(L)->porcelain->every_ms(lua_porcelain(L), ms, lua_porcelain_tick_cb, slot);
    return 0;
}
static void lua_porcelain_push_box(lua_State* L, struct ToriRS_WidgetBounds box)
{
    lua_createtable(L, 0, 4);
    lua_pushinteger(L, box.x); lua_setfield(L, -2, "x");
    lua_pushinteger(L, box.y); lua_setfield(L, -2, "y");
    lua_pushinteger(L, box.width); lua_setfield(L, -2, "width");
    lua_pushinteger(L, box.height); lua_setfield(L, -2, "height");
}

static int lua_porcelain_usable(lua_State* L)
{
    struct ToriRS_WidgetBounds box;
    if( !lua_current_api(L)->porcelain->usable(lua_porcelain(L), &box) )
    { lua_pushnil(L); return 1; }
    lua_porcelain_push_box(L, box);
    return 1;
}

static int lua_porcelain_tick(lua_State* L)
{
    lua_current_api(L)->porcelain->tick(lua_porcelain(L), lua_porcelain_cadence_arg(L, 1));
    return 0;
}

/*
 * The layer's own counters, as a table.
 *
 * A Lua port could not pin its steady state before this: its test asserted
 * against a stand-in reconciler written in the test file, which pins the
 * stand-in. These are the real handle's numbers, so "an unchanged description
 * costs zero engine calls" becomes a reading rather than a belief.
 */
static int lua_porcelain_counters_read(lua_State* L)
{
    struct PorcelainCounters counters;
    memset(&counters, 0, sizeof(counters));
    lua_current_api(L)->porcelain->counters_read(lua_porcelain(L), &counters);
    lua_createtable(L, 0, 8);
    lua_pushinteger(L, (lua_Integer)counters.engine_calls);
    lua_setfield(L, -2, "engine_calls");
    lua_pushinteger(L, (lua_Integer)counters.allocations);
    lua_setfield(L, -2, "allocations");
    lua_pushinteger(L, (lua_Integer)counters.describe_runs);
    lua_setfield(L, -2, "describe_runs");
    lua_pushinteger(L, (lua_Integer)counters.creates);
    lua_setfield(L, -2, "creates");
    lua_pushinteger(L, (lua_Integer)counters.removes);
    lua_setfield(L, -2, "removes");
    lua_pushinteger(L, (lua_Integer)counters.setters);
    lua_setfield(L, -2, "setters");
    lua_pushinteger(L, (lua_Integer)counters.revalidates);
    lua_setfield(L, -2, "revalidates");
    lua_pushinteger(L, (lua_Integer)counters.property_applies);
    lua_setfield(L, -2, "property_applies");
    return 1;
}
static int lua_porcelain_counters_reset(lua_State* L)
{
    lua_current_api(L)->porcelain->counters_reset(lua_porcelain(L));
    return 0;
}

/* ------------------------------------------------------------ api.sandbox
 *
 * What only a Lua plugin needs, so there is no C counterpart in
 * ToriRS_Api: a protected call the host's own refusals pass straight
 * through, and source modules read on demand from the script's directory.
 */

/* sandbox.protect(fn, ...) -> true, results... | false, error
 *
 * pcall was removed so an instruction-budget error could not be caught and
 * the loop resumed. This catches everything EXCEPT that: once the budget hook
 * has fired in this callback, or the allocator refused, the error is raised
 * again, so the callback still ends where the host said it must. */
static int
lua_sandbox_protect(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    int status;
    luaL_checktype(L, 1, LUA_TFUNCTION);
    status = lua_pcall(L, lua_gettop(L) - 1, LUA_MULTRET, 0);
    if( status != LUA_OK )
    {
        if( status == LUA_ERRMEM || status == LUA_ERRERR || script->budget_hit )
            return lua_error(L);
        lua_pushboolean(L, 0);
        lua_insert(L, -2);
        return 2;
    }
    lua_pushboolean(L, 1);
    lua_insert(L, 1);
    return lua_gettop(L);
}

static char const* const LUA_MODULE_STATE_NAMES[] = {
    "none", "pending", "ready", "ready", "missing", "invalid",
};

/* Dotted segments of [a-z0-9_-]: "gen.helpers.quests.xmarksthespot". */
static bool
lua_module_name_ok(char const* name)
{
    size_t const len = strlen(name);
    bool segment = false;
    if( len == 0 || len >= PLUGIN_LUA_MODULE_NAME_MAX )
        return false;
    for( size_t i = 0; i < len; i++ )
    {
        char const c = name[i];
        if( c == '.' )
        {
            if( !segment )
                return false;
            segment = false;
            continue;
        }
        if( !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') )
            return false;
        segment = true;
    }
    return segment;
}

static void
lua_module_path(struct LuaScript const* script, char const* name, char* out, size_t out_size)
{
    int n = snprintf(out, out_size, "%s/", script->module_root);
    for( char const* at = name; *at && n + 1 < (int)out_size; at++ )
        out[n++] = *at == '.' ? '/' : *at;
    out[n] = '\0';
    assert(n + 5 < (int)out_size);
    strcat(out, ".lua");
}

static struct LuaModule*
lua_module_find(struct LuaScript* script, char const* name)
{
    for( int i = 0; i < script->module_count; i++ )
        if( strcmp(script->modules[i].name, name) == 0 )
            return &script->modules[i];
    return NULL;
}

/* A read landing, on the IO task. `serial` carries the epoch and slot it was
 * queued for; anything else is a read the script no longer wants. */
static void
lua_module_deliver(void* user, int serial, char const* path, void* data, int size)
{
    struct LuaScript* script = user;
    int const slot = serial & 1023;
    uint32_t const epoch = ((uint32_t)serial >> 10) & 0x1FFFFFu;
    struct LuaModule* module;

    assert(script);
    assert(path);
    if( !script->modules || epoch != (script->module_epoch & 0x1FFFFFu) || slot >= script->module_count ||
        script->modules[slot].state != LUA_MODULE_PENDING )
    {
        ToriMem_Free(ToriMem_Net(), data);
        return;
    }
    module = &script->modules[slot];
    /* null-sentinel: NULL: the read found no file */
    if( !data )
    {
        module->state = LUA_MODULE_MISSING;
        TORIRS_ERR("plugin: %s module '%s' not found (%s)\n", script->name, module->name, path);
        return;
    }
    module->data = ToriMem_Move(data, ToriMem_Net(), ToriMem_Plugins());
    module->size = size;
    module->state = LUA_MODULE_READY;
}

/* sandbox.memory_limit() -> bytes: this script's heap cap (the manifest's
 * memory_mb=, else 16 MiB), the line an allocation fails at inside a
 * callback. The host's internal reserve is not counted. */
static int
lua_sandbox_memory_limit(lua_State* L)
{
    struct LuaScript* script = *(struct LuaScript**)lua_getextraspace(L);
    assert(script);
    lua_pushinteger(L, (lua_Integer)lua_user_cap(script));
    return 1;
}

/* sandbox.module_request(name) -> 'pending'|'ready'|'missing'|'invalid'
 *
 * The first request queues the read; ask again (a later frame) until it is
 * not pending. Reads go through the same IO item kind plugins.ini does, so
 * the browser lane serves them like every other script file. */
static int
lua_sandbox_module_request(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    char const* name = luaL_checkstring(L, 1);
    struct LuaModule* module;

    if( !lua_module_name_ok(name) )
        return luaL_error(L, "sandbox.module_request: '%s' is not a module name (dotted [a-z0-9_-] segments)", name);
    if( !script->module_root[0] )
        return luaL_error(L, "sandbox.module_request: '%s' has no module directory (its manifest source= names none)", script->name);
    module = lua_module_find(script, name);
    if( module && module->state == LUA_MODULE_NONE )
    {
        /* Unloaded (module_unload): read it again into the same slot, which
         * does not count again toward PLUGIN_LUA_MODULE_MAX. */
        char path[TORIRS_PLUGIN_MODULE_PATH_MAX];
        int const slot = (int)(module - script->modules);
        module->state = LUA_MODULE_PENDING;
        lua_module_path(script, name, path, sizeof(path));
        if( !PluginHost_ScriptRead(script->host, path,
                (int)(((script->module_epoch & 0x1FFFFFu) << 10) | (uint32_t)slot), lua_module_deliver, script) )
            module->state = LUA_MODULE_MISSING;
    }
    else if( !module )
    {
        char path[TORIRS_PLUGIN_MODULE_PATH_MAX];
        int slot;
        if( !script->modules )
        {
            script->modules = ToriMem_Calloc(ToriMem_Plugins(), PLUGIN_LUA_MODULE_MAX, sizeof(*script->modules));
            assert(script->modules);
        }
        if( script->module_count >= PLUGIN_LUA_MODULE_MAX )
            return luaL_error(L, "sandbox.module_request: '%s' already holds %d modules", script->name, PLUGIN_LUA_MODULE_MAX);
        slot = script->module_count++;
        module = &script->modules[slot];
        memset(module, 0, sizeof(*module));
        snprintf(module->name, sizeof(module->name), "%s", name);
        module->state = LUA_MODULE_PENDING;
        lua_module_path(script, name, path, sizeof(path));
        if( !PluginHost_ScriptRead(script->host, path,
                (int)(((script->module_epoch & 0x1FFFFFu) << 10) | (uint32_t)slot), lua_module_deliver, script) )
            module->state = LUA_MODULE_MISSING;
    }
    lua_pushstring(L, LUA_MODULE_STATE_NAMES[module->state]);
    return 1;
}

/* sandbox.module_load(name) -> the module chunk's first result (true when it
 * returns nothing). Compiled as TEXT in this script's own environment and run
 * under the running callback's budget, once: a second load returns what the
 * first one did. */
static int
lua_sandbox_module_load(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    char const* name = luaL_checkstring(L, 1);
    struct LuaModule* module = lua_module_find(script, name);
    char chunk[TORIRS_PLUGIN_MODULE_PATH_MAX + 1];

    if( !module || (module->state != LUA_MODULE_READY && module->state != LUA_MODULE_LOADED) )
        return luaL_error(L, "sandbox.module_load: module '%s' is %s; ask module_request until it is ready",
            name, module ? LUA_MODULE_STATE_NAMES[module->state] : "not requested");
    if( script->modules_ref == LUA_NOREF )
    {
        lua_newtable(L);
        script->modules_ref = luaL_ref(L, LUA_REGISTRYINDEX);
    }
    lua_rawgeti(L, LUA_REGISTRYINDEX, script->modules_ref);
    if( module->state == LUA_MODULE_LOADED )
    {
        lua_getfield(L, -1, name);
        return 1;
    }
    chunk[0] = '@';
    lua_module_path(script, name, chunk + 1, sizeof(chunk) - 1);
    if( luaL_loadbufferx(L, module->data, (size_t)module->size, chunk, "t") != LUA_OK )
    {
        module->state = LUA_MODULE_INVALID;
        ToriMem_Free(ToriMem_Plugins(), module->data);
        module->data = NULL;
        return lua_error(L);
    }
    ToriMem_Free(ToriMem_Plugins(), module->data);
    module->data = NULL;
    module->size = 0;
    /* INVALID while it runs: a module that raises part-way is not run again
     * over the half it already did. */
    module->state = LUA_MODULE_INVALID;
    lua_call(L, 0, 1);
    if( lua_isnil(L, -1) )
    {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
    }
    module->state = LUA_MODULE_LOADED;
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, name);
    return 1;
}

/* sandbox.module_unload(name) -> true
 *
 * Forget a LOADED module: its result leaves the script's module table and its
 * slot goes back to "never requested", so the next module_request reads the
 * file again and module_load compiles and RUNS it again. What the chunk
 * defined elsewhere (globals, classes it registered) is the script's to drop;
 * this only lets the collector have what nothing else holds. A name that is
 * not loaded is the caller's bug: it raises. Quest Helper's residency pass
 * (docs/QUEST_HELPER_PORT.md) loads a quest module, keeps its answers and
 * unloads it; without this every module ever opened stayed resident and the
 * 48 MiB heap filled after three large quests (live, 2026-11-19). */
static int
lua_sandbox_module_unload(lua_State* L)
{
    struct LuaScript* script = lua_upvalue_script(L);
    char const* name = luaL_checkstring(L, 1);
    struct LuaModule* module = lua_module_find(script, name);

    if( !module || module->state != LUA_MODULE_LOADED )
        return luaL_error(L, "sandbox.module_unload: module '%s' is %s; only a loaded module unloads",
            name, module ? LUA_MODULE_STATE_NAMES[module->state] : "not requested");
    assert(script->modules_ref != LUA_NOREF);
    assert(module->data == NULL);
    lua_rawgeti(L, LUA_REGISTRYINDEX, script->modules_ref);
    lua_pushnil(L);
    lua_setfield(L, -2, name);
    lua_pop(L, 1);
    module->state = LUA_MODULE_NONE;
    lua_pushboolean(L, 1);
    return 1;
}

static struct LuaFn const LUA_SANDBOX_FNS[] = {
    {"protect",lua_sandbox_protect},{"module_request",lua_sandbox_module_request},
    {"module_load",lua_sandbox_module_load},{"module_unload",lua_sandbox_module_unload},
    {"memory_limit",lua_sandbox_memory_limit},{NULL,NULL}
};

/* Registration arrays are the runtime inventory.  The Python contract test
 * reads these exact arrays and compares them bidirectionally with LuaLS. */
static struct LuaFn const LUA_SCRIPTS_FNS[] = {
    {"available",lua_scripts_available},{"invalidate",lua_scripts_invalidate},{"counts",lua_scripts_counts},
    {"get_int",lua_scripts_get_int},{"set_int",lua_scripts_set_int},
    {"get_string",lua_scripts_get_string},{"set_string",lua_scripts_set_string},{"run",lua_scripts_run},{"watch",lua_scripts_watch},{NULL,NULL}
};
static struct LuaFn const LUA_CORE_FNS[] = {
    {"log",lua_core_log},{"notify",lua_core_notify},{"screen",lua_core_screen},
    {"frame_ms",lua_core_frame_ms},{"frame_work_us",lua_core_frame_work_us},
    {"lane",lua_core_lane},{"capability",lua_core_capability},{"plugin_id",lua_core_plugin_id},{NULL,NULL}
};
static struct LuaFn const LUA_CONFIG_FNS[] = {
    {"has",lua_config_has},{"get_bool",lua_config_get_bool},{"get_int",lua_config_get_int},
    {"get_color",lua_config_get_color},{"get_string",lua_config_get_string},{"set",lua_config_set},{NULL,NULL}
};
static struct LuaFn const LUA_WORLD_FNS[] = {
    {"scene_origin",lua_world_scene_origin},{"instance_zone",lua_world_instance_zone},{"local_player",lua_world_local_player},{"npc_next",lua_world_npc_next},
    {"npc_by_slot",lua_world_npc_by_slot},{"player_next",lua_world_player_next},
    {"item_next",lua_world_item_next},{"scenery_next",lua_world_scenery_next},{"loc_anim_next",lua_world_loc_anim_next},{NULL,NULL}
};
static struct LuaFn const LUA_INPUT_FNS[] = {
    {"key_held",lua_input_key_held},{"pointer",lua_input_pointer},{"hover_tile",lua_input_hover_tile},
    {"hover_entity",lua_input_hover_entity},{"text_input",lua_input_text_input},{"chat_focus",lua_input_chat_focus},{NULL,NULL}
};
static struct LuaFn const LUA_MENU_FNS[] = {
    {"add",lua_menu_add},{"set_order",lua_menu_set_order},{"set_text",lua_menu_set_text},{"shown",lua_menu_shown},{NULL,NULL}
};
static struct LuaFn const LUA_DRAW_API_FNS[] = {
    {"project",lua_draw_project},{"element_height",lua_draw_element_height},
    {"hsl_from_rgb",lua_draw_hsl_from_rgb},{"hsl_to_rgb",lua_draw_hsl_to_rgb},{NULL,NULL}
};
static struct LuaFn const LUA_ASSETS_FNS[] = {
    {"request",lua_assets_request},{"bytes",lua_assets_bytes},{"save",lua_assets_save},
    {"release",lua_assets_release},{"image",lua_assets_image},{"image_size",lua_assets_image_size},
    {"image_release",lua_assets_image_release},{"model",lua_assets_model},{"model_release",lua_assets_model_release},
    {"screenshot",lua_assets_screenshot},{"image_pixels",lua_assets_image_pixels},
    {"image_compose",lua_assets_image_compose},
    {"capture_root",lua_assets_capture_root},{"capture_list",lua_assets_capture_list},
    {"capture_open",lua_assets_capture_open},{"pick_folder",lua_assets_pick_folder},
    {"capture_answer",lua_assets_capture_answer},{"capture_image",lua_assets_capture_image},
    {NULL,NULL}
};
static struct LuaFn const LUA_SCENE_FNS[] = {
    {"mesh_create",lua_scene_mesh_create},{"mesh_destroy",lua_scene_mesh_destroy},
    {"mesh_vertex",lua_scene_mesh_vertex},{"mesh_face",lua_scene_mesh_face},
    {"instance_create",lua_scene_instance_create},{"instance_destroy",lua_scene_instance_destroy},
    {"instance_model",lua_scene_instance_model},{"instance_position",lua_scene_instance_position},
    {"instance_active",lua_scene_instance_active},{"instance_mesh",lua_scene_instance_mesh},
    {"instance_cache_model",lua_scene_instance_cache_model},{"instance_recolor",lua_scene_instance_recolor},
    {"instance_clear_recolors",lua_scene_instance_clear_recolors},{"instance_animation",lua_scene_instance_animation},
    {"instance_light",lua_scene_instance_light},{"instance_ready",lua_scene_instance_ready},
    {"instance_place",lua_scene_instance_place},{"instance_element",lua_scene_instance_element},{"instance_hit",lua_scene_instance_hit},{NULL,NULL}
};
static struct LuaFn const LUA_PANEL_FNS[] = {
    {"request",lua_panel_request},{"invalidate",lua_panel_invalidate},{"attention",lua_panel_attention},{"show",lua_panel_show},
    {"set_text",lua_panel_set_text},{"set_label",lua_panel_set_label},
    {"set_value",lua_panel_set_value},{"set_height",lua_panel_set_height},
    {"set_options",lua_panel_set_options},{"redraw",lua_panel_redraw},
    {"reidentify",lua_panel_reidentify},
    {"scroll",lua_panel_scroll},{"scroll_to",lua_panel_scroll_to},{NULL,NULL}
};
static struct LuaFn const LUA_CACHE_FNS[] = {
    {"varbit",lua_cache_varbit},{"varp",lua_cache_varp},
    {"component_rect",lua_cache_component_rect},{"invoke",lua_cache_invoke},{"named_id",lua_cache_named_id},
    {"varc_int",lua_cache_varc_int},{"varc_str",lua_cache_varc_str},
    {"set_varc_int",lua_cache_set_varc_int},{"set_varc_str",lua_cache_set_varc_str},
    {"enum_def",lua_cache_enum_def},{"npc_def",lua_cache_npc_def},{"loc_def",lua_cache_loc_def},{"sprite_image",lua_cache_sprite_image},
    {"set_varbit",lua_cache_set_varbit},{"seq_def",lua_cache_seq_def},{NULL,NULL}
};
static struct LuaFn const LUA_CLIENT_FNS[] = {
    {"display_get",lua_client_display_get},{"display_set",lua_client_display_set},
    {"feature_next",lua_client_feature_next},{"feature_get",lua_client_feature_get},
    {"feature_set",lua_client_feature_set},{"world_cycle",lua_client_world_cycle},
    {"datestamp",lua_client_datestamp},{"setting_color",lua_client_setting_color},
    {"memory_bytes",lua_client_memory_bytes},{"disable_self",lua_client_disable_self},
    {"open_url",lua_client_open_url},{"worldmap_jump",lua_client_worldmap_jump},
    {"monitor_arm",lua_client_monitor_arm},{"monitor",lua_client_monitor},{"frame_history",lua_client_frame_history},
    {"telemetry",lua_client_telemetry},{"telemetry_set",lua_client_telemetry_set},
    {NULL,NULL}
};
static struct LuaFn const LUA_GAME_FNS[] = {
    {"skill",lua_game_skill},{"run_energy",lua_game_run_energy},{"inventory_size",lua_game_inventory_size},
    {"inventory_slot",lua_game_inventory_slot},{"item_info",lua_game_item_info},{"item_image",lua_game_item_image},
    {"highlight_next",lua_game_highlight_next},{"loot_source_next",lua_game_loot_source_next},
    {"loot_row_next",lua_game_loot_row_next},{"entity_part",lua_game_entity_part},
    {"entity_look",lua_game_entity_look},{"entity_ops",lua_game_entity_ops},
    {"loot_revision",lua_game_loot_revision},{"loot_source_clear",lua_game_loot_source_clear},
    {"chat_add",lua_game_chat_add},{"hint_arrow_tile",lua_game_hint_arrow_tile},{"hint_arrow_npc",lua_game_hint_arrow_npc},
    {"hint_arrow_clear",lua_game_hint_arrow_clear},{"hint_arrow",lua_game_hint_arrow},{"sound",lua_game_sound},
    {"weight",lua_game_weight},{"world_types",lua_game_world_types},{"tick",lua_game_tick},
    {"container_size",lua_game_container_size},{"container_slot",lua_game_container_slot},
    {"world_entity_next",lua_game_world_entity_next},{"world_entity_to_main",lua_game_world_entity_to_main},
    {"world_entity_loc_next",lua_game_world_entity_loc_next},{NULL,NULL}
};
static struct LuaFn const LUA_GRAPHICS_FNS[] = {
    {"rect",lua_builder_rect},{"line",lua_builder_line},{"text",lua_builder_text},
    {"image",lua_builder_image},{"world_tile",lua_builder_world_tile},{"world_hull",lua_builder_world_hull},
    {"image_clip",lua_builder_image_clip},{"context",lua_builder_context},
    {"polygon",lua_builder_polygon},{"text_width",lua_builder_text_width},{"text_height",lua_builder_text_height},
    {"project",lua_builder_project},{"minimap_project",lua_builder_minimap_project},{"minimap_bounds",lua_builder_minimap_bounds},
    {"worldmap_project",lua_builder_worldmap_project},{"worldmap_bounds",lua_builder_worldmap_bounds},{NULL,NULL}
};

/*
 * The three host callbacks a Lua panel plugin forwards. A script's on_ui_build
 * already holds the builder the host handed it, so panel_build takes only the
 * view -- the same shortening every other Lua verb takes for the handle.
 */
static int lua_porcelain_panel(lua_State* L)
{
    struct Porcelain* porcelain = lua_porcelain(L);
    char const* icon = NULL;
    int width = TORIRS_PANEL_WIDTH_DEFAULT;
    unsigned faces = PORCELAIN_FACE_BOTH;

    if( lua_istable(L, 1) )
    {
        char const* word;
        icon = lua_table_string(L, 1, "icon_asset");
        width = lua_table_int(L, 1, "width", TORIRS_PANEL_WIDTH_DEFAULT);
        lua_raw_getfield(L, 1, "faces");
        word = lua_tostring(L, -1);
        if( word )
        {
            if( strcmp(word, "page") == 0 ) faces = PORCELAIN_FACE_PAGE;
            else if( strcmp(word, "settings") == 0 ) faces = PORCELAIN_FACE_SETTINGS;
            else if( strcmp(word, "both") == 0 ) faces = PORCELAIN_FACE_BOTH;
            else return luaL_error(L, "porcelain panel faces must be page, settings or both");
        }
        lua_pop(L, 1);
    }
    lua_current_api(L)->porcelain->panel(porcelain, icon, width, faces);
    return 0;
}

static int lua_porcelain_panel_build(lua_State* L)
{
    struct Porcelain* porcelain = lua_porcelain(L);
    struct ToriRS_PanelBuilder* builder = lua_panel_builder(L);
    char const* view = luaL_optstring(L, 1, "page");
    lua_current_api(L)->porcelain->panel_build(
        porcelain, builder,
        strcmp(view, "settings") == 0 ? TORIRS_PANEL_VIEW_SETTINGS : TORIRS_PANEL_VIEW_PAGE);
    return 0;
}

static int lua_porcelain_panel_action(lua_State* L)
{
    struct Porcelain* porcelain = lua_porcelain(L);
    struct ToriRS_PanelActionEvent event;
    char const* name;

    luaL_checktype(L, 1, LUA_TTABLE);
    memset(&event, 0, sizeof(event));
    event.id = lua_table_string(L, 1, "id");
    luaL_argcheck(L, event.id != NULL, 1, "a panel action event needs an id");
    event.value = lua_table_int(L, 1, "value", 0);
    event.x = lua_table_int(L, 1, "x", 0);
    event.y = lua_table_int(L, 1, "y", 0);
    event.selection_generation = (uint32_t)lua_table_int(L, 1, "generation", 0);
    event.widget_serial = (uint32_t)lua_table_int(L, 1, "serial", 0);
    lua_raw_getfield(L, 1, "text");
    event.text = lua_isnoneornil(L, -1) ? "" : lua_tostring(L, -1);
    lua_raw_getfield(L, 1, "action");
    name = lua_tostring(L, -1);
    for( int i = 0; name && i < 7; i++ )
        if( strcmp(name, lua_porcelain_action_name(i)) == 0 )
            event.action = i;
    lua_pushboolean(L, lua_current_api(L)->porcelain->panel_action(porcelain, &event));
    /* The text field's string stays alive until here. */
    lua_remove(L, -2);
    lua_remove(L, -2);
    return 1;
}

/*
 * The host's copy of ONE row drifted from the description -- a refused pick,
 * which the host commits before it dispatches. That row's setters and nothing
 * else: no page, no serial, no scroll.
 */
static int lua_porcelain_panel_restate(lua_State* L)
{
    struct Porcelain* porcelain = lua_porcelain(L);
    lua_current_api(L)->porcelain->panel_restate(porcelain, luaL_checkstring(L, 1));
    return 0;
}

static int lua_porcelain_panel_scroll(lua_State* L)
{
    struct Porcelain* porcelain = lua_porcelain(L);
    lua_pushinteger(L, lua_current_api(L)->porcelain->panel_scroll(porcelain));
    return 1;
}

static int lua_porcelain_panel_scroll_to(lua_State* L)
{
    struct Porcelain* porcelain = lua_porcelain(L);
    lua_current_api(L)->porcelain->panel_scroll_to(
        porcelain, (int)luaL_checkinteger(L, 1));
    return 0;
}

static int lua_porcelain_panel_draw(lua_State* L)
{
    struct Porcelain* porcelain = lua_porcelain(L);
    struct LuaScript* script = lua_upvalue_script(L);
    char const* node = luaL_checkstring(L, 1);
    if( !script || !script->cur_draw )
        return luaL_error(L, "porcelain.panel_draw used outside a draw callback");
    lua_pushboolean(
        L, lua_current_api(L)->porcelain->panel_draw(porcelain, node, script->cur_draw));
    return 1;
}

/* ---- round three: the refusals a port could not read, and the partners ---- */

static int lua_porcelain_hull_shape(lua_State* L, int index)
{
    if( lua_type(L, index) == LUA_TSTRING )
    {
        char const* name = lua_tostring(L, index);
        if( strcmp(name, "mesh") == 0 ) return TORIRS_HULL_MESH;
        if( strcmp(name, "bounds") == 0 ) return TORIRS_HULL_BOUNDS;
        return luaL_error(L, "unknown hull shape '%s'", name);
    }
    if( lua_isnoneornil(L, index) ) return TORIRS_HULL_BOUNDS;
    return lua_enum_integer(L, index, TORIRS_HULL_BOUNDS, TORIRS_HULL_MESH, "hull shape");
}
static int lua_porcelain_hull(lua_State* L)
{
    struct ToriRS_Graphics* draw = lua_draw_builder(L);
    lua_pushboolean(L, lua_current_api(L)->porcelain->hull(
                           lua_porcelain(L), draw, (int)luaL_checkinteger(L, 1),
                           lua_color_arg(L, 2), (int)luaL_optinteger(L, 3, 0),
                           lua_porcelain_hull_shape(L, 4)));
    return 1;
}
/* The outline colour defaults to the fill, matching draw.world_tile's own
 * argument order and its own default: one marker in one colour is what every
 * caller of that verb in this tree asks for. */
static int lua_porcelain_tile(lua_State* L)
{
    struct ToriRS_Graphics* draw = lua_draw_builder(L);
    uint32_t fill = lua_color_arg(L, 4);
    uint32_t outline = lua_isnoneornil(L, 5) ? fill : lua_color_arg(L, 5);
    lua_pushboolean(L, lua_current_api(L)->porcelain->tile(
                           lua_porcelain(L), draw, (int)luaL_checkinteger(L, 1),
                           (int)luaL_checkinteger(L, 2), (int)luaL_checkinteger(L, 3), fill,
                           outline, (int)luaL_optinteger(L, 7, TORIRS_TILE_OUTLINE_WIDTH_DEFAULT),
                           (int)luaL_optinteger(L, 6, 0),
                           (int)luaL_optinteger(L, 8, TORIRS_TILE_ON_TOP)));
    return 1;
}
/* The result names, so a plugin writes `"refused"` and not a bare 4. The
 * integers stay legal: findings() reads results back as integers, and a
 * plugin re-recording one it read must be able to hand it straight back. */
static int lua_porcelain_finding_result(lua_State* L, int index)
{
    static struct { char const* name; int value; } const NAMES[] = {
        {"absent", PORCELAIN_FINDING_ABSENT},
        {"refused", PORCELAIN_FINDING_REFUSED},
        {"arbitration_lost", PORCELAIN_FINDING_ARBITRATION_LOST},
        {"asset_missing", PORCELAIN_FINDING_ASSET_MISSING},
        {"asset_error", PORCELAIN_FINDING_ASSET_ERROR},
        {"derived_failed", PORCELAIN_FINDING_DERIVED_FAILED},
        {"budget", PORCELAIN_FINDING_BUDGET},
        {"unsupported", PORCELAIN_FINDING_UNSUPPORTED},
    };
    if( lua_type(L, index) == LUA_TSTRING )
    {
        char const* name = lua_tostring(L, index);
        for( size_t at = 0; at < sizeof(NAMES) / sizeof(NAMES[0]); at++ )
            if( strcmp(name, NAMES[at].name) == 0 ) return NAMES[at].value;
        return luaL_error(L, "unknown finding result '%s'", name);
    }
    return lua_enum_integer(L, index, PORCELAIN_FINDING_ABSENT, PORCELAIN_FINDING_UNSUPPORTED,
                            "finding result");
}
static int lua_porcelain_finding(lua_State* L)
{
    struct PorcelainElement element;
    memset(&element, 0, sizeof(element));
    if( !lua_isnoneornil(L, 2) ) element = lua_porcelain_element_arg(L, 2);
    lua_current_api(L)->porcelain->finding(lua_porcelain(L), luaL_checkstring(L, 1), element,
                                           lua_porcelain_finding_result(L, 3),
                                           luaL_optstring(L, 4, NULL));
    return 0;
}
static int lua_porcelain_menu_untag(lua_State* L)
{
    int subject = 0, op = 0;
    lua_current_api(L)->porcelain->menu_untag((uint32_t)luaL_checkinteger(L, 1), &subject, &op);
    lua_pushinteger(L, subject);
    lua_pushinteger(L, op);
    return 2;
}
static int lua_porcelain_key_down(lua_State* L)
{
    lua_pushboolean(L, lua_current_api(L)->porcelain->key_down(lua_porcelain(L),
                                                               luaL_checkstring(L, 1)));
    return 1;
}
static int lua_porcelain_config_list_remove(lua_State* L)
{
    lua_pushboolean(L, lua_current_api(L)->porcelain->config_list_remove(
                           lua_porcelain(L), luaL_checkstring(L, 1), luaL_checkstring(L, 2)));
    return 1;
}
static int lua_porcelain_config_list_set(lua_State* L)
{
    char const* items[PORCELAIN_CONFIG_LIST_MAX];
    char const* key = luaL_checkstring(L, 1);
    int count = 0;
    luaL_checktype(L, 2, LUA_TTABLE);
    for( int at = 1;; at++ )
    {
        char const* text;
        lua_rawgeti(L, 2, at);
        if( lua_isnil(L, -1) ) { lua_pop(L, 1); break; }
        text = lua_tostring(L, -1);
        if( !text ) { lua_pop(L, 1); return luaL_error(L, "config_list_set item %d is not a string", at); }
        if( count >= PORCELAIN_CONFIG_LIST_MAX )
        { lua_pop(L, 1); return luaL_error(L, "config_list_set takes at most %d items", PORCELAIN_CONFIG_LIST_MAX); }
        /* The string stays alive because the table holding it is on the stack
         * for the whole call; popping only the copy the rawgeti pushed. */
        items[count++] = text;
        lua_pop(L, 1);
    }
    lua_pushboolean(L, lua_current_api(L)->porcelain->config_list_set(lua_porcelain(L), key,
                                                                      items, count));
    return 1;
}

static struct LuaFn const LUA_PORCELAIN_FNS[] = {
    {"open",lua_porcelain_open},{"close",lua_porcelain_close},
    {"describe",lua_porcelain_describe},{"invalidate",lua_porcelain_invalidate},
    {"note",lua_porcelain_note},{"fence",lua_porcelain_fence},
    {"commit",lua_porcelain_commit},{"relinquish",lua_porcelain_relinquish},
    {"element",lua_porcelain_element},{"count",lua_porcelain_count},
    {"set",lua_porcelain_set},{"findings",lua_porcelain_findings},
    {"expect_absent",lua_porcelain_expect_absent},
    {"expect_unsupported",lua_porcelain_expect_unsupported},
    {"note_key",lua_porcelain_note_key},{"has",lua_porcelain_has},
    {"require",lua_porcelain_require},{"tier",lua_porcelain_tier},
    {"tiers_from_config",lua_porcelain_tiers_from_config},
    {"config_list_add",lua_porcelain_config_list_add},{"menu_tag",lua_porcelain_menu_tag},
    {"setting",lua_porcelain_setting},{"setting_value",lua_porcelain_setting_value},
    {"key_edge",lua_porcelain_key_edge},
    {"image",lua_porcelain_image},{"image_size",lua_porcelain_image_size},
    {"model",lua_porcelain_model},
    {"derived",lua_porcelain_derived},{"when_ready",lua_porcelain_when_ready},
    {"every",lua_porcelain_every},{"every_server_tick",lua_porcelain_every_server_tick},
    {"every_ms",lua_porcelain_every_ms},{"cancel_every",lua_porcelain_cancel_every},
    {"tick",lua_porcelain_tick},
    {"counters_read",lua_porcelain_counters_read},
    {"counters_reset",lua_porcelain_counters_reset},
    {"draw_context",lua_porcelain_draw_context},{"menu_add",lua_porcelain_menu_add},
    {"note_menu",lua_porcelain_note_menu},{"hover",lua_porcelain_hover},
    {"native_overlay",lua_porcelain_native_overlay},{"note_script",lua_porcelain_note_script},
    {"table",lua_porcelain_table},{"notify",lua_porcelain_notify},
    {"panel",lua_porcelain_panel},{"panel_build",lua_porcelain_panel_build},
    {"panel_action",lua_porcelain_panel_action},{"panel_draw",lua_porcelain_panel_draw},
    {"panel_restate",lua_porcelain_panel_restate},
    {"panel_scroll",lua_porcelain_panel_scroll},
    {"panel_scroll_to",lua_porcelain_panel_scroll_to},
    /* round three */
    {"hull",lua_porcelain_hull},{"tile",lua_porcelain_tile},
    {"finding",lua_porcelain_finding},
    {"menu_untag",lua_porcelain_menu_untag},{"key_down",lua_porcelain_key_down},
    {"config_list_remove",lua_porcelain_config_list_remove},
    {"config_list_set",lua_porcelain_config_list_set},
    {"usable",lua_porcelain_usable},
    {NULL,NULL}
};

static struct LuaFn const LUA_PORCELAIN_DESCRIBE_FNS[] = {
    {"control",lua_porcelain_control},{"piece",lua_porcelain_piece},
    {"text",lua_porcelain_text},{"blocker",lua_porcelain_blocker},
    {"move",lua_porcelain_move},{"hide",lua_porcelain_hide},
    {"raise",lua_porcelain_raise},
    {"skin",lua_porcelain_skin},{"opacity",lua_porcelain_opacity},
    {"unsupported",lua_porcelain_unsupported},
    {"row",lua_porcelain_row},{"reidentify",lua_porcelain_reidentify},{NULL,NULL}
};

static struct LuaFn const LUA_PANEL_BUILDER_FNS[] = {
    {"heading",lua_panel_builder_heading},{"paragraph",lua_panel_builder_paragraph},
    {"toggle",lua_panel_builder_toggle},{"select",lua_panel_builder_select},
    {"button",lua_panel_builder_button},{"custom",lua_panel_builder_custom},
    {"label",lua_panel_builder_label},{"key_value",lua_panel_builder_key_value},
    {"action_row",lua_panel_builder_action_row},
    {"node",lua_panel_builder_node},{NULL,NULL}
};
struct LuaModuleRegistration
{
    char const* name;
    struct LuaFn const* functions;
};

static struct LuaModuleRegistration const LUA_API_MODULES[] = {
    {"widgets",LUA_WIDGET_FNS},{"core",LUA_CORE_FNS},{"config",LUA_CONFIG_FNS},{"world",LUA_WORLD_FNS},
    {"scripts",LUA_SCRIPTS_FNS},{"input",LUA_INPUT_FNS},{"menu",LUA_MENU_FNS},
    {"draw",LUA_DRAW_API_FNS},{"assets",LUA_ASSETS_FNS},
    {"scene",LUA_SCENE_FNS},{"panel",LUA_PANEL_FNS},{"cache",LUA_CACHE_FNS},
    {"client",LUA_CLIENT_FNS},{"game",LUA_GAME_FNS},
    {"porcelain",LUA_PORCELAIN_FNS},{"sandbox",LUA_SANDBOX_FNS},{NULL,NULL}
};

static void
lua_build_api_table(struct LuaScript* script)
{
    lua_State* L=script->L;
    luaL_newmetatable(L, LUA_WIDGET_MT);
    lua_register_functions(L, script, LUA_WIDGET_METHOD_FNS);
    lua_setfield(L, -2, "__index");
    lua_pushliteral(L, "checked native widget"); lua_setfield(L, -2, "__metatable");
    lua_pop(L, 1);
    lua_newtable(L);
    for(struct LuaModuleRegistration const* module=LUA_API_MODULES;module->name;module++)
    {
        lua_register_functions(L,script,module->functions);
        if(strcmp(module->name,"config")==0)
        {
            lua_newtable(L);
            lua_pushlightuserdata(L,script);lua_pushcclosure(L,lua_config_index,1);lua_setfield(L,-2,"__index");
            lua_pushlightuserdata(L,script);lua_pushcclosure(L,lua_config_newindex,1);lua_setfield(L,-2,"__newindex");
            lua_setmetatable(L,-2);
        }
        if(strcmp(module->name,"widgets")==0)
        {
            /* api.widgets.facet.<name> -- the mask constants, so a plugin can
             * test widget:state().facets without spelling a bit value that
             * only the C header knows. */
            lua_createtable(L,0,(int)(sizeof(LUA_WIDGET_FACETS)/sizeof(LUA_WIDGET_FACETS[0])));
            for(size_t i=0;i<sizeof(LUA_WIDGET_FACETS)/sizeof(LUA_WIDGET_FACETS[0]);i++)
            {
                lua_pushinteger(L,(lua_Integer)LUA_WIDGET_FACETS[i].bit);
                lua_setfield(L,-2,LUA_WIDGET_FACETS[i].name);
            }
            lua_setfield(L,-2,"facet");
        }
        if(strcmp(module->name,"client")==0)
        {
            /* api.client.display.<name> and api.client.renderer_label[kind]. */
            lua_createtable(L,0,(int)(sizeof(LUA_DISPLAY_SETTINGS)/sizeof(LUA_DISPLAY_SETTINGS[0])));
            for(size_t i=0;i<sizeof(LUA_DISPLAY_SETTINGS)/sizeof(LUA_DISPLAY_SETTINGS[0]);i++)
            {
                lua_pushinteger(L,(lua_Integer)LUA_DISPLAY_SETTINGS[i].setting);
                lua_setfield(L,-2,LUA_DISPLAY_SETTINGS[i].name);
            }
            lua_setfield(L,-2,"display");
            lua_createtable(L,0,TORIRS_RENDERER_COUNT);
            for(int kind=0;kind<TORIRS_RENDERER_COUNT;kind++)
            {
                lua_pushstring(L,LUA_RENDERER_LABELS[kind]);
                lua_rawseti(L,-2,kind);
            }
            lua_setfield(L,-2,"renderer_label");
        }
        lua_setfield(L,-2,module->name);
    }
    /* Test-only modules last, so one can never shadow a canonical module by
     * being registered before it -- an installer that tries lands on top of
     * the real table and the inventory test's duplicate check catches it. */
    if( g_test_modules )
        g_test_modules(L, script);
    script->api_ref=luaL_ref(L,LUA_REGISTRYINDEX);
    lua_register_functions(L,script,LUA_GRAPHICS_FNS);script->draw_ref=luaL_ref(L,LUA_REGISTRYINDEX);
    lua_register_functions(L,script,LUA_PANEL_BUILDER_FNS);script->panel_builder_ref=luaL_ref(L,LUA_REGISTRYINDEX);
    lua_register_functions(L,script,LUA_PORCELAIN_DESCRIBE_FNS);script->porcelain_builder_ref=luaL_ref(L,LUA_REGISTRYINDEX);
}

/*
 * setmetatable without finalizers.
 *
 * The reason the sandbox removed it: a __gc on a user table runs from
 * lua_close, outside any callback budget, so a finalizer could hang reload or
 * shutdown. Lua marks a table for finalization only when its metatable
 * carries __gc AT THE TIME of this call (a __gc added afterwards is ignored),
 * so refusing one here is the whole of that protection. Everything else --
 * classes, __index chains, weak tables -- is ordinary Lua, and a plugin that
 * is a real program (the Quest Helper port) cannot be written without it.
 * A protected metatable (__metatable set) stays unchangeable, as in stock Lua.
 */
static int
lua_safe_setmetatable(lua_State* L)
{
    int const t = lua_type(L, 2);
    luaL_checktype(L, 1, LUA_TTABLE);
    luaL_argexpected(L, t == LUA_TNIL || t == LUA_TTABLE, 2, "nil or table");
    if( t == LUA_TTABLE )
    {
        lua_pushliteral(L, "__gc");
        if( lua_rawget(L, 2) != LUA_TNIL )
            return luaL_error(L, "setmetatable: a plugin may not install a __gc finalizer");
        lua_pop(L, 1);
    }
    if( luaL_getmetafield(L, 1, "__metatable") != LUA_TNIL )
        return luaL_error(L, "cannot change a protected metatable");
    lua_settop(L, 2);
    lua_setmetatable(L, 1);
    return 1;
}

static void
lua_open_sandbox_libs(lua_State* L)
{
    /* Scripts are trusted local extensions. The instruction hook bounds Lua
     * bytecode, but cannot preempt one long-running C string-pattern call;
     * changing that trust model needs constrained wrappers or a native
     * watchdog rather than pretending the VM hook covers native library work. */
    static luaL_Reg const LIBS[]={
        {LUA_GNAME,luaopen_base},{LUA_TABLIBNAME,luaopen_table},
        {LUA_STRLIBNAME,luaopen_string},{LUA_MATHLIBNAME,luaopen_math},{LUA_UTF8LIBNAME,luaopen_utf8},{NULL,NULL}
    };
    for(luaL_Reg const* lib=LIBS;lib->name;lib++){luaL_requiref(L,lib->name,lib->func,1);lua_pop(L,1);}
    static char const* const REMOVE[]={
        "dofile", "loadfile", "load", "require", "print", "warn",
        /* A hook error must cross the runtime bridge's outer pcall; script-level
         * protected calls could otherwise catch and repeatedly reset it. */
        "pcall", "xpcall",
        /* getmetatable would hand out the runtime's own protected
         * metatables. setmetatable is not removed: it is REPLACED below by
         * one that refuses __gc. */
        "getmetatable",
    };
    for(size_t i=0;i<sizeof(REMOVE)/sizeof(REMOVE[0]);i++){lua_pushnil(L);lua_setglobal(L,REMOVE[i]);}
    lua_pushcfunction(L, lua_safe_setmetatable);
    lua_setglobal(L, "setmetatable");
}

/* ---------------------------------------------------------- callback glue */

static bool
lua_call_begin(struct LuaScript* script, struct ToriRS_Api* api, enum LuaHandler handler)
{
    assert(script);
    if( !script->alive || script->pending_disable[0] || script->handler_ref[handler]==LUA_NOREF )return false;
    if( !lua_callback_scope_push(script, api) )
    {
        TORIRS_ERR("plugin: Lua callback nesting limit reached in '%s'\n", script->name);
        return false;
    }
    lua_rawgeti(script->L,LUA_REGISTRYINDEX,script->handler_ref[handler]);
    lua_rawgeti(script->L,LUA_REGISTRYINDEX,script->api_ref);
    if( script->callback_depth == 1 )
        script->cur_where = LUA_HANDLER_NAMES[handler];
    return true;
}

static enum ToriRS_CallbackResult
lua_call_end(struct LuaScript* script, enum LuaHandler handler, int argument_count, bool verdict)
{
    lua_State* L=script->L;struct ToriRS_Api* api=script->cur_api;enum ToriRS_CallbackResult result=TORIRS_CALLBACK_CONTINUE;
    int status=lua_callback_pcall(script,argument_count,verdict?1:0);
    if(status!=LUA_OK)
    {
        char const* error=lua_tostring(L,-1);char copy[128];snprintf(copy,sizeof(copy),"%s",error?error:"error");lua_pop(L,1);lua_script_fault(script,api,LUA_HANDLER_NAMES[handler],copy);(void)lua_script_flush_disable(script,api);return TORIRS_CALLBACK_CONTINUE;
    }
    if(verdict)
    {
        if(lua_isboolean(L,-1))result=lua_toboolean(L,-1)?TORIRS_CALLBACK_CONSUME:TORIRS_CALLBACK_CONTINUE;
        else if(lua_type(L,-1)==LUA_TSTRING&&strcmp(lua_tostring(L,-1),"consume")==0)result=TORIRS_CALLBACK_CONSUME;
        lua_pop(L,1);
    }
    if( lua_script_flush_disable(script,api) )
        result = TORIRS_CALLBACK_CONTINUE;
    return result;
}

static void lua_push_frame_event(lua_State* L,struct ToriRS_FrameEvent const* e){lua_createtable(L,0,2);lua_pushinteger(L,(lua_Integer)e->now_ms);lua_setfield(L,-2,"now_ms");lua_pushinteger(L,(lua_Integer)e->drawn_frames);lua_setfield(L,-2,"drawn_frames");}
static void lua_push_tick_event(lua_State* L,struct ToriRS_TickEvent const* e){lua_createtable(L,0,1);lua_pushinteger(L,e->cycle);lua_setfield(L,-2,"cycle");}
static void lua_push_world_event(lua_State* L,struct ToriRS_WorldLoadedEvent const* e){lua_createtable(L,0,2);lua_pushinteger(L,e->base_tile_x);lua_setfield(L,-2,"base_tile_x");lua_pushinteger(L,e->base_tile_z);lua_setfield(L,-2,"base_tile_z");}
static char const* lua_screen_name(int screen){switch(screen){case TORIRS_SCREEN_BOOT:return "boot";case TORIRS_SCREEN_TITLE:return "title";case TORIRS_SCREEN_CONNECTING:return "connecting";case TORIRS_SCREEN_GAME:return "game";default:return "unknown";}}
static void lua_push_screen_event(lua_State* L,struct ToriRS_ScreenChangedEvent const* e){lua_createtable(L,0,2);lua_pushstring(L,lua_screen_name(e->screen));lua_setfield(L,-2,"screen");lua_pushstring(L,lua_screen_name(e->previous));lua_setfield(L,-2,"previous");}
static void lua_push_asset_event(lua_State* L,struct ToriRS_AssetEvent const* e){lua_createtable(L,0,3);lua_pushstring(L,e->name?e->name:"");lua_setfield(L,-2,"name");lua_pushinteger(L,e->size);lua_setfield(L,-2,"size");lua_pushboolean(L,e->ok);lua_setfield(L,-2,"ok");}
static void lua_push_chat_event(lua_State* L,struct ToriRS_ChatMessageEvent const* e){lua_createtable(L,0,3);lua_pushinteger(L,e->type);lua_setfield(L,-2,"type");lua_pushstring(L,e->sender);lua_setfield(L,-2,"sender");lua_pushstring(L,e->text);lua_setfield(L,-2,"text");}
static void lua_push_game_event(lua_State* L,struct ToriRS_GameEvent const* e){lua_createtable(L,0,4);lua_pushstring(L,e->kind?e->kind:"");lua_setfield(L,-2,"kind");lua_pushstring(L,e->subject);lua_setfield(L,-2,"subject");lua_pushinteger(L,e->value);lua_setfield(L,-2,"value");lua_pushstring(L,e->text);lua_setfield(L,-2,"text");}
static void lua_push_key_event(lua_State* L,struct ToriRS_KeyEvent const* e){lua_createtable(L,0,3);lua_pushinteger(L,e->key);lua_setfield(L,-2,"key");lua_pushinteger(L,e->ch);lua_setfield(L,-2,"ch");lua_pushboolean(L,e->down);lua_setfield(L,-2,"down");}

/*
 * RuneLite's MenuEntry option/target split of a row's text: the option is
 * what precedes the first " @tag@" or " <col=" (the target's colour), the
 * target the rest, with the client's @tag@ colours spelt as RuneLite's
 * <col=rrggbb> so Text.removeTags and colour checks read it as RuneLite would.
 * A row with no coloured target is all option and an empty target.
 */
static void
lua_push_menu_option_target(lua_State* L, char const* text)
{
    static struct { char const* tag; char const* rgb; } const TAGS[] = {
        {"red","ff0000"},{"gre","00ff00"},{"blu","0000ff"},{"yel","ffff00"},{"cya","00ffff"},{"mag","ff00ff"},
        {"whi","ffffff"},{"bla","000000"},{"lre","ff9040"},{"dre","800000"},{"dbl","000080"},{"or1","ffb000"},
        {"or2","ff9000"},{"or3","ff7000"},{"gr1","c0ff00"},{"gr2","80ff00"},{"gr3","40ff00"},
    };
    char const* split = NULL;
    for( char const* p = text; *p; p++ )
        if( p[0] == ' ' && (p[1] == '@' || strncmp(p + 1, "<col=", 5) == 0) ) { split = p; break; }
    if( !split )
    {
        lua_pushstring(L, text); lua_setfield(L, -2, "option");
        lua_pushstring(L, ""); lua_setfield(L, -2, "target");
        return;
    }
    lua_pushlstring(L, text, (size_t)(split - text)); lua_setfield(L, -2, "option");
    luaL_Buffer b;
    luaL_buffinit(L, &b);
    for( char const* p = split + 1; *p; )
    {
        if( p[0] == '@' && p[1] && p[2] && p[3] && p[4] == '@' )
        {
            size_t t = 0;
            for( ; t < sizeof(TAGS) / sizeof(TAGS[0]); t++ )
                if( strncmp(p + 1, TAGS[t].tag, 3) == 0 ) break;
            if( t < sizeof(TAGS) / sizeof(TAGS[0]) )
            {
                luaL_addstring(&b, "<col="); luaL_addstring(&b, TAGS[t].rgb); luaL_addchar(&b, '>');
                p += 5;
                continue;
            }
        }
        luaL_addchar(&b, *p++);
    }
    luaL_pushresult(&b);
    lua_setfield(L, -2, "target");
}

static void
lua_push_menu_row(lua_State* L,struct ToriRS_MenuRow const* row)
{
    lua_createtable(L,0,14);
    lua_push_menu_option_target(L,row->text?row->text:"");
    lua_pushinteger(L,row->identifier);lua_setfield(L,-2,"identifier");
    lua_pushinteger(L,row->param0);lua_setfield(L,-2,"param0");
    lua_pushinteger(L,row->param1);lua_setfield(L,-2,"param1");
    lua_pushinteger(L,row->type);lua_setfield(L,-2,"type");lua_pushstring(L,row->text?row->text:"");lua_setfield(L,-2,"text");lua_pushinteger(L,row->action);lua_setfield(L,-2,"action");lua_pushinteger(L,row->pick_kind);lua_setfield(L,-2,"pick_kind");lua_pushinteger(L,row->npc_slot);lua_setfield(L,-2,"npc_slot");lua_pushinteger(L,row->player_pid);lua_setfield(L,-2,"player_pid");lua_pushinteger(L,row->target_id);lua_setfield(L,-2,"target_id");lua_pushinteger(L,row->component_id);lua_setfield(L,-2,"component_id");lua_pushinteger(L,row->slot);lua_setfield(L,-2,"slot");
}
static void lua_push_menu_build_event(lua_State* L,struct ToriRS_MenuBuildEvent const* e){lua_createtable(L,0,2);lua_pushboolean(L,e->hover_pass);lua_setfield(L,-2,"hover_pass");lua_createtable(L,e->row_count,0);for(int i=0;i<e->row_count;i++){lua_push_menu_row(L,&e->rows[i]);lua_rawseti(L,-2,i+1);}lua_setfield(L,-2,"rows");}
static void lua_push_menu_select_event(lua_State* L,struct ToriRS_MenuSelectEvent const* e){lua_createtable(L,0,6);lua_push_menu_row(L,&e->row);lua_setfield(L,-2,"row");lua_pushinteger(L,(lua_Integer)e->plugin_tag);lua_setfield(L,-2,"tag");lua_pushboolean(L,e->owned);lua_setfield(L,-2,"owned");lua_pushinteger(L,e->click_x);lua_setfield(L,-2,"x");lua_pushinteger(L,e->click_y);lua_setfield(L,-2,"y");}

static char const* lua_panel_action_name(int action){static char const* const names[]={"activate","toggle","text","pick","drag","scroll","key"};return action>=0&&action<7?names[action]:"unknown";}
static void lua_push_panel_action(lua_State* L,struct ToriRS_PanelActionEvent const* e){lua_createtable(L,0,10);lua_pushstring(L,e->id?e->id:"");lua_setfield(L,-2,"id");lua_pushstring(L,lua_panel_action_name(e->action));lua_setfield(L,-2,"action");lua_pushinteger(L,e->value);lua_setfield(L,-2,"value");lua_pushboolean(L,e->value!=0);lua_setfield(L,-2,"on");lua_pushstring(L,e->text?e->text:"");lua_setfield(L,-2,"text");lua_pushinteger(L,e->x);lua_setfield(L,-2,"x");lua_pushinteger(L,e->y);lua_setfield(L,-2,"y");lua_pushinteger(L,e->selection_generation);lua_setfield(L,-2,"generation");lua_pushinteger(L,e->widget_serial);lua_setfield(L,-2,"serial");lua_pushinteger(L,(lua_Integer)e->intent_sequence);lua_setfield(L,-2,"sequence");}
static void lua_push_panel_layout(lua_State* L,struct ToriRS_PanelLayoutEvent const* e){static char const* const size[]={"compact","medium","expanded"};lua_createtable(L,0,8);lua_pushinteger(L,e->width);lua_setfield(L,-2,"width");lua_pushinteger(L,e->height);lua_setfield(L,-2,"height");lua_pushinteger(L,e->scale_milli);lua_setfield(L,-2,"scale_milli");lua_pushnumber(L,(lua_Number)e->scale_milli/1000.0);lua_setfield(L,-2,"scale");lua_pushstring(L,e->size_class>=0&&e->size_class<3?size[e->size_class]:"unknown");lua_setfield(L,-2,"size_class");lua_pushboolean(L,e->visible);lua_setfield(L,-2,"visible");lua_pushboolean(L,e->game_visible);lua_setfield(L,-2,"game_visible");lua_pushinteger(L,e->selection_generation);lua_setfield(L,-2,"generation");}

static void
lua_cb_start(struct ToriRS_Api* api, void* state)
{
    struct LuaScript* script = lua_script_for_api(api);
    (void)state;
    if( script && script->reload_failed )
    {
        /* Reload clears the previous run's error before restarting. Refuse
         * here, after that clear, so both ordinary scripts and selected frame
         * providers remain inert and show an actionable current error. */
        if( api->client && api->client->disable_self )
            api->client->disable_self(
                api, "Lua reload changed a static frame offer or failed; see the log");
        return;
    }
    if( lua_call_begin(script, api, LUA_ON_START) )
        (void)lua_call_end(script, LUA_ON_START, 1, false);
}

/*
 * Closing the handle here is what makes "a plugin being stopped relinquishes
 * every claim" true for a Lua plugin: close removes the owned controls,
 * releases the images, resets the edits and drops the claims, so the next
 * claimer gets the element at the following fence rather than eight findings.
 */
static void
lua_porcelain_stop(struct LuaScript* script, struct ToriRS_Api* api)
{
    assert(script);
    if( script->porcelain && api && api->porcelain )
        api->porcelain->close(script->porcelain);
    script->porcelain = NULL;
    script->cur_describe = NULL;
    if( script->porcelain_describe_ref != LUA_NOREF && script->L )
        luaL_unref(script->L, LUA_REGISTRYINDEX, script->porcelain_describe_ref);
    script->porcelain_describe_ref = LUA_NOREF;
    if( script->L ) lua_porcelain_callbacks_clear(script);
}

static void
lua_cb_stop(struct ToriRS_Api* api, void* state)
{
    struct LuaScript* script = lua_script_for_api(api);
    (void)state;
    if( script && script->reload_failed )
    {
        lua_widget_watches_clear(script);
        lua_widget_ops_clear(script);
        lua_porcelain_stop(script, api);
        return;
    }
    if( lua_call_begin(script, api, LUA_ON_STOP) )
        (void)lua_call_end(script, LUA_ON_STOP, 1, false);
    lua_widget_watches_clear(script);
    lua_widget_ops_clear(script);
    lua_porcelain_stop(script, api);
}
static void lua_push_var_event(lua_State* L,struct ToriRS_VarChangedEvent const* e){lua_createtable(L,0,3);lua_pushinteger(L,e->varp);lua_setfield(L,-2,"varp");lua_pushinteger(L,e->value);lua_setfield(L,-2,"value");lua_pushinteger(L,e->old);lua_setfield(L,-2,"old");}
static void lua_push_interface_event(lua_State* L,struct ToriRS_InterfaceEvent const* e){lua_createtable(L,0,2);lua_pushinteger(L,e->group);lua_setfield(L,-2,"group");lua_pushboolean(L,e->open);lua_setfield(L,-2,"open");}
static void lua_push_inventory_event(lua_State* L,struct ToriRS_InventoryChangedEvent const* e){lua_createtable(L,0,1);lua_pushinteger(L,e->inv);lua_setfield(L,-2,"inv");}
static void lua_push_loc_changed_event(lua_State* L,struct ToriRS_LocChangedEvent const* e)
{
    lua_createtable(L,0,9);
#define FIELD(name, value) do { lua_pushinteger(L, (lua_Integer)(value)); lua_setfield(L, -2, (name)); } while( 0 )
    FIELD("tile_x",e->tile_x);FIELD("tile_z",e->tile_z);FIELD("level",e->level);
    FIELD("shape",e->shape);FIELD("angle",e->angle);FIELD("loc_id",e->loc_id);
    FIELD("old_loc_id",e->old_loc_id);FIELD("old_shape",e->old_shape);FIELD("old_angle",e->old_angle);
#undef FIELD
}
static void lua_push_map_anim_event(lua_State* L,struct ToriRS_MapAnimEvent const* e)
{
    lua_createtable(L,0,7);
#define FIELD(name, value) do { lua_pushinteger(L, (lua_Integer)(value)); lua_setfield(L, -2, (name)); } while( 0 )
    FIELD("tile_x",e->tile_x);FIELD("tile_z",e->tile_z);FIELD("level",e->level);
    FIELD("spotanim",e->spotanim);FIELD("height",e->height);FIELD("delay",e->delay);FIELD("cycle",e->cycle);
#undef FIELD
}
#define SIMPLE_EVENT_CB(fn,handler,type,push) static void fn(struct ToriRS_Api*a,void*state,type const*e){(void)state;struct LuaScript*s=lua_script_for_api(a);if(lua_call_begin(s,a,handler)){push(s->L,e);lua_call_end(s,handler,2,false);}}
SIMPLE_EVENT_CB(lua_cb_logic,LUA_ON_LOGIC_TICK,struct ToriRS_TickEvent,lua_push_tick_event)
SIMPLE_EVENT_CB(lua_cb_world,LUA_ON_WORLD_LOADED,struct ToriRS_WorldLoadedEvent,lua_push_world_event)
SIMPLE_EVENT_CB(lua_cb_screen,LUA_ON_SCREEN_CHANGED,struct ToriRS_ScreenChangedEvent,lua_push_screen_event)
SIMPLE_EVENT_CB(lua_cb_asset,LUA_ON_ASSET,struct ToriRS_AssetEvent,lua_push_asset_event)
SIMPLE_EVENT_CB(lua_cb_chat,LUA_ON_CHAT_MESSAGE,struct ToriRS_ChatMessageEvent,lua_push_chat_event)
SIMPLE_EVENT_CB(lua_cb_game_event,LUA_ON_GAME_EVENT,struct ToriRS_GameEvent,lua_push_game_event)
SIMPLE_EVENT_CB(lua_cb_var_changed,LUA_ON_VAR_CHANGED,struct ToriRS_VarChangedEvent,lua_push_var_event)
SIMPLE_EVENT_CB(lua_cb_interface,LUA_ON_INTERFACE,struct ToriRS_InterfaceEvent,lua_push_interface_event)
SIMPLE_EVENT_CB(lua_cb_inventory_changed,LUA_ON_INVENTORY_CHANGED,struct ToriRS_InventoryChangedEvent,lua_push_inventory_event)
SIMPLE_EVENT_CB(lua_cb_loc_changed,LUA_ON_LOC_CHANGED,struct ToriRS_LocChangedEvent,lua_push_loc_changed_event)
SIMPLE_EVENT_CB(lua_cb_map_anim,LUA_ON_MAP_ANIM,struct ToriRS_MapAnimEvent,lua_push_map_anim_event)
/* on_item_search(api, {query, tradeable_only}) -> nil (search as usual) or an
 * array of obj ids (the search shows exactly those). */
static void
lua_cb_item_search(struct ToriRS_Api* a, void* state, struct ToriRS_ItemSearchEvent* e)
{
    struct LuaScript* s;
    lua_State* L;
    int status;

    (void)state;
    assert(e);
    s = lua_script_for_api(a);
    if( !lua_call_begin(s, a, LUA_ON_ITEM_SEARCH) )
        return;
    L = s->L;
    lua_createtable(L, 0, 2);
    lua_pushstring(L, e->query); lua_setfield(L, -2, "query");
    lua_pushboolean(L, e->tradeable_only); lua_setfield(L, -2, "tradeable_only");
    status = lua_callback_pcall(s, 2, 1);
    if( status != LUA_OK )
    {
        char const* error = lua_tostring(L, -1);
        char copy[128];
        snprintf(copy, sizeof(copy), "%s", error ? error : "error");
        lua_pop(L, 1);
        lua_script_fault(s, a, LUA_HANDLER_NAMES[LUA_ON_ITEM_SEARCH], copy);
        (void)lua_script_flush_disable(s, a);
        return;
    }
    if( lua_istable(L, -1) )
    {
        lua_Integer const n = (lua_Integer)lua_rawlen(L, -1);
        e->count = 0;
        for( lua_Integer i = 1; i <= n && e->count < TORIRS_PLUGIN_ITEM_SEARCH_MAX; i++ )
        {
            lua_rawgeti(L, -1, i);
            if( lua_isinteger(L, -1) )
                e->ids[e->count++] = (int)lua_tointeger(L, -1);
            lua_pop(L, 1);
        }
        e->consumed = true;
    }
    lua_pop(L, 1);
    (void)lua_script_flush_disable(s, a);
}
#undef SIMPLE_EVENT_CB

/* ------------------------------------------------------ the porcelain pump */
/*
 * What `api.porcelain.open()` installs.
 *
 * The plan says Porcelain installs the frame, config and tick handlers itself,
 * does its own work first, and forwards to whatever the plugin registered. A C
 * library cannot keep that promise and torirs_plugin_api.h says why in as many
 * words: `open` is handed a `struct ToriRS_PluginDef const*` the host has
 * ALREADY registered, so "the other four are the plugin forwarding its own
 * host events, because a library cannot install callbacks into a definition
 * the host already registered".
 *
 * This runtime can, because this runtime IS the definition every Lua plugin is
 * registered under: the callbacks the host calls are the functions below, and
 * the plugin's own handler is a table field this file decides when to call. So
 * the three lines every ported plugin hand-wrote -- fence/commit,
 * note("config"), tick("server_tick") -- live here, gated on the handle being
 * open, which is exactly what "open installs the pump" means.
 *
 * It is gated on OPEN and nothing finer, and there is no opt-out. Two of the
 * ported plugins have nothing to reconcile -- tile_indicator opens the layer
 * for its refusal channel alone, entity_highlighter has no description -- and
 * the argument for letting them skip the fence is that it costs them something
 * they did not ask for. It does not: a handle with no description, no timer,
 * no asset and no armed key edge makes zero engine calls and zero allocations
 * at a fence, which test_pump_costs_an_idle_plugin_nothing reads off the
 * handle. A knob would be a per-plugin special case in the one place this
 * exists to remove one.
 *
 * A plugin that spells the pump ANYWAY fences twice in one frame; the second
 * fence finds the epoch already fenced, records a `fence without commit`
 * budget finding and flushes. The API inventory test refuses any
 * .lua file under script/plugins/ that spells one, because that finding is an undeclared
 * PORCELAIN_FINDING line and therefore a port-gate failure on every lane.
 *
 * ORDER, and why the frame pump brackets rather than precedes:
 *
 *   fence   -> the plugin's on_frame_start -> commit
 *
 * The fence is the layer's work and it goes FIRST, so a handler that asks the
 * layer anything -- element(), count(), a box -- is answered by a description
 * already reconciled against this frame's geometry rather than last frame's.
 * The commit is not more layer work; it is the END of the frame, and
 * torirs_plugin_api.h defines it as such ("called once per frame AFTER the
 * last plugin has fenced"). Putting it before the plugin's handler would close
 * the frame before the plugin had spoken and leave every direct-motion write
 * it made sitting in the next frame's epoch.
 *
 * on_asset is deliberately NOT installed. The plan lists it, but the layer
 * polls its own pending images at every fence and stamps PORCELAIN_INPUT_ASSET
 * itself (porcelain_helpers.c, "Images still pending"). Forwarding the host's
 * asset event would re-run the describe for every asset in the client that a
 * plugin never asked for, which is a cost this pump exists to remove.
 *
 * on_start and on_stop are already the runtime's: the handle is closed from
 * lua_cb_stop whatever the plugin's own on_stop does, and OPENING is the
 * plugin's own decision -- performance_display branches on open() answering
 * false and says so out loud rather than drawing nothing.
 */
static bool
lua_porcelain_pump_armed(struct LuaScript const* script, struct ToriRS_Api const* api)
{
    assert(api);
    return script && script->alive && script->porcelain && api->porcelain;
}

/*
 * The layer's work runs inside a Lua callback scope, because the layer calls
 * BACK into Lua from it: the describe trampoline, an op handler, a tick or a
 * when_ready callback all need `cur_api` and all need the instruction budget
 * armed. Every one of those was previously reached from inside the plugin's
 * own handler, which had both; a pump that fences outside a scope re-describes
 * into a trampoline that finds no api -- and the first version of this pump
 * did exactly that. The tell was a plugin whose four rows never appeared while
 * the layer cheerfully reported two describe runs and zero findings.
 *
 * The budget is armed here rather than left to the inner pcall, which arms it
 * only for the OUTERMOST scope: this scope is the outermost one.
 */
static bool
lua_porcelain_pump_push(struct LuaScript* script, struct ToriRS_Api* api)
{
    assert(script);
    assert(api);
    if( !lua_callback_scope_push(script, api) )
        return false;
    lua_arm_budget(script);
    return true;
}

static void
lua_porcelain_pump_pop(struct LuaScript* script)
{
    assert(script);
    lua_disarm_budget(script);
    lua_callback_scope_pop(script);
}

static void
lua_cb_frame(struct ToriRS_Api* api, void* state, struct ToriRS_FrameEvent const* event)
{
    struct LuaScript* script = lua_script_for_api(api);
    bool const armed = lua_porcelain_pump_armed(script, api);
    bool fenced = false;
    (void)state;
    if( armed && lua_porcelain_pump_push(script, api) )
    {
        api->porcelain->fence(script->porcelain);
        lua_porcelain_pump_pop(script);
        fenced = true;
    }
    if( lua_call_begin(script, api, LUA_ON_FRAME_START) )
    {
        lua_push_frame_event(script->L, event);
        lua_call_end(script, LUA_ON_FRAME_START, 2, false);
    }
    /* Gated on the FENCE and not on `armed`: the plugin's own handler may have
     * closed the layer, and a fence that already ran still has to be flushed.
     * commit takes the api and no handle for exactly this reason. A handler
     * that FAULTED (budget, error) has stopped its plugin: the runtime is
     * reset under us and its api carries no Porcelain table any more, so
     * there is nothing left to flush. */
    if( fenced && api->porcelain )
        api->porcelain->commit(api);
}

static void
lua_cb_server(struct ToriRS_Api* api, void* state, struct ToriRS_TickEvent const* event)
{
    struct LuaScript* script = lua_script_for_api(api);
    (void)state;
    if( lua_porcelain_pump_armed(script, api) && lua_porcelain_pump_push(script, api) )
    {
        /* The timer callbacks this fires are the plugin's own Lua functions. */
        api->porcelain->tick(script->porcelain, PORCELAIN_SERVER_TICK);
        lua_porcelain_pump_pop(script);
    }
    if( lua_call_begin(script, api, LUA_ON_SERVER_TICK) )
    {
        lua_push_tick_event(script->L, event);
        lua_call_end(script, LUA_ON_SERVER_TICK, 2, false);
    }
}
#define SNAP_CB(fn,handler,type,push) static void fn(struct ToriRS_Api*a,void*state,type const*e){(void)state;struct LuaScript*s=lua_script_for_api(a);if(lua_call_begin(s,a,handler)){push(s->L,e);lua_call_end(s,handler,2,false);}}
SNAP_CB(lua_cb_npc_spawn,LUA_ON_NPC_SPAWN,struct ToriRS_NpcSnapshot,lua_push_npc)
SNAP_CB(lua_cb_npc_retype,LUA_ON_NPC_RETYPE,struct ToriRS_NpcSnapshot,lua_push_npc)
SNAP_CB(lua_cb_npc_despawn,LUA_ON_NPC_DESPAWN,struct ToriRS_NpcSnapshot,lua_push_npc)
SNAP_CB(lua_cb_item_spawn,LUA_ON_ITEM_SPAWN,struct ToriRS_GroundItemSnapshot,lua_push_obj)
SNAP_CB(lua_cb_item_changed,LUA_ON_ITEM_CHANGED,struct ToriRS_GroundItemSnapshot,lua_push_obj)
SNAP_CB(lua_cb_item_despawn,LUA_ON_ITEM_DESPAWN,struct ToriRS_GroundItemSnapshot,lua_push_obj)
#undef SNAP_CB
static void
lua_cb_config(struct ToriRS_Api* api, void* state, char const* key)
{
    struct LuaScript* script = lua_script_for_api(api);
    (void)state;
    if( lua_porcelain_pump_armed(script, api) )
        api->porcelain->note(script->porcelain, PORCELAIN_INPUT_CONFIG);
    if( lua_call_begin(script, api, LUA_ON_CONFIG_CHANGED) )
    {
        lua_pushstring(script->L, key ? key : "");
        lua_call_end(script, LUA_ON_CONFIG_CHANGED, 2, false);
    }
}
static enum ToriRS_CallbackResult lua_cb_key(struct ToriRS_Api*a,void*state,struct ToriRS_KeyEvent const*e){(void)state;struct LuaScript*s=lua_script_for_api(a);if(!lua_call_begin(s,a,LUA_ON_KEY))return TORIRS_CALLBACK_CONTINUE;lua_push_key_event(s->L,e);return lua_call_end(s,LUA_ON_KEY,2,true);}
static enum ToriRS_CallbackResult lua_cb_menu_build(struct ToriRS_Api*a,void*state,struct ToriRS_MenuBuildEvent*e){(void)state;struct LuaScript*s=lua_script_for_api(a);if(!lua_call_begin(s,a,LUA_ON_MENU_BUILD))return TORIRS_CALLBACK_CONTINUE;s->cur_menu=e;lua_push_menu_build_event(s->L,e);return lua_call_end(s,LUA_ON_MENU_BUILD,2,true);}
static enum ToriRS_CallbackResult lua_cb_menu_select(struct ToriRS_Api*a,void*state,struct ToriRS_MenuSelectEvent const*e){(void)state;struct LuaScript*s=lua_script_for_api(a);if(!lua_call_begin(s,a,LUA_ON_MENU_SELECT))return TORIRS_CALLBACK_CONTINUE;lua_push_menu_select_event(s->L,e);return lua_call_end(s,LUA_ON_MENU_SELECT,2,true);}
/* on_command(api, {name, args = {...}, text}) -> "consume" keeps it from the
 * server. `args` is the text after the name split at spaces. */
static enum ToriRS_CallbackResult
lua_cb_command(struct ToriRS_Api* a, void* state, struct ToriRS_CommandEvent const* e)
{
    struct LuaScript* s;
    lua_State* L;
    int n = 0;
    char const* p;
    (void)state;
    assert(e);
    s = lua_script_for_api(a);
    if( !lua_call_begin(s, a, LUA_ON_COMMAND) )
        return TORIRS_CALLBACK_CONTINUE;
    L = s->L;
    lua_createtable(L, 0, 3);
    lua_pushstring(L, e->name); lua_setfield(L, -2, "name");
    lua_pushstring(L, e->text); lua_setfield(L, -2, "text");
    lua_createtable(L, 4, 0);
    p = e->args;
    while( *p )
    {
        char const* start;
        while( *p == ' ' ) p++;
        if( !*p ) break;
        start = p;
        while( *p && *p != ' ' ) p++;
        lua_pushlstring(L, start, (size_t)(p - start));
        lua_rawseti(L, -2, ++n);
    }
    lua_setfield(L, -2, "args");
    return lua_call_end(s, LUA_ON_COMMAND, 2, true);
}
static void lua_cb_script(struct ToriRS_Api* api,void* state,struct ToriRS_ScriptEvent const* event)
{
    (void)state;struct LuaScript* script=lua_script_for_api(api);
    if( !lua_call_begin(script,api,LUA_ON_SCRIPT_CALLBACK) ) return;
    script->cur_script=event;
    lua_State* L=script->L;
    lua_createtable(L,0,3);
    lua_pushstring(L,event->name);lua_setfield(L,-2,"name");
    lua_pushinteger(L,event->script_id);lua_setfield(L,-2,"script_id");
    if( event->widget.opaque[2] ) { lua_push_widget(L,event->widget);lua_setfield(L,-2,"widget"); }
    struct ToriRS_ScriptRef* ref=lua_newuserdatauv(L,sizeof(*ref),0);*ref=event->ref;
    luaL_newmetatable(L,LUA_SCRIPT_REF_MT);lua_setmetatable(L,-2);lua_setfield(L,-2,"ref");
    lua_call_end(script,LUA_ON_SCRIPT_CALLBACK,2,false);
}
/* on_script_pre / on_script_post(api, {script_id, invoked, ref, widget?}):
 * the ref reads and writes the event's values through api.scripts.counts /
 * get_int / set_int / get_string / set_string, as a script callback's does. */
static void lua_cb_script_hook(struct ToriRS_Api* api, enum LuaHandler handler, struct ToriRS_ScriptHookEvent const* event)
{
    struct LuaScript* script = lua_script_for_api(api);
    lua_State* L;
    struct ToriRS_ScriptRef* ref;
    assert(event);
    if( !lua_call_begin(script, api, handler) )
        return;
    L = script->L;
    lua_createtable(L, 0, 4);
    lua_pushinteger(L, event->script_id); lua_setfield(L, -2, "script_id");
    lua_pushboolean(L, event->invoked); lua_setfield(L, -2, "invoked");
    if( event->widget.opaque[2] ) { lua_push_widget(L, event->widget); lua_setfield(L, -2, "widget"); }
    ref = lua_newuserdatauv(L, sizeof(*ref), 0);
    *ref = event->ref;
    luaL_newmetatable(L, LUA_SCRIPT_REF_MT);
    lua_setmetatable(L, -2);
    lua_setfield(L, -2, "ref");
    lua_call_end(script, handler, 2, false);
}
static void lua_cb_script_pre(struct ToriRS_Api* a, void* state, struct ToriRS_ScriptHookEvent const* e)
{ (void)state; lua_cb_script_hook(a, LUA_ON_SCRIPT_PRE, e); }
static void lua_cb_script_post(struct ToriRS_Api* a, void* state, struct ToriRS_ScriptHookEvent const* e)
{ (void)state; lua_cb_script_hook(a, LUA_ON_SCRIPT_POST, e); }
static void lua_callback_draw(struct ToriRS_Api*a,enum LuaHandler h,struct ToriRS_Graphics*d){struct LuaScript*s=lua_script_for_api(a);if(lua_call_begin(s,a,h)){s->cur_draw=d;lua_rawgeti(s->L,LUA_REGISTRYINDEX,s->draw_ref);lua_call_end(s,h,2,false);}}
static void lua_cb_draw_world(struct ToriRS_Api*a,void*state,struct ToriRS_Graphics*d){(void)state;lua_callback_draw(a,LUA_ON_DRAW_WORLD,d);}
static void lua_cb_draw_canvas(struct ToriRS_Api*a,void*state,struct ToriRS_Graphics*d){(void)state;lua_callback_draw(a,LUA_ON_DRAW_CANVAS,d);}
static void lua_cb_ui_build(struct ToriRS_Api*a,void*state,struct ToriRS_PanelBuilder*p,int view){(void)state;struct LuaScript*s=lua_script_for_api(a);if(lua_call_begin(s,a,LUA_ON_UI_BUILD)){s->cur_panel=p;lua_rawgeti(s->L,LUA_REGISTRYINDEX,s->panel_builder_ref);lua_pushstring(s->L,view==TORIRS_PANEL_VIEW_SETTINGS?"settings":"page");lua_call_end(s,LUA_ON_UI_BUILD,3,false);}}
static void lua_cb_ui_action(struct ToriRS_Api*a,void*state,struct ToriRS_PanelActionEvent const*e){(void)state;struct LuaScript*s=lua_script_for_api(a);if(lua_call_begin(s,a,LUA_ON_UI_ACTION)){lua_push_panel_action(s->L,e);lua_call_end(s,LUA_ON_UI_ACTION,2,false);}}
static void lua_cb_ui_draw(struct ToriRS_Api*a,void*state,char const*node,struct ToriRS_Graphics*d){(void)state;struct LuaScript*s=lua_script_for_api(a);if(lua_call_begin(s,a,LUA_ON_UI_DRAW)){s->cur_draw=d;lua_pushstring(s->L,node?node:"");lua_rawgeti(s->L,LUA_REGISTRYINDEX,s->draw_ref);lua_call_end(s,LUA_ON_UI_DRAW,3,false);}}
static void lua_cb_panel_shown(struct ToriRS_Api*a,void*state,bool shown){(void)state;struct LuaScript*s=lua_script_for_api(a);if(lua_call_begin(s,a,LUA_ON_PANEL_SHOWN)){lua_pushboolean(s->L,shown);lua_call_end(s,LUA_ON_PANEL_SHOWN,2,false);}}
static void lua_cb_ui_layout(struct ToriRS_Api*a,void*state,struct ToriRS_PanelLayoutEvent const*e){(void)state;struct LuaScript*s=lua_script_for_api(a);if(lua_call_begin(s,a,LUA_ON_UI_LAYOUT)){lua_push_panel_layout(s->L,e);lua_call_end(s,LUA_ON_UI_LAYOUT,2,false);}}

/* ------------------------------------------------------- script lifecycle */

static void
lua_script_release(struct LuaScript* script)
{
    /* Modules are compiled into the state that is about to close: every one
     * is read again on the next request, and a read still in flight belongs
     * to the old epoch. */
    for( int i = 0; i < script->module_count; i++ )
        ToriMem_Free(ToriMem_Plugins(), script->modules[i].data);
    script->module_count = 0;
    script->module_epoch++;
    script->modules_ref = LUA_NOREF;
    /* TORIRS_PLUGIN_LOG is "tell me what the plugins did" (PluginHost's own
     * log()): with it this survives the optimized build. */
    if( script->L && script->step_peak > 0 && getenv("TORIRS_PLUGIN_LOG") )
        TORIRS_REPORT("plugin: '%s' peak Lua heap %zu KB of %zu KB, largest callback %d instructions (%s) of %d\n",
            script->name, script->mem_peak / 1024u, lua_user_cap(script) / 1024u, script->step_peak,
            script->step_peak_where ? script->step_peak_where : "callback", lua_step_budget(script));
    script->step_peak = 0;
    script->step_peak_where = NULL;
    script->cur_where = NULL;
    script->step_half_logged = false;
    script->mem_peak = 0;
    if( script->L )
        lua_close(script->L);
    script->L = NULL;
    script->alive = false;
    script->cur_api = NULL;
    script->cur_draw = NULL;
    script->cur_panel = NULL;
    script->cur_menu = NULL;
    script->cur_script = NULL;
    script->callback_depth = 0;
    memset(script->callback_scopes, 0, sizeof(script->callback_scopes));
}

static bool
lua_read_config_item(struct LuaScript* script, lua_State* L, int table, int slot)
{
    struct ToriRS_ConfigItem* item = &script->config[slot];
    char* key = script->cfg_str[slot][0];
    char* label = script->cfg_str[slot][1];
    char* default_value = script->cfg_str[slot][2];
    char* choices = script->cfg_str[slot][3];
    char const* type;

    table = lua_absindex(L, table);
    memset(item, 0, sizeof(*item));

    lua_raw_getfield(L, table, "key");
    if( lua_type(L, -1) != LUA_TSTRING || !lua_tostring(L, -1)[0] )
    {
        lua_pop(L, 1);
        return false;
    }
    if( !lua_string_fits(lua_tostring(L, -1), PLUGIN_LUA_STR_MAX) ||
        !lua_config_key_valid(lua_tostring(L, -1)) )
    {
        lua_pop(L, 1);
        return false;
    }
    snprintf(key, PLUGIN_LUA_STR_MAX, "%s", lua_tostring(L, -1));
    lua_pop(L, 1);
    item->key = key;

    lua_raw_getfield(L, table, "type");
    type = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : "string";
    if( strcmp(type, "bool") == 0 ) item->type = TORIRS_CONFIG_BOOL;
    else if( strcmp(type, "int") == 0 ) item->type = TORIRS_CONFIG_INT;
    else if( strcmp(type, "color") == 0 || strcmp(type, "colour") == 0 ) item->type = TORIRS_CONFIG_COLOR;
    else if( strcmp(type, "enum") == 0 ) item->type = TORIRS_CONFIG_ENUM;
    else if( strcmp(type, "text") == 0 ) item->type = TORIRS_CONFIG_TEXT;
    else if( strcmp(type, "string") == 0 ) item->type = TORIRS_CONFIG_STRING;
    else
    {
        TORIRS_ERR("plugin: Lua config '%s' has unknown type '%s'\n", key, type);
        lua_pop(L, 1);
        return false;
    }
    lua_pop(L, 1);

    lua_raw_getfield(L, table, "label");
    if( lua_type(L, -1) == LUA_TSTRING )
    {
        if( !lua_string_fits(lua_tostring(L, -1), PLUGIN_LUA_STR_MAX) )
        {
            lua_pop(L, 1);
            return false;
        }
        snprintf(label, PLUGIN_LUA_STR_MAX, "%s", lua_tostring(L, -1));
        item->label = label;
    }
    lua_pop(L, 1);

    lua_raw_getfield(L, table, "default");
    if( lua_isboolean(L, -1) )
        snprintf(default_value, PLUGIN_LUA_STR_MAX, "%d", lua_toboolean(L, -1) ? 1 : 0);
    else if( lua_type(L, -1) == LUA_TSTRING || lua_isnumber(L, -1) )
    {
        if( !lua_string_fits(lua_tostring(L, -1), PLUGIN_LUA_STR_MAX) )
        {
            lua_pop(L, 1);
            return false;
        }
        snprintf(default_value, PLUGIN_LUA_STR_MAX, "%s", lua_tostring(L, -1));
    }
    else
        default_value[0] = '\0';
    lua_pop(L, 1);
    item->default_value = default_value;

    item->min = lua_table_int(L, table, "min", 0);
    item->max = lua_table_int(L, table, "max", 0);
    item->rows = lua_table_int(L, table, "rows", 0);
    lua_raw_getfield(L, table, "choices");
    if( lua_type(L, -1) == LUA_TSTRING )
    {
        if( !lua_string_fits(lua_tostring(L, -1), PLUGIN_LUA_STR_MAX) )
        {
            lua_pop(L, 1);
            return false;
        }
        snprintf(choices, PLUGIN_LUA_STR_MAX, "%s", lua_tostring(L, -1));
        item->choices = choices;
    }
    lua_pop(L, 1);
    return true;
}

static void
lua_definition_callbacks(struct ToriRS_PluginCallbacks* callbacks)
{
    memset(callbacks, 0, sizeof(*callbacks));
    callbacks->struct_size = sizeof(*callbacks);
    callbacks->on_start = lua_cb_start;
    callbacks->on_stop = lua_cb_stop;
    callbacks->on_frame_start = lua_cb_frame;
    callbacks->on_logic_tick = lua_cb_logic;
    callbacks->on_server_tick = lua_cb_server;
    callbacks->on_world_loaded = lua_cb_world;
    callbacks->on_script_callback = lua_cb_script;
    callbacks->on_screen_changed = lua_cb_screen;
    callbacks->on_npc_spawn = lua_cb_npc_spawn;
    callbacks->on_npc_retype = lua_cb_npc_retype;
    callbacks->on_npc_despawn = lua_cb_npc_despawn;
    callbacks->on_item_spawn = lua_cb_item_spawn;
    callbacks->on_item_changed = lua_cb_item_changed;
    callbacks->on_item_despawn = lua_cb_item_despawn;
    callbacks->on_config_changed = lua_cb_config;
    callbacks->on_asset = lua_cb_asset;
    callbacks->on_chat_message = lua_cb_chat;
    callbacks->on_game_event = lua_cb_game_event;
    callbacks->on_key = lua_cb_key;
    callbacks->on_menu_build = lua_cb_menu_build;
    callbacks->on_menu_select = lua_cb_menu_select;
    callbacks->on_draw_world = lua_cb_draw_world;
    callbacks->on_draw_canvas = lua_cb_draw_canvas;
    callbacks->on_ui_build = lua_cb_ui_build;
    callbacks->on_ui_action = lua_cb_ui_action;
    callbacks->on_ui_draw = lua_cb_ui_draw;
    callbacks->on_ui_layout = lua_cb_ui_layout;
}

/* Runs only through lua_pcall. Descriptor tables are inert data (all reads
 * below are raw), but conversion errors and the runtime's own registry/table
 * allocations still need the same protected memory boundary as user code. */
static int
lua_parse_definition(lua_State* L)
{
    void* allocator_user = NULL;
    struct LuaScript* script;
    char const* id;

    (void)lua_getallocf(L, &allocator_user);
    script = allocator_user;
    assert(script);
    luaL_checktype(L, 1, LUA_TTABLE);

    lua_raw_getfield(L, 1, "id");
    id = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : NULL;
    if( !id || !id[0] )
        return luaL_error(L, "plugin table must declare a non-empty V2 id");
    if( strcmp(id, script->name) != 0 )
        return luaL_error(L, "plugin id '%s' does not match manifest id '%s'", id, script->name);
    lua_pop(L, 1);

    lua_raw_getfield(L, 1, "title");
    if( lua_type(L, -1) == LUA_TSTRING &&
        !lua_string_fits(lua_tostring(L, -1), sizeof(script->title)) )
        return luaL_error(L, "plugin title is too long");
    snprintf(script->title, sizeof(script->title), "%s",
        lua_type(L, -1) == LUA_TSTRING && lua_tostring(L, -1)[0]
            ? lua_tostring(L, -1) : script->name);
    lua_pop(L, 1);
    lua_raw_getfield(L, 1, "version");
    if( lua_type(L, -1) == LUA_TSTRING &&
        !lua_string_fits(lua_tostring(L, -1), sizeof(script->version)) )
        return luaL_error(L, "plugin version is too long");
    snprintf(script->version, sizeof(script->version), "%s",
        lua_type(L, -1) == LUA_TSTRING && lua_tostring(L, -1)[0]
            ? lua_tostring(L, -1) : "0");
    lua_pop(L, 1);

    lua_raw_getfield(L, 1, "config");
    if( lua_istable(L, -1) )
    {
        int const count = (int)lua_rawlen(L, -1);
        if( count > PLUGIN_LUA_MAX_CONFIG )
            return luaL_error(L, "declares %d config items; limit is %d",
                count, PLUGIN_LUA_MAX_CONFIG);
        for( int i = 0; i < count; i++ )
        {
            lua_rawgeti(L, -1, i + 1);
            if( !lua_istable(L, -1) || !lua_read_config_item(script, L, -1, i) )
                return luaL_error(L, "invalid config item at %d", i + 1);
            lua_pop(L, 1);
            script->config_count++;
        }
    }
    else if( !lua_isnil(L, -1) )
        return luaL_error(L, "config must be an array");
    lua_pop(L, 1);

    /* Game frames are no longer a plugin's to provide; a script that still
     * declares offers is refused rather than run without them. */
    lua_raw_getfield(L, 1, "frames");
    if( !lua_isnil(L, -1) )
        return luaL_error(L, "frames are not supported: plugins cannot provide a gameframe");
    lua_pop(L, 1);

    for( int i = 0; i < LUA_HANDLER_COUNT; i++ )
    {
        lua_raw_getfield(L, 1, LUA_HANDLER_NAMES[i]);
        if( lua_isfunction(L, -1) )
            script->handler_ref[i] = luaL_ref(L, LUA_REGISTRYINDEX);
        else if( !lua_isnil(L, -1) )
            return luaL_error(L, "%s must be a function", LUA_HANDLER_NAMES[i]);
        else
            lua_pop(L, 1);
    }
    lua_pushvalue(L, 1);
    script->table_ref = luaL_ref(L, LUA_REGISTRYINDEX);

    memset(&script->def, 0, sizeof(script->def));
    script->config_schema.struct_size = sizeof(script->config_schema);
    script->config_schema.items = script->config;
    script->def.struct_size = sizeof(script->def);
    script->def.id = script->name;
    script->def.title = script->title;
    script->def.version = script->version;
    script->def.flags = script->def_flags;
    /* These addresses are copied into the host once. Keep the stable empty
     * schema published so a reload may add its first item. */
    script->def.config = &script->config_schema;
    script->def.event_priority = lua_table_int(L, 1, "event_priority", 0);
    script->def.draw_order = lua_table_int(L, 1, "draw_order", 0);
    lua_definition_callbacks(&script->def.callbacks);
    /*
     * The engine-news handlers are installed only for a script that defines
     * them: the host asks for varp values, queues mounts and coalesces
     * inventories only while a RUNNING plugin carries the C callback, so a
     * Lua plugin without the handler must not carry it. The host copies the
     * table at registration, so a reload that ADDS one of these handlers
     * takes effect at the next start of the client.
     */
    if( script->handler_ref[LUA_ON_VAR_CHANGED] != LUA_NOREF )
        script->def.callbacks.on_var_changed = lua_cb_var_changed;
    if( script->handler_ref[LUA_ON_INTERFACE] != LUA_NOREF )
        script->def.callbacks.on_interface = lua_cb_interface;
    if( script->handler_ref[LUA_ON_INVENTORY_CHANGED] != LUA_NOREF )
        script->def.callbacks.on_inventory_changed = lua_cb_inventory_changed;
    if( script->handler_ref[LUA_ON_LOC_CHANGED] != LUA_NOREF )
        script->def.callbacks.on_loc_changed = lua_cb_loc_changed;
    if( script->handler_ref[LUA_ON_MAP_ANIM] != LUA_NOREF )
        script->def.callbacks.on_map_anim = lua_cb_map_anim;
    if( script->handler_ref[LUA_ON_ITEM_SEARCH] != LUA_NOREF )
        script->def.callbacks.on_item_search = lua_cb_item_search;
    if( script->handler_ref[LUA_ON_SCRIPT_PRE] != LUA_NOREF )
        script->def.callbacks.on_script_pre = lua_cb_script_pre;
    if( script->handler_ref[LUA_ON_SCRIPT_POST] != LUA_NOREF )
        script->def.callbacks.on_script_post = lua_cb_script_post;
    if( script->handler_ref[LUA_ON_COMMAND] != LUA_NOREF )
        script->def.callbacks.on_command = lua_cb_command;
    if( script->handler_ref[LUA_ON_PANEL_SHOWN] != LUA_NOREF )
        script->def.callbacks.on_panel_shown = lua_cb_panel_shown;
    return 0;
}

static bool
lua_script_build(
    struct LuaScript* script,
    char const* fallback_name,
    char const* source,
    int source_len)
{
    lua_State* L;
    char chunk[TORIRS_PLUGIN_NAME_MAX + 2];
    int parser_ref;

    assert(script && fallback_name && source && source_len > 0);
    script->table_ref = LUA_NOREF;
    script->api_ref = LUA_NOREF;
    script->draw_ref = LUA_NOREF;
    script->panel_builder_ref = LUA_NOREF;
    script->porcelain_builder_ref = LUA_NOREF;
    script->porcelain_describe_ref = LUA_NOREF;
    for( int i = 0; i < LUA_HANDLER_COUNT; i++ )
        script->handler_ref[i] = LUA_NOREF;
    script->config_count = 0;
    memset(script->config, 0, sizeof(script->config));
    script->mem_used = 0;
    script->memory_limit = lua_hard_cap(script);
    if( script->plugin_index < 0 )
        snprintf(script->name, sizeof(script->name), "%s", fallback_name);
    else if( strcmp(script->name, fallback_name) != 0 )
        return false;

    L = lua_newstate(lua_script_alloc, script, 0);
    if( !L )
    {
        TORIRS_ERR("plugin: Lua state for '%s' would not start\n", fallback_name);
        return false;
    }
    script->L = L;
    script->alive = true;
    script->modules_ref = LUA_NOREF;
    /* The budget hook finds its script here; threads copy it at creation. */
    *(struct LuaScript**)lua_getextraspace(L) = script;
    lua_open_sandbox_libs(L);
    /* Reserve all runtime closures before user code can consume its arena,
     * and create the parser closure while the state is still empty. */
    lua_build_api_table(script);
    lua_pushcfunction(L, lua_parse_definition);
    parser_ref = luaL_ref(L, LUA_REGISTRYINDEX);

    snprintf(chunk, sizeof(chunk), "@%s", fallback_name);
    script->memory_limit = lua_user_cap(script);
    lua_arm_budget(script);
    if( luaL_loadbuffer(L, source, (size_t)source_len, chunk) != LUA_OK ||
        lua_pcall(L, 0, 1, 0) != LUA_OK )
    {
        char const* error = lua_tostring(L, -1);
        TORIRS_ERR("plugin: Lua script '%s' failed to load: %s\n", fallback_name, error ? error : "?");
        lua_disarm_budget(script);
        lua_script_release(script);
        return false;
    }
    lua_disarm_budget(script);
    script->memory_limit = lua_hard_cap(script);
    if( !lua_istable(L, -1) )
    {
        TORIRS_ERR("plugin: Lua script '%s' must return a plugin table\n", fallback_name);
        lua_script_release(script);
        return false;
    }

    lua_rawgeti(L, LUA_REGISTRYINDEX, parser_ref);
    lua_insert(L, -2);
    lua_arm_budget(script);
    if( lua_pcall(L, 1, 0, 0) != LUA_OK )
    {
        char const* error = lua_tostring(L, -1);
        TORIRS_ERR("plugin: Lua script '%s' has an invalid V2 definition: %s\n",
            fallback_name, error ? error : "?");
        lua_disarm_budget(script);
        lua_script_release(script);
        return false;
    }
    lua_disarm_budget(script);
    luaL_unref(L, LUA_REGISTRYINDEX, parser_ref);
    return true;

}

static void
lua_script_reload(struct ToriRS_PluginHost* host, int plugin_index, void* userdata)
{
    struct LuaScript* script = userdata;
    char stable_name[TORIRS_PLUGIN_NAME_MAX];
    assert(script && host == script->host && plugin_index == script->plugin_index);
    (void)host;
    (void)plugin_index;
    snprintf(stable_name, sizeof(stable_name), "%s", script->name);
    lua_script_release(script);
    if( !lua_script_build(script, stable_name, script->source, script->source_len) )
    {
        memset(script->config, 0, sizeof(script->config));
        script->config_count = 0;
        script->reload_failed = true;
        return;
    }
    script->reload_failed = false;
}

int
PluginLua_AddScript(
    struct ToriRS_PluginHost* host,
    char const* name,
    char const* source,
    int source_len,
    uint32_t flags)
{
    return PluginLua_AddScriptEx(host, name, source, source_len, flags, NULL);
}

int
PluginLua_AddScriptEx(
    struct ToriRS_PluginHost* host,
    char const* name,
    char const* source,
    int source_len,
    uint32_t flags,
    struct PluginLuaScriptOptions const* options)
{
    struct LuaScript* script;
    int index;

    assert(host);
    assert(name);
    assert(source);
    if( !name[0] || strlen(name) >= TORIRS_PLUGIN_NAME_MAX || source_len <= 0 )
    {
        TORIRS_ERR("plugin: invalid or empty Lua source refused\n");
        return -1;
    }
    if( g_script_count >= PLUGIN_LUA_MAX_SCRIPTS )
    {
        TORIRS_ERR("plugin: Lua script table full, refusing '%s'\n", name);
        return -1;
    }
    assert(!g_scripts[g_script_count]);
    g_scripts[g_script_count] = ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*g_scripts[g_script_count]));
    assert(g_scripts[g_script_count]);
    script = g_scripts[g_script_count];
    script->host = host;
    script->plugin_index = -1;
    script->def_flags = flags;
    if( options )
    {
        if( options->module_root )
        {
            assert(strlen(options->module_root) < sizeof(script->module_root));
            snprintf(script->module_root, sizeof(script->module_root), "%s", options->module_root);
        }
        if( options->step_budget > 0 )
        {
            script->step_budget = options->step_budget;
            if( script->step_budget > PLUGIN_LUA_STEP_BUDGET_MAX )
            {
                TORIRS_ERR("plugin: '%s' asked for budget=%d; the ceiling is %d\n",
                    name, options->step_budget, PLUGIN_LUA_STEP_BUDGET_MAX);
                script->step_budget = PLUGIN_LUA_STEP_BUDGET_MAX;
            }
        }
        if( options->memory_mb > 0 )
        {
            int mb = options->memory_mb;
            if( mb > PLUGIN_LUA_MEM_CAP_MAX_MB )
            {
                TORIRS_ERR("plugin: '%s' asked for memory_mb=%d; the ceiling is %d\n",
                    name, options->memory_mb, PLUGIN_LUA_MEM_CAP_MAX_MB);
                mb = PLUGIN_LUA_MEM_CAP_MAX_MB;
            }
            script->mem_cap = (size_t)mb * 1024u * 1024u;
        }
    }
    script->source = ToriMem_Alloc(ToriMem_Plugins(), (size_t)source_len);
    assert(script->source);
    memcpy(script->source, source, (size_t)source_len);
    script->source_len = source_len;
    if( !lua_script_build(script, name, source, source_len) )
    {
        ToriMem_Free(ToriMem_Plugins(), script->source);
        ToriMem_Free(ToriMem_Plugins(), script);
        g_scripts[g_script_count] = NULL;
        return -1;
    }
    index = PluginHost_Register(host, &script->def);
    if( index < 0 )
    {
        lua_script_release(script);
        ToriMem_Free(ToriMem_Plugins(), script->source);
        ToriMem_Free(ToriMem_Plugins(), script);
        g_scripts[g_script_count] = NULL;
        return -1;
    }
    script->plugin_index = index;
    PluginHost_SetReloadHandler(host, index, lua_script_reload, script);
    g_script_count++;
    lua_script_lookup_insert(g_script_count - 1);
    return index;
}

int
PluginLua_KeyCodeFromName(char const* name)
{
    static struct { char const* name; int code; } const KEYS[] = {
        {"shift",TORIRS_KEY_SHIFT},{"ctrl",TORIRS_KEY_CTRL},
        {"space",TORIRS_KEY_SPACE},{"tab",TORIRS_KEY_TAB},
        {"escape",TORIRS_KEY_ESCAPE},
    };
    assert(name);
    for( size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++ )
        if( strcmp(KEYS[i].name, name) == 0 ) return KEYS[i].code;
    return -1;
}

#if defined(TORIRS_PLUGIN_LUA_TESTING)
bool
PluginLua_TestReplaceSource(int plugin_index, char const* source, int source_len)
{
    if( source_len <= 0 ) return false;
    assert(source);
    for( int i = 0; i < g_script_count; i++ )
    {
        struct LuaScript* script = g_scripts[i];
        if( script->plugin_index != plugin_index ) continue;
        char* replacement = ToriMem_Realloc(ToriMem_Plugins(), script->source, (size_t)source_len);
        memcpy(replacement, source, (size_t)source_len);
        script->source = replacement;
        script->source_len = source_len;
        return true;
    }
    return false;
}
#endif

void
PluginLua_Shutdown(void)
{
    for( int i = 0; i < g_script_count; i++ )
    {
        lua_script_release(g_scripts[i]);
        ToriMem_Free(ToriMem_Plugins(), g_scripts[i]->source);
        g_scripts[i]->source = NULL;
        g_scripts[i]->source_len = 0;
        ToriMem_Free(ToriMem_Plugins(), g_scripts[i]->modules);
        g_scripts[i]->modules = NULL;
        ToriMem_Free(ToriMem_Plugins(), g_scripts[i]);
        g_scripts[i] = NULL;
    }
    g_script_count = 0;
    memset(g_script_lookup, 0, sizeof(g_script_lookup));
}

static void
lua_runtime_stop(struct ToriRS_Api* api, void* state)
{
    (void)api;
    (void)state;
    PluginLua_Shutdown();
}

struct ToriRS_PluginDef const TORIRS_PLUGIN_LUA = {
    .struct_size = sizeof(struct ToriRS_PluginDef),
    .id = "lua",
    .title = "Lua Scripting",
    .version = "2.0.0",
    .flags = TORIRS_PLUGIN_RUNTIME_HOST | TORIRS_PLUGIN_HIDDEN,
    .callbacks = {
        .struct_size = sizeof(struct ToriRS_PluginCallbacks),
        .on_stop = lua_runtime_stop,
    },
};
