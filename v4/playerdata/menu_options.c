#include "playerdata/menu_options.h"

#include "game/rs_attack_option.h"
#include "game/rs_interaction_mode.h"
#include "game/rs_player_ops.h"
#include "playerdata/player_data_internal.h"
#include "playerdata/variables.h"

#include <assert.h>
#include <string.h>

_Static_assert(
    (int)INTERACTION_VIEW_NONE == WORLDVIEW_SLOT_NONE,
    "a view that is not there has World's number for it");

void
PlayerData_ResetMenuOptions(
    struct PlayerData* data,
    bool has_attack_settings)
{
    int const attack = has_attack_settings ? RS_ATTACK_OPTION_DEFAULT : RS_ATTACK_OPTION_DEPENDS;

    assert(data);
    data->player_options =
        (struct RS_PlayerOps){ .player_attack_option = attack, .npc_attack_option = attack };
    RS_InteractionMode_Reset(&data->interaction_modes);
    memset(data->are_options_hidden, 0, sizeof(data->are_options_hidden));
}

struct RS_PlayerOps const*
PlayerData_GetPlayerOptions(struct PlayerData const* data)
{
    assert(data);
    return &data->player_options;
}

void
PlayerData_SetPlayerOption(
    struct PlayerData* data,
    int option,
    char const* text,
    bool is_default)
{
    assert(data);
    RS_PlayerOps_Set(&data->player_options, option - 1, text, is_default);
}

void
PlayerData_ApplyAttackVarp(
    struct PlayerData* data,
    int varp)
{
    int const code = PlayerData_GetVarpClientCode(data, varp);
    int const option = RS_AttackOption_FromVarp(PlayerData_GetVarp(data, varp));

    if( code == RS_ATTACK_OPTION_CLIENTCODE_PLAYER )
        RS_PlayerOps_SetPlayerAttackOption(&data->player_options, option);
    else if( code == RS_ATTACK_OPTION_CLIENTCODE_NPC )
        RS_PlayerOps_SetNpcAttackOption(&data->player_options, option);
}

void
PlayerData_HideOptions(
    struct PlayerData* data,
    enum MenuOptionOwner owner,
    bool are_hidden)
{
    assert(data);
    assert(owner < MENU_OPTION_OWNER_COUNT);
    data->are_options_hidden[owner] = are_hidden;
}

bool
PlayerData_AreOptionsHidden(
    struct PlayerData const* data,
    enum MenuOptionOwner owner)
{
    assert(data);
    assert(owner < MENU_OPTION_OWNER_COUNT);
    return data->are_options_hidden[owner];
}

/* ---- what a click may do ---- */

bool
PlayerData_SetInteractionModes(
    struct PlayerData* data,
    int boat,
    int view,
    struct InteractionModes const* modes)
{
    struct RS_InteractionMode* own;

    assert(data);
    own = &data->interaction_modes;
    if( modes && (modes->tile < 0 || modes->tile > 2 || modes->entity < 0 || modes->entity > 3) )
        return false;
    if( boat == INTERACTION_BOAT_ANY )
    {
        if( modes )
            RS_InteractionMode_SetDefaults(own, modes->tile, modes->entity);
    }
    else if( view == INTERACTION_VIEW_NONE && !modes )
        RS_InteractionMode_ForgetHeld(own, boat);
    else if( view == INTERACTION_VIEW_NONE )
        (void)RS_InteractionMode_Hold(own, boat, modes->tile, modes->entity);
    else if( !modes )
        RS_InteractionMode_ResetView(own, view);
    else
        RS_InteractionMode_SetView(own, view, modes->tile, modes->entity);
    return true;
}

void
PlayerData_ApplyKeptInteractionModes(
    struct PlayerData* data,
    int boat,
    int view)
{
    assert(data);
    (void)RS_InteractionMode_TakeHeld(&data->interaction_modes, boat, view);
}

void
PlayerData_ResetInteractionModesOfView(
    struct PlayerData* data,
    int view)
{
    assert(data);
    RS_InteractionMode_ResetView(&data->interaction_modes, view);
}

struct InteractionModes
PlayerData_GetInteractionModes(
    struct PlayerData const* data,
    int view)
{
    assert(data);
    return (struct InteractionModes){
        .tile = RS_InteractionMode_Tile(&data->interaction_modes, view),
        .entity = RS_InteractionMode_Entity(&data->interaction_modes, view)
    };
}
