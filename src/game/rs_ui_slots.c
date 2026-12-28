#include "telemetry/telemetry.h"
#include "rs_ui_slots.h"
#include "mem/torirs_mem.h"
#include "torirs_env.h"

#include "app.h"
#include "engine/uitree_builder/task_slot_mount.h"
#include "ui/uitree.h"
#include "ui/uitree_role.h"
#include "ui/uitree_layout.h"

#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "log/torirs_log.h"

void
RS_UISlots_Init(struct RS_UISlots* slots)
{
    assert(slots);
    memset(slots, 0, sizeof(*slots));
    for( int i = 0; i < RS_UI_SLOTS_TAB_MAX; i++ )
    {
        slots->side_overlay_id[i] = -1;
        slots->side_owner_index[i] = -1;
    }
    slots->side_modal_id = -1;
    slots->main_modal_id = -1;
    slots->main_overlay_id = -1;
    slots->chat_com_id = -1;
    slots->tut_com_id = -1;
    slots->main_modal_index = -1;
    slots->main_overlay_index = -1;
    slots->side_modal_index = -1;
    slots->chat_index = -1;
    slots->flash_tab = -1;
    slots->modal_host_uid = -1;
}

int
RS_UISlots_ModalHost(struct RS_UISlots const* slots)
{
    assert(slots);
    return slots->modal_host_uid;
}

void
RS_UISlots_SetModalHost(
    struct RS_UISlots* slots,
    int component_uid)
{
    assert(slots);
    slots->modal_host_uid = component_uid;
}

bool
RS_UISlots_ClosingModalsBegin(struct RS_UISlots* slots)
{
    assert(slots);
    if( slots->closing_modals )
        return false;
    slots->closing_modals = 1;
    return true;
}

void
RS_UISlots_ClosingModalsEnd(struct RS_UISlots* slots)
{
    assert(slots);
    slots->closing_modals = 0;
}

void RS_UISlots_RebindTree(struct RS_UISlots* slots,struct UITree const* tree)
{
    int modes[RS_UI_CHAT_FILTER_COUNT];
    int const modal_host_uid = slots->modal_host_uid;
    int const closing_modals = slots->closing_modals;
    memcpy(modes,slots->chat_filter_mode,sizeof(modes));
    RS_UISlots_InitFromTree(slots,tree);
    memcpy(slots->chat_filter_mode,modes,sizeof(modes));
    slots->modal_host_uid = modal_host_uid;
    slots->closing_modals = closing_modals;
}

void
RS_UISlots_InitFromTree(
    struct RS_UISlots* slots,
    struct UITree const* tree)
{
    assert(slots);
    assert(tree);

    RS_UISlots_Init(slots);

    UITREE_SCAN_METER(tree);
    for( uint32_t i = 0; i < tree->component_count; i++ )
    {
        if( UITree_CompFreed(tree, i) )
            continue;

        if( UITree_CompType(tree, i) == UIELEM_BUILTIN_SIDEBAR )
        {
            int tabno = UITree_CompSidebar(tree, i)->tabno;
            if( tabno < 0 || tabno >= RS_UI_SLOTS_TAB_MAX )
                continue;
            slots->side_overlay_id[tabno] =
                UITree_CompSidebar(tree, i)->componentno >= 0 ? UITree_CompSidebar(tree, i)->componentno : -1;
            slots->side_owner_index[tabno] = (int32_t)i;
            if( UITree_CompSidebar(tree, i)->selected )
                slots->side_tab = tabno;
            continue;
        }

        switch( (enum UITreeSlotTag)UITree_CompSlotTag(tree, i) )
        {
        case UITREE_SLOT_MAIN_MODAL:
            slots->main_modal_index = (int32_t)i;
            break;
        case UITREE_SLOT_MAIN_OVERLAY:
            slots->main_overlay_index = (int32_t)i;
            break;
        case UITREE_SLOT_SIDE_MODAL:
            slots->side_modal_index = (int32_t)i;
            break;
        case UITREE_SLOT_CHAT:
            slots->chat_index = (int32_t)i;
            break;
        case UITREE_SLOT_TUT:
            /* Still a legal tag for a gameframe that wants to give the
             * tutorial component a region of its own; this client draws it in
             * the chat region instead (RS_UISlots_OpenTut), so there is
             * nothing to record. */
            break;
        case UITREE_SLOT_ORBS:
        case UITREE_SLOT_CHAT_BUTTON:
        case UITREE_SLOT_COMPASS_CLICK:
            /*
             * All three are stamped by the frame binder, not authored by a
             * profile, and none is a REGION this client mounts an interface
             * into -- an orb column, a chat filter button and the compass's
             * hit region are parts of a frame the provider already placed.
             * There is nothing here to record, and saying so explicitly is
             * what keeps the warning for the NEXT tag somebody adds: this
             * switch has no default on purpose.
             */
            break;
        case UITREE_SLOT_NONE:
            break;
        }
    }
}

/*
 * What the chat region should be showing.
 *
 * Two things compete for it and the order is the reference's: an IF_OPENCHAT
 * dialogue wins, and the tutorial-progress component shows only when there is
 * none (drawChat's `if (chatInterfaceId !== -1) ... else if (tutComId !== -1)`).
 * Every mutation of either goes through here so that closing the dialogue puts
 * the tutorial component back rather than leaving the region empty.
 */
int
RS_UISlots_ChatRegionIface(struct RS_UISlots const* slots)
{
    assert(slots);
    if( slots->chat_com_id != -1 )
        return slots->chat_com_id;
    return slots->tut_com_id;
}

int
RS_UISlots_TabFlashHidden(
    struct RS_UISlots const* slots,
    int tabno,
    uint64_t logic_cycle)
{
    assert(slots);
    if( tabno < 0 || slots->flash_tab != tabno )
        return 0;
    return RS_UISlots_FlashDark(logic_cycle);
}

int
RS_UISlots_FlashDark(uint64_t logic_cycle)
{
    /* Ten ticks lit, ten dark. */
    return (logic_cycle % 20) >= 10;
}

int
RS_UISlots_TabEnabled(
    struct RS_UISlots const* slots,
    int tabno)
{
    assert(slots);
    if( tabno < 0 || tabno >= RS_UI_SLOTS_TAB_MAX )
        return 0;
    return slots->side_overlay_id[tabno] != -1;
}

int
RS_UISlots_TabGiven(struct App* app, int tabno)
{
    char role[UITREE_ROLE_NAME_MAX];
    uint16_t role_id;
    int32_t node;

    assert(app);
    if( tabno < 0 || tabno >= RS_UI_SLOTS_TAB_MAX )
        return 0;

    /*
     * Rung 1. The gate is `side_owner_index` and not the overlay id: a lane
     * whose gameframe is the cache's own has no sidebar builtins at all, so
     * every overlay id is -1, and reading that as "the server took all
     * fourteen away" would blank a rail nobody had said anything about.
     */
    if( app->slots.side_owner_index[tabno] >= 0 &&
        !RS_UISlots_TabEnabled(&app->slots, tabno) )
        return 0;

    if( !app->tree )
        return 1;

    /* Rung 2. A name the PROFILE spells, numbered so it can be reached from a
     * tabno -- `panel_<name>` cannot be. */
    snprintf(role, sizeof(role), "sidetab_%d", tabno);
    role_id = UITree_RoleFind(&app->ui_roles, role);
    if( role_id == 0 )
        return 1;

    node = UITree_RoleNode(app->tree, &app->ui_roles, role_id);
    if( node < 0 )
        return 0;

    /*
     * The node's OWN hide, and not its ancestors'.
     *
     * On a cache gameframe an ancestor hide says something else entirely:
     * `sideN` is `hidden=yes` in the cache and unhidden for the SELECTED tab,
     * and a strip a display mode folds away is hidden with every icon in it.
     * Walking up would read either as "the player has not got this tab" and
     * blank thirteen icons out of fourteen.
     */
    return UITree_CompHide(app->tree, node) ? 0 : 1;
}

/* Wrapper protothread: run the mount, then relayout + CS1 re-request over
 * the new subtree. Enqueued on the app's serial packet queue so a mount a
 * packet triggers completes before the next packet is popped (and UI-driven
 * mounts serialize with packet exec the same way). */
struct Task_SlotMountRefresh
{
    struct ToriRS_Task task;
    struct pt pt;
    struct App* app;
    /* U5: the slot by what it IS -- a sidebar tab, or a region tag -- and
     * not by the node index it had when the mount was queued: a tree rebuilt
     * in between (RS_UISlots_RebindTree) moves the index, and the old one
     * names another node or none. Re-resolved when the mount runs. */
    int owner_tab;
    int owner_tag;
    int iface_id;
};

/* The node that owns slot (`tab`, `tag`) in the tree as it is now; -1 when
 * this tree has none. */
static int32_t
slot_owner_now(
    struct App const* app,
    int tab,
    int tag)
{
    int32_t idx = -1;

    if( tab >= 0 )
        idx = app->slots.side_owner_index[tab];
    else if( tag == UITREE_SLOT_MAIN_MODAL )
        idx = app->slots.main_modal_index;
    else if( tag == UITREE_SLOT_MAIN_OVERLAY )
        idx = app->slots.main_overlay_index;
    else if( tag == UITREE_SLOT_SIDE_MODAL )
        idx = app->slots.side_modal_index;
    else if( tag == UITREE_SLOT_CHAT )
        idx = app->slots.chat_index;
    if( idx < 0 || !app->tree || (uint32_t)idx >= app->tree->component_count ||
        UITree_CompFreed(app->tree, idx) )
        return -1;
    return idx;
}

static enum ToriRS_TaskStep
Task_SlotMountRefresh_Step(
    struct ToriRS_Task* base,
    struct ToriRS_IOBatch* io)
{
    struct Task_SlotMountRefresh* self = (struct Task_SlotMountRefresh*)base;

    PT_BEGIN(&self->pt);
    if( slot_owner_now(self->app, self->owner_tab, self->owner_tag) < 0 )
    {
        TORIRS_LOG(
            "rs_ui_slots: the slot (tab %d, tag %d) for iface %d is gone; skip\n",
            self->owner_tab,
            self->owner_tag,
            self->iface_id);
        PT_EXIT(&self->pt);
    }
    PT_TASK_AWAITSELF_IF(CreateTask_SlotMount(
        self->app,
        &self->app->builder,
        slot_owner_now(self->app, self->owner_tab, self->owner_tag),
        self->iface_id));
    App_RefreshAfterTreeMutation(self->app);
    PT_END(&self->pt);
}

static void
Task_SlotMountRefresh_Free(struct ToriRS_Task* base)
{
    ToriMem_Free(ToriMem_Ui(), base);
}

static struct ToriRS_TaskVTable Task_SlotMountRefresh_VTable = {
    .step = Task_SlotMountRefresh_Step,
    .free = Task_SlotMountRefresh_Free,
};

/* Queue a mount for one slot region on the serial packet queue. Never
 * blocks; the frame pump drives it. */
static void
slot_mount(
    struct App* app,
    int32_t owner_index,
    int iface_id)
{
    struct Task_SlotMountRefresh* task;

    assert(app);
    /* The dat1 lane's half of the rule in app_enqueue_open_sub: an open or a
     * close is the answer the "Please wait..." latch was waiting for. Before
     * the region test, because a slot with no mount region still answered. */
    if( app->tree )
        UITree_SetPausePending(app->tree, -1);
    if( owner_index < 0 )
    {
        if( iface_id > 0 )
            TORIRS_LOG("rs_ui_slots: no mount region for iface %d\n", iface_id);
        return;
    }
    if( !UITreeBuilder_Active(&app->builder) )
    {
        /* Cache-interface boot (dat2 path) has no RevConfig builder; slot
         * mounts there go through the CS2 openSub flow instead. */
        TORIRS_LOG("rs_ui_slots: slot mount requires the RevConfig build path\n");
        return;
    }

    task = ToriMem_Calloc(ToriMem_Ui(), 1, sizeof(*task));
    assert(task);
    task->task.vtable = &Task_SlotMountRefresh_VTable;
    strncpy(task->task.name, "SlotMountRefresh", sizeof(task->task.name) - 1);
    task->app = app;
    assert(app->tree);
    assert((uint32_t)owner_index < app->tree->component_count);
    {
        task->owner_tab = UITree_CompType(app->tree, owner_index) == UIELEM_BUILTIN_SIDEBAR ? UITree_CompSidebar(app->tree, owner_index)->tabno : -1;
        task->owner_tag = (int)UITree_CompSlotTag(app->tree, owner_index);
    }
    task->iface_id = iface_id;
    PT_INIT(&task->pt);
    TaskRunner_Post(&app->packet_runner, &task->task);
}

void
RS_UISlots_OpenMain(struct App* app, int iface_id)
{
    assert(app);
    app->slots.main_modal_id = iface_id > 0 ? iface_id : -1;
    slot_mount(app, app->slots.main_modal_index, iface_id);
}

void
RS_UISlots_OpenMainSide(struct App* app, int main_iface_id, int side_iface_id)
{
    assert(app);
    RS_UISlots_OpenMain(app, main_iface_id);
    RS_UISlots_OpenSide(app, side_iface_id);
}

void
RS_UISlots_OpenSide(struct App* app, int iface_id)
{
    assert(app);
    /* TORIRS_TAB_DEBUG=1 prints what the SERVER mounts where. The sidebar
     * panels a gameframe shows are mounted by IF_SETTAB / IF_OPENSIDE at
     * runtime, so nothing offline -- not the cache, not the scripts -- can say
     * which interface ends up on which tab. This is the only place that knows. */
    if( ToriTelemetry_DebugEnv("TORIRS_TAB_DEBUG") )
        TORIRS_LOG("TABDBG openside iface=%d\n", iface_id);
    app->slots.side_modal_id = iface_id > 0 ? iface_id : -1;
    slot_mount(app, app->slots.side_modal_index, iface_id);
    RedrawRequest_Raise(&app->redraw_request);
}

void
RS_UISlots_OpenChat(struct App* app, int iface_id)
{
    assert(app);
    /* Reference IF_OPENCHAT closes any open modals first. */
    if( app->slots.main_modal_id != -1 || app->slots.side_modal_id != -1 )
        RS_UISlots_CloseModal(app);
    /* DRIVE_STAMP: chat_opened -- a=component_id. The dat1 lane's dialogue
     * mount: osrs239 binds neither IF_OPENCHAT nor P_COUNTDIALOG and never
     * reaches here. Gated on iface_id > 0 the same way sub_mounted is -- a
     * non-positive iface_id clears the mount rather than opening one. */
    app->slots.chat_com_id = iface_id > 0 ? iface_id : -1;
    if( iface_id > 0 )
        APP_DRIVE_EVENT(app, RS_EVENT_CHAT_OPENED, app->slots.chat_com_id, 0, 0, 0);
    slot_mount(app, app->slots.chat_index, RS_UISlots_ChatRegionIface(&app->slots));
}

void
RS_UISlots_OpenOverlay(struct App* app, int iface_id)
{
    assert(app);
    app->slots.main_overlay_id = iface_id > 0 ? iface_id : -1;
    slot_mount(app, app->slots.main_overlay_index, iface_id);
    RedrawRequest_Raise(&app->redraw_request);
}

void
RS_UISlots_OpenTut(struct App* app, int iface_id)
{
    assert(app);
    app->slots.tut_com_id = iface_id > 0 ? iface_id : -1;
    slot_mount(app, app->slots.chat_index, RS_UISlots_ChatRegionIface(&app->slots));
    RedrawRequest_Raise(&app->redraw_request);
}

void
RS_UISlots_CloseModal(struct App* app)
{
    assert(app);
    if( app->slots.main_modal_id != -1 )
    {
        app->slots.main_modal_id = -1;
        slot_mount(app, app->slots.main_modal_index, -1);
    }
    if( app->slots.side_modal_id != -1 )
    {
        app->slots.side_modal_id = -1;
        slot_mount(app, app->slots.side_modal_index, -1);
    }
    if( app->slots.chat_com_id != -1 )
    {
        app->slots.chat_com_id = -1;
        /* Not -1: the tutorial component was underneath and comes back. */
        slot_mount(app, app->slots.chat_index, RS_UISlots_ChatRegionIface(&app->slots));
    }
    RedrawRequest_Raise(&app->redraw_request);
}

void
RS_UISlots_SetTab(struct App* app, int tabno, int iface_id)
{
    assert(app);
    if( tabno < 0 || tabno >= RS_UI_SLOTS_TAB_MAX )
        return;
    /* Wire format: 65535 clears the slot. */
    if( iface_id == 65535 )
        iface_id = -1;
    if( torirs_env_net_debug() )
        TORIRS_LOG("rs_ui_slots: settab tab=%d iface=%d owner=%d\n",
            tabno,
            iface_id,
            app->slots.side_owner_index[tabno]);
    if( ToriTelemetry_DebugEnv("TORIRS_TAB_DEBUG") )
        TORIRS_LOG("TABDBG settab tab=%d iface=%d\n", tabno, iface_id);
    app->slots.side_overlay_id[tabno] = iface_id > 0 ? iface_id : -1;
    slot_mount(app, app->slots.side_owner_index[tabno], iface_id);
}

void
RS_UISlots_SetSideTab(struct App* app, int tabno)
{
    assert(app);
    if( tabno < 0 || tabno >= RS_UI_SLOTS_TAB_MAX )
        return;
    if( app->slots.side_tab != tabno )
    {
        app->slots.side_tab = tabno;
        RedrawRequest_Raise(&app->redraw_request);
    }
}

/* Mode counts per filter, reference Client-TS gameLoop (public %4, private %3,
 * trade %3; report is a click-through, not a cycle). */
static int const k_chat_mode_count[RS_UI_CHAT_FILTER_COUNT] = { 4, 3, 3, 1 };

int
RS_UISlots_ChatFilterModeCount(int filter)
{
    if( filter < 0 || filter >= RS_UI_CHAT_FILTER_COUNT )
        return 0;
    return k_chat_mode_count[filter];
}

int
RS_UISlots_CycleChatFilter(
    struct RS_UISlots* slots,
    int filter)
{
    assert(slots);
    if( filter < 0 || filter >= RS_UI_CHAT_FILTER_COUNT )
        return 0;
    slots->chat_filter_mode[filter] =
        (slots->chat_filter_mode[filter] + 1) % k_chat_mode_count[filter];
    return slots->chat_filter_mode[filter];
}

/*
 * Set one filter outright, rather than stepping to the next.
 *
 * The step is what a LEFT click on the button does and the set is what a menu
 * row does -- "Public chat: Friends" names the mode it means, and reaching it
 * by cycling would be a different number of clicks depending on where you
 * started. Both exist because the frame decides which gesture it offers: the
 * modern layouts give the click to the chatbox switch and leave the modes to
 * the right-click menu.
 */
int
RS_UISlots_SetChatFilter(
    struct RS_UISlots* slots,
    int filter,
    int mode)
{
    assert(slots);
    if( filter < 0 || filter >= RS_UI_CHAT_FILTER_COUNT )
        return 0;
    if( mode < 0 || mode >= k_chat_mode_count[filter] )
        return 0;
    slots->chat_filter_mode[filter] = mode;
    return 1;
}
