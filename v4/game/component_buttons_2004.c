#include "game/component_buttons_2004.h"

#include "game/chat_changes.h"
#include "game/combat_area_2004.h"
#include "game/core.h"
#include "game/gameframe_changes.h"
#include "game/interface_changes.h"
#include "game/music_2004.h"
#include "game/player_names_2004.h"
#include "game/rs_clientcode.h"
#include "game/rs_cs2_host.h"
#include "game/sound_changes.h"
#include "interface/client_components.h"
#include "interface/component_values.h"
#include "interface/interface.h"
#include "interface/item_cells.h"
#include "interface/nodes.h"
#include "net/net_out.h"
#include "playerdata/variables.h"
#include "session/session.h"
#include "ui/uitree_minimenu.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

#define OUT net->rev, net->opcode_cipher, buf, sizeof(buf)

enum
{
    CARET_STEPS = 20, /* seen for half of it */
    CYCLES_A_SECOND = 50,
    CODE_BANK = RS_CC_BANKMODE, /* its items can also be moved between two others */
    /* What a varp says to the client itself, by the cache's number for it. */
    VARP_MUSIC_VOLUME = 3,
    VARP_SOUND_VOLUME = 4,
    VARP_ONE_BUTTON = 5,
    VARP_PLAIN_SPEECH = 6,
    VARP_SPLIT_LETTERS = 8,
    VARP_BANK_INSERTS = 9,
    VOLUME_OFF = 4,
    VOLUME_FULL_PERCENT = 100 /* of a hundred */
};

/* ---- the buttons that the client knows ---- */

static void
open_name_prompt(
    struct GameCore* core,
    enum RS_ChatSocialInput name_for,
    char const* words)
{
    ChatBox_OpenNamePrompt(&core->chat_box, &core->chat, name_for, words);
}

/* True: the server is told of the click, too. */
static bool
handle_client_button(
    struct GameCore* core,
    int code)
{
    bool const has_friends = core->friends.server_status == RS_SOCIAL_SERVER_CONNECTED;

    if( code >= RS_CC_CHANGE_HEAD_L && code <= RS_CC_SWITCH_TO_FEMALE )
    {
        GameCore_HandleDesignButton(core, code);
        return false;
    }
    if( code >= RS_CC_REPORT_RULE1 && code <= RS_CC_REPORT_RULE12 )
    {
        GameCore_SendReport(core, code - RS_CC_REPORT_RULE1);
        return false;
    }
    switch( code )
    {
    case RS_CC_LOGOUT:
        return true;
    case RS_CC_ACCEPT_DESIGN:
        GameCore_SendDesign(core);
        return true;
    case RS_CC_ADD_FRIEND:
        if( has_friends )
            open_name_prompt(
                core, RS_CHAT_SOCIAL_ADD_FRIEND, "Enter name of friend to add to list");
        return false;
    case RS_CC_DEL_FRIEND:
        if( has_friends )
            open_name_prompt(
                core, RS_CHAT_SOCIAL_DEL_FRIEND, "Enter name of friend to delete from list");
        return false;
    case RS_CC_ADD_IGNORE:
        open_name_prompt(core, RS_CHAT_SOCIAL_ADD_IGNORE, "Enter name of player to add to list");
        return false;
    case RS_CC_DEL_IGNORE:
        open_name_prompt(
            core, RS_CHAT_SOCIAL_DEL_IGNORE, "Enter name of player to delete from list");
        return false;
    case RS_CC_MOD_MUTE:
        core->report.mute_selected = !core->report.mute_selected;
        core->client_components_dirty = true;
        return false;
    default:
        return false;
    }
}

static void
set_button_varp(
    struct GameCore* core,
    int32_t node,
    bool toggles)
{
    struct ButtonVarp of;

    if( !Interface_FindButtonVarp(core->interface, node, toggles, &of) )
        return;
    GameCore_SetVarpOptimistic(
        core, of.varp, toggles ? 1 - PlayerData_GetVarp(core->player_data, of.varp) : of.target);
}

bool
GameCore_PressButton2004(
    struct GameCore* core,
    struct UIMinimenuOption const* row,
    int32_t node)
{
    int const component = row->pick.id;
    int const code = Interface_GetClientCode(core->interface, node);

    switch( row->action )
    {
    case REVCONFIG_MINIMENU_IF_BUTTON:
        if( code > 0 && !handle_client_button(core, code) )
            return true;
        break;
    case REVCONFIG_MINIMENU_IF_BUTTON_TOGGLE:
    case REVCONFIG_MINIMENU_IF_BUTTON_SELECT:
        break;
    case REVCONFIG_MINIMENU_CLOSE_MODAL:
        GameCore_CloseGameframeModals(core);
        return true;
    default:
        return false;
    }
    SESSION_SEND(core->session, net_out_if_button(OUT, component));
    if( row->action != REVCONFIG_MINIMENU_IF_BUTTON )
        set_button_varp(core, node, row->action == REVCONFIG_MINIMENU_IF_BUTTON_TOGGLE);
    else if( code == RS_CC_LOGOUT )
        Session_Logout(core->session);
    return true;
}

bool
GameCore_RunItemOption2004(
    struct GameCore* core,
    struct UIMinimenuOption const* row)
{
    struct UIMinimenuPick const* const pick = &row->pick;
    int const op = row->action_index + 1;

    switch( row->action )
    {
    case REVCONFIG_MINIMENU_OPHELD1:
    case REVCONFIG_MINIMENU_OPHELD2:
    case REVCONFIG_MINIMENU_OPHELD3:
    case REVCONFIG_MINIMENU_OPHELD4:
    case REVCONFIG_MINIMENU_OPHELD5:
        SESSION_SEND(
            core->session,
            net_out_opheld(OUT, op, pick->tertiary_id, pick->secondary_id, pick->id));
        return true;
    case REVCONFIG_MINIMENU_INV_BUTTON1:
    case REVCONFIG_MINIMENU_INV_BUTTON2:
    case REVCONFIG_MINIMENU_INV_BUTTON3:
    case REVCONFIG_MINIMENU_INV_BUTTON4:
    case REVCONFIG_MINIMENU_INV_BUTTON5:
        SESSION_SEND(
            core->session,
            net_out_inv_button(OUT, op, pick->tertiary_id, pick->secondary_id, pick->id));
        return true;
    default:
        return false;
    }
}

/* ---- an item is dropped ---- */

/* Each between the two makes room. */
static void
insert_item(
    struct GameCore* core,
    int grid,
    int from,
    int to)
{
    int const way = to > from ? 1 : -1;

    for( ; from != to; from += way )
        InvManager_SwapSlots(&core->invs, grid, from, from + way);
}

void
GameCore_MoveItem2004(
    struct GameCore* core,
    struct InterfaceCell const* from,
    struct InterfaceCell const* to)
{
    int const code = Interface_GetClientCode(
        core->interface, Interface_FindNode(core->interface, from->component));
    bool const inserts = core->client_varps.bank_inserts && code == CODE_BANK && to->obj >= 0;

    if( to->component != from->component )
        return; /* the client of 2004 knows no such thing */
    if( inserts )
        insert_item(core, from->component, from->sub, to->sub);
    else
        InvManager_SwapSlots(&core->invs, from->component, from->sub, to->sub);
    GameCore_NotifyInventoryChanged(core, from->component);
    SESSION_SEND(
        core->session,
        net_out_inv_buttond(
            OUT, from->component, from->obj, from->sub, to->component, to->obj, to->sub, inserts));
}

/* ---- what v3's walk asks ---- */

static int
answer_slot_item(
    struct GameCore* core,
    int grid,
    int slot,
    struct UIInvSlotData* out)
{
    struct InvSlot in;

    if( !InvManager_GetSlot(&core->invs, grid, slot, &in) )
        return 0;
    *out = (struct UIInvSlotData){ .obj_id = in.obj_id, .obj_count = in.obj_count, .scene_id = -1 };
    if( in.obj_id >= 0 )
        out->scene_id = GameCore_LockItemIcon(core, in.obj_id, in.obj_count, SCENE_ICON_SHADOW);
    return 1;
}

bool
GameCore_AnswerTreeRequest2004(
    struct GameCore* core,
    struct UITreeHostRequest* request,
    int* answer)
{
    struct RS_SessionInfo* const said = &Session_GetServerInfo(core->session)->info;
    int32_t node;

    switch( request->kind )
    {
    case UITREE_HOST_GET_INV_SOURCE_SLOT:
        *answer = answer_slot_item(
            core,
            request->u.get_inv_source_slot.source_id,
            request->u.get_inv_source_slot.slot,
            request->u.get_inv_source_slot.out);
        return true;
    case UITREE_HOST_SET_SELECTED_TAB:
        GameCore_SelectTab(core, request->u.set_selected_tab.tabno);
        *answer = 1;
        return true;
    /* Conditions_Update has written both into the node. */
    case UITREE_HOST_IS_ACTIVE:
        node = request->u.is_active.node;
        *answer = node >= 0 && UITree_CompCs1Active(request->u.is_active.tree, node);
        return true;
    case UITREE_HOST_EVAL_TEXT_PLACEHOLDER:
        node = request->u.eval_text_placeholder.node;
        assert(request->u.eval_text_placeholder.script_idx < UITREE_CS1_VALUE_MAX);
        *answer = UITree_CompCs1Values(
            request->u.eval_text_placeholder.tree,
            node)[request->u.eval_text_placeholder.script_idx];
        return true;
    case UITREE_HOST_GET_MULTIWAY:
        *answer = RS_SessionInfo_Multiway(said) == 1 && !GameCore_HasCombatAreaSign(core);
        return true;
    case UITREE_HOST_GET_REBOOT_TIMER:
        *request->u.get_reboot_timer.out_text =
            RS_SessionInfo_RebootTimerText(said, CYCLES_A_SECOND);
        *answer = *request->u.get_reboot_timer.out_text != NULL;
        return true;
    case UITREE_HOST_GET_HOVERTEXT_STATE:
        *request->u.get_hovertext_state.out = &core->pointer.hover_text;
        *answer = 1;
        return true;
    default:
        return GameCore_AnswerTreeChatRequest(core, request, answer);
    }
}

/* 0 is the loudest; each step takes 4 decibels away, and 4 is nothing. */
static int
volume_level_to_percent(int level)
{
    static int const k_percent[] = { 100, 63, 40, 25 };

    return level >= 0 && level < VOLUME_OFF ? k_percent[level] : 0;
}

/* They are the server's to keep, so they are not written into the settings of this machine. */
static void
apply_volumes(struct GameCore* core)
{
    GameCore_SetVolumes(
        core,
        &(struct SoundVolumes){
            .master = VOLUME_FULL_PERCENT, /* the client of 2004 knows no such thing */
            .music = volume_level_to_percent(core->client_varps.music),
            .effects = volume_level_to_percent(core->client_varps.sounds),
            .area = volume_level_to_percent(core->client_varps.sounds),
        });
    GameCore_SetMusicLevel2004(core, core->client_varps.music); /* in its own steps */
}

void
GameCore_ResetClientVarps(struct GameCore* core)
{
    memset(&core->client_varps, 0, sizeof(core->client_varps));
    apply_volumes(core);
}

void
GameCore_ApplyClientVarp(
    struct GameCore* core,
    int varp)
{
    int const value = PlayerData_GetVarp(core->player_data, varp);

    switch( PlayerData_GetVarpClientCode(core->player_data, varp) )
    {
    case VARP_MUSIC_VOLUME:
        core->client_varps.music = value;
        apply_volumes(core);
        break;
    case VARP_SOUND_VOLUME:
        core->client_varps.sounds = value;
        apply_volumes(core);
        break;
    case VARP_ONE_BUTTON:
        core->client_varps.one_mouse_button = value == 1;
        break;
    case VARP_SPLIT_LETTERS:
        core->client_varps.split_letters = value != 0;
        GameCore_InvalidateChatBox(core);
        break;
    case VARP_PLAIN_SPEECH:
        core->client_varps.plain_speech = value != 0;
        break;
    case VARP_BANK_INSERTS:
        core->client_varps.bank_inserts = value == 1;
        break;
    default:
        break;
    }
}

/* ---- what the client writes ---- */

void
GameCore_StepClientComponents(struct GameCore* core)
{
    bool const caret = core->step_count % CARET_STEPS < CARET_STEPS / 2;
    bool const all =
        core->client_components_dirty || Interface_HasNewClientComponents(core->interface);
    struct ClientComponentValues const rows = {
        .friends = &core->friends,
        .welcome = &Session_GetServerInfo(core->session)->info.welcome,
        .report_name = core->report.name,
        .caret_visible = caret,
        .is_staff = Session_Player(core->session).staff_mod_level >= 1,
        .mute_selected = core->report.mute_selected,
        .is_woman = core->character_design.gender != 0,
    };

    if( all )
        Interface_WriteClientComponents(core->interface, &rows);
    else if( core->step_count % (CARET_STEPS / 2) == 0 && GameCore_IsReportOpen(core) )
        Interface_WriteReportName(core->interface, &rows);
    core->client_components_dirty = false;
}
