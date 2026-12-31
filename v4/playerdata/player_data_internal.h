#ifndef V4_PLAYERDATA_PLAYER_DATA_INTERNAL_H
#define V4_PLAYERDATA_PLAYER_DATA_INTERNAL_H

/* PlayerData's own files alone. */
#include "game/rs_interaction_mode.h"
#include "game/rs_loot_store.h"
#include "game/rs_player_ops.h"
#include "game/rs_player_stats.h"
#include "game/rs_social.h"
#include "game/rs_ui_slots.h"
#include "inv/inv_manager.h"
#include "playerdata/menu_options.h"
#include "playerdata/player_data.h"
#include "playerdata/settings_2004.h"
#include "playerdata/variables.h"
#include "varc/varc_manager.h"
#include "varp/varp_manager.h"

/* Varps that were written, in their order, until somebody has taken them. */
struct VarpChanges
{
    struct VarpChange* list;
    int count;
    int taken; /* so many of them; all: the list begins anew */
    int capacity;
};

struct PlayerData
{
    struct VarPManager varps;
    struct VarpChanges varp_changes;
    struct VarCManager varcs;
    struct RS_PlayerStats stats;
    struct InvManager inventories;
    struct RS_Social friends;
    int chat_filters[RS_UI_CHAT_FILTER_COUNT];
    struct RS_PlayerOps player_options;
    struct RS_InteractionMode interaction_modes;
    bool are_options_hidden[MENU_OPTION_OWNER_COUNT];
    struct ClientSettings2004 settings_2004;
    struct LootStore loot;
};

void
PlayerData_InitVariables(struct PlayerData* data);
void
PlayerData_FreeVariables(struct PlayerData* data);

#endif
