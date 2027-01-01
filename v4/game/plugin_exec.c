/*
 * PluginExec: what a plugin asks for, or wants done.
 *
 * It fills v3's table, struct ToriRS_PluginEngine, which v3's host calls. v3's host has asked
 * already what needs no game: may this plugin do this now, are its numbers in range. An entry that
 * stays NULL is one that this client does not have, and the plugin is told so.
 */
#include "cfgstore/cfgstore.h"
#include "configs/configs.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_runtime.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/plugin_changes.h"
#include "game/rs_cs2_host.h"
#include "game/rs_game_events.h"
#include "game/rs_loot_store.h"
#include "game/rs_player_stats.h"
#include "game/sound_changes.h"
#include "interface/component_roles.h"
#include "inv/inv_manager.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/rev/revpacket.h"
#include "playerdata/inventories.h"
#include "playerdata/loot.h"
#include "playerdata/stats.h"
#include "playerdata/variables.h"
#include "plugins/plugins.h"
#include "pluginsnapshots/definition_snapshots.h"
#include "pluginsnapshots/player_snapshots.h"
#include "revision/revision.h"
#include "scripts/scripts.h"
#include "session/session.h"
#include "settings/settings.h"
#include "toridraw.h"
#include "ui/uitree_debug_overlay.h"
#include "varc/varc_manager.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

_Static_assert(
    TORIRS_PLUGIN_CHAT_TYPE_MAX == RS_CHAT_TYPE_MAX,
    "a plugin's line has a type of the chat box");
/* ---- the client ---- */

static int
get_screen(void* user)
{
    struct GameCore const* const core = user;

    if( core->starting )
        return TORIRS_SCREEN_BOOT;
    if( Session_IsInGame(core->session) )
        return TORIRS_SCREEN_GAME;
    return Session_IsLoggingIn(core->session) ? TORIRS_SCREEN_CONNECTING : TORIRS_SCREEN_TITLE;
}

static int
world_cycle(void* user)
{
    return GameWorld_GetRootMap(((struct GameCore*)user)->world)->cycle;
}

static uint64_t
frame_ms(void* user)
{
    struct GameCore const* const core = user;

    return core->config.frame_locked ? core->step_count * 20u : core->timing.began_us / 1000u;
}

static uint64_t
frame_work_us(void* user)
{
    return ((struct GameCore*)user)->timing.work_us;
}

static bool
memory_bytes(
    void* user,
    uint64_t* out)
{
    *out = ((struct GameCore*)user)->memory_used;
    return *out > 0;
}

static int
find_named_id(
    struct GameCore const* core,
    char const* kind,
    char const* name)
{
    return RevConfigRefs_Get(&core->revision->refs, kind, name);
}

static int
cache_id(
    void* core,
    char const* kind,
    char const* name)
{
    return find_named_id(core, kind, name);
}

static bool
has_packet(
    struct GameCore* core,
    int packet)
{
    struct GameProtoRevTable const* const rev = core->protocol;

    return rev && rev->packetin_wire && rev->packetin_wire(packet) >= 0;
}

/* The script that has a place for plugins, by the name of what is called there. -1: none. */
static int
script_with_callback(
    struct GameCore const* core,
    char const* name)
{
    return strcmp(name, "groundItemCaption") == 0 &&
                   find_named_id(core, "script", "ground_items_overlay") > 0
               ? find_named_id(core, "script", "ground_items_caption")
               : -1;
}

static int
has_capability(
    void* user,
    char const* name)
{
    struct GameCore* const core = user;

    if( strncmp(name, "varbit:", 7) == 0 )
        return find_named_id(core, "varbit", name + 7) >= 0;
    if( strncmp(name, "varp:", 5) == 0 )
        return find_named_id(core, "varp", name + 5) >= 0;
    if( strncmp(name, "script_callback:", 16) == 0 )
        return script_with_callback(core, name + 16) > 0;
    if( strcmp(name, "highlight_groups") == 0 )
        return find_named_id(core, "script", "highlight_hover_tile") >= 0;
    if( strcmp(name, "native_layout") == 0 )
        return find_named_id(core, "iface", "toplevel_fixed") >= 0 &&
               find_named_id(core, "iface", "settings_side") >= 0;
    if( strcmp(name, "native_orbs") == 0 )
        return Interface_FindRegion(core->interface, "orb_run") >= 0;
    if( strcmp(name, "tab_select") == 0 )
        return find_named_id(core, "script", "sidebar_switch") > 0;
    if( strcmp(name, "server_tick.fenced") == 0 )
        return has_packet(core, PKT_NAME_SERVER_TICK_END);
    if( strcmp(name, "if_settab") == 0 )
        return has_packet(core, PKT_NAME_IF_SETTAB);
    if( strcmp(name, "touch") == 0 )
        return core->features.has_touch;
    if( strcmp(name, "input.screen_keyboard") == 0 )
        return core->features.has_screen_keyboard;
    /* What every cache and every machine of this client has. */
    return strcmp(name, "widgets.geometry") == 0 || strcmp(name, "scripts.callbacks") == 0 ||
           strcmp(name, "cs2_scripts") == 0 || strcmp(name, "server_tick") == 0 ||
           strcmp(name, "item_bonuses") == 0;
}

static int
get_lane_info(
    void* user,
    struct ToriRS_LaneInfo* out)
{
    struct RSCache const* const cache = &((struct GameCore*)user)->revision->cache;

    if( !RSCache_ProfileIsIdentified(cache) )
        return 0;
    *out = (struct ToriRS_LaneInfo){
        .game = cache->game == RSCACHE_GAME_OLDSCHOOL ? TORIRS_GAME_OLDSCHOOL
                : cache->game == RSCACHE_GAME_RS2     ? TORIRS_GAME_RS2
                                                      : TORIRS_GAME_UNKNOWN,
        .epoch = cache->epoch == RSCACHE_EPOCH_DAT2   ? TORIRS_CACHE_EPOCH_DAT2
                 : cache->epoch == RSCACHE_EPOCH_DAT1 ? TORIRS_CACHE_EPOCH_DAT1
                                                      : TORIRS_CACHE_EPOCH_UNKNOWN,
        .revision = cache->revision,
    };
    return 1;
}

static int
key_held(
    void* user,
    int key)
{
    return key >= 0 && key < TORIRSK_COUNT &&
           Device_IsKeyHeld(&((struct GameCore*)user)->device, (enum LibToriRS_KeyCode)key);
}

static int
mouse_pos(
    void* user,
    int* out_x,
    int* out_y)
{
    struct Device const* const device = &((struct GameCore*)user)->device;

    if( !Device_HasPointer(device) )
        return 0;
    *out_x = device->input->curr.mouse_x;
    *out_y = device->input->curr.mouse_y;
    return 1;
}

/* The on-screen keyboard is to come up, whatever has the letters. */
static void
request_text_input(
    void* user,
    int on)
{
    TextInputGate_SetPluginRequest(&((struct GameCore*)user)->phone.keyboard, on);
}

/* ---- varps, varcs, stats, inventories ---- */

static int
get_varp(
    void* user,
    int id)
{
    return PlayerData_GetVarp(((struct GameCore*)user)->player_data, id);
}

static int
get_varbit(
    void* user,
    int id)
{
    return PlayerData_GetVarbit(((struct GameCore*)user)->player_data, id);
}

/* v3's host reads all of them once in a server tick, if a plugin that is on listens for them. */
static int
varp_values(
    void* user,
    int32_t const** out)
{
    struct VarPManager const* const varps =
        PlayerData_GetVarps(((struct GameCore*)user)->player_data);

    *out = varps->var;
    return varps->var ? varps->varp_count : 0;
}

/* A script's write: the server has not confirmed it. */
static int
set_varbit(
    void* user,
    int id,
    int value)
{
    struct GameCore* const core = user;

    if( PlayerData_FindVarpOfVarbit(core->player_data, id) < 0 )
        return 0;
    RS_CS2Host_ScriptWriteVarbit(core->cs2, id, value);
    GameCore_HandleVarpChanges(core);
    return 1;
}

static int
varc_int(
    void* user,
    int id)
{
    return PlayerData_GetVarc(((struct GameCore*)user)->player_data, id);
}

static char const*
varc_str(
    void* user,
    int id)
{
    return PlayerData_GetVarcText(((struct GameCore*)user)->player_data, id);
}

static void
set_varc_int(
    void* user,
    int id,
    int value)
{
    PlayerData_SetVarc(((struct GameCore*)user)->player_data, id, value);
}

static void
set_varc_str(
    void* user,
    int id,
    char const* value)
{
    PlayerData_SetVarcText(((struct GameCore*)user)->player_data, id, value);
}

static int
get_stat(
    void* user,
    int skill,
    int* out_now,
    int* out_base)
{
    return PluginSnapshots_ReadSkillLevels(
        PlayerData_GetStats(((struct GameCore*)user)->player_data), skill, out_now, out_base);
}

static int
stat_xp(
    void* user,
    int skill,
    int* out_xp,
    int* out_level_xp,
    int* out_next_xp)
{
    return PluginSnapshots_ReadSkillXp(
        PlayerData_GetStats(((struct GameCore*)user)->player_data),
        skill,
        out_xp,
        out_level_xp,
        out_next_xp);
}

static char const*
skill_name(
    void* user,
    int skill)
{
    (void)user;
    return RS_GameEvent_SkillName(skill);
}

static int
run_energy(void* user)
{
    return PlayerData_GetStats(((struct GameCore*)user)->player_data)->run_energy;
}

static int
get_run_weight(void* user)
{
    return PlayerData_GetStats(((struct GameCore*)user)->player_data)->run_weight;
}

static int
container_size(
    void* user,
    int id)
{
    return PluginSnapshots_CountContainerSlots(
        PlayerData_GetInventories(((struct GameCore*)user)->player_data), id);
}

static int
container_slot(
    void* user,
    int id,
    int slot,
    int* out_obj,
    int* out_count)
{
    return PluginSnapshots_ReadContainerSlot(
        PlayerData_GetInventories(((struct GameCore*)user)->player_data),
        id,
        slot,
        out_obj,
        out_count);
}

static int
inv_slot(
    void* core,
    int inventory,
    int slot,
    int* out_obj,
    int* out_count)
{
    return container_slot(
        core, PluginSnapshots_GetContainerId(inventory), slot, out_obj, out_count);
}

/* v3's: of one that the server has not sent, too. */
static int
inv_size(
    void* user,
    int inventory)
{
    int const id = PluginSnapshots_GetContainerId(inventory);

    return id == INV_MANAGER_CONTAINER_NONE
               ? 0
               : PlayerData_CountInventorySlots(((struct GameCore*)user)->player_data, id);
}

/* ---- the kills that are written down ---- */

/* v3's iterators: the index of the last one, -1 before the first and behind the last. */
static int
loot_source_next(
    void* user,
    int iterator,
    struct ToriRS_LootSource* out)
{
    int const next = iterator < 0 ? 0 : iterator + 1;

    return PluginSnapshots_ReadLootSource(
               PlayerData_GetLoot(((struct GameCore*)user)->player_data), next, out)
               ? next
               : -1;
}

static int
loot_row_next(
    void* user,
    int source_id,
    int iterator,
    struct ToriRS_LootRow* out)
{
    int const next = iterator < 0 ? 0 : iterator + 1;

    return PluginSnapshots_ReadLootRow(
               PlayerData_GetLoot(((struct GameCore*)user)->player_data), source_id, next, out)
               ? next
               : -1;
}

static uint64_t
loot_revision(void* user)
{
    return PlayerData_GetLoot(((struct GameCore*)user)->player_data)->revision;
}

static int
loot_source_clear(
    void* user,
    int source_id)
{
    struct PlayerData* const player = ((struct GameCore*)user)->player_data;

    if( !PluginSnapshots_HasLootSource(PlayerData_GetLoot(player), source_id) )
        return 0;
    PlayerData_RemoveLootSource(player, source_id);
    return 1;
}

/* ---- types. All are in memory, so none is ever "not yet" ---- */

/* The npc or loc that a varbit or varp makes of this one now. -1: none. */
static int
find_impostor(
    struct GameCore const* core,
    int const* transforms,
    int count,
    int varbit,
    int varp)
{
    return PlayerData_ResolveTransform(
        core->player_data,
        &(struct VarpTransform){
            .ids = transforms, .count = count, .varbit = varbit, .varp = varp });
}

static int
obj_info(
    void* user,
    int obj,
    struct ToriRS_ItemInfo* out)
{
    struct Configs* const configs = ((struct GameCore*)user)->configs;

    if( obj < 0 || !Configs_HasRecord(configs, RSCACHE_DAT2_CONFIG_KIND_OBJECT, obj) )
        return 0;
    PluginSnapshots_FillItem(obj, Configs_Obj(configs, obj), out);
    return 1;
}

static int
npc_def(
    void* user,
    int id,
    struct ToriRS_NpcDef* out)
{
    struct GameCore* const core = user;
    struct ToriRS_Npctype const* type;

    if( id < 0 || !Configs_HasRecord(core->configs, RSCACHE_DAT2_CONFIG_KIND_NPC, id) )
        return TORIRS_ASSET_MISSING;
    type = Configs_Npc(core->configs, id);
    PluginSnapshots_FillNpcDefinition(
        id,
        type,
        find_impostor(
            core,
            type->transforms,
            type->transform_count,
            type->transform_varbit,
            type->transform_varp),
        out);
    return TORIRS_ASSET_READY;
}

static int
loc_def(
    void* user,
    int id,
    struct ToriRS_LocDef* out)
{
    struct GameCore* const core = user;
    struct ToriRS_Location const* type;

    if( id < 0 || !Configs_HasRecord(core->configs, RSCACHE_DAT2_CONFIG_KIND_LOCS, id) )
        return TORIRS_ASSET_MISSING;
    type = Configs_Loc(core->configs, id);
    PluginSnapshots_FillLocDefinition(
        id,
        type,
        find_impostor(
            core,
            type->transforms,
            type->transform_count,
            type->transform_varbit,
            type->transform_varp),
        out);
    return TORIRS_ASSET_READY;
}

static int
seq_def(
    void* user,
    int id,
    struct ToriRS_SeqDef* out)
{
    struct Configs* const configs = ((struct GameCore*)user)->configs;
    struct World_SeqInfo const* info;

    if( id < 0 || !Configs_HasRecord(configs, RSCACHE_DAT2_CONFIG_KIND_SEQUENCE, id) )
        return TORIRS_ASSET_MISSING;
    info = &Configs_Seq(configs, id)->info;
    if( info->frame_count <= 0 )
        return TORIRS_ASSET_MISSING;
    PluginSnapshots_FillSequenceDefinition(id, info, out);
    return TORIRS_ASSET_READY;
}

static int
enum_def(
    void* user,
    int id,
    struct ToriRS_EnumDef* out,
    struct ToriRS_EnumEntry* entries,
    int capacity)
{
    struct CfgStore const* const store = Configs_RecordStore(((struct GameCore*)user)->configs);

    if( id < 0 || (uint32_t)id >= store->enum_count )
        return TORIRS_ASSET_MISSING;
    PluginSnapshots_FillEnumDefinition(id, store, out, entries, capacity);
    return TORIRS_ASSET_READY;
}

/* ---- what the player hears and reads ---- */

static void
chat_add(
    void* user,
    int type,
    char const* sender,
    char const* text)
{
    struct GameCore* const core = user;
    char const* const who = sender[0] ? sender : NULL;

    GameCore_AddChatLine(core, type, who, who, text);
}

static void
add_game_message(
    void* core,
    char const* text)
{
    chat_add(core, RS_CHAT_TYPE_GAME, "", text);
}

static void
play_sound(
    void* core,
    int effect,
    int loops,
    int delay)
{
    GameCore_PlaySound(core, effect, loops, delay);
}

static int
world_types(void* user)
{
    return ((struct GameCore*)user)->cs2->client.world_flags;
}

static int
get_server_tick(void* user)
{
    return ((struct GameCore*)user)->server_tick_count;
}

/* ---- scripts ---- */

static int
copy_script_results(
    struct CS2VM2_Thread* thread,
    struct ToriRS_ScriptResult* out)
{
    if( thread->ints_stack_top > TORIRS_SCRIPT_RUN_INTS_MAX ||
        thread->strs_stack_top > TORIRS_SCRIPT_RUN_STRINGS_MAX )
        return TORIRS_CONTRACT_BUDGET_EXCEEDED;
    for( int i = 0; i < thread->strs_stack_top; i++ )
        if( strlen(CS2VM2_StrText(thread->strs_stack[i])) >= TORIRS_SCRIPT_RUN_STRING_LEN )
            return TORIRS_CONTRACT_BUDGET_EXCEEDED;
    out->int_count = (size_t)thread->ints_stack_top;
    for( int i = 0; i < thread->ints_stack_top; i++ )
        out->ints[i] = thread->ints_stack[i];
    out->string_count = (size_t)thread->strs_stack_top;
    for( int i = 0; i < thread->strs_stack_top; i++ )
        snprintf(
            out->strings[i], sizeof(out->strings[i]), "%s", CS2VM2_StrText(thread->strs_stack[i]));
    return TORIRS_CONTRACT_OK;
}

/* Not Scripts_RunPrepared: what it leaves on its stacks is the answer. Plugins are not told of what
 * happens in it, or one could be asked while it asks. */
static int
script_run(
    void* user,
    int id,
    struct ToriRS_ScriptArg const* args,
    int count,
    struct ToriRS_ScriptResult* out)
{
    struct GameCore* const core = user;
    struct RS_CS2Host* const host = core->cs2;
    struct CS2VM2_Script* const script = CacheProvider_ClientScriptGet(host->provider, id);
    struct CS2VM2_ThreadError error;
    struct CS2VM2* vm;
    struct CS2VM2_Thread* thread;
    int ints = 0;
    int strings = 0;
    int result = TORIRS_CONTRACT_FAILED;

    if( host->script_running || host->script_callback_running )
        return TORIRS_CONTRACT_WRONG_CONTEXT;
    if( !script )
        return TORIRS_CONTRACT_INVALID_ARGUMENT;
    for( int i = 0; i < count; i++ )
        *(args[i].is_string ? &strings : &ints) += 1;
    if( ints > script->int_argument_count || strings > script->string_argument_count )
        return TORIRS_CONTRACT_INVALID_ARGUMENT;
    GameCore_RefreshScriptInputs(core);
    host->script_running = host->script_callback_running = true;
    vm = CS2VM2_Acquire(host->vms);
    CS2VM2_BindHost(vm, host, GameCore_HandleScriptRequest);
    thread = CS2VM2_ThreadMain(vm);
    CS2VM2_ThreadSetCanvas(thread, host->viewport_w, host->viewport_h);
    CS2VM2_ThreadSetWindowMode(
        thread,
        Settings_GetWindowMode(core->settings),
        Settings_GetDefaultWindowMode(core->settings));
    CS2VM2_ThreadStart(thread, script);
    for( int i = 0; i < count; i++ )
        if( args[i].is_string )
            (void)CS2VM2_SetStringCurrentFrameLocal(
                thread, --strings, args[count - 1 - i].string_value);
    for( int i = 0; i < count; i++ )
        if( !args[i].is_string )
            (void)CS2VM2_SetIntCurrentFrameLocal(thread, --ints, args[count - 1 - i].int_value);
    CS2VM2_SetActiveAndDotComponentId(thread, -1);
    if( CS2VM2_ThreadRun(thread, &error) == CS2VM2_THREAD_DONE )
        result = copy_script_results(thread, out);
    else
        TORIRS_ERR("plugins: script %d failed\n", id);
    CS2VM2_Release(vm);
    host->script_running = host->script_callback_running = false;
    GameCore_RunScriptAftermath(core);
    return result;
}

/* v3's VM tells of a script that begins and ends only for those that were asked for. */
static bool
script_watch(
    void* user,
    int id,
    bool on)
{
    return CS2VM2_ScriptWatch(((struct GameCore*)user)->cs2->vms, id, on);
}

/* The labels of what lies on the ground are to be made anew: a plugin says something else there. */
static bool
script_invalidate(
    void* user,
    char const* callback)
{
    struct GameCore* const core = user;

    if( strcmp(callback, "groundItemCaption") != 0 ||
        find_named_id(core, "script", "ground_items_overlay") <= 0 )
        return false;
    GameCore_InvalidateGroundLabels(core);
    return true;
}

/* ---- colours ---- */

static int
hsl_from_rgb(
    void* user,
    uint32_t rgb)
{
    (void)user;
    return ToriRSChrome_Hsl16FromRgb(rgb);
}

static uint32_t
hsl_to_rgb(
    void* user,
    int hsl)
{
    (void)user;
    return (uint32_t)ToriDraw_Hsl16ToDefaultRgb((uint16_t)(hsl & 0xffff)) & 0xffffffu;
}

struct ToriRS_PluginEngine
PluginExec_Table(struct GameCore* core)
{
    struct ToriRS_PluginEngine t = {
        .user = core,
        .screen = get_screen,
        .world_cycle = world_cycle,
        .frame_ms = frame_ms,
        .frame_work_us = frame_work_us,
        .memory_bytes = memory_bytes,
        .capability = has_capability,
        .cache_id = cache_id,
        .lane = get_lane_info,
        .key_held = key_held,
        .mouse_pos = mouse_pos,
        .text_input = request_text_input,

        .varp = get_varp,
        .varbit = get_varbit,
        .varp_values = varp_values,
        .set_varbit = set_varbit,
        .varc_int = varc_int,
        .varc_str = varc_str,
        .set_varc_int = set_varc_int,
        .set_varc_str = set_varc_str,
        .stat = get_stat,
        .stat_xp = stat_xp,
        .skill_name = skill_name,
        .run_energy = run_energy,
        .weight = get_run_weight,
        .container_size = container_size,
        .container_slot = container_slot,
        .inv_slot = inv_slot,
        .inv_size = inv_size,
        .loot_source_next = loot_source_next,
        .loot_row_next = loot_row_next,
        .loot_revision = loot_revision,
        .loot_source_clear = loot_source_clear,

        .obj_info = obj_info,
        .npc_def = npc_def,
        .loc_def = loc_def,
        .seq_def = seq_def,
        .enum_def = enum_def,

        .chat_add = chat_add,
        .notify = add_game_message,
        .sound = play_sound,
        .world_types = world_types,
        .tick = get_server_tick,
        .script_run = script_run,
        .script_watch = script_watch,
        .script_invalidate = script_invalidate,
        .hsl_from_rgb = hsl_from_rgb,
        .hsl_to_rgb = hsl_to_rgb,
    };

    PluginExec_World(&t);
    PluginExec_Drawing(&t);
    PluginExec_Settings(&t);
    PluginExec_Status(&t);
    PluginExec_Objects(&t);
    PluginExec_Widgets(&t);
    PluginExec_Menu(&t);
    PluginExec_Files(&t);
    return t;
}
