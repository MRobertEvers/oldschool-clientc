/* What can change of the player's data: one function for each kind (core.h). */
#include "game/core.h"
#include "game/rs_attack_option.h"
#include "game/rs_cs2_host.h"
#include "game/rs_entity_sync.h"
#include "game/rs_hint_arrow.h"
#include "game/rs_interaction_mode.h"
#include "game/rs_npc_update_origin.h"
#include "game/rs_server_state.h"
#include "game/rs_server_tick.h"
#include "game/world_part.h"
#include "net/rev/revpacket.h"
#include "net/session_end.h"
#include "revision/revision.h"
#include "session/session.h"
#include "ui/uitree_if_events.h"
#include "ui/uitree_if_store.h"
#include "world/worldview.h"

#include <assert.h>

/* ---- varps ---- */

void
GameCore_ForgetPlayerOps(struct GameCore* core)
{
    int const option =
        core->revision->features.attack_option_model == TORIRS_ATTACK_OPTION_MODEL_SETTINGS
            ? RS_ATTACK_OPTION_DEFAULT
            : RS_ATTACK_OPTION_DEPENDS;

    core->player_ops =
        (struct RS_PlayerOps){ .player_attack_option = option, .npc_attack_option = option };
}

/* Whether "Attack" is a left click, a row of the menu, or not there: two settings, which only the
 * server says. (A script that sets one tells the server, and that says it back.) */
static void
set_attack_option(
    struct GameCore* core,
    int varp)
{
    int const code = VarPManager_GetClientcode(&core->varps, varp);
    int const option = RS_AttackOption_FromVarp(VarPManager_GetVarp(&core->varps, varp));

    if( core->revision->features.attack_option_model != TORIRS_ATTACK_OPTION_MODEL_SETTINGS )
        return;
    if( code == RS_ATTACK_OPTION_CLIENTCODE_PLAYER )
        RS_PlayerOps_SetPlayerAttackOption(&core->player_ops, option);
    else if( code == RS_ATTACK_OPTION_CLIENTCODE_NPC )
        RS_PlayerOps_SetNpcAttackOption(&core->player_ops, option);
}

/* `id` -1: any of them. */
static void
varp_told(
    void* core,
    int id)
{
    if( id >= 0 )
        set_attack_option(core, id);
    /* World is told by the write itself (scripts_changes.c, varp_written): a script's writes,
     * too. */
    RS_CS2Host_NotifyVarChanged(((struct GameCore*)core)->cs2, id);
}

void
GameCore_SetVarp(
    struct GameCore* core,
    int id,
    int value)
{
    assert(core);
    if( VarPManager_ApplyLarge(&core->varps, id, value) )
        varp_told(core, id);
}

void
GameCore_SetVarpLong(
    struct GameCore* core,
    int id,
    int64_t value)
{
    assert(core);
    if( VarPManager_ApplyLong(&core->varps, id, value) )
        varp_told(core, id);
}

void
GameCore_SyncVarps(struct GameCore* core)
{
    assert(core);
    VarPManager_ApplySyncEach(&core->varps, varp_told, core);
}

void
GameCore_ResetVarps(struct GameCore* core)
{
    assert(core);
    VarPManager_ResetAll(&core->varps);
    varp_told(core, -1);
}

/* ---- stats ---- */

void
GameCore_SetStat(
    struct GameCore* core,
    int stat,
    int level,
    int xp)
{
    assert(core);
    assert(stat >= 0);
    assert(stat < RS_PLAYER_STATS_SKILL_COUNT);
    RS_PlayerStats_SetXp(&core->stats, stat, xp);
    core->stats.current_level[stat] = level;
    RS_PlayerStats_RecomputeCombatLevel(&core->stats);
    RS_CS2Host_NotifyStatChanged(core->cs2, stat);
    GameCore_TellPluginsStatChanged(core, stat);
}

void
GameCore_SetRunEnergy(
    struct GameCore* core,
    int percent,
    int hundredths)
{
    assert(core);
    core->stats.run_energy = percent;
    core->stats.run_energy_raw = hundredths;
    core->cs2->misc_transmit_dirty = 1;
}

void
GameCore_SetRunWeight(
    struct GameCore* core,
    int weight)
{
    assert(core);
    core->stats.run_weight = weight;
    core->cs2->misc_transmit_dirty = 1;
}

/* ---- inventories ---- */

static void
inventory_told(
    struct GameCore* core,
    int inv)
{
    RS_CS2Host_NotifyInvChanged(core->cs2, inv);
    GameCore_TellPluginsInventoryChanged(core, inv);
}

void
GameCore_SetInventory(
    struct GameCore* core,
    int inv,
    int const* objs,
    int const* counts,
    int count)
{
    assert(core);
    assert(inv >= 0);
    (void)InvManager_ServerContainer(&core->invs, inv, count);
    InvManager_ApplyFull(&core->invs, inv, objs, counts, count);
    inventory_told(core, inv);
}

void
GameCore_SetInventorySlots(
    struct GameCore* core,
    int inv,
    struct PktUpdateInvPartialEntry const* slots,
    int count)
{
    assert(core);
    assert(inv >= 0);
    (void)InvManager_ServerContainer(&core->invs, inv, 0);
    for( int i = 0; i < count; i++ )
        InvManager_ApplyPartial(
            &core->invs, inv, &slots[i].slot, &slots[i].obj_id, &slots[i].count, 1);
    if( count > 0 )
        inventory_told(core, inv);
}

void
GameCore_EmptyInventory(
    struct GameCore* core,
    int inv)
{
    assert(core);
    InvManager_ApplyFull(&core->invs, inv, NULL, NULL, 0);
    inventory_told(core, inv);
}

/* ---- what v3's packet rules write ---- */

/* They ask for every record there is. These are not written for the packets of this file; whoever
 * builds the module such a record belongs to gives them its own. */
struct NotWritten
{
    struct UIIfTextStore if_texts;
    struct UIIfIntStore if_hides;
    struct UIIfIntStore if_colours;
    struct UIIfEventTable if_events;
    struct SessionEnd session_end;
    struct RS_ServerTick server_tick;
    struct RS_HintArrow hint_arrow;
    struct RS_NpcUpdateOrigin npc_update_origin;
    struct RS_InteractionMode interaction_mode;
};

static bool
applied(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    struct NotWritten not_written = { 0 };
    int const clock = core->cs2->client_clock;
    struct RS_ServerState const state = {
        .varps = &core->varps,
        .stats = &core->stats,
        .invs = &core->invs,
        .chat = &core->chat,
        .chat_clock = &clock,
        .social = &core->friends,
        .chat_filter_mode = core->chat_filters,
        .session_info = &Session_Records(core->session)->info,
        .player_ops = &core->player_ops,
        .rev_number = core->revision->protocol->number,
        .staff_mod_level = Session_Player(core->session).staff_mod_level,
        .if_texts = &not_written.if_texts,
        .if_hides = &not_written.if_hides,
        .if_colours = &not_written.if_colours,
        .if_events = &not_written.if_events,
        .session_end = &not_written.session_end,
        .server_tick = &not_written.server_tick,
        .hint_arrow = &not_written.hint_arrow,
        .npc_update_origin = &not_written.npc_update_origin,
        .interaction_mode = &not_written.interaction_mode,
        .worldviews = &core->world->views,
        .world = core->world->root,
        .esync = &core->world->sync,
    };
    enum RS_ServerStateApply const did = RS_ServerState_Apply(&state, packet);

    assert(did != RS_SERVER_STATE_PASS);
    return did == RS_SERVER_STATE_APPLIED;
}

void
GameCore_AddChat(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    assert(core);
    assert(packet);
    if( !applied(core, packet) )
        return;
    core->cs2->chat_transmit_dirty = 1;
    GameCore_TellPluginsChatMessage(core, packet);
    /* step 8: World: the words over a head */
}

void
GameCore_SetFriends(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    assert(core);
    assert(packet);
    if( !applied(core, packet) )
        return;
    core->cs2->friend_transmit_dirty = 1; /* one of them reads the filters, too */
}

void
GameCore_SetAccountInfo(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    assert(core);
    assert(packet);
    if( !applied(core, packet) )
        return;
    /* Nobody is told: in v3 only the layouts of 2004 have a node for the time to an update, or for
     * the swords. */
}

void
GameCore_SetMenuRules(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    assert(core);
    assert(packet);
    (void)applied(core, packet); /* nobody is told: the menu reads them when it opens */
}
