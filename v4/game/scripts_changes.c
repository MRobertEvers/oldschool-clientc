/*
 * Running client scripts, and the changes that packets make to what only scripts read.
 *
 * THESE VALUES STAY INSIDE v3's STRUCT (core->cs2), because the op code that reads them reads
 * them there, and they are nowhere else:
 *   clan, groups, tables->handle_friends_chat_packet: v3's own modules rs_clan, rs_group_store,
 *   rs_friends_chat stockmarket, trading_post, tables->objunlock_*: the exchange, and what is
 *   unlocked game_options, device_options, volume_*: the settings; RS_CS2Host_SetOption has their
 *   rules window_mode, default_window_mode, client_layout_mode, safe_area_*, battery_*,
 *   network_kind, renderer_*, osrs_key_*, mouse_x, mouse_y, client: the device
 *   viewport_zoom*, viewport_fov*, viewport_aspect*, cam_follow_height, minimap_zoom: what scripts
 *   set of the camera
 *   tables->highlight, ->clientop, ->overlay, worldmap: what scripts mark and put over the world
 * These are copies, made before each script (GameCore_RefreshScriptInputs): local_coord, local_pid,
 * cam_angle_*, viewport_w, viewport_h (the canvas), client.now_ms.
 */
#include "game/scripts_changes.h"

#include "configs/configs.h"
#include "cs2vm2/cs2vm2.h"
#include "cs2vm2/cs2vm2_runtime.h"
#include "cs2vm2/cs2vm2_script.h"
#include "duelisteners/due_listeners.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "game/component_buttons_2004.h"
#include "game/core.h"
#include "game/interface_changes.h"
#include "game/rs_cs2_host.h"
#include "game/rs_server_state.h"
#include "game/rs_worldmap.h"
#include "game/settings_changes.h"
#include "game/sound_changes.h"
#include "game/world_changes.h"
#include "interface/hooks.h"
#include "interface/interface.h"
#include "interface/nodes.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/net_out.h"
#include "net/rev/revpacket.h"
#include "net/torirs_control.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "scripts/scripts.h"
#include "session/packet_names.h"
#include "session/session.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* v3's bound, of rounds of due scripts and of scripts that press each other's operations. One that
 * makes itself due again and again would hang the client with nothing to see: it ends, and names
 * them, in every build. */
#define ROUNDS_MOST 256

/* A varp has another value, whoever wrote it: v3's writers all say so here. */
static void
handle_varp_written(
    void* user,
    int varp)
{
    struct GameCore* const core = user;
    struct RS_CS2Host* const host = core->cs2;

    if( GameCore_Is2004Interface(core) )
        GameCore_ApplyClientVarp(core, varp); /* the cache says which are the volumes */
    else
        RS_CS2Host_SyncAudioVarp(host, varp); /* four of them are the volumes, by their numbers */
    GameCore_ApplyVolumeSettings(core);
    Conditions_MarkChanged(&core->conditions, CONDITION_VARPS);
    GameCore_UpdateWorldForVarp(core, varp);
    if( varp == core->cannon_varp && varp > 0 && VarPManager_GetVarp(&core->varps, varp) > 0 )
        GameCore_LoadBuiltInPlugins(core);
    /* No listener of the labels' script names the two that turn them on. */
    if( varp == VarPManager_VarbitBaseVar(&core->varps, host->varbit_ground_items_enabled) ||
        varp == VarPManager_VarbitBaseVar(&core->varps, host->varbit_ground_items_modifier_key) )
        GameCore_InvalidateGroundLabels(core);
}

void
GameCore_InitScripts(struct GameCore* core)
{
    struct RS_CS2Host* const host = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*host));

    assert(host);
    RS_CS2Host_Init(
        host,
        Interface_GetTree(core->interface), /* v3's op code works on it directly */
        Configs_Provider(core->configs),
        &core->invs,
        &core->varps,
        &core->varcs,
        &core->revision->refs);
    RS_CS2Host_MakeTables(host);
    RS_CS2Host_SetStats(host, &core->stats);
    RS_CS2Host_SetChat(host, &core->chat);
    RS_CS2Host_SetSocial(host, &core->friends, core->chat_filters, core->friends.node_id);
    host->loot = &core->loot;
    host->world_user = core;
    core->cs2 = host;
    Conditions_Init(
        &core->conditions,
        Interface_GetTree(core->interface),
        Configs_Provider(core->configs),
        &core->invs,
        &core->varps,
        &core->stats);
    core->scripts =
        (struct Scripts){ .vms = host->vms, .exec = GameCore_HandleScriptRequest, .user = host };
    core->due_listeners = DueListeners_New(core->interface, core->cs2);
    GameCore_ResetPlayerOps(core);
    host->client_clock++; /* v3's counts one step of its startup more: the recordings are compared
                             by it */
    GameCore_ApplySettings(core);
    GameCore_InitScriptsClientType(core);
    /* What idletimer_get counts down from (click.c). */
    host->client.last_input_ms = (int64_t)core->step_count * 20;
    host->client.idle_timeout_ms =
        (int64_t)ToriRS_Features_IdleLogoutCycles(&core->rules.features) *
        TORIRS_IDLE_LOGOUT_CYCLE_MS;
    GameCore_ConnectScriptsToWorld(core);
    VarPManager_SetChangeCallback(&core->varps, handle_varp_written, core);
    GameCore_StartTrackingSettings(core);
}

void
GameCore_FreeScripts(struct GameCore* core)
{
    if( !core->cs2 )
        return;
    DueListeners_Free(core->due_listeners);
    core->due_listeners = NULL;
    RS_CS2Host_Free(core->cs2);
    ToriMem_Free(ToriMem_Script(), core->cs2);
    core->cs2 = NULL;
}

/* ---- one script ---- */

static void
abort_on_script_loop(char const* why)
{
    TORIRS_ERR("fatal: the scripts do not come to rest: %s\n", why);
    fflush(stderr);
    abort();
}

/* CLOSE_MODAL: every slot that has a modal in it (types 0 and 3) is emptied. An overlay stays. */
static void
close_modals(struct GameCore* core)
{
    struct InterfaceSlots open;

    SESSION_SEND(
        core->session, net_out_close_modal(net->rev, net->opcode_cipher, buf, sizeof(buf)));
    Interface_ListSlots(core->interface, &open);
    for( int i = 0; i < open.count; i++ )
        if( open.slots[i].type == 0 || open.slots[i].type == 3 )
            GameCore_CloseInterface(core, open.slots[i].component);
}

/* The script of the frame's layout ends at once if it is of the same class as before; and the
 * server has to be told all the same (canvas.c), as in v3. */
static void
record_layout_choice(
    struct RS_CS2Host* host,
    struct RS_CS2Call const* call)
{
    if( host->script_settings_client_mode <= 0 ||
        call->script_id != host->script_settings_client_mode || call->count < 1 ||
        call->ints[0] < 0 || call->ints[0] > 2 )
        return;
    host->client_layout_mode = call->ints[0];
    host->client_layout_dirty = true;
}

/* The component that it runs for, as it may ask of it: one that a script made is named by its layer
 * and its place there, which is what scripts give to cc_find. */
static void
describe_component(
    struct Interface const* ui,
    struct RS_CS2Call const* call,
    int32_t node,
    struct ScriptsEvent* event)
{
    struct InterfaceNode of;

    event->component = call->component_id;
    event->child = -1;
    if( node < 0 )
        return;
    if( call->str_count > 0 )
        event->option = Interface_GetNodeOption(ui, node);
    of = Interface_DescribeNode(ui, node);
    if( of.child < 0 )
        return;
    event->child = of.child;
    event->component = of.parent;
}

/* Not for one whose component has gone. */
static void
run_in_vm(
    struct GameCore* core,
    struct RS_CS2Call const* call,
    struct ScriptsEvent event)
{
    struct RS_CS2Host* const h = core->cs2;
    int32_t const node = Interface_FindNode(core->interface, call->component_id);
    struct ScriptsWindow const window = {
        h->viewport_w, h->viewport_h, h->window_mode, h->default_window_mode
    };
    struct CS2VM2_Script* script;
    struct CS2VM2* vm;

    assert(!h->script_running);
    if( call->component_id >= 0 && node < 0 )
        return;
    if( call->subject )
        RS_ClientOpActiveSet(
            &h->tables->clientop, (enum RS_ClientOpKind)call->subject->kind, call->subject);
    script = CacheProvider_ClientScriptGet(h->provider, call->script_id);
    if( !script )
    {
        TORIRS_ERR("the cache has no script %d\n", call->script_id);
        return;
    }
    describe_component(core->interface, call, node, &event);
    h->script_running = true;
    h->close_at_end =
        false; /* as the reference: one by an operation's script is not the picker's */
    h->trace_script_id = script->script_id;
    vm = Scripts_BeginRun(&core->scripts, script, call, &event, &window);
    /* What it is given says which row of "All settings" was pressed
     * (GameCore_OpenSettingsPickers). */
    RS_CS2Host_ScriptStarted(h, CS2VM2_ThreadMain(vm), call->component_id);
    Scripts_RunPrepared(&core->scripts, vm, call);
    h->trace_script_id = -1;
    h->script_running = false;
}

/* `event` NULL: nothing that a script could ask about. */
static void
run_script(
    struct GameCore* core,
    struct RS_CS2Call const* call,
    struct ScriptsEvent const* event)
{
    static struct ScriptsEvent const nothing = { .op = 1, .key_code = -1 };

    GameCore_RefreshScriptInputs(core);
    record_layout_choice(core->cs2, call);
    run_in_vm(core, call, event ? *event : nothing);
    GameCore_RunScriptAftermath(core);
}

void
GameCore_RunScriptAftermath(struct GameCore* core)
{
    struct DueOperation picked;

    while( DueListeners_TakeOperation(core->due_listeners, &picked) )
    {
        bool const allowed =
            picked.op >= 1 && picked.op <= 10 &&
            (Interface_GetEvents(core->interface, picked.component) & (1u << picked.op));

        if( ++core->script_depth >= ROUNDS_MOST )
        {
            TORIRS_ERR("operation %d of component 0x%x\n", picked.op, (unsigned)picked.component);
            abort_on_script_loop("this operation's script presses it again");
        }
        if( picked.call.script_id > 0 )
            run_script(
                core, &picked.call, &(struct ScriptsEvent){ .op = picked.op, .key_code = -1 });
        core->script_depth--;
        if( allowed )
            GameCore_SendComponentOperation(core, &picked);
    }
    if( !core->cs2->close_at_end )
        return;
    core->cs2->close_at_end = false;
    close_modals(core);
}

void
GameCore_RunScript(
    struct GameCore* core,
    struct RS_CS2Call const* call)
{
    assert(core);
    assert(call);
    run_script(core, call, NULL);
}

void
GameCore_RunScriptWithEvent(
    struct GameCore* core,
    struct RS_CS2Call const* call,
    struct ScriptsEvent const* event)
{
    assert(core);
    assert(call);
    assert(event);
    run_script(core, call, event);
}

/* ---- the due ones ---- */

static void
count_round(
    struct RS_CS2Call const* call,
    int round)
{
    if( round == ROUNDS_MOST )
        TORIRS_ERR(
            "round %d: script %d for component 0x%x\n",
            round,
            call->script_id,
            (unsigned)call->component_id);
    if( round > ROUNDS_MOST )
        abort_on_script_loop("those above make each other due");
}

void
GameCore_BeginListenerCycle(struct GameCore* core)
{
    assert(core);
    RS_CS2Host_Tick(core->cs2);
    (void)RS_WorldMap_Cycle(core->cs2->worldmap); /* it glides, and what is searched for flashes */
    DueListeners_AddTimers(core->due_listeners);
}

void
GameCore_RunDueScripts(struct GameCore* core)
{
    struct RS_CS2Call call = { 0 };

    assert(core->step_phase == STEP_ENDED);
    for( int round = 1; DueListeners_AddChanged(core->due_listeners); round++ )
    {
        while( DueListeners_TakeCall(core->due_listeners, &call) )
        {
            count_round(&call, round);
            run_script(core, &call, NULL);
        }
        Interface_UpdateLayout(core->interface);
    }
}

/* The timers, and who listens. A step is one script. */
struct Task_Scripts
{
    struct ToriRS_Task task;
    struct pt pt;
    struct GameCore* core;
    struct RS_CS2Call call;
    int rounds;
};

static enum ToriRS_TaskStep
scripts_step(
    struct ToriRS_Task* task,
    struct ToriRS_Pass* pass)
{
    struct Task_Scripts* const self = (struct Task_Scripts*)task;
    struct GameCore* const core = self->core;

    (void)pass;
    PT_BEGIN(&self->pt);
    GameCore_BeginListenerCycle(core);
    while( DueListeners_AddChanged(core->due_listeners) )
    {
        self->rounds++;
        while( DueListeners_TakeCall(core->due_listeners, &self->call) )
        {
            count_round(&self->call, self->rounds);
            run_script(core, &self->call, NULL);
            PT_YIELD(&self->pt);
        }
        Interface_UpdateLayout(core->interface);
    }
    PT_END(&self->pt);
}

static void
scripts_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Script(), task);
}

void
GameCore_PostScriptsStep(struct GameCore* core)
{
    static struct ToriRS_TaskVTable const k_scripts = { .step = scripts_step,
                                                        .free = scripts_free };
    struct Task_Scripts* self;

    assert(core);
    if( !core->cs2 )
        return; /* startup */
    if( core->ground_labels_dirty )
        GameCore_QueueAllGroundLabels(core);
    self = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*self));
    assert(self);
    self->task.vtable = &k_scripts;
    snprintf(self->task.name, sizeof(self->task.name), "Scripts");
    self->core = core;
    PT_INIT(&self->pt);
    Strand_PostTask(core->main_strand, &self->task);
}

/* ---- of the interface ---- */

void
GameCore_RunOpenedHooks(
    struct GameCore* core,
    int group)
{
    struct ToriRS_ComponentPack const* const file = GameCore_FindComponentPack(core, group);

    assert(file);
    for( int i = 0; i < file->component_count; i++ )
        RS_CS2_RegisterCacheTransmitHooks(core->cs2, core->cs2->tree, &file->components[i]);
    for( int i = 0; i < file->component_count; i++ )
    {
        struct ToriRS_ScriptHook const* const hook =
            ToriRS_ComponentHookPeek(&file->components[i], TORIRS_COMPONENT_HOOK_LOAD);
        char const* strs[TORIRS_COMPONENT_HOOK_STR_MAX];
        struct RS_CS2Call call;

        if( !hook || hook->argc <= 0 || hook->argv[0] <= 0 )
            continue;
        /* The first argument is the script. */
        call = RS_CS2_CallMake(hook->argv[0], file->components[i].id);
        call.ints = hook->argv + 1;
        call.count = hook->argc - 1;
        call.str_mask = hook->str_mask >> 1;
        for( int k = 0; k < hook->str_argc; k++ )
            strs[k] = hook->strv[k];
        call.strs = strs;
        call.str_count = hook->str_argc;
        GameCore_RunScript(core, &call);
    }
    /* Whoever has never looked is due. */
    core->cs2->inv_transmit_dirty = 1;
    core->cs2->var_transmit_dirty = 1;
}

void
GameCore_RemoveClosedHooks(
    struct GameCore* core,
    int group)
{
    assert(core);
    RS_CS2Host_ClearHooksForInterfaceGroup(core->cs2, group);
}

/* Noted before the first one runs: one may make the nodes anew that another stands on. */
static void
run_node_hooks(
    struct GameCore* core,
    struct UITreeNodeRef const* noted,
    int count,
    enum UITreeHookKind kind)
{
    struct RS_CS2Call call;

    for( int i = 0; i < count; i++ )
    {
        int32_t const node = Interface_ResolveNode(core->interface, noted[i]);

        if( node >= 0 && DueListeners_FindHook(core->due_listeners, node, kind, &call) )
            GameCore_RunScript(core, &call);
    }
}

/* One walk through all that is open: it happens only when a slot has changed. Each runs with the
 * arguments that it has when its turn comes, for the reference walks and runs at once
 * (class108.method3748). */
void
GameCore_RunSubChangeHooks(struct GameCore* core)
{
    int const listening = Interface_CountSlotListeners(core->interface);
    struct UITreeNodeRef* noted;

    if( listening == 0 )
        return;
    noted = ToriMem_Alloc(ToriMem_Script(), (size_t)listening * sizeof(*noted));
    assert(noted);
    run_node_hooks(
        core,
        noted,
        Interface_ListSlotListeners(core->interface, noted),
        UITREE_HOOK_ON_SUB_CHANGE);
    ToriMem_Free(ToriMem_Script(), noted);
}

/* TRIGGER_ONDIALOGABORT: whoever is shown and listens for it. */
static void
run_dialog_abort_hooks(struct GameCore* core)
{
    struct UITreeNodeRef noted[64];
    int32_t node = -1;
    int count = 0;

    while( count < 64 && (node = Interface_NextListener(
                              core->interface, UITREE_HOOK_ON_DIALOG_ABORT, node)) >= 0 )
        noted[count++] = Interface_NodeRef(core->interface, node);
    run_node_hooks(core, noted, count, UITREE_HOOK_ON_DIALOG_ABORT);
}

void
GameCore_MarkComponentShown(struct GameCore* core)
{
    assert(core);
    core->cs2->widgets_loaded_dirty = 1;
}

void
GameCore_QueueResizeHooks(
    struct GameCore* core,
    int const* components,
    int count)
{
    assert(core);
    for( int i = 0; i < count; i++ )
    {
        int32_t const node = Interface_FindNode(core->interface, components[i]);

        if( node >= 0 )
            *(struct UITreeNodeRef*)RS_CS2Records_Push(
                &core->cs2->resizes, sizeof(struct UITreeNodeRef)) =
                Interface_NodeRef(core->interface, node);
    }
}

/* ---- packets ---- */

static void
run_client_script(
    struct GameCore* core,
    struct PktRunClientScript const* p)
{
    char const* strs[PKT_RUNCLIENTSCRIPT_ARG_MAX];
    struct RS_CS2Call call = RS_CS2_CallMake(p->script_id, -1);

    if( p->script_id <= 0 )
        return;
    call.ints = p->intv;
    call.count = p->argc;
    call.str_mask = p->str_mask;
    call.str_count = pkt_runclientscript_compact_strings(p, strs, PKT_RUNCLIENTSCRIPT_ARG_MAX);
    call.strs = strs;
    call.long_mask = p->long_mask;
    call.longs = p->longv;
    GameCore_RunScript(core, &call);
}

static void
handle_friends_chat_packet(
    struct GameCore* core,
    int packet,
    struct PktRawPayload const* p)
{
    struct RS_CS2Host* const host = core->cs2;
    struct RS_FriendsChat* const chat = &host->tables->friends_chat;
    bool const read =
        packet == PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_FULL
            ? RS_FriendsChat_ApplyFull(chat, p->data, p->length, host->local_player_name)
            : RS_FriendsChat_ApplySingleUser(chat, p->data, p->length, host->local_player_name);

    if( !read )
        TORIRS_ERR("packet: %s was not understood\n", Session_GetPacketName(packet));
    RS_FriendsChat_Sort(chat, host->map_world);
    core->cs2->clan_transmit_dirty = 1;
}

static int
get_varclan_type(
    void* host,
    int var)
{
    return RS_CS2Host_VarClanType(host, var);
}

static void
handle_clan_packet(
    struct GameCore* core,
    int packet,
    struct PktRawPayload const* p)
{
    struct RS_CS2Host* const host = core->cs2;
    struct RS_ClanStore* const store = &host->clan;
    int missed =
        INT32_MIN; /* the clan whose change had nothing to build on: all of it is asked for */
    bool read = true;

    switch( packet )
    {
    case PKT_NAME_VARCLAN_ENABLE:
        RS_ClanStore_VarClanEnable(store);
        return;
    case PKT_NAME_VARCLAN_DISABLE:
        RS_ClanStore_VarClanDisable(store);
        return;
    case PKT_NAME_VARCLAN:
        read = RS_ClanStore_ApplyVarClan(store, p->data, p->length, get_varclan_type, host);
        break;
    case PKT_NAME_CLANCHANNEL_FULL:
        read = RS_ClanStore_ApplyChannelFull(store, p->data, p->length);
        core->cs2->clan_channel_transmit_dirty = 1;
        break;
    case PKT_NAME_CLANCHANNEL_DELTA:
        read = RS_ClanStore_ApplyChannelDelta(store, p->data, p->length, &missed);
        core->cs2->clan_channel_transmit_dirty = 1;
        if( missed != INT32_MIN )
            SESSION_SEND(
                core->session,
                net_out_clanchannel_full_request(
                    net->rev, net->opcode_cipher, buf, sizeof(buf), missed));
        break;
    case PKT_NAME_CLANSETTINGS_FULL:
        read = RS_ClanStore_ApplySettingsFull(store, p->data, p->length);
        core->cs2->clan_settings_transmit_dirty = 1;
        break;
    default:
        assert(packet == PKT_NAME_CLANSETTINGS_DELTA);
        read = RS_ClanStore_ApplySettingsDelta(store, p->data, p->length, &missed);
        core->cs2->clan_settings_transmit_dirty = 1;
        if( missed != INT32_MIN )
            SESSION_SEND(
                core->session,
                net_out_clansettings_full_request(
                    net->rev, net->opcode_cipher, buf, sizeof(buf), missed));
        break;
    }
    if( !read )
        TORIRS_ERR("packet: %s was not understood\n", Session_GetPacketName(packet));
}

/* A line of a clan channel that this client is in. */
static void
add_clan_message(
    struct GameCore* core,
    bool system,
    struct PktMessageClanChannel const* p)
{
    struct RS_ClanStore const* const store = &core->cs2->clan;
    bool const own = p->clan_type >= 0;
    struct RS_ClanChannel const* const channel = !own ? store->listened_channel
                                                 : p->clan_type < RS_CLAN_AFFINED_SLOTS
                                                     ? store->affined_channel[p->clan_type]
                                                     : NULL;
    int64_t const key = ((int64_t)p->world << 32) + p->counter;
    char const* const text = p->text ? p->text : "";
    char name[RS_CHAT_SENDER_LEN] = "";
    char shown[RS_CHAT_TEXT_LEN];
    int type;

    if( !channel || RS_Social_MessageSeen(&core->friends, key) )
        return;
    if( system )
        snprintf(shown, sizeof(shown), "%s", text);
    else
    {
        int ignorable;

        (void)RS_Chat_CrownImage(p->crown, &ignorable);
        if( ignorable && RS_Social_IsIgnored(&core->friends, p->sender) )
            return;
        RS_ServerState_EscapeTags(text, shown, sizeof(shown));
        RS_Chat_CrownedName(p->crown, p->sender, name, sizeof(name));
    }
    RS_Social_MessageRemember(&core->friends, key);
    if( system )
        type = own ? RS_CHAT_TYPE_CLAN_MESSAGE : RS_CHAT_TYPE_CLAN_GUEST_MESSAGE;
    else
        type = own ? RS_CHAT_TYPE_CLAN_CHAT : RS_CHAT_TYPE_CLAN_GUEST_CHAT;
    RS_Chat_AddMessage(&core->chat, type, name, channel->name, shown, core->cs2->client_clock);
    core->cs2->chat_transmit_dirty = 1;
    GameCore_NotifyPluginsChatLine(core, type, system ? channel->name : p->sender, text);
}

/* Script 85 hears of a group that comes or goes. */
static void
run_group_changed_script(
    void* user,
    int type,
    int index,
    int64_t uid)
{
    int const ints[3] = { type, index, 0 };
    int64_t const longs[3] = { 0, 0, uid };
    struct RS_CS2Call call = RS_CS2_CallMake(85, -1);

    call.ints = ints;
    call.count = 3;
    call.long_mask = 1u << 2;
    call.longs = longs;
    GameCore_RunScript(user, &call);
}

static void
handle_group_packet(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    struct RS_GroupStore* const store = &core->cs2->groups;
    struct PktRawPayload const* const p = &packet->_raw_payload;

    if( packet->packet_type == PKT_NAME_GROUP_VAR )
        for( int i = 0; i < packet->_group_var.count; i++ )
            RS_GroupStore_ApplyVar(
                store,
                packet->_group_var.updates[i].index,
                packet->_group_var.updates[i].packed,
                packet->_group_var.updates[i].int_value,
                packet->_group_var.updates[i].long_value,
                packet->_group_var.updates[i].string_value);
    else if( p->length > 0 ) /* empty: he is in none */
        RS_GroupStore_ApplyFull(
            store,
            Configs_GroupTypes(core->configs),
            p->data,
            p->length,
            run_group_changed_script,
            core);
}

static void
handle_exchange_offer(
    struct GameCore* core,
    struct PktUpdateStockmarketSlot const* p)
{
    if( p->slot >= RS_CS2_STOCKMARKET_SLOTS )
    {
        TORIRS_ERR("packet: the exchange has no slot %d\n", p->slot);
        return;
    }
    core->cs2->stockmarket[p->slot] = (struct RS_CS2StockmarketOffer){
        .status = p->status,
        .obj = p->obj,
        .price = p->price,
        .count = p->count,
        .completed_count = p->completed_count,
        .completed_gold = p->completed_gold,
    };
    core->cs2->stock_transmit_dirty = 1;
}

static void
handle_obj_unlocks(
    struct GameCore* core,
    struct PktObjUnlock const* p)
{
    struct RS_CS2HostTables* const t = core->cs2->tables;
    int word = 0;

    if( !t->objunlock_present )
        memset(t->objunlock_words, 0, sizeof(t->objunlock_words));
    t->objunlock_present = true;
    for( int i = 0; i < p->count; i++ )
    {
        word += p->entries[i].delta;
        if( word < 0 || word >= RS_CS2_OBJUNLOCK_WORDS )
        {
            TORIRS_ERR("packet: OBJUNLOCK_UPDATE names word %d\n", word);
            return;
        }
        t->objunlock_words[word] = (uint64_t)p->entries[i].bits;
    }
}

bool
GameCore_HandleScriptPacket(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    assert(core);
    assert(packet);
    switch( packet->packet_type )
    {
    case PKT_NAME_RUNCLIENTSCRIPT:
        run_client_script(core, packet->_runclientscript);
        return true;
    case PKT_NAME_TRIGGER_ONDIALOGABORT:
        run_dialog_abort_hooks(core);
        return true;
    case PKT_NAME_URL_OPEN:
        snprintf(
            core->cs2->client.pending_open_url,
            sizeof(core->cs2->client.pending_open_url),
            "%s",
            packet->_text.text);
        GameCore_QueuePageToOpen(core);
        return true;
    case PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_FULL:
    case PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_SINGLEUSER:
        handle_friends_chat_packet(core, packet->packet_type, &packet->_raw_payload);
        return true;
    case PKT_NAME_VARCLAN:
    case PKT_NAME_VARCLAN_ENABLE:
    case PKT_NAME_VARCLAN_DISABLE:
    case PKT_NAME_CLANCHANNEL_FULL:
    case PKT_NAME_CLANCHANNEL_DELTA:
    case PKT_NAME_CLANSETTINGS_FULL:
    case PKT_NAME_CLANSETTINGS_DELTA:
        handle_clan_packet(core, packet->packet_type, &packet->_raw_payload);
        return true;
    case PKT_NAME_MESSAGE_CLANCHANNEL:
    case PKT_NAME_MESSAGE_CLANCHANNEL_SYSTEM:
        add_clan_message(
            core,
            packet->packet_type == PKT_NAME_MESSAGE_CLANCHANNEL_SYSTEM,
            &packet->_message_clanchannel);
        return true;
    case PKT_NAME_GROUP_FULL:
    case PKT_NAME_GROUP_VAR:
        handle_group_packet(core, packet);
        return true;
    case PKT_NAME_UPDATE_STOCKMARKET_SLOT:
        handle_exchange_offer(core, &packet->_update_stockmarket_slot);
        return true;
    case PKT_NAME_UPDATE_TRADINGPOST:
        RS_CS2Host_ApplyTradingPost(
            core->cs2, &packet->_update_tradingpost, (int64_t)core->step_count * 20);
        core->cs2->active_offers_transmit_dirty = 1;
        return true;
    case PKT_NAME_OBJUNLOCK_RESET:
        core->cs2->tables->objunlock_present = false;
        return true;
    case PKT_NAME_OBJUNLOCK_UPDATE:
        handle_obj_unlocks(core, &packet->_objunlock_update);
        return true;
    default:
        return false;
    }
}

/* [proc,meslayer_close_299](clear the text, rebuild the chat, resume): with it ends every script
 * that answers a prompt. The answer itself is in the recording. */
#define SCRIPT_CLOSE_PROMPT 299

void
GameCore_ReplayPlayerAction(
    struct GameCore* core,
    struct TorirsControlFrame const* frame)
{
    struct RS_CS2Host* const host = core->cs2;
    int value;

    if( frame->type == TORIRS_CONTROL_REPLAY_DIALOG )
    {
        static int const ints[3] = { 1, 1, 0 };
        struct RS_CS2Call call = RS_CS2_CallMake(SCRIPT_CLOSE_PROMPT, -1);

        call.ints = ints;
        call.count = 3;
        GameCore_RunScript(core, &call);
    }
    else if(
        frame->type == TORIRS_CONTROL_REPLAY_WINDOW &&
        torirs_control_replay_window_decode(frame, &value) )
        host->window_mode = host->default_window_mode = value;
}

void
GameCore_ResetScripts(struct GameCore* core)
{
    assert(core);
    if( !core->cs2 )
        return;
    /* Clans, chats, offers, and what is due. The varcs stay, as in v3. */
    RS_CS2Host_ResetSocialForLogin(core->cs2);
    RS_GroupStore_Free(&core->cs2->groups);
    core->cs2->tables->objunlock_present = false;
    DueListeners_Clear(core->due_listeners);
}
