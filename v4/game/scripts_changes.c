/*
 * Running client scripts, and the changes that packets make to what only scripts read.
 *
 * THESE VALUES STAY INSIDE v3's STRUCT (core->cs2), because the op code that reads them reads
 * them there, and they are nowhere else:
 *   clan, groups, tables->friends_chat: v3's own modules rs_clan, rs_group_store, rs_friends_chat
 *   stockmarket, trading_post, tables->objunlock_*: the exchange, and what is unlocked
 *   game_options, device_options, volume_*: the settings; RS_CS2Host_SetOption has their rules
 *   window_mode, default_window_mode, client_layout_mode, safe_area_*, battery_*, network_kind,
 *   renderer_*, osrs_key_*, mouse_x, mouse_y, client: the device
 *   viewport_zoom*, viewport_fov*, viewport_aspect*, cam_follow_height, minimap_zoom: what scripts
 *   set of the camera
 *   tables->highlight, ->clientop, ->overlay, worldmap: what scripts mark and put over the world
 * These are copies, made before each script (GameCore_RefreshScriptInputs): local_coord, local_pid,
 * cam_angle_*, viewport_w, viewport_h (the canvas), client.now_ms.
 */
#include "configs/configs.h"
#include "cs2vm2/cs2vm2_runtime.h"
#include "cs2vm2/cs2vm2_script.h"
#include "engine/cache_provider.h"
#include "engine/torirs_types.h"
#include "game/core.h"
#include "game/interface_part.h"
#include "game/rs_cs2_host.h"
#include "game/rs_server_state.h"
#include "game/scripts_part.h"
#include "game/settings_part.h"
#include "game/sound_part.h"
#include "game/world_part.h"
#include "interface/interface.h"
#include "log/torirs_log.h"
#include "mem/torirs_mem.h"
#include "net/net.h"
#include "net/net_out.h"
#include "net/rev/revpacket.h"
#include "net/torirs_control.h"
#include "revision/revision.h"
#include "scheduler/game_core_scheduler.h"
#include "scripts/scripts.h"
#include "session/session.h"
#include "ui/uitree.h"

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
varp_written(
    void* user,
    int varp)
{
    struct GameCore* const core = user;
    struct RS_CS2Host* const host = core->cs2;

    RS_CS2Host_SyncAudioVarp(host, varp); /* four of them are the volumes */
    GameCore_ApplyVolumeSettings(core);
    GameCore_UpdateWorldForVarp(core, varp);
    if( varp == core->cannon_varp && varp > 0 && VarPManager_GetVarp(&core->varps, varp) > 0 )
        GameCore_LoadBuiltInPlugins(core);
    /* No listener of the labels' script names the two that turn them on. */
    if( varp == VarPManager_VarbitBaseVar(&core->varps, host->varbit_ground_items_enabled) ||
        varp == VarPManager_VarbitBaseVar(&core->varps, host->varbit_ground_items_modifier_key) )
        GameCore_TellScriptsAllItemsChanged(core);
}

void
GameCore_OpenScripts(struct GameCore* core)
{
    struct RS_CS2Host* const host = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*host));

    assert(host);
    RS_CS2Host_Init(
        host,
        Interface_Tree(core->interface),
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
    core->scripts = (struct Scripts){ .vms = host->vms, .exec = GameCore_HostExec, .user = host };
    GameCore_OpenListeners(core);
    host->client_clock++; /* v3's counts one step of its startup more: the recordings are compared
                             by it */
    GameCore_ApplySettings(core);
    GameCore_TellScriptsClientType(core);
    /* What idletimer_get counts down from (click.c). */
    host->client.last_input_ms = (int64_t)core->steps * 20;
    host->client.idle_timeout_ms =
        (int64_t)ToriRS_Features_IdleLogoutCycles(&core->revision->features) *
        TORIRS_IDLE_LOGOUT_CYCLE_MS;
    GameCore_SetScriptWorldFields(core);
    VarPManager_SetChangeCallback(&core->varps, varp_written, core);
    GameCore_BeginSettings(core);
}

void
GameCore_CloseScripts(struct GameCore* core)
{
    if( !core->cs2 )
        return;
    GameCore_CloseListeners(core);
    RS_CS2Host_Free(core->cs2);
    ToriMem_Free(ToriMem_Script(), core->cs2);
    core->cs2 = NULL;
}

/* ---- one script ---- */

static void
stop_client(char const* why)
{
    TORIRS_ERR("fatal: the scripts do not come to rest: %s\n", why);
    fflush(stderr);
    abort();
}

/* CLOSE_MODAL: every slot that has a modal in it (types 0 and 3) is emptied. An overlay stays. */
static void
close_modals(struct GameCore* core)
{
    struct UITree const* const tree = Interface_Tree(core->interface);
    int slots[UITREE_INTERFACE_PARENT_MAX];
    int count = 0;

    SESSION_SEND(core->session, net_out_close_modal(net->rev, net->random_out, buf, sizeof(buf)));
    for( int i = 0; i < tree->interface_parent_count; i++ ) /* a close changes the list */
        if( tree->interface_parents[i].type == 0 || tree->interface_parents[i].type == 3 )
            slots[count++] = tree->interface_parents[i].container_uid;
    for( int i = 0; i < count; i++ )
        GameCore_CloseInterface(core, slots[i]);
}

/* The script of the frame's layout ends at once if it is of the same class as before; and the
 * server has to be told all the same (canvas.c), as in v3. */
static void
note_layout(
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
    struct UITree const* tree,
    struct RS_CS2Call const* call,
    int32_t node,
    struct ScriptsEvent* event)
{
    event->component = call->component_id;
    event->child = -1;
    if( node < 0 )
        return;
    if( call->str_count > 0 )
        event->option = UITree_MenuOption(tree, node).text;
    if( !UITree_CompDynamic(tree, node) )
        return;
    event->child = UITree_CompDynamicChildIndex(tree, node);
    if( UITree_CompParent(tree, node) >= 0 )
        event->component = UITree_CompComponentId(tree, UITree_CompParent(tree, node));
}

/* Not for one whose component has gone. */
static void
run_machine(
    struct GameCore* core,
    struct RS_CS2Call const* call,
    struct ScriptsEvent event)
{
    struct RS_CS2Host* const h = core->cs2;
    int32_t const node = UITree_FindByComponentId(h->tree, call->component_id);
    struct ScriptsWindow const window = {
        h->viewport_w, h->viewport_h, h->window_mode, h->default_window_mode
    };
    struct CS2VM2_Script* script;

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
    describe_component(h->tree, call, node, &event);
    h->script_running = true;
    h->close_at_end =
        false; /* as the reference: one by an operation's script is not the picker's */
    h->trace_script_id = script->script_id;
    Scripts_Run(&core->scripts, script, call, &event, &window);
    h->trace_script_id = -1;
    h->script_running = false;
}

/* `event` NULL: nothing that a script could ask about. */
static void
run(
    struct GameCore* core,
    struct RS_CS2Call const* call,
    struct ScriptsEvent const* event)
{
    static struct ScriptsEvent const nothing = { .op = 1, .key_code = -1 };

    GameCore_RefreshScriptInputs(core);
    note_layout(core->cs2, call);
    run_machine(core, call, event ? *event : nothing);
    GameCore_FinishScript(core);
}

void
GameCore_FinishScript(struct GameCore* core)
{
    struct ScriptsPicked picked;

    while( GameCore_TakeQueuedOperations(core, &picked) )
    {
        bool const allowed =
            picked.op >= 1 && picked.op <= 10 &&
            (Interface_Events(core->interface, picked.component) & (1u << picked.op));

        if( ++core->scripts_nested >= ROUNDS_MOST )
        {
            TORIRS_ERR("operation %d of component 0x%x\n", picked.op, (unsigned)picked.component);
            stop_client("this operation's script presses it again");
        }
        if( picked.call.script_id > 0 )
            run(core, &picked.call, &(struct ScriptsEvent){ .op = picked.op, .key_code = -1 });
        core->scripts_nested--;
        if( allowed )
            GameCore_SendOperation(core, &picked);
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
    run(core, call, NULL);
}

void
GameCore_RunEvent(
    struct GameCore* core,
    struct RS_CS2Call const* call,
    struct ScriptsEvent const* event)
{
    assert(core);
    assert(call);
    assert(event);
    run(core, call, event);
}

/* ---- the due ones ---- */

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
    while( GameCore_AddListener(core) )
    {
        if( ++self->rounds > ROUNDS_MOST )
            stop_client("those above make each other due");
        while( GameCore_NextDueListener(core, &self->call) )
        {
            if( self->rounds == ROUNDS_MOST )
                TORIRS_ERR(
                    "round %d: script %d for component 0x%x\n",
                    self->rounds,
                    self->call.script_id,
                    (unsigned)self->call.component_id);
            run(core, &self->call, NULL);
            PT_YIELD(&self->pt);
        }
        Interface_Layout(core->interface);
    }
    PT_END(&self->pt);
}

static void
scripts_free(struct ToriRS_Task* task)
{
    ToriMem_Free(ToriMem_Script(), task);
}

void
GameCore_StepScripts(struct GameCore* core)
{
    static struct ToriRS_TaskVTable const k_scripts = { .step = scripts_step,
                                                        .free = scripts_free };
    struct Task_Scripts* self;

    assert(core);
    if( !core->cs2 )
        return; /* startup */
    if( core->all_piles )
        GameCore_RequestAllItems(core);
    self = ToriMem_Calloc(ToriMem_Script(), 1, sizeof(*self));
    assert(self);
    self->task.vtable = &k_scripts;
    snprintf(self->task.name, sizeof(self->task.name), "Scripts");
    self->core = core;
    PT_INIT(&self->pt);
    Strand_Post(core->main, &self->task);
}

/* ---- of the interface ---- */

void
GameCore_RunInterfaceOpened(
    struct GameCore* core,
    int group)
{
    struct ToriRS_ComponentPack const* const file = Interface_FindGroup(core->interface, group);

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
GameCore_RunInterfaceClosed(
    struct GameCore* core,
    int group)
{
    assert(core);
    RS_CS2Host_ClearHooksForInterfaceGroup(core->cs2, group);
}

/* Noted before the first one runs: one may make the nodes anew that another stands on. */
static void
run_noted(
    struct GameCore* core,
    struct UITreeNodeRef const* noted,
    int count,
    enum UITreeHookKind kind)
{
    struct UITree const* const tree = Interface_Tree(core->interface);
    struct RS_CS2Call call;

    for( int i = 0; i < count; i++ )
    {
        int32_t const node = UITree_ResolveRef(tree, noted[i]);

        if( node >= 0 && GameCore_FindHook(core, node, kind, &call) )
            GameCore_RunScript(core, &call);
    }
}

static void
note(
    struct UITree const* tree,
    int32_t node,
    struct UITreeNodeRef* noted,
    int* count)
{
    if( UITree_Hook(tree, node, UITREE_HOOK_ON_SUB_CHANGE).script_id > 0 )
        noted[(*count)++] = UITree_RefAt(tree, node);
}

/* What scripts made in it, each behind what they made in that. */
static void
note_made(
    struct UITree const* tree,
    int32_t node,
    struct UITreeNodeRef* noted,
    int* count)
{
    for( int32_t in = UITree_CompFirstChild(tree, node); in >= 0;
         in = UITree_CompNextSibling(tree, in) )
        if( UITree_CompDynamic(tree, in) )
        {
            note_made(tree, in, noted, count);
            note(tree, in, noted, count);
        }
}

/* The components of files that are slots, that listen, or in which a script made one that
 * listens. */
static int
list_components(
    struct UITree const* tree,
    int* components)
{
    int count = 0;

    for( int i = 0; i < tree->interface_parent_count; i++ )
        components[count++] = tree->interface_parents[i].container_uid;
    for( int i = 0; i < tree->sub_change_hooks.count; i++ )
    {
        int32_t node = tree->sub_change_hooks.slots[i];

        while( node >= 0 && UITree_CompDynamic(tree, node) )
            node = UITree_CompParent(tree, node);
        if( node >= 0 )
            components[count++] = UITree_CompComponentId(tree, node);
    }
    return count;
}

static bool
is_listed(
    int const* components,
    int count,
    int component)
{
    for( int i = 0; i < count; i++ )
        if( components[i] == component )
            return true;
    return false;
}

/* Who listens, in the reference's order (rev-239 class415.method9509): the components of an
 * interface as its file has them, and of each what scripts made in it, then what is open in it,
 * then itself. Of `listed` (list_components) alone: a look at every node took a phone 2 ms, and a
 * login changes thirty slots. */
static void
note_listeners(
    struct GameCore* core,
    int group,
    int const* listed,
    int listed_count,
    struct UITreeNodeRef* noted,
    int* count)
{
    struct UITree const* const tree = Interface_Tree(core->interface);
    struct ToriRS_ComponentPack const* const file = Interface_FindGroup(core->interface, group);

    assert(file);
    for( int i = 0; i < file->component_count; i++ )
    {
        int const component = file->components[i].id;
        int32_t node;
        int inside;

        if( !is_listed(listed, listed_count, component) )
            continue;
        node = UITree_FindByComponentId(tree, component);
        inside = Interface_GroupInSlot(core->interface, component);
        if( node < 0 )
            continue;
        note_made(tree, node, noted, count);
        if( inside >= 0 )
            note_listeners(core, inside, listed, listed_count, noted, count);
        note(tree, node, noted, count);
    }
}

/* One walk through all that is open: it happens only when a slot has changed. Each runs with the
 * arguments that it has when its turn comes, for the reference walks and runs at once
 * (class108.method3748). */
void
GameCore_RunSlotsChanged(struct GameCore* core)
{
    struct UITree const* const tree = Interface_Tree(core->interface);
    int const listening = tree->sub_change_hooks.count;
    struct UITreeNodeRef* noted;
    int* listed;
    int listed_count;
    int count = 0;

    if( Interface_TopGroup(core->interface) < 0 || listening == 0 )
        return;
    noted = ToriMem_Alloc(ToriMem_Script(), (size_t)listening * sizeof(*noted));
    assert(noted);
    listed = ToriMem_Alloc(
        ToriMem_Script(), (size_t)(listening + tree->interface_parent_count) * sizeof(*listed));
    assert(listed);
    listed_count = list_components(tree, listed);
    note_listeners(core, Interface_TopGroup(core->interface), listed, listed_count, noted, &count);
    ToriMem_Free(ToriMem_Script(), listed);
    run_noted(core, noted, count, UITREE_HOOK_ON_SUB_CHANGE);
    ToriMem_Free(ToriMem_Script(), noted);
}

/* TRIGGER_ONDIALOGABORT: whoever is shown and listens for it. */
static void
dialog_abort(struct GameCore* core)
{
    struct UITree* const tree = Interface_Tree(core->interface);
    struct UITreeNodeRef noted[64];
    int count = 0;

    UITREE_SCAN_METER(tree);
    for( int32_t i = 0; i < (int32_t)tree->component_count && count < 64; i++ )
        if( !UITree_CompFreed(tree, i) &&
            UITree_Hook(tree, i, UITREE_HOOK_ON_DIALOG_ABORT).script_id > 0 &&
            !UITree_ComponentOrAncestorHidden(tree, UITree_CompComponentId(tree, i)) )
            noted[count++] = UITree_RefAt(tree, i);
    run_noted(core, noted, count, UITREE_HOOK_ON_DIALOG_ABORT);
}

void
GameCore_RunComponentShown(struct GameCore* core)
{
    assert(core);
    core->cs2->widgets_loaded_dirty = 1;
}

void
GameCore_RunComponentsResized(
    struct GameCore* core,
    int const* components,
    int count)
{
    assert(core);
    for( int i = 0; i < count; i++ )
    {
        int32_t const node = UITree_FindByComponentId(core->cs2->tree, components[i]);

        if( node >= 0 )
            *(struct UITreeNodeRef*)RS_CS2Records_Push(
                &core->cs2->resizes, sizeof(struct UITreeNodeRef)) =
                UITree_RefAt(core->cs2->tree, node);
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
friends_chat(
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
        TORIRS_ERR("packet: %s was not understood\n", PacketName(packet));
    RS_FriendsChat_Sort(chat, host->map_world);
    core->cs2->clan_transmit_dirty = 1;
}

static int
varclan_type(
    void* host,
    int var)
{
    return RS_CS2Host_VarClanType(host, var);
}

static void
clan(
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
        read = RS_ClanStore_ApplyVarClan(store, p->data, p->length, varclan_type, host);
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
                    net->rev, net->random_out, buf, sizeof(buf), missed));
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
                    net->rev, net->random_out, buf, sizeof(buf), missed));
        break;
    }
    if( !read )
        TORIRS_ERR("packet: %s was not understood\n", PacketName(packet));
}

/* A line of a clan channel that this client is in. */
static void
clan_line(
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
    GameCore_TellPluginsChatLine(core, type, system ? channel->name : p->sender, text);
}

/* Script 85 hears of a group that comes or goes. */
static void
group_told(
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
group(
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
            store, Configs_Groups(core->configs), p->data, p->length, group_told, core);
}

static void
offer(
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
unlocks(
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
        dialog_abort(core);
        return true;
    case PKT_NAME_URL_OPEN:
        snprintf(
            core->cs2->client.pending_open_url,
            sizeof(core->cs2->client.pending_open_url),
            "%s",
            packet->_text.text);
        GameCore_OpenPage(core);
        return true;
    case PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_FULL:
    case PKT_NAME_UPDATE_FRIENDCHAT_CHANNEL_SINGLEUSER:
        friends_chat(core, packet->packet_type, &packet->_raw_payload);
        return true;
    case PKT_NAME_VARCLAN:
    case PKT_NAME_VARCLAN_ENABLE:
    case PKT_NAME_VARCLAN_DISABLE:
    case PKT_NAME_CLANCHANNEL_FULL:
    case PKT_NAME_CLANCHANNEL_DELTA:
    case PKT_NAME_CLANSETTINGS_FULL:
    case PKT_NAME_CLANSETTINGS_DELTA:
        clan(core, packet->packet_type, &packet->_raw_payload);
        return true;
    case PKT_NAME_MESSAGE_CLANCHANNEL:
    case PKT_NAME_MESSAGE_CLANCHANNEL_SYSTEM:
        clan_line(
            core,
            packet->packet_type == PKT_NAME_MESSAGE_CLANCHANNEL_SYSTEM,
            &packet->_message_clanchannel);
        return true;
    case PKT_NAME_GROUP_FULL:
    case PKT_NAME_GROUP_VAR:
        group(core, packet);
        return true;
    case PKT_NAME_UPDATE_STOCKMARKET_SLOT:
        offer(core, &packet->_update_stockmarket_slot);
        return true;
    case PKT_NAME_UPDATE_TRADINGPOST:
        RS_CS2Host_ApplyTradingPost(
            core->cs2, &packet->_update_tradingpost, (int64_t)core->steps * 20);
        core->cs2->active_offers_transmit_dirty = 1;
        return true;
    case PKT_NAME_OBJUNLOCK_RESET:
        core->cs2->tables->objunlock_present = false;
        return true;
    case PKT_NAME_OBJUNLOCK_UPDATE:
        unlocks(core, &packet->_objunlock_update);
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
GameCore_ForgetScripts(struct GameCore* core)
{
    assert(core);
    if( !core->cs2 )
        return;
    /* Clans, chats, offers, and what is due. The varcs stay, as in v3. */
    RS_CS2Host_ResetSocialForLogin(core->cs2);
    RS_GroupStore_Free(&core->cs2->groups);
    core->cs2->tables->objunlock_present = false;
    GameCore_ClearDueListeners(core);
}
