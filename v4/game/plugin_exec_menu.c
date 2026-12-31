/* PluginExec, of the menu: a plugin adds rows, takes some away, and says their order. */
#include "game/core.h"
#include "game/input_part.h"
#include "game/plugin_part.h"
#include "game/rs_minimenu_build.h"
#include "interface/interface.h"
#include "mem/torirs_mem.h"
#include "plugins/plugins.h"
#include "revconfig/revconfig.h"
#include "ui/uitree_minimenu.h"
#include "world/game_world.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

_Static_assert(
    UITREE_MINIMENU_MAX_OPTIONS <= TORIRS_PLUGIN_MENU_ROWS_MAX,
    "a plugin is shown all rows of a menu");

/* ---- a row, as a plugin sees it ---- */

/* RuneLite's number for what a row does: plugins of players are written with those. -1: it has
 * none. */
static int
runelite_type(
    struct GameCore const* core,
    int action,
    bool if3)
{
    static struct
    {
        int action;
        int type;
    } const table[] = {
        { REVCONFIG_MINIMENU_OPNPC1,             9    },
        { REVCONFIG_MINIMENU_OPNPC2,             10   },
        { REVCONFIG_MINIMENU_OPNPC3,             11   },
        { REVCONFIG_MINIMENU_OPNPC4,             12   },
        { REVCONFIG_MINIMENU_OPNPC5,             13   },
        { REVCONFIG_MINIMENU_OPNPC6,             1003 },
        { REVCONFIG_MINIMENU_OPLOC1,             3    },
        { REVCONFIG_MINIMENU_OPLOC2,             4    },
        { REVCONFIG_MINIMENU_OPLOC3,             5    },
        { REVCONFIG_MINIMENU_OPLOC4,             6    },
        { REVCONFIG_MINIMENU_OPLOC5,             1001 },
        { REVCONFIG_MINIMENU_OPLOC6,             1002 },
        { REVCONFIG_MINIMENU_OPOBJ1,             18   },
        { REVCONFIG_MINIMENU_OPOBJ2,             19   },
        { REVCONFIG_MINIMENU_OPOBJ3,             20   },
        { REVCONFIG_MINIMENU_OPOBJ4,             21   },
        { REVCONFIG_MINIMENU_OPOBJ5,             22   },
        { REVCONFIG_MINIMENU_OPOBJ6,             1004 },
        { REVCONFIG_MINIMENU_OPPLAYER1,          44   },
        { REVCONFIG_MINIMENU_OPPLAYER2,          45   },
        { REVCONFIG_MINIMENU_OPPLAYER3,          46   },
        { REVCONFIG_MINIMENU_OPPLAYER4,          47   },
        { REVCONFIG_MINIMENU_OPPLAYER5,          48   },
        { REVCONFIG_MINIMENU_WALK,               23   },
        { REVCONFIG_MINIMENU_CANCEL,             1006 },
        { REVCONFIG_MINIMENU_IF_BUTTON_TOGGLE,   28   },
        { REVCONFIG_MINIMENU_IF_BUTTON_SELECT,   29   },
        { REVCONFIG_MINIMENU_RESUME_PAUSEBUTTON, 30   },
        { REVCONFIG_MINIMENU_CLOSE_MODAL,        26   },
        { REVCONFIG_MINIMENU_INV_BUTTON1,        39   },
        { REVCONFIG_MINIMENU_INV_BUTTON2,        40   },
        { REVCONFIG_MINIMENU_INV_BUTTON3,        41   },
        { REVCONFIG_MINIMENU_INV_BUTTON4,        42   },
        { REVCONFIG_MINIMENU_INV_BUTTON5,        43   },
        { REVCONFIG_MINIMENU_OPHELD1,            33   },
        { REVCONFIG_MINIMENU_OPHELD2,            34   },
        { REVCONFIG_MINIMENU_OPHELD3,            35   },
        { REVCONFIG_MINIMENU_OPHELD4,            36   },
        { REVCONFIG_MINIMENU_OPHELD5,            37   },
        { REVCONFIG_MINIMENU_OPHELD6,            1005 },
        { REVCONFIG_MINIMENU_OPHELDT_START,      38   },
        { REVCONFIG_MINIMENU_USEHELD_ONLOC,      1    },
        { REVCONFIG_MINIMENU_USEHELD_ONNPC,      7    },
        { REVCONFIG_MINIMENU_USEHELD_ONOBJ,      16   },
        { REVCONFIG_MINIMENU_USEHELD_ONPLAYER,   14   },
        { REVCONFIG_MINIMENU_USEHELD_ONHELD,     31   },
        { REVCONFIG_MINIMENU_TGT_BUTTON,         25   },
        { REVCONFIG_MINIMENU_TGT_LOC,            2    },
        { REVCONFIG_MINIMENU_TGT_NPC,            8    },
        { REVCONFIG_MINIMENU_TGT_OBJ,            17   },
        { REVCONFIG_MINIMENU_TGT_PLAYER,         15   },
        { REVCONFIG_MINIMENU_TGT_HELD,           32   },
    };

    if( action == REVCONFIG_MINIMENU_IF_BUTTON )
        return if3 ? 57 : 24;
    for( size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++ )
        if( table[i].action == action )
            return table[i].type;
    return PluginHost_OwnsMenuAction(core->plugins->host, action) ? 1500 : -1;
}

/* A row of the interface: which component, and which child of it that a script made. */
static void
fill_component_row(
    struct GameCore* core,
    struct UIMinimenuOption const* option,
    struct ToriRS_MenuRow* row)
{
    struct UITree const* const tree = Interface_Tree(core->interface);
    struct UIMinimenuPick const* const pick = &option->pick;
    bool const cell = pick->kind == UI_MINIMENU_PICK_INV_SLOT;
    int32_t const node = pick->has_node_identity
                             ? UITree_ResolveRef(
                                   tree,
                                   (struct UITreeNodeRef){ .tree_instance = tree->instance_id,
                                                           .index = pick->node_index,
                                                           .incarnation = pick->node_incarnation })
                             : -1;
    bool const made =
        node >= 0 && UITree_CompDynamic(tree, node) && UITree_CompParent(tree, node) >= 0;

    row->component_id = pick->id;
    if( cell )
    {
        row->slot = pick->secondary_id;
        row->target_id = pick->tertiary_id;
    }
    row->type = runelite_type(core, row->action, node < 0 || UITree_CompIf3(tree, node));
    if( row->type == 57 || row->type == 24 )
        row->identifier = option->action_index >= 0 ? option->action_index + 1 : 0;
    else if( cell )
        row->identifier = row->target_id;
    row->param0 = cell ? row->slot : made ? UITree_CompDynamicChildIndex(tree, node) : -1;
    row->param1 =
        made ? UITree_CompComponentId(tree, UITree_CompParent(tree, node)) : row->component_id;
}

static void
fill_row(
    struct GameCore* core,
    struct UIMinimenuOption const* option,
    struct ToriRS_MenuRow* row)
{
    struct UIMinimenuPick const* const pick = &option->pick;

    *row = (struct ToriRS_MenuRow){
        .text = option->text,
        .action = UIMinimenu_ActionNormalize(option->action),
        .pick_kind = (int)pick->kind,
        .npc_slot = -1,
        .player_pid = -1,
        .target_id = -1,
        .component_id = -1,
        .slot = -1,
    };
    if( pick->kind == UI_MINIMENU_PICK_UI || pick->kind == UI_MINIMENU_PICK_INV_SLOT )
    {
        fill_component_row(core, option, row);
        return;
    }
    row->type = runelite_type(core, row->action, true);
    if( pick->kind == UI_MINIMENU_PICK_NPC )
    {
        struct WorldEntity_NPC const* const npc =
            World_NpcGetByElementId(core->world->root, pick->id, NULL);

        row->npc_slot = npc ? npc->server_slot : -1;
        row->target_id = pick->secondary_id;
        row->identifier = row->npc_slot >= 0 ? row->npc_slot : 0;
    }
    else if( pick->kind == UI_MINIMENU_PICK_PLAYER )
    {
        row->player_pid = pick->secondary_id;
        row->identifier = row->player_pid >= 0 ? row->player_pid : 0;
    }
    else if( pick->kind == UI_MINIMENU_PICK_SCENERY || pick->kind == UI_MINIMENU_PICK_OBJ )
    {
        row->target_id = row->identifier = pick->secondary_id;
        row->param0 = pick->tertiary_id;
        row->param1 = pick->quaternary_id;
    }
    else if( pick->kind == UI_MINIMENU_PICK_TERRAIN )
    {
        row->param0 = pick->secondary_id;
        row->param1 = pick->tertiary_id;
    }
}

/* ---- the menu that is being built ---- */

static int
menu_add(
    void* core,
    void* menu,
    char const* text,
    int action)
{
    struct UIMinimenuPick const pick = { .kind = UI_MINIMENU_PICK_NONE };

    (void)core;
    return ((struct UIMinimenu*)menu)->option_count < UITREE_MINIMENU_MAX_OPTIONS &&
           UIMinimenu_AddOption(menu, text, action, -1, pick);
}

static int
menu_count(
    void* core,
    void* menu)
{
    (void)core;
    return ((struct UIMinimenu*)menu)->option_count;
}

static int
menu_drop(
    void* core,
    void* cursor,
    int index)
{
    struct UIMinimenu* const menu = cursor;

    (void)core;
    if( index < 0 || index >= menu->option_count )
        return 0;
    menu->option_count--;
    memmove(
        &menu->options[index],
        &menu->options[index + 1],
        (size_t)(menu->option_count - index) * sizeof(*menu->options));
    return 1;
}

static void
menu_set_text(
    void* core,
    void* cursor,
    int index,
    char const* text)
{
    struct UIMinimenu* const menu = cursor;

    (void)core;
    assert(index >= 0);
    assert(index < menu->option_count);
    snprintf(menu->options[index].text, sizeof(menu->options[index].text), "%s", text);
}

static void
menu_permute(
    void* core,
    void* cursor,
    int const* order,
    int count)
{
    struct UIMinimenu* const menu = cursor;
    size_t const size = (size_t)menu->option_count * sizeof(*menu->options);
    struct UIMinimenuOption* was;

    (void)core;
    assert(count <= menu->option_count);
    if( count == 0 )
    {
        menu->option_count = 0;
        return;
    }
    was = ToriMem_Alloc(ToriMem_Plugins(), size);
    assert(was);
    memcpy(was, menu->options, size);
    for( int i = 0; i < count; i++ )
    {
        assert(order[i] >= 0);
        assert(order[i] < menu->option_count);
        menu->options[i] = was[order[i]];
    }
    menu->option_count = count;
    ToriMem_Free(ToriMem_Plugins(), was);
}

static void
menu_row(
    void* core,
    void* menu,
    int index,
    struct ToriRS_MenuRow* out)
{
    fill_row(core, &((struct UIMinimenu*)menu)->options[index], out);
}

static int
menu_shown(
    void* core,
    struct ToriRS_Rect* out)
{
    struct UIMinimenu const* const menu = &((struct GameCore*)core)->pointer.minimenu;

    if( !menu->visible )
        return 0;
    *out = (struct ToriRS_Rect){ menu->x, menu->y, menu->width, menu->height };
    return 1;
}

/* ---- told ---- */

void
GameCore_PluginsBuildMenu(
    struct GameCore* core,
    struct UIMinimenu* menu,
    bool hover)
{
    struct ToriRS_MenuBuildEvent* event;

    if( !core->plugins )
        return;
    event = ToriMem_Alloc(ToriMem_Plugins(), sizeof(*event)); /* 24 KB: not cleared */
    assert(event);
    event->row_count = menu->option_count;
    event->hover_pass = hover;
    event->host_cursor = NULL;
    for( int i = 0; i < menu->option_count; i++ )
        fill_row(core, &menu->options[i], &event->rows[i]);
    if( !PluginHost_MenuBuild(core->plugins->host, menu, event, hover) )
        UIMinimenu_SortPriorityActions(menu);
    ToriMem_Free(ToriMem_Plugins(), event);
}

bool
GameCore_GivePluginsMenuRow(
    struct GameCore* core,
    struct UIMinimenuOption const* option,
    int x,
    int y)
{
    struct UITree const* const tree = Interface_Tree(core->interface);
    struct ToriRS_MenuRow row;

    if( !core->plugins )
        return false;
    fill_row(core, option, &row);
    row.action = option->action; /* a plugin's own row is known by the number as it is */
    if( PluginHost_MenuSelect(core->plugins->host, &row, x, y) )
        return true;
    if( option->action != RS_MINIMENU_ACTION_PLUGIN_WIDGET )
        return false;
    /* A control that a plugin made, if it is still that one. */
    if( option->pick.has_node_identity &&
        UITree_ResolveRef(
            tree,
            (struct UITreeNodeRef){ .tree_instance = tree->instance_id,
                                    .index = option->pick.node_index,
                                    .incarnation = option->pick.node_incarnation }) >= 0 )
        (void)PluginHost_WidgetOperation(
            core->plugins->host,
            UITree_CompPluginOwner(tree, option->pick.node_index),
            GameCore_PluginWidget(core, option->pick.node_index),
            UITree_CompPluginOpSerial(tree, option->pick.node_index),
            option->action_index + 1);
    return true;
}

void
PluginExec_Menu(struct ToriRS_PluginEngine* t)
{
    t->menu_add = menu_add;
    t->menu_count = menu_count;
    t->menu_drop = menu_drop;
    t->menu_set_text = menu_set_text;
    t->menu_permute = menu_permute;
    t->menu_row = menu_row;
    t->menu_shown = menu_shown;
}
