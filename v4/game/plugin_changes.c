/* What plugins are told, and when they run (plugin_changes.h). */
#include "game/plugin_changes.h"

#include "configs/configs.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_runtime.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/game_host.h"
#include "game/rs_cs2_host.h"
#include "game/rs_game_events.h"
#include "game/rs_minimenu_build.h"
#include "game/rs_player_stats.h"
#include "interface/nodes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/rev/revpacket.h"
#include "playerdata/stats.h"
#include "plugin/native_script_hooks.gen.h"
#include "plugin/task_plugin_io.h"
#include "plugin/torirs_plugin_registry.h"
#include "pluginobjects/plugin_objects.h"
#include "plugins/plugins.h"
#include "pluginsnapshots/highlight_snapshots.h"
#include "pluginsnapshots/widget_snapshots.h"
#include "pluginwindow/plugin_page.h"
#include "render/panel_overlay_stage.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>
#include <string.h>

/* `all`: the player's own as well; else only those that the client's settings switch (nxt_highlight
 * and the like). None is started before the Task of the settings has ended: CreateTask_PluginBoot.
 */
static void
create_host(
    struct GameCore* core,
    bool all)
{
    struct ToriRS_PluginEngine const table = PluginExec_Table(core);

    core->plugins = Plugins_New(&table, all ? core->config.plugin_settings : NULL);
    if( all )
        PluginRegistry_RegisterAll(core->plugins->host);
    else
        PluginRegistry_RegisterBuiltins(core->plugins->host);
    GameCore_InitGameframeRoles(core);
    GameCore_ConnectPluginsToScripts(core);
}

/* ---- their window ---- */

static void
attach_plugins_to_window(struct GameCore* core)
{
    struct Plugins* const p = core->plugins;

    if( !core->plugin_page )
        return;
    p->drawn_on_panel.panel_stage =
        ToriMem_Calloc(ToriMem_Plugins(), 1, sizeof(*p->drawn_on_panel.panel_stage));
    assert(p->drawn_on_panel.panel_stage);
    PluginPage_SetPlugins(core->plugin_page, p->host, p->drawn_on_panel.panel_stage);
}

void
GameCore_UpdatePluginWindow(struct GameCore* core)
{
    if( core->plugin_page &&
        PluginPage_Update(core->plugin_page, core->device.input, core->step_count) )
        GameCore_LoadAllPlugins(core);
}

bool
GameCore_RunManagePluginsRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    if( row->action != RS_MINIMENU_ACTION_PLUGIN_PANEL )
        return false;
    if( core->plugin_page )
        PluginPage_ToggleOpen(core->plugin_page);
    return true;
}

bool
GameCore_HandlePluginWindowCommand(
    struct GameCore* core,
    int type,
    void const* payload,
    int length)
{
    if( type < PLUGIN_WINDOW_RESIZED || type >= PLUGIN_WINDOW_COMMANDS_END )
        return false;
    if( core->plugin_page ) /* what was recorded in a window is played without one */
        PluginPage_HandleCommand(core->plugin_page, type, payload, length);
    return true;
}

struct PluginWindowContent const*
GameCore_GetPluginWindowContent(struct GameCore* core)
{
    struct PluginWindowSprite* picture;

    assert(core);
    if( !core->plugin_page )
        return NULL;
    while( (picture = PluginPage_NextMissingSprite(core->plugin_page)) )
        if( !GameCore_GetPluginSpritePixels(
                core, picture->id, &picture->argb, &picture->width, &picture->height) )
            picture->argb = NULL;
    return PluginPage_GetContent(core->plugin_page);
}

/* ---- */

void
GameCore_LoadBuiltInPlugins(struct GameCore* core)
{
    if( core->plugins || core->starting || core->config.plugins == GAME_PLUGINS_NONE )
        return;
    create_host(core, false);
    PluginHost_Start(core->plugins->host); /* nothing of theirs is in a file */
}

void
GameCore_InitPlugins(struct GameCore* core)
{
    struct GameConfig const* const config = &core->config;

    assert(core);
    assert(!core->starting);
    core->cannon_varp = RevConfigRefs_Get(&core->revision->refs, "varp", "varp3551_cannon_coord");
    core->raid_group = RevConfigRefs_Get(&core->revision->refs, "iface", "raids_overlay");
    /* The player's are only made if one of them is on. */
    if( config->plugins == GAME_PLUGINS_ALL &&
        (config->has_plugin_manifest ||
         (config->plugin_settings_text && Plugins_HasSavedSettings(config->plugin_settings_text))) )
        GameCore_LoadAllPlugins(core);
}

static void
post_settings_save(struct GameCore* core)
{
    Strand_PostTask(
        core->save_strand, CreateTask_PluginSave(core->plugins->host, core->plugins->settings));
}

/* What was set in the last seconds and is not written. */
static bool
has_unsaved_settings(struct Plugins const* p)
{
    return p && p->settings[0] && (PluginHost_ConfigDirty(p->host) || p->save.dirty_cycle > 0);
}

void
GameCore_SavePendingPluginSettings(struct GameCore* core)
{
    if( has_unsaved_settings(core->plugins) )
        post_settings_save(core);
}

void
GameCore_FreePlugins(struct GameCore* core)
{
    if( !core->plugins )
        return;
    if( core->plugins->drawn_on_panel.panel_stage )
        PluginPage_SetPlugins(core->plugin_page, NULL, NULL);
    /* Each plugin stops first, and removes its objects from the world. */
    Plugins_Free(core->plugins);
    core->plugins = NULL;
    HighlightSnapshots_Clear(&core->highlights);
    PluginObjects_Free(core->plugin_objects);
    core->plugin_objects = NULL;
}

void
GameCore_LoadAllPlugins(struct GameCore* core)
{
    /* The client's own four are among them, and those keep no settings. */
    assert(!has_unsaved_settings(core->plugins));
    GameCore_FreePlugins(core);
    create_host(core, true);
    attach_plugins_to_window(core);
    /* It ends by starting those that are on. Not on the main strand, for it waits; like the rest of
     * the startup. */
    Strand_PostTask(
        core->startup_strand,
        CreateTask_PluginBoot(
            core->plugins->host, PluginManifest_Path(), core->config.plugin_settings));
}

void
GameCore_BeginPluginsFrame(struct GameCore* core)
{
    if( core->plugins && PluginHost_Started(core->plugins->host) )
        PluginHost_FrameStart(
            core->plugins->host,
            core->config.frame_locked ? core->step_count * 20u : core->timing.began_us / 1000u,
            core->timing.frames);
}

void
GameCore_StepPlugins(struct GameCore* core)
{
    if( !core->plugins || !PluginHost_Started(core->plugins->host) )
        return;
    PluginHost_LogicTick(core->plugins->host, (int)core->step_count);
    if( Plugins_TakeSaveDue(core->plugins, core->step_count) )
        post_settings_save(core);
}

/* ---- the player ---- */

void
GameCore_NotifyPluginsTick(struct GameCore* core)
{
    GameCore_LoadPluginForHighlights(core);
    if( core->plugins )
        PluginHost_ServerTick(core->plugins->host, GameWorld_GetRootMap(core->world)->cycle);
}

static void
send_game_event(
    struct GameCore* core,
    struct RS_GameEvent const* event)
{
    PluginHost_GameEvent(
        core->plugins->host,
        RS_GameEvent_KindName(event->kind),
        event->subject,
        event->value,
        event->text);
}

/* By the level that his experience makes: a potion is no advance. */
void
GameCore_NotifyPluginsStatChanged(
    struct GameCore* core,
    int stat)
{
    int const level = PlayerData_GetStats(core->player_data)->base_level[stat];
    struct RS_GameEvent event;

    if( !core->plugins )
        return;
    if( RS_GameEvent_FromStat(
            stat, PlayerData_TakePreviousLevel(core->player_data, stat), level, &event) )
        send_game_event(core, &event);
}

void
GameCore_NotifyPluginsInventoryChanged(
    struct GameCore* core,
    int inv)
{
    if( core->plugins )
        PluginHost_InventoryChanged(core->plugins->host, inv);
}

/* ---- what is said and written ---- */

void
GameCore_NotifyPluginsChatLine(
    struct GameCore* core,
    int type,
    char const* sender,
    char const* text)
{
    struct RS_GameEvent event;

    if( !core->plugins )
        return;
    PluginHost_ChatMessage(core->plugins->host, type, sender, text ? text : "");
    if( type == RS_CHAT_TYPE_GAME && text &&
        RS_GameEvent_FromText(RS_GAME_EVENT_SRC_CHAT, text, &event) )
        send_game_event(core, &event);
}

void
GameCore_NotifyPluginsChatMessage(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    switch( packet->packet_type )
    {
    case PKT_NAME_MESSAGE_GAME:
        GameCore_NotifyPluginsChatLine(
            core,
            packet->_message_game.type,
            packet->_message_game.name,
            packet->_message_game.text);
        break;
    case PKT_NAME_MESSAGE_PRIVATE:
        GameCore_NotifyPluginsChatLine(
            core,
            RS_Chat_CrownIsStaff(packet->_message_private.staff_mod) ? RS_CHAT_TYPE_PRIVATE_FROM_MOD
                                                                     : RS_CHAT_TYPE_PRIVATE_FROM,
            packet->_message_private.sender,
            packet->_message_private.text);
        break;
    case PKT_NAME_MESSAGE_PRIVATE_ECHO:
        GameCore_NotifyPluginsChatLine(
            core,
            RS_CHAT_TYPE_PRIVATE_TO,
            packet->_message_private_echo.recipient,
            packet->_message_private_echo.text);
        break;
    default:
        assert(packet->packet_type == PKT_NAME_MESSAGE_FRIENDCHANNEL);
        GameCore_NotifyPluginsChatLine(
            core,
            RS_CHAT_TYPE_FRIENDS_CHAT,
            packet->_message_friendchannel.sender,
            packet->_message_friendchannel.text);
        break;
    }
}

void
GameCore_NotifyPluginsTextChanged(
    struct GameCore* core,
    char const* text)
{
    struct RS_GameEvent event;

    if( core->plugins && text && RS_GameEvent_FromText(RS_GAME_EVENT_SRC_INTERFACE, text, &event) )
        send_game_event(core, &event);
}

void
GameCore_NotifyPluginsInterfaceChanged(
    struct GameCore* core,
    int group,
    bool open)
{
    if( open && group == core->raid_group )
        GameCore_LoadBuiltInPlugins(core); /* what its helper shows */
    if( core->plugins && group > 0 )
        PluginHost_InterfaceChanged(core->plugins->host, group, open);
}

/* ---- the world ---- */

void
GameCore_NotifyPluginsNpcSpawned(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc)
{
    struct ToriRS_NpcSnapshot snapshot;

    if( !core->plugins )
        return;
    GameCore_FillPluginNpc(core, npc, &snapshot);
    PluginHost_NpcSpawn(core->plugins->host, &snapshot);
}

void
GameCore_NotifyPluginsNpcAdded(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc)
{
    struct ToriRS_NpcSnapshot snapshot;

    if( !core->plugins )
        return;
    GameCore_FillPluginNpc(core, npc, &snapshot);
    PluginHost_NpcRetype(core->plugins->host, &snapshot);
}

void
GameCore_NotifyPluginsNpcRemoved(
    struct GameCore* core,
    struct WorldEntity_NPC const* npc)
{
    struct ToriRS_NpcSnapshot snapshot;

    if( !core->plugins )
        return;
    GameCore_FillPluginNpc(core, npc, &snapshot);
    PluginHost_NpcDespawn(core->plugins->host, &snapshot);
}

void
GameCore_NotifyPluginsMapChanged(struct GameCore* core)
{
    struct World const* const root = GameWorld_GetRootMap(core->world);

    HighlightSnapshots_NoteLocChange(&core->highlights);
    if( !core->plugins )
        return;
    PluginHost_WorldLoaded(core->plugins->host, root->_base_tile_x, root->_base_tile_z);
}

void
GameCore_NotifyPluginsLocChanged(
    struct GameCore* core,
    int x,
    int z,
    int level,
    struct PluginLoc old,
    struct PluginLoc now)
{
    struct World const* const root = GameWorld_GetRootMap(core->world);

    HighlightSnapshots_NoteLocChange(&core->highlights);
    if( !core->plugins )
        return;
    PluginHost_LocChanged(
        core->plugins->host,
        &(struct ToriRS_LocChangedEvent){
            .tile_x = root->_base_tile_x + x,
            .tile_z = root->_base_tile_z + z,
            .level = level,
            .shape = now.shape,
            .angle = now.angle,
            .loc_id = now.loc,
            .old_loc_id = old.loc,
            .old_shape = old.loc >= 0 ? old.shape : -1,
            .old_angle = old.loc >= 0 ? old.angle : 0,
        });
}

void
GameCore_NotifyPluginsLocAnimated(
    struct GameCore* core,
    struct ToriRS_LocAnimSnapshot const* anim)
{
    if( core->plugins )
        Plugins_AddLocAnim(core->plugins, anim);
}

void
GameCore_NotifyPluginsSpotanimPlayed(
    struct GameCore* core,
    struct ToriRS_MapAnimEvent const* graphic)
{
    if( core->plugins )
        PluginHost_MapAnim(core->plugins->host, graphic);
}

/* The ten that nxt_bird_nest knows are all that have this name. */
static bool
is_bird_nest(
    struct GameCore* core,
    int obj)
{
    struct ToriRS_Objtype const* const type = Configs_Obj(core->configs, obj);

    return type && strcmp(type->name, "Bird nest") == 0;
}

void
GameCore_NotifyPluginsItemChanged(
    struct GameCore* core,
    struct WorldEntity_ObjStack const* item,
    enum PluginItemChange change)
{
    struct ToriRS_GroundItemSnapshot snapshot;

    if( !core->plugins && change == PLUGIN_ITEM_ADDED && is_bird_nest(core, item->obj_id) )
        GameCore_LoadBuiltInPlugins(core);
    if( !core->plugins )
        return;
    GameCore_FillPluginGroundItem(core, item, &snapshot);
    if( change == PLUGIN_ITEM_ADDED )
        PluginHost_ObjSpawn(core->plugins->host, &snapshot);
    else if( change == PLUGIN_ITEM_COUNT_CHANGED )
        PluginHost_ObjCount(core->plugins->host, &snapshot);
    else
        PluginHost_ObjDespawn(core->plugins->host, &snapshot);
}

void
GameCore_SnapshotItemsForPlugins(struct GameCore* core)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct WorldEntity_ObjStack const* item;
    int count = 0;
    struct Plugins* const p = core->plugins;

    if( !p )
        return;
    ToriMem_Free(ToriMem_Plugins(), p->ground_items);
    p->ground_items = NULL;
    p->ground_item_count = 0;
    for( int at = -1; GameWorld_NextItem(map, &at); )
        count++;
    if( count == 0 )
        return;
    p->ground_items = ToriMem_Alloc(ToriMem_Plugins(), (size_t)count * sizeof(*p->ground_items));
    assert(p->ground_items);
    for( int at = -1; (item = GameWorld_NextItem(map, &at)); )
        GameCore_FillPluginGroundItem(core, item, &p->ground_items[p->ground_item_count++]);
}

void
GameCore_NotifyPluginsItemsRemoved(struct GameCore* core)
{
    struct Plugins* const p = core->plugins;
    int view;

    for( int i = 0; p && i < p->ground_item_count; i++ )
        if( !GameWorld_FindItemByEntityId(core->world, p->ground_items[i].element_id, &view) )
            PluginHost_ObjDespawn(p->host, &p->ground_items[i]);
}

/* ---- keys and commands ---- */

bool
GameCore_IsTypingToPlugins(struct GameCore const* core)
{
    return core->plugin_page && PluginPage_HasFocus(core->plugin_page);
}

bool
GameCore_SendKeysToPlugins(struct GameCore* core)
{
    struct LibToriRS_Input* const input = core->device.input;
    bool taken = GameCore_IsTypingToPlugins(core);

    if( !core->plugins || taken )
        return taken;
    for( int key = 0; key < TORIRSK_COUNT; key++ )
        if( LibToriRS_Input_IsKeyDown(input, (enum LibToriRS_KeyCode)key) )
            taken |= PluginHost_Key(core->plugins->host, key, 0, true) != 0;
        else if( LibToriRS_Input_IsKeyUp(input, (enum LibToriRS_KeyCode)key) )
            taken |= PluginHost_Key(core->plugins->host, key, 0, false) != 0;
    return taken;
}

bool
GameCore_SendCommandToPlugins(
    struct GameCore* core,
    char const* text)
{
    return core->plugins && PluginHost_Command(core->plugins->host, text) != 0;
}

/* ---- scripts: a plugin may look at one, and change what it is about to do ----
 * v3's VM calls these. What they are given lies on the stacks of the script. */

struct ScriptView
{
    struct CS2VM2_Thread* thread;
    int ints;
    int strings;
};

static int32_t
stack_int(
    void* view,
    size_t i)
{
    struct CS2VM2_Thread const* const t = ((struct ScriptView*)view)->thread;

    return t->ints_stack[t->ints_stack_top - 1 - (int)i];
}

static void
set_stack_int(
    void* view,
    size_t i,
    int32_t value)
{
    struct CS2VM2_Thread* const t = ((struct ScriptView*)view)->thread;

    t->ints_stack[t->ints_stack_top - 1 - (int)i] = value;
}

static char const*
stack_string(
    void* view,
    size_t i)
{
    struct CS2VM2_Thread* const t = ((struct ScriptView*)view)->thread;

    return CS2VM2_StrText(t->strs_stack[t->strs_stack_top - 1 - (int)i]);
}

static bool
set_stack_string(
    void* view,
    size_t i,
    char const* value)
{
    struct CS2VM2_Thread* const t = ((struct ScriptView*)view)->thread;
    struct CS2VM2_Str* const copy = CS2VM2_StrDup(t, value);

    assert(copy);
    t->strs_stack[t->strs_stack_top - 1 - (int)i] = copy;
    return true;
}

static int32_t
local_int(
    void* view,
    size_t i)
{
    struct ScriptView const* const v = view;

    return CS2VM2_GetIntCurrentFrameLocal(v->thread, v->ints - 1 - (int)i);
}

static void
set_local_int(
    void* view,
    size_t i,
    int32_t value)
{
    struct ScriptView const* const v = view;

    (void)CS2VM2_SetIntCurrentFrameLocal(v->thread, v->ints - 1 - (int)i, value);
}

static char const*
local_string(
    void* view,
    size_t i)
{
    struct ScriptView const* const v = view;

    return CS2VM2_StrText(CS2VM2_GetStringCurrentFrameLocal(v->thread, v->strings - 1 - (int)i));
}

static bool
set_local_string(
    void* view,
    size_t i,
    char const* value)
{
    struct ScriptView const* const v = view;

    return CS2VM2_SetStringCurrentFrameLocal(v->thread, v->strings - 1 - (int)i, value) ==
           CS2VM_EXECNO_OK;
}

static uint64_t
make_low_mask(int count)
{
    return count >= 64 ? UINT64_MAX : (UINT64_C(1) << count) - 1;
}

/* One that a plugin watches begins or ends. A script that runs by itself has its arguments in its
 * locals; one that another calls still has them on the stack. */
static void
handle_script_hook(
    void* user,
    struct CS2VM2_Thread* thread,
    int script,
    enum CS2VM2_ScriptHookPhase phase,
    int called,
    int ints,
    int strings)
{
    struct GameCore* const core = user;
    struct RS_CS2Host* const host = core->cs2;
    bool const locals = phase == CS2VM2_SCRIPT_HOOK_PRE && !called;
    bool const was = host->script_callback_running;
    struct ScriptView view;
    struct PluginScriptStack stack;

    if( !locals && ints > thread->ints_stack_top )
        ints = thread->ints_stack_top;
    if( !locals && strings > thread->strs_stack_top )
        strings = thread->strs_stack_top;
    view = (struct ScriptView){ thread, ints, strings };
    stack = (struct PluginScriptStack){
        .user = &view,
        .int_count = (size_t)ints,
        .string_count = (size_t)strings,
        .writable_ints = make_low_mask(ints),
        .writable_strings = make_low_mask(strings),
        .get_int = locals ? local_int : stack_int,
        .set_int = locals ? set_local_int : set_stack_int,
        .get_string = locals ? local_string : stack_string,
        .set_string = locals ? set_local_string : set_stack_string,
    };
    if( !called && thread->active_component_id >= 0 )
        stack.widget = PluginSnapshots_MakeWidgetRef(
            core->interface, Interface_FindNode(core->interface, thread->active_component_id));
    host->script_callback_running = true;
    PluginHost_ScriptHook(
        core->plugins->host, phase == CS2VM2_SCRIPT_HOOK_POST, script, called != 0, &stack);
    host->script_callback_running = was;
}

/* Our cache has one place of its own for plugins: what a label of an item on the ground says. */
static void
handle_script_callback(
    void* user,
    struct CS2VM2_Thread* thread,
    char const* name)
{
    struct GameCore* const core = user;
    struct CS2VM2_Script const* const script =
        thread->frame_sp > 0 ? CS2VM_FRAME(thread)->script : NULL;
    struct ScriptView view = { thread, TORIRS_GROUND_CAPTION_INTS, 1 };
    struct PluginScriptStack stack = {
        .user = &view,
        .int_count = TORIRS_GROUND_CAPTION_INTS,
        .string_count = 1,
        .writable_ints = TORIRS_GROUND_CAPTION_WRITE_INTS,
        .writable_strings = 1,
        .get_int = stack_int,
        .set_int = set_stack_int,
        .get_string = stack_string,
        .set_string = set_stack_string,
    };

    if( !script || strcmp(name, "groundItemCaption") != 0 )
        return;
    if( script->script_id != TORIRS_GROUND_CAPTION_SCRIPT ||
        thread->ints_stack_top < TORIRS_GROUND_CAPTION_INTS || thread->strs_stack_top < 1 )
    {
        TORIRS_ERR("plugins: script %d is no label of an item\n", script->script_id);
        return;
    }
    stack.widget = PluginSnapshots_MakeWidgetRef(
        core->interface, Interface_FindNode(core->interface, thread->active_component_id));
    PluginHost_ScriptCallback(core->plugins->host, name, script->script_id, &stack);
}

static int
search_items(
    void* core,
    char const* words,
    bool tradeable,
    int* out,
    int most)
{
    return PluginHost_ItemSearch(
        ((struct GameCore*)core)->plugins->host, words, tradeable, out, most);
}

void
GameCore_ConnectPluginsToScripts(struct GameCore* core)
{
    struct RS_CS2Host* const host = core->cs2;

    host->vms->script_hook = handle_script_hook;
    host->vms->script_hook_user = core;
    host->script_callback = handle_script_callback;
    host->script_callback_user = core;
    host->item_search = search_items;
    host->item_search_user = core;
}
