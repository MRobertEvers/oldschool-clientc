/* The menu as the scripts and the settings have it, and what scripts are told of it. */
#include "game/core.h"
#include "game/rs_clientop.h"
#include "game/rs_cs2_host.h"
#include "game/rs_minimenu_build.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/ground.h"

#include <assert.h>
#include <stdio.h>

_Static_assert(
    RS_CLIENTOP_MENU_ENTRY_MAX == UITREE_MINIMENU_MAX_OPTIONS,
    "scripts are told of every row that a menu can have");

/* The key, or the one that a script holds down for a client that has none. */
static bool
is_shifted(struct GameCore* core)
{
    return core->cs2->client.simulated_shift || Device_IsKeyHeld(&core->device, TORIRSK_SHIFT);
}

/* What in the world a row is about. -1: nothing. */
static int
kind_of(struct UIMinimenuPick const* pick)
{
    switch( pick->kind )
    {
    case UI_MINIMENU_PICK_NPC:
        return RS_CLIENTOP_NPC;
    case UI_MINIMENU_PICK_SCENERY:
        return RS_CLIENTOP_LOC;
    case UI_MINIMENU_PICK_OBJ:
        return RS_CLIENTOP_OBJ;
    case UI_MINIMENU_PICK_PLAYER:
        return RS_CLIENTOP_PLAYER;
    case UI_MINIMENU_PICK_TERRAIN:
        return pick->secondary_id < 0 ? -1 : RS_CLIENTOP_TILE;
    default:
        return -1;
    }
}

/* ---- the scripts' own rows ("Tag", "Mark tile") ---- */

/* Once for each kind of thing that has a row: not five times for an npc with five operations. */
static void
add_scripts_rows(
    struct GameCore* core,
    struct UIMinimenu* menu)
{
    struct RS_ClientOpState* const ops = &core->cs2->tables->clientop;
    int const count = menu->option_count;
    unsigned seen = 0;

    for( int i = 0; i < count; i++ )
    {
        struct UIMinimenuPick const pick = menu->options[i].pick;
        int const kind = kind_of(&pick);
        struct RS_ClientOpContext about = { .name = "" };

        if( kind < 0 || (seen & (1u << kind)) ||
            (kind != RS_CLIENTOP_TILE && !GameCore_FindScriptSubject(core, kind, pick.id, &about)) )
            continue;
        seen |= 1u << kind;
        for( int slot = 0; slot < RS_CLIENTOP_SLOT_MAX; slot++ )
        {
            struct RS_ClientOpSlot const* const op = RS_ClientOpGet(ops, kind, slot);
            char text[UITREE_MINIMENU_OPTION_LEN];

            if( !op )
                continue;
            snprintf(
                text, sizeof(text), about.name[0] ? "%s @whi@%s" : "%s", op->label, about.name);
            (void)UIMinimenu_AddOption(
                menu,
                text,
                RS_MINIMENU_ACTION_CLIENTOP,
                RS_MINIMENU_CLIENTOP_INDEX(kind, slot),
                pick);
        }
    }
}

void
GameCore_RunScriptMenuRow(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    enum RS_ClientOpKind const kind = RS_MINIMENU_CLIENTOP_KIND(row->action_index);
    struct RS_ClientOpSlot const* const op = RS_ClientOpGet(
        &core->cs2->tables->clientop, kind, RS_MINIMENU_CLIENTOP_SLOT(row->action_index));
    struct World const* const world = GameWorld_Map(core->world, row->pick.view_id);
    struct RS_ClientOpContext about = {
        .kind = RS_CLIENTOP_TILE, .uid = -1, .type = -1, .count = -1, .layer = -1
    };

    if( !op || !world )
        return;
    if( kind == RS_CLIENTOP_TILE )
        about.coord = RS_CLIENTOP_COORD(
            row->pick.quaternary_id,
            world->_base_tile_x + row->pick.secondary_id,
            world->_base_tile_z + row->pick.tertiary_id);
    else if( !GameCore_FindScriptSubject(core, kind, row->pick.id, &about) )
        return;
    about.script_id = op->script_id;
    GameCore_QueueScriptAbout(core, op->script_id, &about);
}

/* ---- the modes: a row goes when a property of it is blocked, or none of them may be added ---- */

#define PROPERTY(name) (1u << RS_MINIMENU_PROP_##name)

static unsigned
properties_of(struct UIMinimenuOption const* row)
{
    int const action = UIMinimenu_ActionNormalize(row->action);
    int const kind = kind_of(&row->pick);
    unsigned const entity =
        kind < 0 || kind == RS_CLIENTOP_TILE
            ? 0
            : PROPERTY(ENTITY) | (kind == RS_CLIENTOP_PLAYER ? PROPERTY(PLAYER) : 0);

    if( row->action == RS_MINIMENU_ACTION_CLIENTOP )
        return entity | PROPERTY(GLOBAL);
    if( action == REVCONFIG_MINIMENU_WALK )
        return PROPERTY(WALK);
    if( action == REVCONFIG_MINIMENU_OPNPC6 || action == REVCONFIG_MINIMENU_OPLOC6 ||
        action == REVCONFIG_MINIMENU_OPOBJ6 )
        return entity | PROPERTY(EXAMINE);
    if( action == REVCONFIG_MINIMENU_USEHELD_ONLOC || action == REVCONFIG_MINIMENU_USEHELD_ONNPC ||
        action == REVCONFIG_MINIMENU_USEHELD_ONOBJ ||
        action == REVCONFIG_MINIMENU_USEHELD_ONPLAYER )
        return entity | PROPERTY(USE);
    if( action == REVCONFIG_MINIMENU_TGT_LOC || action == REVCONFIG_MINIMENU_TGT_NPC ||
        action == REVCONFIG_MINIMENU_TGT_OBJ || action == REVCONFIG_MINIMENU_TGT_PLAYER )
        return entity | PROPERTY(TARGET);
    return entity;
}

static bool
holds(
    int mode,
    bool shifted)
{
    return mode == RS_MINIMENU_MODE_ALWAYS ||
           (mode != RS_MINIMENU_MODE_NEVER && (mode == RS_MINIMENU_MODE_SHIFT) == shifted);
}

static bool
stays(
    struct RS_CS2ClientState const* client,
    struct UIMinimenuOption const* row,
    bool shifted)
{
    unsigned const properties = properties_of(row);
    bool may = properties == 0;

    for( int i = 0; i < RS_MINIMENU_PROP_COUNT; i++ )
    {
        if( !(properties & (1u << i)) )
            continue;
        if( holds(client->minimenu_block_mode[i], shifted) )
            return false;
        may |= holds(client->minimenu_add_mode[i], shifted);
    }
    return may;
}

void
GameCore_FilterMenu(
    struct GameCore* core,
    struct UIMinimenu* menu,
    bool opening)
{
    struct RS_CS2ClientState const* const client = &core->cs2->client;
    bool const shifted = is_shifted(core);
    int kept = 0;

    /* First: a tile's hang on "Walk here", which may be blocked. A menu that is not opened has them
     * only under the scripts' own shift: a click with the key held still walks. */
    if( shifted && (opening || client->simulated_shift) )
        add_scripts_rows(core, menu);
    for( int i = 0; i < menu->option_count; i++ )
        if( stays(client, &menu->options[i], shifted) )
            menu->options[kept++] = menu->options[i];
    menu->option_count = kept;
}

/* ---- what the pointer is on ---- */

static int
type_of(
    struct GameCore* core,
    struct UIMinimenuPick const* pick,
    struct RS_ClientOpContext* about)
{
    int const kind = kind_of(pick);

    *about = (struct RS_ClientOpContext){ .kind = RS_CLIENTOP_TILE,
                                          .script_id = -1,
                                          .uid = -1,
                                          .type = -1,
                                          .count = -1,
                                          .layer = -1,
                                          .coord = -1 };
    if( pick->kind == UI_MINIMENU_PICK_UI || pick->kind == UI_MINIMENU_PICK_INV_SLOT )
        return RS_MINIMENU_TYPE_COMPONENT;
    if( kind < 0 || kind == RS_CLIENTOP_TILE ||
        !GameCore_FindScriptSubject(core, kind, pick->id, about) )
        return RS_MINIMENU_TYPE_NONE;
    return kind == RS_CLIENTOP_NPC   ? RS_MINIMENU_TYPE_NPC
           : kind == RS_CLIENTOP_LOC ? RS_MINIMENU_TYPE_LOC
           : kind == RS_CLIENTOP_OBJ ? RS_MINIMENU_TYPE_OBJ
                                     : RS_MINIMENU_TYPE_PLAYER;
}

void
GameCore_TellScriptsHoveredTile(
    struct GameCore* core,
    bool over_world)
{
    struct ToriRS_PickResult const* const at = &core->picked.tile;
    struct World const* const world = GameWorld_BigMap(core->world);
    int const script = core->cs2->script_highlight_hover_tile;
    struct RS_ClientOpContext tile = { .kind = RS_CLIENTOP_TILE,
                                       .script_id = script,
                                       .uid = -1,
                                       .type = -1,
                                       .count = -1,
                                       .layer = -1,
                                       .coord = -1 };

    if( over_world && at->hover_tile_valid )
        tile.coord = RS_CLIENTOP_COORD(
            Ground_WalkedLevel(world, at->hover_tile_x, at->hover_tile_z, at->hover_tile_level) & 3,
            world->_base_tile_x + at->hover_tile_x,
            world->_base_tile_z + at->hover_tile_z);
    if( tile.coord == core->picked.told_coord )
        return;
    core->picked.told_coord = tile.coord;
    if( tile.coord >= 0 && script > 0 )
        GameCore_QueueScriptAbout(core, script, &tile);
}

void
GameCore_TellScriptsMenuEntry(
    struct GameCore* core,
    struct UIMinimenu const* menu)
{
    struct RS_ClientOpState* const ops = &core->cs2->tables->clientop;
    struct UIMinimenu const* const shown = &core->pointer.minimenu;
    struct UIMinimenu const* const rows = shown->visible ? shown : menu;
    int const count = menu ? menu->option_count : 0;
    struct UIMinimenuPick const none = { .kind = UI_MINIMENU_PICK_NONE };
    /* The last is what a left click does; the first is Cancel. */
    struct UIMinimenuPick const* const pick = count > 1 ? &menu->options[count - 1].pick : &none;
    struct RS_ClientOpContext about;
    int const type = type_of(core, pick, &about);

    snprintf(
        ops->mouseover_op,
        sizeof(ops->mouseover_op),
        "%s",
        count > 1 ? menu->options[count - 1].text : "");
    ops->mouseover_target[0] = '\0';
    ops->mouseover_opcount = count > 1 ? count - 1 : 0;
    ops->mouseover_component = type == RS_MINIMENU_TYPE_COMPONENT ? pick->id : -1;
    RS_ClientOpMouseoverSet(ops, &about, type);
    ops->menu_open = shown->visible; /* then the hover text is not drawn */
    ops->menu_entry_count = rows ? rows->option_count : 0;
    ops->menu_hovered_index = shown->visible ? shown->hovered_option : -1;
    for( int i = 0; i < ops->menu_entry_count; i++ )
    {
        int const row_type = type_of(core, &rows->options[i].pick, &about);

        RS_ClientOpMenuEntrySet(ops, i, row_type, &about);
    }
}
