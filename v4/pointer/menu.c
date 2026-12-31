#include "pointer/menu.h"

#include "game/rs_cs2_host.h" /* the modes and the properties */
#include "game/rs_minimenu_build.h"
#include "interface/item_cells.h"
#include "pointer/pointer.h"
#include "revconfig/revconfig.h"
#include "toridraw_font.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

enum
{
    STEP_MS = 20
};

_Static_assert(
    RS_CLIENTOP_MENU_ENTRY_MAX == UITREE_MINIMENU_MAX_OPTIONS,
    "scripts are told of every row that a menu can have");

int
Menu_FindScriptKind(struct UIMinimenuPick const* pick)
{
    assert(pick);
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

int
Menu_FindScriptEntryType(
    struct UIMinimenuPick const* pick,
    bool is_known)
{
    int const kind = Menu_FindScriptKind(pick);

    if( pick->kind == UI_MINIMENU_PICK_UI || pick->kind == UI_MINIMENU_PICK_INV_SLOT )
        return RS_MINIMENU_TYPE_COMPONENT;
    if( kind < 0 || kind == RS_CLIENTOP_TILE || !is_known )
        return RS_MINIMENU_TYPE_NONE;
    return kind == RS_CLIENTOP_NPC   ? RS_MINIMENU_TYPE_NPC
           : kind == RS_CLIENTOP_LOC ? RS_MINIMENU_TYPE_LOC
           : kind == RS_CLIENTOP_OBJ ? RS_MINIMENU_TYPE_OBJ
                                     : RS_MINIMENU_TYPE_PLAYER;
}

/* ---- the scripts' own rows ---- */

struct MenuScriptSubjects
Menu_BeginScriptSubjects(struct UIMinimenu const* menu)
{
    assert(menu);
    return (struct MenuScriptSubjects){ .rows = menu->option_count };
}

bool
Menu_NextScriptSubject(
    struct MenuScriptSubjects* subjects,
    struct UIMinimenu const* menu,
    struct UIMinimenuPick* pick)
{
    assert(subjects);
    assert(pick);
    while( subjects->at < subjects->rows )
    {
        int kind;

        *pick = menu->options[subjects->at++].pick;
        kind = Menu_FindScriptKind(pick);
        if( kind >= 0 && !(subjects->done & (1u << kind)) )
            return true;
    }
    return false;
}

void
Menu_AddScriptRows(
    struct MenuScriptSubjects* subjects,
    struct UIMinimenu* menu,
    struct RS_ClientOpState const* ops,
    struct UIMinimenuPick const* pick,
    char const* name)
{
    int const kind = Menu_FindScriptKind(pick);

    assert(subjects);
    assert(name);
    assert(kind >= 0);
    subjects->done |= 1u << kind;
    for( int slot = 0; slot < RS_CLIENTOP_SLOT_MAX; slot++ )
    {
        struct RS_ClientOpSlot const* const op = RS_ClientOpGet(ops, kind, slot);
        char text[UITREE_MINIMENU_OPTION_LEN];

        if( !op )
            continue;
        snprintf(text, sizeof(text), name[0] ? "%s @whi@%s" : "%s", op->label, name);
        (void)UIMinimenu_AddOption(
            menu, text, RS_MINIMENU_ACTION_CLIENTOP, RS_MINIMENU_CLIENTOP_INDEX(kind, slot), *pick);
    }
}

/* ---- the modes ---- */

#define PROPERTY(name) (1u << RS_MINIMENU_PROP_##name)

static unsigned
find_row_properties(struct UIMinimenuOption const* row)
{
    int const action = UIMinimenu_ActionNormalize(row->action);
    int const kind = Menu_FindScriptKind(&row->pick);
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
is_mode_active(
    int mode,
    bool shifted)
{
    return mode == RS_MINIMENU_MODE_ALWAYS ||
           (mode != RS_MINIMENU_MODE_NEVER && (mode == RS_MINIMENU_MODE_SHIFT) == shifted);
}

static bool
is_row_allowed(
    struct UIMinimenuOption const* row,
    unsigned char const* block_modes,
    unsigned char const* add_modes,
    bool shifted)
{
    unsigned const properties = find_row_properties(row);
    bool may = properties == 0;

    for( int i = 0; i < RS_MINIMENU_PROP_COUNT; i++ )
    {
        if( !(properties & (1u << i)) )
            continue;
        if( is_mode_active(block_modes[i], shifted) )
            return false;
        may |= is_mode_active(add_modes[i], shifted);
    }
    return may;
}

void
Menu_FilterRows(
    struct UIMinimenu* menu,
    unsigned char const* block_modes,
    unsigned char const* add_modes,
    bool shifted)
{
    int kept = 0;

    assert(menu);
    assert(block_modes);
    assert(add_modes);
    for( int i = 0; i < menu->option_count; i++ )
        if( is_row_allowed(&menu->options[i], block_modes, add_modes, shifted) )
            menu->options[kept++] = menu->options[i];
    menu->option_count = kept;
}

/* ---- its default row, which is the last ---- */

bool
Menu_ShouldOpenOnLeftClick(
    struct UIMinimenu const* menu,
    bool one_button)
{
    assert(menu);
    return menu->option_count > 2 && (one_button || menu->options[menu->option_count - 1].action ==
                                                        REVCONFIG_MINIMENU_FRIENDLIST_ADD);
}

int
Menu_FindDefaultHeading(struct UIMinimenu const* menu)
{
    struct UIMinimenuPick const* const pick =
        menu && menu->option_count > 0 ? &menu->options[menu->option_count - 1].pick : NULL;

    return pick && pick->kind == UI_MINIMENU_PICK_HEADING ? pick->id : -1;
}

/* ---- the one that is shown ---- */

/* The menu has one font, and v3 asks with its name. */
static int
measure_menu_text(
    void* font,
    int its_name,
    char const* text)
{
    (void)its_name;
    return font ? ToriDraw2D_MeasureString(font, text) : 0;
}

void
Pointer_OpenMenu(
    struct Pointer* p,
    struct ToriDraw_Font* font,
    bool by_finger,
    int x,
    int y,
    int canvas_width,
    int canvas_height)
{
    struct UIMinimenu* const menu = &p->interaction.minimenu;
    struct UIMinimenuLayout layout;
    int width = 0;

    assert(p);
    if( UIMinimenu_PrepareShowStyled(
            menu,
            font ? ToriDraw_FontLineBoxHeight(font) : 0,
            by_finger ? UI_MINIMENU_STYLE_TOUCH : UI_MINIMENU_STYLE_DESKTOP,
            measure_menu_text,
            font,
            &layout,
            &width) )
        UIMinimenu_ShowAt(menu, layout, width, x, y, canvas_width, canvas_height);
}

bool
Pointer_CloseMenu(struct Pointer* p)
{
    assert(p);
    if( !p->interaction.minimenu.visible )
        return false;
    UIMinimenu_Hide(&p->interaction.minimenu);
    return true;
}

bool
Pointer_HasInvalidMenuRow(
    struct Pointer const* p,
    struct Interface* ui,
    struct UITreeHost* asks)
{
    struct UIMinimenu const* const menu = &p->interaction.minimenu;

    assert(p);
    for( int i = 0; menu->visible && i < menu->option_count; i++ )
        if( !Interface_IsMenuOptionValid(ui, asks, &menu->options[i].pick) )
            return true;
    return false;
}

struct UIMinimenuOption
Pointer_SelectMenuRow(
    struct Pointer* p,
    int row,
    bool by_finger)
{
    struct UIMinimenu* const menu = &p->interaction.minimenu;

    assert(p);
    assert(row >= 0);
    assert(row < menu->option_count);
    if( by_finger )
        UIMinimenu_AfterimageShow(menu, row);
    return menu->options[row];
}

bool
Pointer_AdvanceSelectedRowFade(struct Pointer* p)
{
    struct UIMinimenu* const menu = &p->interaction.minimenu;

    assert(p);
    if( !UIMinimenu_AfterimageActive(menu) )
        return false;
    UIMinimenu_AfterimageTick(menu, STEP_MS);
    return true;
}
