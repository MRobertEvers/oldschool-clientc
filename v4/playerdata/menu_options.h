#ifndef V4_PLAYERDATA_MENU_OPTIONS_H
#define V4_PLAYERDATA_MENU_OPTIONS_H

/* What the server has said of the menu: the options of another player, whose options are not shown
 * at all, what a click may do in each view of the world, and whether "Attack" is a left click. It
 * is read when a menu is built. */
#include <stdbool.h>

struct PlayerData;
struct RS_PlayerOps;

/* As for a new login. `has_attack_settings`: this client has the two settings of
 * PlayerData_ApplyAttackVarp; without them "Attack" goes by the combat levels. */
void
PlayerData_ResetMenuOptions(
    struct PlayerData* data,
    bool has_attack_settings);

struct RS_PlayerOps const*
PlayerData_GetPlayerOptions(struct PlayerData const* data);
/* `option`: as the server counts them, from 1. "": there is none. `is_default`: a left click does
 * it. */
void
PlayerData_SetPlayerOption(
    struct PlayerData* data,
    int option,
    char const* text,
    bool is_default);
/* Whether "Attack" on a player and on an npc is a left click, a row of the menu, or not there: two
 * varps, which the cache marks. Nothing for any other varp. */
void
PlayerData_ApplyAttackVarp(
    struct PlayerData* data,
    int varp);

enum MenuOptionOwner
{
    OPTIONS_OF_NPCS,
    OPTIONS_OF_LOCS,
    OPTIONS_OF_ITEMS, /* on the ground */
    MENU_OPTION_OWNER_COUNT
};
void
PlayerData_HideOptions(
    struct PlayerData* data,
    enum MenuOptionOwner owner,
    bool are_hidden);
bool
PlayerData_AreOptionsHidden(
    struct PlayerData const* data,
    enum MenuOptionOwner owner);

/* ---- what a click may do in a view of the world: the map, or a boat's deck ---- */

/* The server's numbers: `tile` 0 to 2, `entity` 0 to 3. */
struct InteractionModes
{
    int tile;
    int entity;
};
enum
{
    INTERACTION_BOAT_ANY = -2, /* those of every view that has none of its own */
    INTERACTION_VIEW_NONE = -1
};
/* `boat`: the server's number of it. `view`: its place here, INTERACTION_VIEW_NONE while it has not
 * come: then they are kept for it. `modes` NULL: it has none of its own any more. False: there are
 * no such modes, and nothing is changed. */
bool
PlayerData_SetInteractionModes(
    struct PlayerData* data,
    int boat,
    int view,
    struct InteractionModes const* modes);
/* A boat has come, or gone. */
void
PlayerData_ApplyKeptInteractionModes(
    struct PlayerData* data,
    int boat,
    int view);
void
PlayerData_ResetInteractionModesOfView(
    struct PlayerData* data,
    int view);
struct InteractionModes
PlayerData_GetInteractionModes(
    struct PlayerData const* data,
    int view);

#endif
