/* What scripts have to do with the menu: their own rows, which rows they leave in, and what they
 * are told of it. */
#include "duelisteners/due_listeners.h"
#include "game/core.h"
#include "game/rs_clientop.h"
#include "game/rs_cs2_host.h"
#include "game/rs_minimenu_build.h"
#include "pointer/menu.h"
#include "world/entities.h"
#include "world/game_world.h"
#include "world/ground.h"

#include <assert.h>
#include <stdio.h>

/* The key, or the one that a script holds down for a client that has none. */
static bool
is_shifted(struct GameCore* core)
{
    return core->cs2->client.simulated_shift || Device_IsKeyHeld(&core->device, TORIRSK_SHIFT);
}

/* ---- the scripts' own rows ("Tag", "Mark tile") ---- */

static void
add_script_rows(
    struct GameCore* core,
    struct UIMinimenu* menu)
{
    struct MenuScriptSubjects subjects = Menu_BeginScriptSubjects(menu);
    struct UIMinimenuPick pick;

    while( Menu_NextScriptSubject(&subjects, menu, &pick) )
    {
        int const kind = Menu_FindScriptKind(&pick);
        struct RS_ClientOpContext about = { .name = "" };

        if( kind == RS_CLIENTOP_TILE || GameCore_FindScriptSubject(core, kind, pick.id, &about) )
            Menu_AddScriptRows(&subjects, menu, &core->cs2->tables->clientop, &pick, about.name);
    }
}

void
GameCore_RunScriptMenuOption(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    enum RS_ClientOpKind const kind = RS_MINIMENU_CLIENTOP_KIND(row->action_index);
    struct RS_ClientOpSlot const* const op = RS_ClientOpGet(
        &core->cs2->tables->clientop, kind, RS_MINIMENU_CLIENTOP_SLOT(row->action_index));
    struct World const* const world = GameWorld_GetMap(core->world, row->pick.view_id);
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
    DueListeners_AddScript(core->due_listeners, op->script_id, &about);
}

/* ---- which stay ---- */

void
GameCore_FilterMenu(
    struct GameCore* core,
    struct UIMinimenu* menu,
    bool opening)
{
    struct RS_CS2ClientState const* const client = &core->cs2->client;
    bool const shifted = is_shifted(core);

    /* First: a tile's hang on "Walk here", which may be blocked. A menu that is not opened has them
     * only under the scripts' own shift: a click with the key held still walks. */
    if( shifted && (opening || client->simulated_shift) )
        add_script_rows(core, menu);
    Menu_FilterRows(menu, client->minimenu_block_mode, client->minimenu_add_mode, shifted);
}

/* ---- what the pointer is on ---- */

static int
find_script_entry(
    struct GameCore* core,
    struct UIMinimenuPick const* pick,
    struct RS_ClientOpContext* about)
{
    int const kind = Menu_FindScriptKind(pick);

    *about = (struct RS_ClientOpContext){ .kind = RS_CLIENTOP_TILE,
                                          .script_id = -1,
                                          .uid = -1,
                                          .type = -1,
                                          .count = -1,
                                          .layer = -1,
                                          .coord = -1 };
    return Menu_FindScriptEntryType(
        pick,
        kind >= 0 && kind != RS_CLIENTOP_TILE &&
            GameCore_FindScriptSubject(core, kind, pick->id, about));
}

void
GameCore_NotifyScriptsHoveredTile(
    struct GameCore* core,
    bool over_world)
{
    struct ToriRS_PickResult const* const at = &core->pointer.picked.tile;
    struct World const* const world = GameWorld_GetRootMap(core->world);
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
            Ground_GetWalkedLevel(world, at->hover_tile_x, at->hover_tile_z, at->hover_tile_level) &
                3,
            world->_base_tile_x + at->hover_tile_x,
            world->_base_tile_z + at->hover_tile_z);
    if( tile.coord == core->pointer.picked.notified_coord )
        return;
    core->pointer.picked.notified_coord = tile.coord;
    if( tile.coord >= 0 && script > 0 )
        DueListeners_AddScript(core->due_listeners, script, &tile);
}

void
GameCore_NotifyScriptsMenuEntry(
    struct GameCore* core,
    struct UIMinimenu const* menu)
{
    struct RS_ClientOpState* const ops = &core->cs2->tables->clientop;
    struct UIMinimenu const* const shown = &core->pointer.interaction.minimenu;
    struct UIMinimenu const* const rows = shown->visible ? shown : menu;
    int const count = menu ? menu->option_count : 0;
    struct UIMinimenuPick const none = { .kind = UI_MINIMENU_PICK_NONE };
    /* The last is what a left click does; the first is Cancel. */
    struct UIMinimenuPick const* const pick = count > 1 ? &menu->options[count - 1].pick : &none;
    struct RS_ClientOpContext about;
    int const type = find_script_entry(core, pick, &about);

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
        int const row_type = find_script_entry(core, &rows->options[i].pick, &about);

        RS_ClientOpMenuEntrySet(ops, i, row_type, &about);
    }
}
