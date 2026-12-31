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
#include "game/sound_changes.h"
#include "interface/component_roles.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/rev/revpacket.h"
#include "plugins/plugins.h"
#include "revision/revision.h"
#include "scripts/scripts.h"
#include "session/session.h"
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
_Static_assert(
    TORIRS_DEF_ACTIONS == TORIRS_MENU_ACTION_SLOTS,
    "a type's options");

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

/* The equipment's numbers are params of the item's type. */
static bool
fill_bonuses(
    struct ToriRS_Objtype const* type,
    struct ToriRS_ItemInfo* out)
{
    bool found = false;

    for( int i = 0; i < type->param_count; i++ )
    {
        struct ToriRS_Param const* const param = &type->params[i];

        if( param->string_value )
            continue;
        if( param->key >= 0 && param->key < TORIRS_EQUIPMENT_BONUS_COUNT )
            out->bonus[param->key] = param->int_value;
        else if( param->key == 14 )
            out->attack_rate = param->int_value;
        else if( param->key == 12 || param->key == 189 )
            out->ranged_strength += param->int_value;
        else
            continue;
        found = true;
    }
    return found;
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
    return VarPManager_GetVarp(&((struct GameCore*)user)->varps, id);
}

static int
get_varbit(
    void* user,
    int id)
{
    return VarPManager_GetVarbit(&((struct GameCore*)user)->varps, id);
}

/* v3's host reads all of them once in a server tick, if a plugin that is on listens for them. */
static int
varp_values(
    void* user,
    int32_t const** out)
{
    struct VarPManager const* const varps = &((struct GameCore*)user)->varps;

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

    if( VarPManager_VarbitBaseVar(&core->varps, id) < 0 )
        return 0;
    RS_CS2Host_ScriptWriteVarbit(core->cs2, id, value);
    return 1;
}

static struct VarCManager*
get_varcs(struct GameCore* core)
{
    return core->cs2->varcs;
}

static int
varc_int(
    void* core,
    int id)
{
    return VarCManager_GetInt(get_varcs(core), id);
}

static char const*
varc_str(
    void* core,
    int id)
{
    return VarCManager_GetString(get_varcs(core), id);
}

static void
set_varc_int(
    void* core,
    int id,
    int value)
{
    VarCManager_SetInt(get_varcs(core), id, value);
}

static void
set_varc_str(
    void* core,
    int id,
    char const* value)
{
    VarCManager_SetString(get_varcs(core), id, value);
}

static int
get_stat(
    void* user,
    int skill,
    int* out_now,
    int* out_base)
{
    struct RS_PlayerStats const* const stats = &((struct GameCore*)user)->stats;

    if( skill < 0 || skill >= RS_PLAYER_STATS_SKILL_COUNT )
        return 0;
    if( out_now )
        *out_now = stats->current_level[skill];
    if( out_base )
        *out_base = stats->base_level[skill];
    return 1;
}

/* Before the server has said it there is no answer: those of a new account are no reading. */
static int
stat_xp(
    void* user,
    int skill,
    int* out_xp,
    int* out_level_xp,
    int* out_next_xp)
{
    struct RS_PlayerStats const* const stats = &((struct GameCore*)user)->stats;
    int level;

    if( skill < 0 || skill >= RS_PLAYER_STATS_SKILL_COUNT || stats->last_seen_level[skill] == 0 )
        return 0;
    level = stats->base_level[skill] < 1 ? 1 : stats->base_level[skill];
    if( out_xp )
        *out_xp = stats->xp[skill];
    if( out_level_xp )
        *out_level_xp = level >= 2 ? stats->level_xp[level - 2] : 0;
    if( out_next_xp )
        *out_next_xp = level < RS_PLAYER_STATS_LEVEL_MAX ? stats->level_xp[level - 1] : 0;
    return 1;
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
    return ((struct GameCore*)user)->stats.run_energy;
}

static int
get_run_weight(void* user)
{
    return ((struct GameCore*)user)->stats.run_weight;
}

static int
container_size(
    void* user,
    int id)
{
    struct InvManager* const invs = &((struct GameCore*)user)->invs;

    return id >= 0 && InvManager_FindContainer(invs, id) ? InvManager_Size(invs, id) : 0;
}

static int
container_slot(
    void* user,
    int id,
    int slot,
    int* out_obj,
    int* out_count)
{
    struct InvManager* const invs = &((struct GameCore*)user)->invs;

    if( slot < 0 || slot >= container_size(user, id) )
        return 0;
    if( out_obj )
        *out_obj = InvManager_GetObj(invs, id, slot);
    if( out_count )
        *out_count = InvManager_GetNum(invs, id, slot);
    return 1;
}

static int
get_container_id(int inventory)
{
    return inventory == TORIRS_INVENTORY_BACKPACK ? INV_MANAGER_CONTAINER_BACKPACK
           : inventory == TORIRS_INVENTORY_WORN   ? INV_MANAGER_CONTAINER_WORN
           : inventory == TORIRS_INVENTORY_BANK   ? INV_MANAGER_CONTAINER_BANK
                                                  : INV_MANAGER_CONTAINER_NONE;
}

static int
inv_slot(
    void* core,
    int inventory,
    int slot,
    int* out_obj,
    int* out_count)
{
    return container_slot(core, get_container_id(inventory), slot, out_obj, out_count);
}

/* v3's: of one that the server has not sent, too. */
static int
inv_size(
    void* user,
    int inventory)
{
    int const id = get_container_id(inventory);

    return id == INV_MANAGER_CONTAINER_NONE ? 0
                                            : InvManager_Size(&((struct GameCore*)user)->invs, id);
}

/* ---- the kills that are written down ---- */

static int
loot_source_next(
    void* user,
    int iterator,
    struct ToriRS_LootSource* out)
{
    struct LootStore const* const loot = &((struct GameCore*)user)->loot;
    int const at = iterator < 0 ? 0 : iterator + 1;

    if( at >= loot->source_count )
        return -1;
    *out = (struct ToriRS_LootSource){
        .id = loot->sources[at].id,
        .row_count = loot->sources[at].row_count,
        .kill_count = loot->sources[at].kill_count,
    };
    snprintf(
        out->name, sizeof(out->name), "%s", loot->sources[at].name ? loot->sources[at].name : "");
    return at;
}

static struct LootSource const*
loot_source(
    struct GameCore const* core,
    int id)
{
    for( int i = 0; i < core->loot.source_count; i++ )
        if( core->loot.sources[i].id == id )
            return &core->loot.sources[i];
    return NULL;
}

static int
loot_row_next(
    void* user,
    int source_id,
    int iterator,
    struct ToriRS_LootRow* out)
{
    struct LootSource const* const source = loot_source(user, source_id);
    int const at = iterator < 0 ? 0 : iterator + 1;

    if( !source || at >= source->row_count )
        return -1;
    *out = (struct ToriRS_LootRow){
        .obj_id = source->rows[at].obj_id,
        .quantity = source->rows[at].qty,
        .value = source->rows[at].value,
    };
    return at;
}

static uint64_t
loot_revision(void* user)
{
    return ((struct GameCore*)user)->loot.revision;
}

static int
loot_source_clear(
    void* user,
    int source_id)
{
    if( !loot_source(user, source_id) )
        return 0;
    LootStore_RemoveById(&((struct GameCore*)user)->loot, source_id);
    return 1;
}

/* ---- types. All are in memory, so none is ever "not yet" ---- */

static void
copy_text(
    char* out,
    size_t size,
    char const* text)
{
    snprintf(out, size, "%s", text ? text : "");
}

static void
copy_list(
    struct ToriRS_DefList* list,
    int const* values,
    int count)
{
    list->count = values ? count : 0;
    for( int i = 0; i < list->count && i < list->capacity; i++ )
        list->values[i] = values[i];
}

static int
resolve_transform(
    struct GameCore* core,
    int const* forms,
    int count,
    int by_varbit,
    int by_varp)
{
    return count > 0 ? VarPManager_ResolveTransform(&core->varps, forms, count, by_varbit, by_varp)
                     : -1;
}

static int
obj_info(
    void* user,
    int obj,
    struct ToriRS_ItemInfo* out)
{
    struct Configs* const configs = ((struct GameCore*)user)->configs;
    struct ToriRS_Objtype const* type;

    if( obj < 0 || !Configs_HasRecord(configs, RSCACHE_DAT2_CONFIG_KIND_OBJECT, obj) )
        return 0;
    type = Configs_Obj(configs, obj);
    *out = (struct ToriRS_ItemInfo){
        .obj_id = obj,
        .cost = type->cost,
        .stackable = type->stackable != 0,
        .cert_link = type->cert_template >= 0 ? type->cert_link : -1,
        .wearpos = type->wearpos,
        .wearpos2 = type->wearpos2,
        .wearpos3 = type->wearpos3,
        .attack_rate = -1,
    };
    copy_text(out->name, sizeof(out->name), type->name);
    out->has_bonuses = fill_bonuses(type, out);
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
    out->id = id;
    copy_text(out->name, sizeof(out->name), type->name);
    for( int i = 0; i < TORIRS_DEF_ACTIONS; i++ )
        copy_text(out->actions[i], sizeof(out->actions[i]), type->actions[i]);
    out->size = type->size;
    out->combat_level = type->combat_level;
    out->transform_varbit = type->transform_varbit;
    out->transform_varp = type->transform_varp;
    out->impostor = resolve_transform(
        core,
        type->transforms,
        type->transform_count,
        type->transform_varbit,
        type->transform_varp);
    copy_list(&out->transforms, type->transforms, type->transform_count);
    copy_list(&out->models, type->models, type->models_count);
    copy_list(&out->recolor_from, type->recolors_from, type->recolor_count);
    copy_list(&out->recolor_to, type->recolors_to, type->recolor_count);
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
    out->id = id;
    copy_text(out->name, sizeof(out->name), type->name);
    for( int i = 0; i < TORIRS_DEF_ACTIONS; i++ )
        copy_text(out->actions[i], sizeof(out->actions[i]), type->actions[i]);
    out->size_x = type->size_x;
    out->size_z = type->size_z;
    out->transform_varbit = type->transform_varbit;
    out->transform_varp = type->transform_varp;
    out->impostor = resolve_transform(
        core,
        type->transforms,
        type->transform_count,
        type->transform_varbit,
        type->transform_varp);
    out->map_scene = type->map_scene_id;
    out->map_icon = type->map_function_id;
    copy_list(&out->transforms, type->transforms, type->transform_count);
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
    out->id = id;
    out->frame_count = info->frame_count;
    out->frame_step = info->frame_step > 0 ? info->frame_step : -1;
    out->skeletal = info->frame_delays == NULL;
    out->duration = 0;
    out->frame_lengths.count = info->frame_count;
    for( int i = 0; i < info->frame_count; i++ )
    {
        int const length = info->frame_delays ? info->frame_delays[i] : 1;

        out->duration += length;
        if( i < out->frame_lengths.capacity )
            out->frame_lengths.values[i] = length;
    }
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
    struct CfgStore_Enum const* e;
    int32_t* keys;
    int count;

    if( id < 0 || (uint32_t)id >= store->enum_count )
        return TORIRS_ASSET_MISSING;
    e = CfgStore_Enum(store, id);
    memset(out, 0, sizeof(*out));
    out->id = id;
    out->key_type = e->input_type;
    out->value_type = e->output_type ? e->output_type : 'i';
    out->value_is_string = (e->flags & CFGSTORE_ENUM_STRING_OUT) != 0;
    out->default_int = out->value_is_string ? 0 : (int)e->default_value;
    copy_text(
        out->default_string,
        sizeof(out->default_string),
        CfgStore_String(store, e->default_string));
    out->count = e->count;
    if( e->count <= 0 || capacity <= 0 )
        return TORIRS_ASSET_READY;
    keys = ToriMem_Alloc(ToriMem_Plugins(), (size_t)e->count * sizeof(*keys));
    assert(keys);
    count = CfgStore_EnumKeys(store, id, keys, e->count);
    for( int i = 0; i < count && i < capacity; i++ )
    {
        entries[i].key = keys[i];
        entries[i].int_value = out->value_is_string ? 0 : CfgStore_EnumInt(store, id, keys[i]);
        copy_text(
            entries[i].string_value,
            sizeof(entries[i].string_value),
            out->value_is_string ? CfgStore_EnumString(store, id, keys[i]) : "");
    }
    ToriMem_Free(ToriMem_Plugins(), keys);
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

    RS_Chat_AddMessage(&core->chat, type, who, who, text, core->cs2->client_clock);
    core->cs2->chat_transmit_dirty = 1;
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
        copy_text(out->strings[i], sizeof(out->strings[i]), CS2VM2_StrText(thread->strs_stack[i]));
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
    CS2VM2_ThreadSetWindowMode(thread, host->window_mode, host->default_window_mode);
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
    return (uint32_t)ToriDraw_Hsl16ToRgb((uint16_t)(hsl & 0xffff)) & 0xffffffu;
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
    PluginExec_Draw(&t);
    PluginExec_Highlights(&t);
    PluginExec_Settings(&t);
    PluginExec_Objects(&t);
    PluginExec_Widgets(&t);
    PluginExec_Menu(&t);
    PluginExec_Files(&t);
    return t;
}
