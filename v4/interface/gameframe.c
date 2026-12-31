#include "interface/gameframe.h"

#include "interface/interface.h"
#include "interface/interface_internal.h"
#include "ui/uitree_host.h"
#include "ui/uitree_layout.h"

#include <assert.h>

enum
{
    FRAME_GROUP = 0x7ffe, /* no interface has so high a number */
    NO_TAB = -1,
    BLINK_STEPS = 20, /* seen for half of it */
    FIRST_TAB = 3     /* the inventory */
};

int
Interface_GetGameframeSlotId(int slot)
{
    assert(slot >= 0);
    assert(slot < FRAME_SLOTS);
    return FRAME_GROUP << 16 | (slot + 1);
}

/* ---- made ---- */

void
Interface_ResetGameframe(struct Interface* ui)
{
    ui->gameframe = (struct InterfaceGameframe){ .selected_tab = FIRST_TAB,
                                                 .flashing_tab = NO_TAB,
                                                 .chat_node = -1 };
}

/* Under a region of the frame, as large as that. */
static void
add_slot(
    struct UITree* tree,
    int slot,
    int32_t region)
{
    int width = 0;
    int height = 0;
    int32_t node;

    UITree_LayoutGetBounds(tree, region, NULL, NULL, &width, &height);
    node = UITree_Push(
        tree,
        region,
        &(struct UITreeNodeSpec){
            .type = UIELEM_RS_LAYER,
            .component_id = Interface_GetGameframeSlotId(slot),
            .width = width,
            .height = height,
        });

    assert(node >= 0);
}

static void
add_region_slots(
    struct Interface* ui,
    int32_t region)
{
    struct UITree* const tree = ui->tree;

    if( UITree_CompType(tree, region) == UIELEM_BUILTIN_SIDEBAR )
    {
        assert(UITree_CompSidebar(tree, region)->tabno < FRAME_TABS);
        add_slot(tree, FRAME_SLOT_TAB + UITree_CompSidebar(tree, region)->tabno, region);
        return;
    }
    switch( UITree_CompSlotTag(tree, region) )
    {
    case UITREE_SLOT_MAIN_MODAL:
        add_slot(tree, FRAME_SLOT_OVERLAY, region);
        add_slot(tree, FRAME_SLOT_MAIN, region);
        break;
    case UITREE_SLOT_SIDE_MODAL:
        add_slot(tree, FRAME_SLOT_SIDE, region);
        break;
    case UITREE_SLOT_CHAT:
        add_slot(tree, FRAME_SLOT_TUTORIAL, region);
        add_slot(tree, FRAME_SLOT_CHAT, region);
        ui->gameframe.chat_node = region;
        break;
    default:
        break;
    }
}

int32_t
Interface_GetTopLayer(struct Interface const* ui)
{
    assert(ui);
    return ui->top_layer;
}

void
Interface_InitGameframe(struct Interface* ui)
{
    struct UITree* const tree = ui->tree;
    int count;

    assert(!ui->gameframe.is_built && "one in each session");
    ui->gameframe.is_built = true;
    ui->top = FRAME_GROUP;
    Interface_UpdateLayout(ui); /* how large each region is */
    count = (int)tree->component_count;
    /* tree-walk-exempt: once in a session, when its frame is made */
    for( int32_t node = 0; node < count; node++ )
        if( !UITree_CompFreed(tree, node) )
            add_region_slots(ui, node);
    UITree_LayoutInvalidate(tree);
}

bool
Interface_HasGameframe(struct Interface const* ui)
{
    assert(ui);
    return ui->gameframe.is_built;
}

/* ---- what is in it ---- */

static bool
is_slot_filled(
    struct Interface const* ui,
    int slot)
{
    return Interface_GroupInSlot(ui, Interface_GetGameframeSlotId(slot)) >= 0;
}

static void
set_slot_hidden(
    struct Interface* ui,
    int slot,
    bool hidden)
{
    (void)UITree_SetMountHiddenAt(
        ui->tree, UITree_FindByComponentId(ui->tree, Interface_GetGameframeSlotId(slot)), hidden);
}

/* What is asked for, over a dialogue, over the tutorial's words. */
static void
update_chat_slots(struct Interface* ui)
{
    set_slot_hidden(ui, FRAME_SLOT_CHAT, ui->gameframe.input_prompt_open);
    set_slot_hidden(
        ui,
        FRAME_SLOT_TUTORIAL,
        ui->gameframe.input_prompt_open || is_slot_filled(ui, FRAME_SLOT_CHAT));
}

void
Interface_UpdateChatSlots(
    struct Interface* ui,
    int slot)
{
    if( ui->gameframe.is_built && (slot == Interface_GetGameframeSlotId(FRAME_SLOT_CHAT) ||
                                   slot == Interface_GetGameframeSlotId(FRAME_SLOT_TUTORIAL)) )
        update_chat_slots(ui);
}

static void
mark_changed(struct Interface* ui)
{
    ui->gameframe.changed = true;
}

bool
Interface_TakeGameframeChanged(struct Interface* ui)
{
    bool const was = ui->gameframe.changed;

    ui->gameframe.changed = false;
    return was;
}

/* ---- the tabs ---- */

bool
Interface_SelectTab(
    struct Interface* ui,
    int tab)
{
    bool const flashed = ui->gameframe.flashing_tab == tab;

    assert(ui);
    assert(tab >= 0);
    assert(tab < FRAME_TABS);
    if( flashed )
        ui->gameframe.flashing_tab = NO_TAB;
    ui->gameframe.selected_tab = tab;
    mark_changed(ui);
    return flashed;
}

int
Interface_SelectedTab(struct Interface const* ui)
{
    assert(ui);
    return ui->gameframe.selected_tab;
}

void
Interface_FlashTab(
    struct Interface* ui,
    int tab)
{
    assert(ui);
    ui->gameframe.flashing_tab = tab;
    /* He is to press it himself: so it is not the one that is seen. */
    if( tab == ui->gameframe.selected_tab )
        ui->gameframe.selected_tab = tab == FIRST_TAB ? 1 : FIRST_TAB;
    mark_changed(ui);
}

bool
Interface_StepFlashingTab(
    struct Interface* ui,
    uint64_t step)
{
    bool const hidden = step % BLINK_STEPS >= BLINK_STEPS / 2;

    assert(ui);
    if( ui->gameframe.flashing_tab == NO_TAB || hidden == ui->gameframe.flash_hidden )
        return false;
    ui->gameframe.flash_hidden = hidden;
    mark_changed(ui);
    return true;
}

int
Interface_FindTabForKey(
    struct Interface const* ui,
    int key)
{
    struct UITree const* const tree = ui->tree;

    for( int i = 0; ui->gameframe.is_built && i < tree->hotkey_count; i++ )
    {
        int32_t const node = tree->hotkeys[i].node_index;

        if( tree->hotkeys[i].osrs_key == key &&
            tree->hotkeys[i].effect == UITREE_HOTKEY_EFFECT_SELECT_TAB &&
            UITree_CompType(tree, node) == UIELEM_BUILTIN_TAB_ICONS &&
            is_slot_filled(ui, FRAME_SLOT_TAB + UITree_CompTabIcon(tree, node)->tabno) )
            return UITree_CompTabIcon(tree, node)->tabno;
    }
    return -1;
}

/* ---- the chat box ---- */

bool
Interface_FindChatBox(
    struct Interface const* ui,
    struct GameframeChatBox* box)
{
    int32_t const node = ui->gameframe.chat_node;

    assert(box);
    if( !ui->gameframe.is_built || node < 0 )
        return false;
    UITree_LayoutGetBounds(ui->tree, node, &box->x, &box->y, &box->width, &box->height);
    box->font = UITree_Chat(ui->tree, node)->font_id;
    box->prompt = UITree_Chat(ui->tree, node)->prompt;
    return true;
}

void
Interface_SetInputPromptOpen(
    struct Interface* ui,
    bool asking)
{
    assert(ui);
    assert(ui->gameframe.is_built);
    if( asking == ui->gameframe.input_prompt_open )
        return;
    ui->gameframe.input_prompt_open = asking;
    update_chat_slots(ui);
}

bool
Interface_IsChatCovered(struct Interface const* ui)
{
    assert(ui);
    if( ui->gameframe.input_prompt_open )
        return false;
    return is_slot_filled(ui, FRAME_SLOT_CHAT) || is_slot_filled(ui, FRAME_SLOT_TUTORIAL);
}

bool
Interface_AnswerGameframeRequest(
    struct Interface* ui,
    struct UITreeHostRequest const* request,
    int* answer)
{
    int tab;

    assert(ui);
    assert(answer);
    if( !ui->gameframe.is_built )
        return false;
    switch( request->kind )
    {
    case UITREE_HOST_GET_SELECTED_TAB:
        /* Something else is there in its place: no tab has this number. */
        *answer = is_slot_filled(ui, FRAME_SLOT_SIDE) ? NO_TAB : ui->gameframe.selected_tab;
        return true;
    case UITREE_HOST_GET_TAB_ENABLED:
        tab = request->u.tab_enabled.tabno;
        *answer = tab >= 0 && tab < FRAME_TABS && is_slot_filled(ui, FRAME_SLOT_TAB + tab);
        return true;
    case UITREE_HOST_GET_TAB_FLASH_HIDDEN:
        *answer = request->u.tab_enabled.tabno == ui->gameframe.flashing_tab &&
                  ui->gameframe.flash_hidden;
        return true;
    default:
        return false;
    }
}
