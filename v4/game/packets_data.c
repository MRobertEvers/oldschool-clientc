/* The packets that say what the player has: each calls the one function for what it changes. */
#include "game/core.h"
#include "game/rs_player_stats.h"
#include "game/rs_server_state.h"
#include "log/torirs_log.h"
#include "net/rev/revpacket.h"
#include "revision/revision.h"
#include "session/session.h"

#include <assert.h>

/* A packet names an inventory by its id and by the component that shows it. The first counts, if
 * there is one. The client of 2013 ([features] inv_component_mirror) draws by the second, so there
 * it is kept under both. `at`: where to write it. */
static int
resolve_inventory_ids(
    struct GameCore const* core,
    int inv,
    int component,
    int at[2])
{
    int const id = RS_ServerState_InvContainerId(inv, component);

    if( id < 0 )
    {
        TORIRS_LOG("packet: an inventory without a name\n");
        return 0;
    }
    at[0] = id;
    at[1] = component;
    return core->revision->profile.features.inv_component_mirror > 0 && inv > 0 && component >= 0
               ? 2
               : 1;
}

static void
handle_inventory_packet(
    struct GameCore* core,
    struct RevPacket const* packet)
{
    struct PktUpdateInvFull const* const full = &packet->_update_inv_full;
    struct PktUpdateInvPartial const* const slots = &packet->_update_inv_partial;
    struct PktUpdateInvStopTransmit const* const stop = &packet->_update_inv_stop_transmit;
    int at[2];

    if( packet->packet_type == PKT_NAME_UPDATE_INV_FULL )
        for( int i = resolve_inventory_ids(core, full->inv_id, full->component_id, at) - 1; i >= 0;
             i-- )
            GameCore_SetInventory(core, at[i], full->obj_ids, full->obj_counts, full->size);
    else if( packet->packet_type == PKT_NAME_UPDATE_INV_PARTIAL )
        for( int i = resolve_inventory_ids(core, slots->inv_id, slots->component_id, at) - 1;
             i >= 0;
             i-- )
            GameCore_SetInventorySlots(core, at[i], slots->entries, slots->count);
    else
        GameCore_EmptyInventory(
            core, RS_ServerState_InvContainerId(stop->inv_id, stop->component_id));
}

bool
GameCore_HandleDataPacket(
    struct GameCore* core,
    struct RevPacket* packet)
{
    assert(core);
    assert(packet);
    switch( packet->packet_type )
    {
    case PKT_NAME_VARP_SMALL:
        GameCore_SetVarp(core, packet->_varp_small.variable, packet->_varp_small.value);
        return true;
    case PKT_NAME_VARP_LARGE:
        GameCore_SetVarp(core, packet->_varp_large.variable, packet->_varp_large.value);
        return true;
    case PKT_NAME_VARP_LONG:
        GameCore_SetVarpLong(core, packet->_varp_long.variable, packet->_varp_long.value);
        return true;
    case PKT_NAME_VARP_SYNC:
        GameCore_SyncVarps(core);
        return true;
    case PKT_NAME_VARP_RESET:
        GameCore_ResetVarps(core);
        return true;

    case PKT_NAME_UPDATE_STAT:
        /* A skill that this client does not know. */
        if( packet->_update_stat.stat < RS_PLAYER_STATS_SKILL_COUNT )
            GameCore_SetStat(
                core,
                packet->_update_stat.stat,
                packet->_update_stat.level,
                packet->_update_stat.xp);
        return true;
    case PKT_NAME_UPDATE_RUNENERGY:
        GameCore_SetRunEnergy(
            core, packet->_update_run_energy.run_energy, packet->_update_run_energy.run_energy_raw);
        return true;
    case PKT_NAME_UPDATE_RUNWEIGHT:
        GameCore_SetRunWeight(core, packet->_update_runweight.run_weight);
        return true;

    case PKT_NAME_UPDATE_INV_FULL:
    case PKT_NAME_UPDATE_INV_PARTIAL:
    case PKT_NAME_UPDATE_INV_STOP_TRANSMIT:
        handle_inventory_packet(core, packet);
        return true;

    /* The clan's lines, the friends chat, groups and the exchange: GameCore_HandleScriptPacket. */
    case PKT_NAME_MESSAGE_GAME:
    case PKT_NAME_MESSAGE_PRIVATE:
    case PKT_NAME_MESSAGE_PRIVATE_ECHO:
    case PKT_NAME_MESSAGE_FRIENDCHANNEL:
        GameCore_AddChat(core, packet);
        return true;
    case PKT_NAME_UPDATE_FRIENDLIST:
    case PKT_NAME_UPDATE_IGNORELIST:
    case PKT_NAME_FRIENDLIST_LOADED:
    case PKT_NAME_CHAT_FILTER_SETTINGS:
        GameCore_SetFriends(core, packet);
        return true;

    case PKT_NAME_UPDATE_PID:
        Session_GetServerInfo(core->session)->pid = packet->_update_pid.local_player_index;
        return true;
    case PKT_NAME_UPDATE_REBOOT_TIMER:
    case PKT_NAME_SET_MULTIWAY:
    case PKT_NAME_ENABLE_TRACKING:
    case PKT_NAME_FINISH_TRACKING:
    case PKT_NAME_UNKNOWN_STRING:
    case PKT_NAME_SITE_SETTINGS:
    case PKT_NAME_SET_WEBSITE_TOKEN:
    case PKT_NAME_UPDATE_UID192:
        GameCore_SetAccountInfo(core, packet);
        return true;
    case PKT_NAME_SET_PLAYER_OP:
        GameCore_SetMenuRules(core, packet);
        return true;
    default:
        return false;
    }
}
