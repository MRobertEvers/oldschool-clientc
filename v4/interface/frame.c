#include "interface/frame.h"

#include "interface/interface.h"
#include "interface/interface_own.h"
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
Interface_FrameSlot(int slot)
{
    assert(slot >= 0);
    assert(slot < FRAME_SLOTS);
    return FRAME_GROUP << 16 | (slot + 1);
}

/* ---- made ---- */

void
Frame_Clear(struct Interface* ui)
{
    ui->frame = (struct Frame){ .tab = FIRST_TAB, .flashing = NO_TAB, .chat = -1 };
}

/* Under a region of the frame, as large as that. */
static void
push_slot(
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
            .component_id = Interface_FrameSlot(slot),
            .width = width,
            .height = height,
        });

    assert(node >= 0);
}

static void
push_slots(
    struct Interface* ui,
    int32_t region)
{
    struct UITree* const tree = ui->tree;

    if( UITree_CompType(tree, region) == UIELEM_BUILTIN_SIDEBAR )
    {
        assert(UITree_CompSidebar(tree, region)->tabno < FRAME_TABS);
        push_slot(tree, FRAME_SLOT_TAB + UITree_CompSidebar(tree, region)->tabno, region);
        return;
    }
    switch( UITree_CompSlotTag(tree, region) )
    {
    case UITREE_SLOT_MAIN_MODAL:
        push_slot(tree, FRAME_SLOT_OVERLAY, region);
        push_slot(tree, FRAME_SLOT_MAIN, region);
        break;
    case UITREE_SLOT_SIDE_MODAL:
        push_slot(tree, FRAME_SLOT_SIDE, region);
        break;
    case UITREE_SLOT_CHAT:
        push_slot(tree, FRAME_SLOT_TUTORIAL, region);
        push_slot(tree, FRAME_SLOT_CHAT, region);
        ui->frame.chat = region;
        break;
    default:
        break;
    }
}

int32_t
Interface_PlaceOfTop(struct Interface const* ui)
{
    assert(ui);
    return ui->top_place;
}

void
Interface_OpenFrame(struct Interface* ui)
{
    struct UITree* const tree = ui->tree;
    int count;

    assert(!ui->frame.made && "one in each session");
    ui->frame.made = true;
    ui->top = FRAME_GROUP;
    Interface_Layout(ui); /* how large each region is */
    count = (int)tree->component_count;
    /* tree-walk-exempt: once in a session, when its frame is made */
    for( int32_t node = 0; node < count; node++ )
        if( !UITree_CompFreed(tree, node) )
            push_slots(ui, node);
    UITree_LayoutInvalidate(tree);
}

bool
Interface_HasFrame(struct Interface const* ui)
{
    assert(ui);
    return ui->frame.made;
}

/* ---- what is in it ---- */

static bool
is_filled(
    struct Interface const* ui,
    int slot)
{
    return Interface_GroupInSlot(ui, Interface_FrameSlot(slot)) >= 0;
}

static void
hide_slot(
    struct Interface* ui,
    int slot,
    bool hidden)
{
    (void)UITree_SetMountHiddenAt(
        ui->tree, UITree_FindByComponentId(ui->tree, Interface_FrameSlot(slot)), hidden);
}

/* What is asked for, over a dialogue, over the tutorial's words. */
static void
choose_chat_slot(struct Interface* ui)
{
    hide_slot(ui, FRAME_SLOT_CHAT, ui->frame.asking);
    hide_slot(ui, FRAME_SLOT_TUTORIAL, ui->frame.asking || is_filled(ui, FRAME_SLOT_CHAT));
}

void
Frame_HandleSlot(
    struct Interface* ui,
    int slot)
{
    if( ui->frame.made && (slot == Interface_FrameSlot(FRAME_SLOT_CHAT) ||
                           slot == Interface_FrameSlot(FRAME_SLOT_TUTORIAL)) )
        choose_chat_slot(ui);
}

static void
mark_changed(struct Interface* ui)
{
    ui->frame.changed = true;
}

bool
Frame_TakeChanged(struct Interface* ui)
{
    bool const was = ui->frame.changed;

    ui->frame.changed = false;
    return was;
}

/* ---- the tabs ---- */

bool
Interface_SelectTab(
    struct Interface* ui,
    int tab)
{
    bool const flashed = ui->frame.flashing == tab;

    assert(ui);
    assert(tab >= 0);
    assert(tab < FRAME_TABS);
    if( flashed )
        ui->frame.flashing = NO_TAB;
    ui->frame.tab = tab;
    mark_changed(ui);
    return flashed;
}

int
Interface_SelectedTab(struct Interface const* ui)
{
    assert(ui);
    return ui->frame.tab;
}

void
Interface_FlashTab(
    struct Interface* ui,
    int tab)
{
    assert(ui);
    ui->frame.flashing = tab;
    /* He is to press it himself: so it is not the one that is seen. */
    if( tab == ui->frame.tab )
        ui->frame.tab = tab == FIRST_TAB ? 1 : FIRST_TAB;
    mark_changed(ui);
}

bool
Interface_StepFrame(
    struct Interface* ui,
    uint64_t step)
{
    bool const hidden = step % BLINK_STEPS >= BLINK_STEPS / 2;

    assert(ui);
    if( ui->frame.flashing == NO_TAB || hidden == ui->frame.flash_hidden )
        return false;
    ui->frame.flash_hidden = hidden;
    mark_changed(ui);
    return true;
}

int
Interface_FindTabForKey(
    struct Interface const* ui,
    int key)
{
    struct UITree const* const tree = ui->tree;

    for( int i = 0; ui->frame.made && i < tree->hotkey_count; i++ )
    {
        int32_t const node = tree->hotkeys[i].node_index;

        if( tree->hotkeys[i].osrs_key == key &&
            tree->hotkeys[i].effect == UITREE_HOTKEY_EFFECT_SELECT_TAB &&
            UITree_CompType(tree, node) == UIELEM_BUILTIN_TAB_ICONS &&
            is_filled(ui, FRAME_SLOT_TAB + UITree_CompTabIcon(tree, node)->tabno) )
            return UITree_CompTabIcon(tree, node)->tabno;
    }
    return -1;
}

/* ---- the chat box ---- */

bool
Interface_FindChatBox(
    struct Interface const* ui,
    struct FrameChatBox* box)
{
    int32_t const node = ui->frame.chat;

    assert(box);
    if( !ui->frame.made || node < 0 )
        return false;
    UITree_LayoutGetBounds(ui->tree, node, &box->x, &box->y, &box->width, &box->height);
    box->font = UITree_Chat(ui->tree, node)->font_id;
    box->prompt = UITree_Chat(ui->tree, node)->prompt;
    return true;
}

void
Interface_SetChatAsking(
    struct Interface* ui,
    bool asking)
{
    assert(ui);
    assert(ui->frame.made);
    if( asking == ui->frame.asking )
        return;
    ui->frame.asking = asking;
    choose_chat_slot(ui);
}

bool
Interface_IsChatCovered(struct Interface const* ui)
{
    assert(ui);
    if( ui->frame.asking )
        return false;
    return is_filled(ui, FRAME_SLOT_CHAT) || is_filled(ui, FRAME_SLOT_TUTORIAL);
}

bool
Interface_AnswerFrame(
    struct Interface* ui,
    struct UITreeHostRequest const* request,
    int* answer)
{
    int tab;

    assert(ui);
    assert(answer);
    if( !ui->frame.made )
        return false;
    switch( request->kind )
    {
    case UITREE_HOST_GET_SELECTED_TAB:
        /* Something else is there in its place: no tab has this number. */
        *answer = is_filled(ui, FRAME_SLOT_SIDE) ? NO_TAB : ui->frame.tab;
        return true;
    case UITREE_HOST_GET_TAB_ENABLED:
        tab = request->u.tab_enabled.tabno;
        *answer = tab >= 0 && tab < FRAME_TABS && is_filled(ui, FRAME_SLOT_TAB + tab);
        return true;
    case UITREE_HOST_GET_TAB_FLASH_HIDDEN:
        *answer = request->u.tab_enabled.tabno == ui->frame.flashing && ui->frame.flash_hidden;
        return true;
    default:
        return false;
    }
}
