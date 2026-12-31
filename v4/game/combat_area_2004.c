#include "game/combat_area_2004.h"

#include "game/client_sprites.h"
#include "game/core.h"
#include "game/rs_minimenu_build.h"
#include "game/rs_player_ops.h"
#include "interface/gameframe.h"
#include "net/rev/gameproto_revisions.h"
#include "net/rev/pktnames.h"
#include "overlays/overlays.h"
#include "playerdata/menu_options.h"
#include "revision/revision.h"
#include "session/session.h"
#include "world/entities.h"
#include "world/game_world.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* The numbers of a player's operations, as the server counts them from 1. */
enum
{
    OP_DUEL = 1,
    OP_ATTACK = 2,
    OP_FOLLOW = 3,
    OP_TRADE = 4,
    OPS = 4
};

/* Frames of the cache's "headicons". */
enum
{
    ICON_WILDERNESS = 0,
    ICON_MULTI_COMBAT = 1,
    ICON_ARENA = 6
};

/* Pixels from the world's upper left corner. */
enum
{
    ICON_X = 472,
    ICON_Y = 296,
    ICON_Y_ABOVE = 258,
    LABEL_CENTRE_X = 484,
    LABEL_BASELINE = 329
};

struct CombatArea
{
    int wilderness_level; /* 0: it is not the wilderness */
    bool is_arena;        /* a ring of the Duel Arena, where a duel is fought */
    bool is_duel_lobby;   /* round the rings: here a player is challenged */
    bool is_tutorial_island;
};

static bool
is_within(
    int value,
    int first,
    int last)
{
    return value >= first && value <= last;
}

/* Six rings, two beside each other and three rows, all in one map square. */
static bool
is_in_arena_ring(
    int x,
    int z)
{
    int const x_in_square = x - 3328;
    int const z_in_square = z - 3200;

    return (is_within(x_in_square, 4, 29) || is_within(x_in_square, 36, 61)) &&
           (is_within(z_in_square, 6, 20) || is_within(z_in_square, 25, 39) ||
            is_within(z_in_square, 44, 58));
}

static int
find_wilderness_level(
    int x,
    int z)
{
    int const first_row = is_within(z, 3520, 6399)    ? 3520
                          : is_within(z, 9920, 12799) ? 9920 /* its dungeons */
                                                      : -1;

    return first_row >= 0 && is_within(x, 2944, 3391) ? (z - first_row) / 8 + 1 : 0;
}

/* The server says none of it. */
static bool
is_menu_fixed(struct GameCore const* core)
{
    return Interface_HasGameframe(core->interface) &&
           core->protocol->packetin_wire(PKT_NAME_SET_PLAYER_OP) < 0;
}

static struct CombatArea
find_combat_area(struct GameCore* core)
{
    struct World const* const map = GameWorld_GetRootMap(core->world);
    struct WorldEntity_Player const* const player =
        is_menu_fixed(core) ? GameWorld_LocalPlayer(core->world) : NULL;
    struct CombatArea area = { 0 };
    int x;
    int z;

    if( !player )
        return area;
    x = map->_base_tile_x + ((int)player->draw_position.x >> 7);
    z = map->_base_tile_z + ((int)player->draw_position.z >> 7);
    area.wilderness_level = find_wilderness_level(x, z);
    area.is_arena = is_in_arena_ring(x, z);
    area.is_duel_lobby = !area.is_arena && is_within(x, 3328, 3393) && is_within(z, 3203, 3325);
    area.is_tutorial_island = RS_Chat_InTutorialArea(x, z);
    return area;
}

/* ---- the sign ---- */

bool
GameCore_HasCombatAreaSign(struct GameCore* core)
{
    struct CombatArea const area = find_combat_area(core);

    return area.wilderness_level > 0 || area.is_arena;
}

static void
draw_icon(
    struct GameCore* core,
    int frame,
    int y)
{
    SceneId const icons = GameCore_GetClientSprite(core, STATIC_SPRITE_HEADICONS);

    if( icons <= 0 )
        return;
    Overlays_AddPluginItem(
        &core->overlays,
        &(struct UITreeEntityOverlay){ .kind = UITREE_ENTITY_OVERLAY_SPRITE,
                                       .x = core->picture.world_entry.x + ICON_X,
                                       .y = core->picture.world_entry.y + y,
                                       .scene_id = icons,
                                       .atlas_index = frame });
}

void
GameCore_DrawCombatAreaSign(struct GameCore* core)
{
    struct CombatArea const area = find_combat_area(core);
    int const font = Revision_FindFont(core->revision, "p12");
    struct UITreeEntityOverlay label = {
        .kind = UITREE_ENTITY_OVERLAY_TEXT,
        .x = core->picture.world_entry.x + LABEL_CENTRE_X,
        .y = core->picture.world_entry.y + LABEL_BASELINE,
        .color = 0xffffff00u,
    };

    if( area.wilderness_level == 0 && !area.is_arena )
        return;
    if( area.is_arena )
        snprintf(label.text, sizeof(label.text), "Arena");
    else
        snprintf(label.text, sizeof(label.text), "Level: %d", area.wilderness_level);
    draw_icon(core, area.is_arena ? ICON_ARENA : ICON_WILDERNESS, ICON_Y);
    if( RS_SessionInfo_Multiway(&Session_GetServerInfo(core->session)->info) == 1 )
        draw_icon(core, ICON_MULTI_COMBAT, ICON_Y_ABOVE);
    if( font < 0 )
        return;
    label.font_id = GameCore_LoadFont(core, font);
    Overlays_AddPluginItem(&core->overlays, &label);
}

/* ---- the menu ---- */

void
GameCore_SetFixedPlayerOps(struct GameCore* core)
{
    struct PlayerData* const player = core->player_data;
    struct CombatArea area;

    assert(core);
    if( !is_menu_fixed(core) )
        return;
    area = find_combat_area(core);
    for( int op = 1; op <= OPS; op++ )
        PlayerData_SetPlayerOption(player, op, "", false);
    PlayerData_SetPlayerOption(player, OP_FOLLOW, "Follow", false);
    if( !area.is_tutorial_island )
        PlayerData_SetPlayerOption(player, OP_TRADE, "Trade with", false);
    /* v3's builder makes "Attack" the default click by the two combat levels, as the original. */
    if( area.wilderness_level > 0 )
        PlayerData_SetPlayerOption(player, OP_ATTACK, "Attack", false);
    if( area.is_arena )
        PlayerData_SetPlayerOption(player, OP_ATTACK, "Fight", true);
    if( area.is_duel_lobby )
        PlayerData_SetPlayerOption(player, OP_DUEL, "Duel-with", false);
}

void
GameCore_OrderFixedPlayerRows(
    struct GameCore const* core,
    struct UIMinimenu* menu)
{
    assert(core);
    assert(menu);
    if( !is_menu_fixed(core) )
        return;
    for( int i = 0; i + 1 < menu->option_count; i++ )
    {
        struct UIMinimenuOption const trade = menu->options[i];
        struct UIMinimenuOption const follow = menu->options[i + 1];

        if( trade.pick.kind != UI_MINIMENU_PICK_PLAYER || trade.action_index != OP_TRADE - 1 ||
            follow.action_index != OP_FOLLOW - 1 ||
            follow.pick.secondary_id != trade.pick.secondary_id )
            continue;
        menu->options[i] = follow;
        menu->options[i + 1] = trade;
    }
}
